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


def verified_wellhead(reader, native, expected_bore):
    """Download a submitted wire file as its independent recipient and check the control point."""
    from store import SOFTWARE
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
    if (native["well"],native["bore"],row["Well_Name"],row["Wellbore_Name"]) != (
            "SYN-01",expected_bore,"SYN-01",expected_bore):
        raise RuntimeError("Receiver well/bore names do not match the reopened workstation")
    if (row["Horizontal_coordinate_system"], row["Coord_Units"], row["Longitude"], row["Latitude"]) != (
            "EPSG:32650", "m", 117.015039, 30.014668):
        raise RuntimeError("Independent receiver's published CRS, units or geographic coordinates changed")
    if any(not math.isclose(row[key], expected, rel_tol=0, abs_tol=.001)
           for key, expected in (("X", 501450.26340), ("Y", 3320410.78284))):
        raise RuntimeError("Independent receiver's projected coordinates disagree with the control point")
    return {"fileId": file_id, "resultId": native["resultId"], "row": row,
            "receiverSha256": hashlib.sha256(data).hexdigest()}


def run(args, output):
    sys.path.insert(0, str(args.simulator.resolve()))
    from acceptance import LocalPeer, start_server
    from store import SCENARIO
    source_sha = None
    expected_bore = "SIDE-1"
    if args.name_input:
        # Seed the upstream scene before starting the server. All subsequent
        # conversion, download, publication and readback use the normal APIs.
        from store import Platform
        from scene_mapping import make_source_slice
        platform = Platform(output / "platform", False)
        seed = next(r for r in platform.seeds if r["typeCode"] == "VDB_1")
        row = json.loads(seed["content"])[0]
        expected_bore = "SYN-01"
        row["Wellbore_Name"] = expected_bore
        del row["Wellbore_Name" if args.name_input=="well-only" else "Well_Name"]
        source = make_source_slice({**seed, "content": json.dumps([row]).encode()})
        source_sha = platform.store_bytes(source)
        with platform.session() as db:
            updated = db.execute("UPDATE scene_inputs SET source_sha=? WHERE resource=?",
                                 (source_sha,seed["resourceId"]))
            if updated.rowcount != 1:
                raise RuntimeError("Missing upstream wellhead slice")
        (output/"original-scene.json").write_bytes(source)
    server, ready = start_server(output, 0, 0, lose_first_submit_reply=False)
    env = dict(os.environ, PALEO_VDB_SIM_HELPER_PORT=str(ready["helperPort"]),
               PALEO_VDB_SIM_API_PORT=str(ready["apiPort"]))
    for key in ("PALEO_VDB_SIM_CA", "PALEO_VDB_SIM_ISSUER"):
        env.pop(key, None)
    env["PDS_TEST_WELLHEAD_BORE"] = expected_bore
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
        proof = verified_wellhead(reader, native, expected_bore)
        if source_sha and hashlib.sha256((platform.blobs/source_sha).read_bytes()).hexdigest()!=source_sha:
            raise RuntimeError("Name completion changed the original scene file")
        proof.update(inputCase=args.name_input or "both", originalSceneSha256=source_sha)
        receiver.write_text(json.dumps(proof, ensure_ascii=False, indent=2), encoding="utf-8")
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
    parser.add_argument("--name-input", choices=("well-only","bore-only"),
                        help="send only one wellhead name and verify the copied identity after return")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="vdb-target-crs-") as temporary:
        if args.output:
            args.output.mkdir(parents=True, exist_ok=False)
        run(args, args.output.resolve() if args.output else Path(temporary))
