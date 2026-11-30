"""Run the incomplete producer's sample through the workstation, then reopen it offline."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import sqlite3
import subprocess
import sys
import tempfile
import time
from contextlib import closing


def run(args, output, tls_work):
    ready_file = output / "ready.json"
    sys.path.insert(0, str(args.simulator.resolve()))
    command = [sys.executable, "-B", str(args.simulator / "server.py"),
                               "--profile", "site-sample", "--helper-port", "0", "--port", "0",
                               "--state", str(output / "platform"), "--ready-file", str(ready_file)]
    env = dict(os.environ)
    env.pop("PALEO_VDB_SIM_CA", None)
    env.pop("PALEO_VDB_SIM_ISSUER", None)
    if args.tls:
        from local_tls import generate
        certs = tls_work / "certificates"
        generate(certs, args.tls)
        command.extend(["--tls-cert", str(certs / "server.pem"), "--tls-key", str(certs / "server.key")])
        env["PALEO_VDB_SIM_CA"] = str(certs / "trust.crt")
        if args.tls == "chain":
            env["PALEO_VDB_SIM_ISSUER"] = str(certs / "issuer.crt")
    server = subprocess.Popen(command)
    project = output / "project"
    receipt_path = output / "review.json"
    try:
        deadline = time.monotonic() + 15
        while not ready_file.exists():
            if server.poll() is not None or time.monotonic() >= deadline:
                raise RuntimeError("Standalone site-sample failed to start")
            time.sleep(.05)
        ready = json.loads(ready_file.read_text(encoding="utf-8"))
        env.update(PALEO_VDB_SIM_HELPER_PORT=str(ready["helperPort"]), PALEO_VDB_SIM_API_PORT=str(ready["apiPort"]))
        def drive(stage):
            subprocess.run([str(args.driver), stage, str(args.agent), str(project), str(receipt_path)],
                           check=True, timeout=90, env=env)
        drive("--receive")
    finally:
        if server.poll() is None:
            server.terminate()
        server.wait(timeout=10)
    drive("--reopen")
    receipt = json.loads(receipt_path.read_text(encoding="utf-8"))
    payload = (project / receipt["storedPath"]).read_bytes()
    from site_fixtures import site_sample
    if payload != site_sample()["content"]:
        raise RuntimeError("Reopened asset differs from the producer's initial bytes")
    with closing(sqlite3.connect((output / "platform" / "simulator.sqlite").as_uri() + "?mode=ro", uri=True)) as db:
        actions = dict(db.execute("SELECT route,count(*) FROM wire_audit GROUP BY route"))
        if any(actions.get(p, 0) for p in ("/exchange/uploadFile", "/exchange/saveResourceList")):
            raise RuntimeError("The workstation sent an incomplete source")
        if actions.get("/exchange/downloadResources") != 1:
            raise RuntimeError("Duplicate wire rows caused an incorrect conversion count")
    with closing(sqlite3.connect((project / "data.sqlite").as_uri() + "?mode=ro", uri=True)) as db:
        totals = db.execute("SELECT sum(wire_rows),sum(duplicates),sum(excluded) FROM vdb_exchange_scan_page").fetchone()
        if totals[1] < 1 or totals[0] != 1 + totals[1] + totals[2]:
            raise RuntimeError("Page diagnostics do not reconcile with the single received resource")
    if receipt["sha256"] != hashlib.sha256(payload).hexdigest() or receipt["originalRows"] != json.loads(payload):
        raise RuntimeError("Raw bytes, independent hash or reopened original rows differ")
    print(f"Reopened {len(receipt['originalRows'])} producer rows offline, {totals[1]} duplicate wire row(s), "
          f"{receipt['sendJobs']} send jobs")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for key in ("simulator", "driver", "agent"):
        parser.add_argument("--" + key, required=True, type=Path)
    parser.add_argument("--output", type=Path, help="new directory for permanent test evidence")
    parser.add_argument("--tls", choices=("self-signed", "chain"), help="use a generated local HTTPS profile")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="vdb-tops-review-") as workspace:
        if args.output:
            args.output.mkdir(parents=True, exist_ok=False)
        run(args, args.output.resolve() if args.output else Path(workspace), Path(workspace))
