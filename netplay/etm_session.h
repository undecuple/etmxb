#ifndef ETM_SESSION_H
#define ETM_SESSION_H

#include <stdint.h>

typedef struct etm_session etm_session;
typedef struct { uint8_t bytes[20]; } etm_report;
enum { ETM_FAILED = -1, ETM_PENDING = 0, ETM_READY = 1 };
enum { ETM_NO_ERROR, ETM_INCOMPATIBLE, ETM_DESYNC, ETM_PEER_LEFT, ETM_DISCONNECTED, ETM_OTHER };
/* Reason for a terminal session failure. */
int etm_error(const etm_session *s);
enum { ETM_DIRECT = 1, ETM_RELAY = 2 };

/* One owner thread. Read PSNR_SERVER and PSNR_PAIR_RELAY before starting
 * threads. Pass NULL to host, or an eight-character invite to join.
 * The profile must cover the build, mode and simulation settings. */
etm_session *etm_start(const char *invite, const char *name,
                       const uint8_t profile[31], int delay);
int etm_connect(etm_session *s);
const char *etm_invite(const etm_session *s);

/* Poll once per simulation step, retrying PENDING without advancing the game.
 * The first sample is latched until delivery. Publish the completed pair to the
 * USB thread as a unit. Call finish after advancing exactly one simulation step. */
int etm_inputs(etm_session *s, const etm_report *local, etm_report seats[2]);
int etm_finish(etm_session *s, uint64_t state_hash);
int etm_route(const etm_session *s);
uint32_t etm_comparisons(const etm_session *s);
void etm_close(etm_session *s);

#endif
