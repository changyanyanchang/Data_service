"""Native §4.19/4.9 target WKT, reopened native well, §4.7 and independent recipient."""
import argparse
import hashlib
import json
import math
import os
from pathlib import Path
import subprocess
import sys
import tempfile
from urllib.parse import urlencode


def run(args, output):
    sys.path.insert(0, str(args.simulator.resolve()))
    from acceptance import LocalPeer, start_server
    from store import SCENARIO, SOFTWARE
    server, ready = start_server(output, 0, 0, lose_first_submit_reply=False)
    env = dict(os.environ, PALEO_VDB_SIM_HELPER_PORT=str(ready["helperPort"]),
               PALEO_VDB_SIM_API_PORT=str(ready["apiPort"]))
    for key in ("PALEO_VDB_SIM_CA", "PALEO_VDB_SIM_ISSUER"):
        env.pop(key, None)
    project = output / "project"
    workstation = output / "workstation.json"
    receiver = output / "receiver.json"

    def drive(stage, receipt):
        subprocess.run([str(args.driver), "--project-" + stage, str(args.agent), str(project), str(receipt)],
                       check=True, timeout=90, env=env)
    try:
        scene = LocalPeer(ready["apiPort"])
        scene.login()
        scene.call("POST", "/exchangeResource/oioToSoftware", {"scenarioId": SCENARIO, "dataSource": "sim-source",
                   "dtoList": [{"id": "90071992547411001", "typeId": "sim-vdb-1"}]})
        drive("receive", workstation)
        drive("send", workstation)
        native = json.loads(workstation.read_text(encoding="utf-8"))
        reader = LocalPeer(ready["apiPort"])
        reader.login()
        packages = reader.call("GET", "/exchange/searchAllPackageList?" + urlencode(
            {"current": 1, "size": 100, "software": SOFTWARE}))
        matches = []
        for package in packages["records"]:
            listing = reader.call("GET", "/exchange/getResourceListBySynergistic?" + urlencode(
                {"packageId": package["id"], "current": 1, "size": 100}))
            matches.extend(row for row in listing["records"] if row["id"] == native["resultId"])
        if len(matches) != 1 or matches[0]["typeCode"] != "VDB_1" or matches[0]["bo"] != "SYN-01":
            raise RuntimeError("Independent receiver did not find the unique submitted wellhead")
        file_id = matches[0]["vdbFileId"]
        data = reader.call("GET", "/exchange/downloadFile/" + file_id, raw=True)
        rows = json.loads(data)
        if len(rows) != 1:
            raise RuntimeError("Invalid number of result rows")
        row = rows[0]
        if (row["Horizontal_coordinate_system"], row["Coord_Units"], row["Longitude"], row["Latitude"]) != (
                "EPSG:32650", "m", 117.015039, 30.014668):
            raise RuntimeError("Independent receiver's published CRS, units or geographic coordinates changed")
        if any(not math.isclose(row[key], expected, rel_tol=0, abs_tol=.001)
               for key, expected in (("X", 501450.26340), ("Y", 3320410.78284))):
            raise RuntimeError("Independent receiver's projected coordinates disagree with the control point")
        receiver.write_text(json.dumps({"fileId": file_id, "resultId": native["resultId"], "row": row,
                            "receiverSha256": hashlib.sha256(data).hexdigest()}, ensure_ascii=False, indent=2), encoding="utf-8")
    finally:
        server.terminate()
        server.wait(timeout=10)
    drive("readback", receiver)
    print("Verified native EPSG:3857 wellhead and independent EPSG:32650 receiver against the control point (<1 mm).")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for option in ("simulator", "driver", "agent"):
        parser.add_argument("--" + option, type=Path, required=True)
    parser.add_argument("--output", type=Path, help="new directory for permanent receipts")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="vdb-target-crs-") as temporary:
        if args.output:
            args.output.mkdir(parents=True, exist_ok=False)
        run(args, args.output.resolve() if args.output else Path(temporary))
