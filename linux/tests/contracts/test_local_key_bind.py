import os
import select
import socket
import subprocess
import sys
import tempfile
from pathlib import Path


def main(binary):
    with tempfile.TemporaryDirectory() as home:
        key = Path(home) / "local.key"
        env = dict(os.environ, HOME=home, TAILREMOTE_SETTINGS_PATH=f"{home}/settings.json")
        with socket.socket() as sock:
            sock.bind(("127.0.0.1", 0))
            port = str(sock.getsockname()[1])

        up = [binary, "up", "--no-serve", "--port", port]
        with subprocess.Popen(up, env=env, stdout=subprocess.PIPE) as host:
            try:
                if not select.select([host.stdout], [], [], 10)[0] or not host.stdout.readline():
                    raise AssertionError("Host did not start")
                original = key.read_bytes()
                ctime = key.stat().st_ctime_ns
                second = subprocess.run([*up, "--direct"], env=env, stderr=subprocess.PIPE, text=True, timeout=10)
                assert second.returncode == 1 and port in second.stderr, second.stderr
                assert key.exists(), "Failed bind removed the running host's key"
                assert key.read_bytes() == original and key.stat().st_ctime_ns == ctime
                assert host.poll() is None
                subprocess.run([binary, "status", "--port", port], env=env, check=True, timeout=5)
            finally:
                host.terminate()
                host.wait(timeout=5)
        assert host.returncode == 0
        assert not key.exists()


if __name__ == "__main__":
    main(sys.argv[1])
