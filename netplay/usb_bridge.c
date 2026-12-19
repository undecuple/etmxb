#include "usb_bridge.h"
#include <pthread.h>
#include <string.h>

/* The runtime calls usb_gamepad_report from a separate OHCI translation unit.
 * Keep the real input, movie and menu processing outside the snapshot lock. */
int __real_usb_gamepad_report(int pad, uint8_t *out, int max);
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static etm_report local, frozen[2];
static unsigned polls[2];
static int active, sampled;

void etm_usb_publish(const etm_report seats[2])
{
    pthread_mutex_lock(&lock);
    active = seats != NULL;
    if (active) {
        memcpy(frozen, seats, sizeof frozen);
    } else {
        sampled = 0;
        memset(frozen, 0, sizeof frozen);
        memset(&local, 0, sizeof local);
    }
    pthread_mutex_unlock(&lock);
}

int etm_usb_local(etm_report *report)
{
    pthread_mutex_lock(&lock);
    int valid = sampled;
    if (valid) *report = local;
    pthread_mutex_unlock(&lock);
    return valid;
}

void etm_usb_counts(unsigned counts[2])
{
    pthread_mutex_lock(&lock);
    memcpy(counts, polls, sizeof polls);
    polls[0] = polls[1] = 0;
    pthread_mutex_unlock(&lock);
}

int __wrap_usb_gamepad_report(int pad, uint8_t *out, int max)
{
    int n = __real_usb_gamepad_report(pad, out, max);
    if (pad < 0 || pad > 1 || n != 20 || out[0] || out[1] != 20) return n;
    pthread_mutex_lock(&lock);
    ++polls[pad];
    if (pad == 0) {
        memcpy(local.bytes, out, 20);
        sampled = 1;
    }
    if (active) memcpy(out, frozen[pad].bytes, 20);
    pthread_mutex_unlock(&lock);
    return n;
}
