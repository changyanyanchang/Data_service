"""Run the relocated SDK's local platform and workstation against an existing project."""
import argparse
from contextlib import contextmanager
import json
import os
from pathlib import Path
import shutil
import signal
import stat
import subprocess
import sys
import tempfile
import time

from vdb_target_crs import verified_wellhead


@contextmanager
def temporary_install():
    root = Path(tempfile.mkdtemp(prefix="paleo-vdb-installed-")).resolve()
    try:
        yield root
    finally:
        if root.parent != Path(tempfile.gettempdir()).resolve() or not root.name.startswith("paleo-vdb-installed-"):
            raise RuntimeError("Invalid temporary installation path")
        # The worker acknowledges stop before draining its final IPC reply.
        # Windows holds its image mapped briefly after the last driver exits.
        def remove_sealed_asset(func, path, exc):
            if os.name=="nt" and issubclass(exc[0], PermissionError) and Path(path).is_file():
                # The project deliberately seals downloaded bytes read-only.
                os.chmod(path, stat.S_IREAD | stat.S_IWRITE)
                func(path)
            else:
                raise exc[1]
        deadline = time.monotonic() + 10
        while True:
            try:
                shutil.rmtree(root, onerror=remove_sealed_asset)
                break
            except PermissionError:
                if os.name != "nt" or time.monotonic() >= deadline:
                    raise
                time.sleep(.1)


def load(path):
    return json.loads(path.read_text(encoding="utf-8"))


def check(condition, message):
    if not condition:
        raise RuntimeError(message)


def stop_test_platform(ready_path):
    # This receipt is in a directory created privately for just this test.
    # Match the live instance again before terminating our detached child.
    if not ready_path.is_file():
        return
    from handshake_flow import helper_response
    ready = load(ready_path)
    try:
        status, reply = helper_response(ready, "/local-cec/status", {})
    except ConnectionError:
        return
    check(status == 200 and reply.get("data", {}).get("instanceId") == ready["instanceId"],
          "A different platform owns the test port")
    os.kill(ready["pid"], signal.SIGTERM)
    for _ in range(100):
        try:
            helper_response(ready, "/local-cec/status", {})
        except OSError:
            return
        time.sleep(.05)
    raise RuntimeError("Test platform did not stop")


def run(args, root, evidence):
    install_at = root / "first install"
    install = [str(args.cmake), "--install", str(args.build), "--prefix", str(install_at)]
    if args.config:
        install.extend(["--config", args.config])
    subprocess.run(install, check=True, stdout=subprocess.DEVNULL, timeout=120)
    relocated = root / "移动后 SDK"
    install_at.rename(relocated)
    bin_dir = relocated / "bin"
    runtime = bin_dir / "vdb-simulator"
    suffix = ".exe" if os.name == "nt" else ""
    agent = bin_dir / ("paleo_vdb_local_agent" + suffix)
    host = bin_dir / ("paleo_data_demo" + suffix)
    registration = runtime / "workstation-models.json"
    check(all(p.is_file() for p in (agent, host, runtime/"open_window.py", registration)),
          "Installed desktop, local agent, simulator entry point or registration is missing")
    models = load(registration)["models"]
    check(len({m["typeId"] for m in models if m["download"]}) == 21 and
          len({m["typeId"] for m in models if m["upload"]}) == 19, "Incorrect registered directions")
    sys.path.insert(0, str(runtime))
    from acceptance import LocalPeer

    project = root / "用户自选 工区"
    state = root / "本地服务 状态"
    receipt = evidence / "workstation.json"
    receiver_path = evidence / "receiver.json"
    env = dict(os.environ, PYTHONPATH="", PYTHONUTF8="1", PYTHONDONTWRITEBYTECODE="1",
               QT_QPA_PLATFORM="offscreen")
    for key in ("PALEO_VDB_SIM_CA", "PALEO_VDB_SIM_ISSUER", "PALEO_VDB_SIM_API_PORT", "PALEO_VDB_SIM_HELPER_PORT",
                "PDS_TEST_WELLHEAD_BORE"):
        env.pop(key, None)

    def drive(stage, file=receipt):
        subprocess.run([str(args.driver), stage, str(agent), str(project), str(file)],
                       check=True, env=env, cwd=root, timeout=100)

    def session():
        result = subprocess.run([sys.executable, "-B", "-X", "utf8", str(runtime/"open_window.py"),
                                 "--session-only", "--directory", str(state), "--helper-port", "0", "--port", "0"],
                                stdout=subprocess.PIPE,
                                encoding="utf-8", cwd=root, env=env, timeout=100)
        result.check_returncode()
        return json.loads(result.stdout)

    drive("--control-create")
    before, opened, after = [evidence/name for name in ("before-launch.json", "after-launch.json", "after-exchange.json")]
    drive("--control-before", before)
    try:
        local = session()
        ready = load(state / "server.json")
        anchor = Path(local["trustAnchor"])
        check(local["protocolVersion"] == 1 and local["base"] == f"https://127.0.0.1:{ready['apiPort']}/vdb/sim"
              and anchor.is_file() and anchor.resolve().parent == (state/"tls").resolve()
              and all(local[k] == ready[k] for k in ("instanceId", "base", "helperPort", "apiPort")),
              "Launcher returned a different service or trust profile")
        handshake = load(state / "handshake.json")
        check(handshake["completed"] and len(handshake["steps"]) >= 24 and handshake["platformTransport"] == "https",
              "Installed service skipped the full local CEC/HTTPS handshake")
        reopened = session()
        check(all(reopened[key] == local[key] for key in ("instanceId","helperPort","apiPort","base","trustAnchor")),
              "Reopening the launcher changed the live session")
        env.update(PALEO_VDB_SIM_API_PORT=str(local["apiPort"]), PALEO_VDB_SIM_HELPER_PORT=str(local["helperPort"]),
                   PALEO_VDB_SIM_CA=str(anchor))
        subprocess.run([str(host), "--project", str(project), "--smoke-ui", str(root/"host.png")],
                       check=True, env=env, cwd=root, timeout=55)
        check((root/"host.png").read_bytes().startswith(b"\x89PNG"), "Installed desktop failed to open this project")
        drive("--control-before", opened)
        check(load(before) == load(opened), "Launching the installed service or desktop modified the owner's project")
        drive("--project-receive-existing", registration)
        drive("--project-send")
        reader = LocalPeer.from_endpoint(ready, anchor)
        reader.login()
        proof = verified_wellhead(reader, load(receipt), "SIDE-1")
        receiver_path.write_text(json.dumps(proof, ensure_ascii=False, indent=2), encoding="utf-8")
        shutil.copyfile(state/"handshake.json", evidence/"handshake.json")
    finally:
        stop_test_platform(state/"server.json")
    drive("--project-readback", receiver_path)
    drive("--control-after", after)
    check(load(after) == {**load(before), "numberOfWells": 2},
          "Publishing the received well changed the original project or its control well identity")
    print("Relocated installation: existing well preserved, received well reopened and returned, "
          "independent recipient verified original coordinates, offline acknowledgement persisted.")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("cmake", "build", "driver"):
        parser.add_argument("--"+name, type=Path, required=True)
    parser.add_argument("--config", default="")
    parser.add_argument("--output", type=Path, help="new directory for public receipts")
    options = parser.parse_args()
    with temporary_install() as working:
        destination = options.output.resolve() if options.output else working/"receipts"
        destination.mkdir(parents=True, exist_ok=False)
        run(options, working, destination)
