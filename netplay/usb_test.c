/* Supply synthetic hardware to the pinned runtime's real report encoder. */
#include "usb_bridge.h"
#include "usb/usb_gamepad.h"
#include "input/xinput_xbox.h"
#include <string.h>

_Static_assert(offsetof(XBOX_INPUT_STATE, Gamepad) == 4, "unexpected packet prefix");
_Static_assert(sizeof(XBOX_GAMEPAD) == 18, "unexpected gamepad size");
_Static_assert(offsetof(XBOX_GAMEPAD, bAnalogButtons) == 2, "unexpected pressure offset");
_Static_assert(offsetof(XBOX_GAMEPAD, sThumbLX) == 10, "unexpected axis offset");

static etm_report device;
static int connected, published;
static etm_report previous;

DWORD GetTickCount(void) { return 0; }
uint32_t nv2a_pb_exec_flip_count(void) { return 0; }
int xbox_FramebufferKeyDown(int vk) { (void)vk; return 0; }
void recomp_menu_pad(int pad, uint8_t *report) { (void)pad; (void)report; }

static SHORT axis(int offset)
{
    return (SHORT)(device.bytes[offset] | device.bytes[offset + 1] << 8);
}

DWORD xbox_InputGetState(DWORD port, XBOX_INPUT_STATE *state)
{
    if (port || !connected) return 1;
    memset(state, 0, sizeof *state);
    XBOX_GAMEPAD *g = &state->Gamepad;
    g->wButtons = (WORD)axis(2);
    memcpy(g->bAnalogButtons, device.bytes + 4, 8);
    g->sThumbLX = axis(12);
    g->sThumbLY = axis(14);
    g->sThumbRX = axis(16);
    g->sThumbRY = axis(18);
    return 0;
}

int test_usb_sample(etm_report *sample)
{
    device = *sample;
    connected = 1;
    uint8_t out[20];
    if (usb_gamepad_report(0, out, 19) != 0 ||
        usb_gamepad_report(0, out, sizeof out) != 20 ||
        memcmp(out, published ? previous.bytes : device.bytes, 20) ||
        !etm_usb_local(sample) || memcmp(sample->bytes, device.bytes, 20)) return 0;
    return 1;
}

int test_usb_pair(const etm_report seats[2])
{
    etm_usb_publish(seats);
    previous = seats[0];
    published = 1;
    connected = 0;
    for (int i = 0; i < 4; ++i) {
        int pad = 1 - i % 2;
        uint8_t out[32];
        if (usb_gamepad_report(pad, out, sizeof out) != 20 ||
            memcmp(out, seats[pad].bytes, 20)) return 0;
    }
    unsigned counts[2];
    etm_usb_counts(counts);
    if (counts[0] != 3 || counts[1] != 2) return 0;
    etm_usb_counts(counts);
    return !counts[0] && !counts[1];
}

int test_usb_reset(void)
{
    etm_report out, neutral = {{0, 20}};
    etm_usb_publish(NULL);
    if (etm_usb_local(&out) || usb_gamepad_report(1, out.bytes, 20) != 20 ||
        memcmp(out.bytes, neutral.bytes, 20)) return 0;
    connected = 1;
    device = neutral;
    device.bytes[4] = 255;
    device.bytes[13] = 128;
    return usb_gamepad_report(0, out.bytes, 20) == 20 && !memcmp(out.bytes, device.bytes, 20);
}
