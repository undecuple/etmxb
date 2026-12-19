"""Drive the standalone input test over direct and forced-relay loopback links."""
from contextlib import ExitStack, contextmanager
from pathlib import Path
import re
import signal
import subprocess
import sys


@contextmanager
def process(command, env):
    with subprocess.Popen(command, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                          stderr=subprocess.DEVNULL, env=env) as child:
        try:
            yield child
        finally:
            if child.poll() is None:
                child.kill()


def receive(child, pattern, stage):
    # Never echo the invite or other process output on failure.
    line = child.stdout.readline(512)
    match = re.fullmatch(pattern + rb"\n", line)
    if not match:
        raise RuntimeError(stage)
    return match


def release(peer):
    peer.stdin.write(b"done\n")
    peer.stdin.flush()


def run(server, client, policy, route, scenario):
    with ExitStack() as stack:
        service = stack.enter_context(process([server, "dev"], {}))
        for _ in range(20):
            line = service.stdout.readline(512)
            endpoint = re.fullmatch(rb"\s*PSNR_SERVER=(127\.0\.0\.1:[0-9]+)\n", line)
            if endpoint:
                break
            if not line:
                raise RuntimeError("dev server exited during startup")
        else:
            raise RuntimeError("missing loopback server address")

        env = {"PSNR_SERVER": endpoint[1].decode("ascii"), "PSNR_PAIR_RELAY": policy}
        host = stack.enter_context(process([client, "host", scenario], env))
        code = receive(host, rb"INVITE ([0-9A-HJKMNP-TV-Z]{8})", "missing invite")[1]
        guest = stack.enter_context(process([client, "join", scenario], env))
        guest.stdin.write(code + b"\n")
        guest.stdin.flush()

        if scenario in ("drift", "leave"):
            marker = b"HASHED" if scenario == "drift" else b"AT LEAVE"
            for peer in (host, guest):
                receive(peer, marker, "missing synchronization point")
            for peer in (host, guest):
                release(peer)
        if scenario in ("stall", "ordered-stall"):
            receive(guest, b"PAUSED", "guest did not pause")
            receive(host, b"WAITING", "host advanced without input")
            release(guest)
            release(host)
        expected = {"mismatch": b"REJECT mismatch", "drift": b"STOP drift",
                    "leave": b"STOP leave"}.get(scenario, f"PASS {route} 180".encode("ascii"))
        peers = (host,) if scenario == "leave" else (host, guest)
        for peer in peers:
            receive(peer, expected, "unexpected session result")
        for peer in peers:
            release(peer)
        for peer in (host, guest):
            if peer.wait() != 0:
                raise RuntimeError("client failed during shutdown")
        if service.poll() is not None:
            raise RuntimeError("dev server stopped unexpectedly")
    print(f"PASS {policy} {scenario} via {route}")


def timeout(signum, frame):
    raise TimeoutError("loopback deadline expired")


if __name__ == "__main__":
    if len(sys.argv) != 3:
        sys.exit("usage: open_net_loopback.py SERVER INPUT_TEST")
    server, client = (Path(arg).resolve() for arg in sys.argv[1:])
    signal.signal(signal.SIGALRM, timeout)
    cases = [("direct", "direct", case) for case in
             ("mismatch", "leave", "drift", "stall", "normal")]
    cases.append(("only", "relay", "normal"))
    if sys.platform.startswith("linux"):
        cases.append(("fallback", "relay", "normal"))
        cases.append(("fallback", "relay", "ordered-stall"))
    cases.extend([("direct", "direct", "ordered-stall"), ("only", "relay", "ordered")])
    for policy, route, scenario in cases:
        signal.alarm(60)
        try:
            run(server, client, policy, route, scenario)
        except (OSError, RuntimeError) as error:
            sys.exit(f"{policy} {scenario} loopback failed: {error}")
        finally:
            signal.alarm(0)
