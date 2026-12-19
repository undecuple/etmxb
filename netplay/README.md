# Open-Net controller exchange

This standalone test runs two native clients against a disposable loopback server.
It needs no game files. The game and launcher do not use this library yet.

## Run on Linux

Set `OPEN_NET_DIR` to an absolute path to [Open-Net](https://github.com/undecuple/open-net/tree/dfadec6d61cd8f1a06c30d2a9a5e96acbd4fb352)
at the linked revision. From the game repository root, run

```sh
cmake -S netplay -B build-net -DOPEN_NET_DIR="$OPEN_NET_DIR"
cmake --build build-net
go -C "$OPEN_NET_DIR" build -o "$PWD/build-net/server" ./server
python3 tests/open_net_loopback.py build-net/server build-net/etm-input-test
```

Both clients must verify 180 steps on direct and forced-relay connections.
On Linux both controller APIs run with outgoing peer datagrams dropped
while server traffic stays available. Each client must attempt direct
delivery while the connection is pending. The ordered case also pauses the
guest and checks that the host waits and resumes. This simulates loss on
loopback. It does not qualify internet play.

The direct tests also require both peers to reject different delay settings,
stop on a deliberately different hash at step 30, detect a departing guest
and resume after the guest pauses without losing its place.

The host owns port 1 and the guest owns port 2. Each report starts with
`00 14`. The remaining 18 bytes travel through lockstep. Three neutral steps
precede the delayed input stream. The test checks every byte and requires at
least four matching input-history hashes.

## Guest controller state

After `etm_inputs` returns `ETM_READY`, call `etm_write_gamepad` for seat 0
and seat 1 before the game applies its dead zones. Give it a writable Xbox
controller state of at least 22 bytes. It preserves the four-byte packet
number and writes the 18-byte body. Repeat reads use the same delivered pair.
Use a session-relative update number starting at 1, including neutral delay
steps. Keep counting across rounds.

If either write fails, stop before advancing the game. Call `etm_finish` with
the state hash only after both writes and one simulation update. Finishing
early or supplying invalid write arguments returns `ETM_FAILED` without
clearing earlier seat writes. Correct the arguments and retry the missing
seat before advancing. This changes the previous USB-only contract. Publishing
a USB pair alone no longer satisfies `etm_finish`.

The loopback test checks both seats,
stale and future updates, short buffers and repeated reads. It uses synthetic
state buffers. The game still needs to call the adapter.

## Integration requirements

Use one session owner. Supply a 31-byte compatibility fingerprint covering
the game, runtime, mode and deterministic settings. The last key byte records
input delay. The development title and synthetic profile are for testing only.
Keep invites private and use a trusted server.

Before enabling play, identify a repeatable simulation boundary, publish both
reports together for repeated USB reads and compare actual game state across
two instances. USB polling frequency and rendering cadence can vary. A passing
input test cannot establish deterministic gameplay.

## Xbox USB path on Linux

CI also checks out xboxrecomp v0.19.0, applies the port's USB patch and
configures the standalone test with `-DETM_TEST_USB=ON` and
`-DXBOXRECOMP_DIR=/absolute/path/to/patched/xboxrecomp`. Use a separate
build directory when testing this configuration.

The test supplies synthetic host hardware to the runtime's report encoder.
Each client samples its first physical pad before substituting network input.
Repeated reads of both virtual ports must return the published pair, including
when the local device is disconnected. Clearing the pair restores local input.
The lock protects one report read at a time. The simulation owner must still
prevent a step change between guest reads that belong to the same update.

For a private game build, configure the root project with `-DETM_USB_PROBE=ON`
and rebuild. Start the game with `RECOMP_SPEED_PROBE=1 RECOMP_USB_PADS=2`.
The probe preserves local controls. It logs elapsed-clock timestamps, the
world step counter when available, and per-port report counts since the
previous limiter call. Use disposable saves. Compare both pads in Versus
and a rematch. Record intervals with zero or multiple steps and missing or
repeated reads. The probe does not log input values or start a network session.
A limiter sample alone cannot identify the instruction that consumes input.

### Linux integration probe

Configure with `-DETM_BUILD_PROBE=ON` to build `libetm-probe.so` alongside
the static adapter. Load the library from a trusted test harness using the
ABI in `etm_session.h`. Keep the network owner on one thread. The shared
library omits the test executable's packet loss wrapper.

Successful main CI runs retain `linux-x64-loopback` for one day. Download
only from a verified main revision. In a fresh directory run
`sha256sum -c SHA256SUMS`, then `chmod +x open-net` and `./open-net dev`.
Use the printed loopback server setting for both peers. Keep invites private.
The archives include the adapter build recipe and pinned Open-Net sources
with their licenses. This developer kit contains no game or save files.

### Ordered controller conversion

Use `etm_convert` when the simulation reads seat zero and then seat one
exactly once per update. Sample the local pad once, even on the guest.
Pass the report to seat zero with the one-based update number. On
`ETM_PENDING`, keep the simulation paused and poll seat zero with a null
report. Each call accepts a fresh 22-byte destination. Only `ETM_READY`
writes the 18 controller bytes after the packet number.

After seat zero succeeds, call seat one with a null report. Advance the
simulation only after both succeed. Call `etm_finish` with the resulting
state hash before the next update. Stop on failure. Keep the session on
one thread and use one API per update. Callers that need repeated reads
or arbitrary seat order can use `etm_inputs` and `etm_write_gamepad`.
