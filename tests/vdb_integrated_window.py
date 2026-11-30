"""Run the host toolbar against a disposable, process-owned HTTPS simulator."""
import argparse
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import time


def run(driver, simulator):
    sys.path.insert(0, str(simulator))
    from local_tls import generate

    with tempfile.TemporaryDirectory(prefix="vdb-integrated-window-") as folder:
        state = Path(folder) / "session"
        state.mkdir()
        certs = state / "tls"
        generate(certs, "self-signed")
        ready = state / "server.json"
        command = [sys.executable, "-B", str(simulator / "server.py"), "--simulate-cec",
                   "--state", str(state / "platform"), "--ready-file", str(ready),
                   "--helper-port", "0", "--port", "0", "--tls-cert", str(certs / "server.pem"),
                   "--tls-key", str(certs / "server.key")]
        with subprocess.Popen(command) as platform:
            try:
                deadline = time.monotonic() + 30
                while not ready.exists():
                    if platform.poll() is not None or time.monotonic() >= deadline:
                        raise RuntimeError("The local HTTPS service did not become ready")
                    time.sleep(0.05)
                env = {**os.environ, "QT_QPA_PLATFORM": "offscreen",
                       "PALEO_VDB_SIM_PYTHON": sys.executable,
                       "PALEO_VDB_SIM_HELPER_PORT": "invalid-parent-value",
                       "PALEO_VDB_SIM_ISSUER": "invalid-parent-issuer"}
                subprocess.run([str(driver), str(state), folder], check=True, env=env, timeout=150)
            finally:
                platform.terminate()
                platform.wait(timeout=15)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--driver", required=True, type=Path)
    parser.add_argument("--simulator", required=True, type=Path)
    args = parser.parse_args()
    run(args.driver.resolve(), args.simulator.resolve())
