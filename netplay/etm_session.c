#include "etm_session.h"
#include "psnr_lockstep.h"
#include <stdlib.h>
#include <string.h>

enum { REPORT_BODY = 18 };
_Static_assert(REPORT_BODY <= PSNR_LS_MAX_INPUT, "controller input exceeds kit limit");
_Static_assert(PSNR_PAIR_KEY_LEN == 32, "unexpected compatibility key size");

struct etm_session {
    psnr_pair *pair;
    psnr_lockstep *sync;
    etm_report reports[2];
    uint64_t completed;
    unsigned written;
    int delay, ordered, submitted, delivered, failed, peer_left;
};

static int fail(etm_session *s)
{
    s->failed = 1;
    return ETM_FAILED;
}

etm_session *etm_start(const char *invite, const char *name,
                       const uint8_t profile[31], int delay)
{
    psnr_pair_config cfg;
    if (!profile || !name || !*name || strlen(name) >= sizeof cfg.name ||
        delay < 1 || delay > PSNR_LS_MAX_DELAY || psnr_pair_config_from_env(&cfg) != 1)
        return NULL;
    /* Never inherit a numeric room or switch a failed invite to a public join. */
    cfg.role = invite ? PSNR_PAIR_GUEST : PSNR_PAIR_HOST;
    cfg.public_room = 0;
    cfg.room = 0;
    cfg.code[0] = 0;
    if (invite && (strlen(invite) != PSNR_PAIR_CODE_LEN ||
                   psnr_pair_parse_room(invite, NULL, cfg.code) != PSNR_PAIR_ROOM_CODE))
        return NULL;
    strcpy(cfg.title, "DEVL00001_00");
    strcpy(cfg.name, name);
    memcpy(cfg.compat_key, profile, 31);
    cfg.compat_key[31] = (uint8_t)delay;
    etm_session *s = calloc(1, sizeof *s);
    if (!s) return NULL;
    s->delay = delay;
    s->pair = psnr_pair_start(&cfg);
    if (!s->pair) { free(s); return NULL; }
    return s;
}

static void session_event(void *user, const psnr_lockstep_event *event)
{
    etm_session *s = user;
    if (event->type == PSNR_LS_EVENT_PEER_LEFT &&
        (event->pair_error == PSNR_PAIR_E_NONE || event->pair_error == PSNR_PAIR_E_PEER_LEFT))
        s->peer_left = 1;
}

int etm_error(const etm_session *s)
{
    if (!s) return ETM_OTHER;
    if (!s->failed) return ETM_NO_ERROR;
    if (psnr_pair_error(s->pair) == PSNR_PAIR_E_INCOMPATIBLE) return ETM_INCOMPATIBLE;
    psnr_lockstep_status_t status;
    if (s->sync && psnr_lockstep_status(s->sync, &status) == PSNR_LS_OK) {
        if (status.desync_frame) return ETM_DESYNC;
        if (s->peer_left) return ETM_PEER_LEFT;
        if (status.peer_gone) return ETM_DISCONNECTED;
    }
    return ETM_OTHER;
}

int etm_connect(etm_session *s)
{
    if (!s || s->failed) return ETM_FAILED;
    if (s->sync) return ETM_READY;
    int state = psnr_pair_step(s->pair, 25);
    if (state == PSNR_PAIR_FAILED) return fail(s);
    if (state != PSNR_PAIR_READY) return ETM_PENDING;
    psnr_lockstep_config cfg;
    psnr_lockstep_config_init(&cfg);
    cfg.input_size = REPORT_BODY;
    cfg.delay = s->delay;
    cfg.hash_every = 30;
    psnr_lockstep_callbacks callbacks = {0};
    callbacks.user = s;
    callbacks.on_event = session_event;
    s->sync = psnr_lockstep_start(s->pair, &cfg, &callbacks);
    return s->sync ? ETM_READY : fail(s);
}

const char *etm_invite(const etm_session *s)
{
    return s && !s->failed && !s->sync && psnr_pair_is_host(s->pair)
        ? psnr_pair_code(s->pair) : "";
}

static int healthy(const etm_session *s, psnr_lockstep_status_t *status)
{
    return s && !s->failed && s->sync &&
        psnr_lockstep_status(s->sync, status) == PSNR_LS_OK &&
        !status->desync_frame && !status->peer_gone;
}

static int poll_inputs(etm_session *s, const etm_report *local, etm_report seats[2])
{
    if (!s || s->failed || !s->sync || s->delivered || !seats) return ETM_FAILED;
    if (!s->submitted) {
        if (!local || local->bytes[0] || local->bytes[1] != 20 ||
            psnr_lockstep_add_local_input(s->sync, local->bytes + 2) != PSNR_LS_OK)
            return fail(s);
        s->submitted = 1;
    }
    etm_report next[2] = {{{0, 20}}, {{0, 20}}};
    int result = psnr_lockstep_frame_inputs(s->sync, next[0].bytes + 2, next[1].bytes + 2, 10);
    psnr_lockstep_status_t status;
    if (!healthy(s, &status)) return fail(s);
    if (result == PSNR_LS_WAITING) return ETM_PENDING;
    if (result != PSNR_LS_OK) return fail(s);
    memcpy(s->reports, next, sizeof next);
    memcpy(seats, next, sizeof next);
    s->written = 0;
    s->delivered = 1;
    return ETM_READY;
}

static int write_pad(etm_session *s, uint64_t update, unsigned seat,
                      void *state, size_t capacity)
{
    if (!s || s->failed || !s->delivered || !update || update != s->completed + 1 ||
        seat >= 2 || !state || capacity < 4 + REPORT_BODY) return ETM_FAILED;
    memcpy((uint8_t *)state + 4, s->reports[seat].bytes + 2, REPORT_BODY);
    s->written |= 1u << seat;
    return ETM_READY;
}

int etm_inputs(etm_session *s, const etm_report *local, etm_report seats[2])
{
    if (!s || s->ordered) return ETM_FAILED;
    return poll_inputs(s, local, seats);
}

int etm_write_gamepad(etm_session *s, uint64_t update, unsigned seat,
                      void *state, size_t capacity)
{
    if (!s || s->ordered) return ETM_FAILED;
    return write_pad(s, update, seat, state, capacity);
}

int etm_convert(etm_session *s, uint64_t update, unsigned seat,
                const etm_report *local, void *state, size_t capacity)
{
    if (!s || !s->sync || s->failed || !state || capacity < 4 + REPORT_BODY ||
        !update || update != s->completed + 1 || seat > 1) return ETM_FAILED;
    if (seat == 0) {
        if (s->delivered || (s->submitted && !s->ordered) ||
            (s->submitted ? local != NULL : local == NULL)) return ETM_FAILED;
        s->ordered = 1;
        etm_report pair[2];
        int rc = poll_inputs(s, local, pair);
        if (rc != ETM_READY) return rc;
    } else if (!s->ordered || local || s->written != 1 || !s->delivered) {
        return ETM_FAILED;
    }
    return write_pad(s, update, seat, state, capacity);
}

int etm_finish(etm_session *s, uint64_t state_hash)
{
    if (!s || s->failed || !s->delivered || s->written != 3) return ETM_FAILED;
    psnr_lockstep_end_frame(s->sync, state_hash);
    ++s->completed;
    s->ordered = s->delivered = s->submitted = 0;
    psnr_lockstep_status_t status;
    return healthy(s, &status) ? ETM_READY : fail(s);
}

int etm_route(const etm_session *s)
{
    psnr_lockstep_status_t status;
    if (!healthy(s, &status)) return 0;
    if (status.path == PSNR_PAIR_PATH_DIRECT) return ETM_DIRECT;
    if (status.path == PSNR_PAIR_PATH_RELAY) return ETM_RELAY;
    return 0;
}

uint32_t etm_comparisons(const etm_session *s)
{
    psnr_lockstep_status_t status;
    return healthy(s, &status) ? status.hashes_compared : 0;
}

void etm_close(etm_session *s)
{
    if (!s) return;
    if (s->sync) psnr_lockstep_close(s->sync);
    psnr_pair_close(s->pair);
    free(s);
}
