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

Both clients must verify 180 steps on each route, first direct and then forced
relay. The host owns port 1 and the guest owns port 2. Each report starts with
`00 14`. The remaining 18 bytes travel through lockstep. Three neutral steps
precede the delayed input stream. The test checks every byte and requires at
least four matching input-history hashes. Forced relay does not test failover.

## Integration requirements

Use one session owner. Supply a 31-byte compatibility fingerprint covering
the game, runtime, mode and deterministic settings. The last key byte records
input delay. The development title and synthetic profile are for testing only.
Keep invites private and use a trusted server.

Before enabling play, identify a repeatable simulation boundary, publish both
reports together for repeated USB reads and compare actual game state across
two instances. USB polling frequency and rendering cadence can vary. A passing
input test cannot establish deterministic gameplay.
