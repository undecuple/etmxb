#include "etm_session.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <time.h>
#endif

#ifdef ETM_TEST_DROP_DIRECT
#include <netinet/in.h>
#include <sys/socket.h>

/* Test process only. Preserve the server path and simulate loss to the peer. */
static unsigned server_port, dropped;
ssize_t __real_sendto(int, const void *, size_t, int, const struct sockaddr *, socklen_t);
ssize_t __wrap_sendto(int fd, const void *buf, size_t size, int flags,
                      const struct sockaddr *addr, socklen_t len)
{
    if (server_port && addr && len >= sizeof(struct sockaddr_in) && addr->sa_family == AF_INET &&
        ntohs(((const struct sockaddr_in *)addr)->sin_port) != server_port) {
        ++dropped;
        return (ssize_t)size;
    }
    return __real_sendto(fd, buf, size, flags, addr, len);
}
#endif

#ifdef ETM_TEST_USB
int test_usb_sample(etm_report *sample);
int test_usb_pair(const etm_report seats[2]);
int test_usb_reset(void);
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

static int barrier(const char *message)
{
    puts(message);
    fflush(stdout);
    char line[16];
    return !fgets(line, sizeof line, stdin) || strcmp(line, "done\n") != 0;
}

static int check_conversion(etm_session *s, uint64_t update, const etm_report seats[2])
{
    /* One leading guard byte makes the destination deliberately unaligned. */
    uint8_t buf[24], expected[24];
    memset(buf, 0x5a, sizeof buf);
    memcpy(expected, buf, sizeof buf);
    if (etm_write_gamepad(s, update - 1, 0, buf + 1, 22) != ETM_FAILED ||
        etm_write_gamepad(s, update + 1, 0, buf + 1, 22) != ETM_FAILED ||
        etm_write_gamepad(s, update, 2, buf + 1, 22) != ETM_FAILED ||
        etm_write_gamepad(s, update, 0, NULL, 22) != ETM_FAILED ||
        etm_write_gamepad(s, update, 0, buf + 1, 21) != ETM_FAILED ||
        memcmp(buf, expected, sizeof buf)) return 0;
    uint8_t states[2][24], want[2][24];
    memset(states, 0x5a, sizeof states);
    memcpy(want, states, sizeof want);
    if (etm_convert(s, update, 1, NULL, buf + 1, 22) != ETM_FAILED) return 0;
    unsigned first = (unsigned)(update & 1);
    for (int i = 0; i < 3; ++i) {
        unsigned seat = i < 2 ? first : 1 - first;
        memset(states[seat], 0x5a, sizeof states[seat]);
        memcpy(want[seat] + 5, seats[seat].bytes + 2, 18);
        if (etm_write_gamepad(s, update, seat, states[seat] + 1, 22) != ETM_READY ||
            memcmp(states, want, sizeof states)) return 0;
        if (i < 2 && etm_finish(s, 0) != ETM_FAILED) return 0;
    }
    return 1;
}

static int ordered_exchange(etm_session *s, int guest, int route, int stall)
{
    uint64_t hash = UINT64_C(14695981039346656037);
    for (int step = 0; step < STEPS; ++step) {
        uint64_t n = step + 1;
        etm_report local = sample(guest, step), scratch[2];
#ifdef ETM_TEST_USB
        if (!test_usb_sample(&local)) return 1;
#endif
        if (guest && stall && step == 12 && barrier("PAUSED")) return 1;
        uint8_t pads[2][24], want[2][24];
        memset(pads, 0xa5, sizeof pads);
        memcpy(want, pads, sizeof want);
        uint8_t *first = pads[0] + 1, *second = pads[1] + 1;
        if (etm_convert(s, n, 1, NULL, second, 22) != ETM_FAILED ||
            etm_convert(s, n, 0, NULL, first, 22) != ETM_FAILED ||
            etm_convert(s, n + 1, 0, &local, first, 22) != ETM_FAILED ||
            etm_convert(s, n, 0, &local, first, 21) != ETM_FAILED ||
            memcmp(pads, want, sizeof pads)) return 1;
        uint8_t initial[24];
        memcpy(initial, want[0], sizeof initial);
        /* Switch APIs for one complete update, then switch back. */
        int legacy = step == 60;
        int rc;
        if (legacy) {
            rc = etm_inputs(s, &local, scratch);
            while (rc == ETM_PENDING) rc = etm_inputs(s, NULL, scratch);
            if (rc != ETM_READY) return 1;
            rc = etm_write_gamepad(s, n, 0, initial + 1, 22);
        } else {
            rc = etm_convert(s, n, 0, &local, initial + 1, 22);
        }
        int deferred = rc == ETM_PENDING;
        if (!guest && stall && step == 12 + DELAY &&
            (rc != ETM_PENDING || barrier("WAITING"))) return 1;
        while (rc == ETM_PENDING) {
            if (memcmp(initial, want[0], sizeof initial) ||
                etm_convert(s, n, 0, &local, first, 22) != ETM_FAILED ||
                etm_convert(s, n, 1, NULL, second, 22) != ETM_FAILED ||
                etm_inputs(s, NULL, scratch) != ETM_FAILED ||
                etm_finish(s, hash) != ETM_FAILED ||
                memcmp(pads, want, sizeof pads)) return 1;
            rc = etm_convert(s, n, 0, NULL, first, 22);
        }
        if (rc != ETM_READY) return 1;
        if (deferred) {
            if (memcmp(initial, want[0], sizeof initial)) return 1;
        } else {
            memcpy(pads[0], initial, sizeof initial);
        }
        for (int seat = 0; seat < 2; ++seat) {
            etm_report expected = sample(seat, step - DELAY);
            memcpy(want[seat] + 5, expected.bytes + 2, 18);
            if (seat) {
                rc = legacy ? etm_write_gamepad(s, n, 1, second, 22)
                            : etm_convert(s, n, 1, NULL, second, 22);
                if (rc != ETM_READY) return 1;
            }
            if (etm_convert(s, n, seat, NULL, pads[1-seat] + 1, 22) != ETM_FAILED ||
                (!legacy && etm_write_gamepad(s, n, 1, first, 22) != ETM_FAILED) ||
                memcmp(pads, want, sizeof pads)) return 1;
            if (!seat && (etm_finish(s, hash) != ETM_FAILED ||
                          etm_convert(s, n, 1, &local, second, 22) != ETM_FAILED)) return 1;
            for (int i = 5; i < 23; ++i)
                hash = (hash ^ pads[seat][i]) * UINT64_C(1099511628211);
        }
#ifdef ETM_TEST_USB
        for (int i = 0; i < 2; ++i) {
            scratch[i] = sample(i, -1);
            memcpy(scratch[i].bytes + 2, pads[i] + 5, 18);
        }
        if (!test_usb_pair(scratch)) return 1;
#endif
        if (etm_finish(s, hash) != ETM_READY || etm_route(s) != route) return 1;
#ifdef _WIN32
        Sleep(16);
#else
        nanosleep(&(struct timespec){0, 16000000}, NULL);
#endif
    }
    if (etm_comparisons(s) < 4) return 1;
    return barrier(route == ETM_DIRECT ? "PASS direct 180" : "PASS relay 180");
}

static int exchange(etm_session *s, int guest, int route, const char *scenario)
{
    int announced = 0, result;
#ifdef ETM_TEST_DROP_DIRECT
    int attempted = 0;
#endif
    while ((result = etm_connect(s)) == ETM_PENDING) {
#ifdef ETM_TEST_DROP_DIRECT
        /* A final hello can also be sent when the pair becomes ready. */
        if (dropped) attempted = 1;
#endif
        if (!guest && !announced && strlen(etm_invite(s)) == 8) {
            printf("INVITE %s\n", etm_invite(s));
            fflush(stdout);
            announced = 1;
        }
    }
    if (!strcmp(scenario, "mismatch"))
        return result == ETM_FAILED && etm_error(s) == ETM_INCOMPATIBLE
            ? barrier("REJECT mismatch") : 1;
    if (result != ETM_READY || etm_route(s) != route) return 1;
#ifdef ETM_TEST_DROP_DIRECT
    if (server_port && !attempted) return 1;
#endif
    uint64_t hash = UINT64_C(14695981039346656037);
    if (!strcmp(scenario, "ordered") || !strcmp(scenario, "ordered-stall"))
        return ordered_exchange(s, guest, route, !strcmp(scenario, "ordered-stall"));
    int stalled = 0;
    for (int step = 0; step < STEPS; ++step) {
        etm_report seats[2], local = sample(guest, step);
        if (step == 12 && !strcmp(scenario, "leave")) {
            if (barrier("AT LEAVE")) return 1;
            if (guest) return 0;
        }
        if (guest && step == 12 && !strcmp(scenario, "stall") && barrier("PAUSED")) return 1;
#ifdef ETM_TEST_USB
        if (!test_usb_sample(&local)) return 1;
#endif
        uint8_t state[22];
        if (etm_write_gamepad(s, step + 1, 0, state, sizeof state) != ETM_FAILED) return 1;
        result = etm_inputs(s, &local, seats);
        if (!guest && step == 12 + DELAY && !strcmp(scenario, "stall")) {
            if (result != ETM_PENDING || barrier("WAITING")) return 1;
            stalled = 1;
        }
        while (result == ETM_PENDING) {
            if (etm_convert(s, step + 1, 0, NULL, state, sizeof state) != ETM_FAILED ||
                etm_convert(s, step + 1, 0, &local, state, sizeof state) != ETM_FAILED) return 1;
            if (etm_write_gamepad(s, step + 1, 1, state, sizeof state) != ETM_FAILED) return 1;
            result = etm_inputs(s, NULL, seats);
        }
        if (result == ETM_FAILED && !guest && !strcmp(scenario, "leave") &&
            step >= 12 && etm_error(s) == ETM_PEER_LEFT) return barrier("STOP leave");
        if (result == ETM_FAILED && !strcmp(scenario, "drift") &&
            step > 30 && etm_error(s) == ETM_DESYNC) return barrier("STOP drift");
        if (result != ETM_READY) return 1;
#ifdef ETM_TEST_USB
        if (!test_usb_pair(seats)) return 1;
#endif
        for (int player = 0; player < 2; ++player) {
            etm_report expected = sample(player, step - DELAY);
            if (memcmp(expected.bytes, seats[player].bytes, 20)) return 1;
            for (int i = 0; i < 20; ++i)
                hash = (hash ^ seats[player].bytes[i]) * UINT64_C(1099511628211);
        }
        etm_report delivered[2];
        memcpy(delivered, seats, sizeof delivered);
        memset(seats, 0, sizeof seats);
        if (!check_conversion(s, step + 1, delivered)) return 1;
        uint64_t reported = hash ^ (guest && step == 30 && !strcmp(scenario, "drift"));
        if (etm_finish(s, reported) != ETM_READY || etm_route(s) != route) return 1;
        /* Both hashes must be queued before either client can transmit step 31. */
        if (step == 30 && !strcmp(scenario, "drift") && barrier("HASHED")) return 1;
#ifdef _WIN32
        Sleep(16);
#else
        nanosleep(&(struct timespec){0, 16000000}, NULL);
#endif
    }
    if (strcmp(scenario, "normal") && strcmp(scenario, "stall")) return 1;
    if (!guest && !strcmp(scenario, "stall") && !stalled) return 1;
    if (etm_comparisons(s) < 4) return 1;
    printf("PASS %s %d\n", route == ETM_DIRECT ? "direct" : "relay", STEPS);
    fflush(stdout);
    char line[16];
    return !fgets(line, sizeof line, stdin) || strcmp(line, "done\n") != 0;
}

int main(int argc, char **argv)
{
    const char *server = getenv("PSNR_SERVER"), *policy = getenv("PSNR_PAIR_RELAY");
    if (argc != 3 || !server || strncmp(server, "127.0.0.1:", 10) ||
        !server[10] || strspn(server + 10, "0123456789") != strlen(server + 10) ||
        !policy) return 2;
    if (!strcmp(policy, "fallback")) {
#ifdef ETM_TEST_DROP_DIRECT
        server_port = (unsigned)strtoul(server + 10, NULL, 10);
        if (!server_port || server_port > 65535) return 2;
#else
        return 2;
#endif
    } else if (strcmp(policy, "direct") && strcmp(policy, "only")) return 2;
    int guest = !strcmp(argv[1], "join");
    if (!guest && strcmp(argv[1], "host")) return 2;
    char code[10];
    if (guest) {
        if (!fgets(code, sizeof code, stdin) || strlen(code) != 9 || code[8] != '\n')
            return 2;
        code[8] = 0;
    }
    static const uint8_t profile[31] = "etm-synthetic-reports-v1";
    int delay = DELAY + (guest && !strcmp(argv[2], "mismatch"));
    etm_session *s = etm_start(guest ? code : NULL, guest ? "Guest" : "Host", profile, delay);
    if (!s) return 1;
    int result = exchange(s, guest, !strcmp(policy, "direct") ? ETM_DIRECT : ETM_RELAY, argv[2]);
    etm_close(s);
#ifdef ETM_TEST_USB
    if (!test_usb_reset()) return 1;
#endif
    return result;
}
