#include "etm_session.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <time.h>
#endif

enum { DELAY = 3, STEPS = 180 };

static etm_report sample(int player, int step)
{
    etm_report report = {{0, 20}};
    if (step >= 0)
        for (int i = 2; i < 20; ++i)
            report.bytes[i] = (uint8_t)(player * 127 + step * 17 + i * 31);
    return report;
}

static int exchange(etm_session *s, int guest, int route)
{
    int announced = 0, result;
    while ((result = etm_connect(s)) == ETM_PENDING) {
        if (!guest && !announced && strlen(etm_invite(s)) == 8) {
            printf("INVITE %s\n", etm_invite(s));
            fflush(stdout);
            announced = 1;
        }
    }
    if (result != ETM_READY || etm_route(s) != route) return 1;
    uint64_t hash = UINT64_C(14695981039346656037);
    for (int step = 0; step < STEPS; ++step) {
        etm_report seats[2], local = sample(guest, step);
        result = etm_inputs(s, &local, seats);
        while (result == ETM_PENDING)
            result = etm_inputs(s, NULL, seats);
        if (result != ETM_READY) return 1;
        for (int player = 0; player < 2; ++player) {
            etm_report expected = sample(player, step - DELAY);
            if (memcmp(expected.bytes, seats[player].bytes, 20)) return 1;
            for (int i = 0; i < 20; ++i)
                hash = (hash ^ seats[player].bytes[i]) * UINT64_C(1099511628211);
        }
        if (etm_finish(s, hash) != ETM_READY || etm_route(s) != route) return 1;
#ifdef _WIN32
        Sleep(16);
#else
        nanosleep(&(struct timespec){0, 16000000}, NULL);
#endif
    }
    if (etm_comparisons(s) < 4) return 1;
    printf("PASS %s %d\n", route == ETM_DIRECT ? "direct" : "relay", STEPS);
    fflush(stdout);
    char line[16];
    return !fgets(line, sizeof line, stdin) || strcmp(line, "done\n") != 0;
}

int main(int argc, char **argv)
{
    const char *server = getenv("PSNR_SERVER"), *policy = getenv("PSNR_PAIR_RELAY");
    if (argc != 2 || !server || strncmp(server, "127.0.0.1:", 10) ||
        !server[10] || strspn(server + 10, "0123456789") != strlen(server + 10) ||
        !policy || (strcmp(policy, "direct") && strcmp(policy, "only"))) return 2;
    int guest = !strcmp(argv[1], "join");
    if (!guest && strcmp(argv[1], "host")) return 2;
    char code[10];
    if (guest) {
        if (!fgets(code, sizeof code, stdin) || strlen(code) != 9 || code[8] != '\n')
            return 2;
        code[8] = 0;
    }
    static const uint8_t profile[31] = "etm-synthetic-reports-v1";
    etm_session *s = etm_start(guest ? code : NULL, guest ? "Guest" : "Host", profile, DELAY);
    if (!s) return 1;
    int result = exchange(s, guest, !strcmp(policy, "direct") ? ETM_DIRECT : ETM_RELAY);
    etm_close(s);
    return result;
}
