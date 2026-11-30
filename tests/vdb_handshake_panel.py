"""Exercise the installed-style Qt panel and SDK across one local CEC/HTTPS session."""
import argparse
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
from threading import Thread
import time
from queue import Queue, Empty


def exercise(args, root):
    sys.path.insert(0, str(args.simulator.resolve()))
    from handshake_flow import helper_response
    from local_access import TEST_LOGIN, TEST_PASSWORD
    from local_tls import generate

    certificates = root / "certificates"
    unrelated = root / "unrelated"
    generate(certificates, args.tls)
    generate(unrelated, "self-signed")
    project = root / "project"
    project.mkdir()
    ready_file = root / "ready.json"
    state = root / "platform"
    server = subprocess.Popen([
        sys.executable, "-B", str(args.simulator / "server.py"), "--state", str(state),
        "--port", "0", "--helper-port", "0", "--ready-file", str(ready_file), "--simulate-cec",
        "--tls-cert", str(certificates / "server.pem"), "--tls-key", str(certificates / "server.key")])
    gui = None
    try:
        deadline = time.monotonic() + 15
        while not ready_file.is_file():
            if server.poll() is not None or time.monotonic() >= deadline:
                raise RuntimeError("Local handshake server did not become ready")
            time.sleep(.05)
        ready = json.loads(ready_file.read_bytes())
        env = dict(os.environ, QT_QPA_PLATFORM="offscreen",
                   PALEO_VDB_SIM_API_PORT=str(ready["apiPort"]),
                   PALEO_VDB_SIM_HELPER_PORT=str(ready["helperPort"]),
                   PALEO_VDB_SIM_CA=str(certificates / "trust.crt"))
        env.pop("PALEO_VDB_SIM_ISSUER", None)
        if args.tls == "chain":
            env["PALEO_VDB_SIM_ISSUER"] = str(certificates / "issuer.crt")

        # Keep the UI and its detached agent alive while the platform changes state.
        gui = subprocess.Popen([str(args.panel), "--handshake-panel", str(project), "--interactive"],
                               stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True, env=env)
        replies = Queue()
        def read_replies():
            for line in gui.stdout:
                replies.put(line.rstrip())
            replies.put(None)
        Thread(target=read_replies, daemon=True).start()
        def panel(expected):
            gui.stdin.write(expected + "\n")
            gui.stdin.flush()
            try:
                reply = replies.get(timeout=35)
            except Empty:
                raise RuntimeError(f"Workstation panel timed out checking {expected}") from None
            if reply != "verified " + expected:
                raise RuntimeError(f"Workstation panel failed checking {expected}")

        def post(path, payload):
            status, answer = helper_response(ready, path, payload)
            if status != 200 or answer.get("code") != 0:
                raise RuntimeError(f"Local handshake step failed at {path}")
            return answer.get("data")

        panel("unprovisioned")
        prepare = [str(args.driver), "--prepare", str(args.agent), str(project)]
        cold = subprocess.run(prepare, env=env, capture_output=True, timeout=60)
        if cold.returncode == 0 or b"Credential not found" not in cold.stderr or (project / "data.sqlite").exists():
            raise RuntimeError("Cold desktop preparation did not stop before creating its project")
        challenge = post("/local-cec/login", {"login": TEST_LOGIN, "password": TEST_PASSWORD})
        sms = json.loads((state / "local-cec-sms.json").read_bytes())
        if sms["challenge"] != challenge["challenge"]:
            raise RuntimeError("SMS challenge differs from the current login")
        session = post("/local-cec/verify", sms)
        post("/local-cec/connect", session)
        panel("unprovisioned")
        post("/save", post("/local-cec/grant", session))
        subprocess.run(prepare, check=True, timeout=60, env=env)
        panel("ready")
        subprocess.run([str(args.panel), "--handshake-panel", str(project), "untrusted"],
                       env=dict(env, PALEO_VDB_SIM_CA=str(unrelated / "trust.crt")), check=True, timeout=35)
        post("/local-cec/disconnect", session)
        panel("unprovisioned")
        post("/local-cec/connect", session)
        panel("unprovisioned")
        post("/save", post("/local-cec/grant", session))
        panel("ready")
        server.terminate()
        server.wait(timeout=10)
        panel("unavailable")
        gui.stdin.close()
        if gui.wait(timeout=15):
            raise RuntimeError("Workstation panel reported a verification failure")
    finally:
        if server.poll() is None:
            server.terminate()
        server.wait(timeout=10)
        if gui is not None:
            if not gui.stdin.closed:
                gui.stdin.close()
            try:
                gui.wait(timeout=15)
            except subprocess.TimeoutExpired:
                gui.kill()
                gui.wait()
            gui.stdout.close()
    print(f"Qt panel and SDK verified {args.tls} HTTPS registration, grants, disconnect and recovery")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("simulator", "panel", "driver", "agent"):
        parser.add_argument("--" + name, required=True, type=Path)
    parser.add_argument("--tls", required=True, choices=("self-signed", "chain"))
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="vdb-handshake-panel-") as temp:
        exercise(args, Path(temp))
