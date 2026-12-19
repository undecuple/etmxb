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


def run(server, client, policy, route):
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
        host = stack.enter_context(process([client, "host"], env))
        code = receive(host, rb"INVITE ([0-9A-HJKMNP-TV-Z]{8})", "missing invite")[1]
        guest = stack.enter_context(process([client, "join"], env))
        guest.stdin.write(code + b"\n")
        guest.stdin.flush()

        # Neither process may leave until its peer has checked the last input.
        expected = f"PASS {route} 180".encode("ascii")
        for peer in (host, guest):
            receive(peer, expected, "wrong route or incomplete exchange")
        for peer in (host, guest):
            peer.stdin.write(b"done\n")
            peer.stdin.flush()
        for peer in (host, guest):
            if peer.wait() != 0:
                raise RuntimeError("client failed during shutdown")
        if service.poll() is not None:
            raise RuntimeError("dev server stopped unexpectedly")
    print(f"PASS {route}: both processes verified 180 steps")


def timeout(signum, frame):
    raise TimeoutError("loopback deadline expired")


if __name__ == "__main__":
    if len(sys.argv) != 3:
        sys.exit("usage: open_net_loopback.py SERVER INPUT_TEST")
    server, client = (Path(arg).resolve() for arg in sys.argv[1:])
    signal.signal(signal.SIGALRM, timeout)
    for policy, route in (("direct", "direct"), ("only", "relay")):
        signal.alarm(60)
        try:
            run(server, client, policy, route)
        except (OSError, RuntimeError) as error:
            sys.exit(f"{route} loopback failed: {error}")
        finally:
            signal.alarm(0)
