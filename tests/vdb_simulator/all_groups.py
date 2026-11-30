"""Exercise every attachment-defined file direction using an isolated local platform and workstation."""
import argparse
import csv
import hashlib
import http.client
import json
import os
import secrets
import sqlite3
import subprocess
import sys
import tempfile
from contextlib import closing
from pathlib import Path

from acceptance import LocalPeer, check, start_server
from fixtures import fixture_manifest, group_resources
from group_expectations import FIELDS, GROUPS, STANDARD_FIELDS
from server import FIXTURE_LOGIN
from store import PACKAGE, PROJECT, SCENARIO, SCENE_BATCH, SOFTWARE, VERSION


def save(path, data):
    path.write_text(json.dumps(data, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")


def by_code(items):
    items = list(items)
    indexed = {item["typeCode"]: item for item in items}
    check(len(indexed) == len(items), "Duplicate dataset in fixture or workstation receipt")
    return indexed


def prepare_inputs(root):
    policy = {g["code"]: g for g in GROUPS if g["kind"] == "dataset" and g["download"] != "待确认"}
    check(len(GROUPS) == 25 and len(policy) == 21, "Incomplete attachment inventory")
    manifest = fixture_manifest()
    inputs = by_code(manifest["groups"])
    sources = by_code(group_resources())
    check(inputs.keys() == sources.keys() == policy.keys(), "Mismatch between source workbook and fixture datasets")
    check(manifest["packageId"] == PACKAGE and manifest["projectId"] == PROJECT, "Inconsistent fixture context")
    for code, group in inputs.items():
        source, expected = sources[code], policy[code]
        fmt = {"JSON": "json", "LAS": "las", "SEG-Y": "sgy"}[expected["download"]]
        check(group["download"] is True and group["format"] == fmt
              and group["scene"] is (expected["scene"] != "待确认")
              and group["upload"] is (expected["upload"] != "待确认"), f"{code}: wrong direction profile")
        file_name = group["fileName"]
        check(file_name == Path(file_name).name and group["resourceId"] == source["resourceId"]
              and file_name == source["fileName"], f"{code}: inconsistent source identity")
        data = source["content"]
        check(group["sha256"] == hashlib.sha256(data).hexdigest(), f"{code}: source hash mismatch")
        if fmt == "json":
            rows = json.loads(data)
            check(rows and rows == group["rows"], f"{code}: manifest and source records differ")
            fields = [f for f in STANDARD_FIELDS if f["group"] == expected["sourceRow"]]
            for row in rows:
                for field in fields:
                    key = field["wire"]
                    value = row.get(key)
                    if field["requirement"] == "必填":
                        check(value is not None and value != "", f"{code}: missing A02 required field {key}")
                    if value is not None and field["shape"]:
                        allowed = {"int": (int,), "double": (int, float), "string": (str,), "date": (str,)}
                        check(type(value) in allowed[field["shape"]], f"{code}.{key}: A02 value type mismatch")
        folder = root / "inputs" / code
        folder.mkdir(parents=True)
        (folder / file_name).write_bytes(data)
    save(root / "manifest.json", manifest)
    return inputs


def helper_request(ready, path, payload):
    with closing(http.client.HTTPConnection("127.0.0.1", ready["helperPort"], timeout=10)) as connection:
        connection.request("POST", path, json.dumps(payload), {"Content-Type": "application/json"})
        response = connection.getresponse()
        check(response.status == 200, f"Helper {path} HTTP {response.status}")
        return json.loads(response.read())


def provision_helper(ready, ticket, root):
    identity = {"software": SOFTWARE, "softwareVersion": VERSION}
    def missing():
        reply = helper_request(ready, "/getTicket", identity)
        check(reply["code"] == 1 and reply["msg"] == "Credential not found", "Unexpected unprovisioned helper state")
    missing()
    grant = {"domain": ready["base"], "ticket": ticket, "loginName": FIXTURE_LOGIN}
    # A grant for a different path must not provision this workstation.
    check(helper_request(ready, "/save", dict(grant, domain=ready["base"] + "/other"))["code"] == 1,
          "Helper accepted an unregistered target")
    missing()
    check(helper_request(ready, "/save", grant)["code"] == 0, "Local grant rejected")
    reply = helper_request(ready, "/getTicket", identity)
    check(reply["code"] == 0 and all(reply["data"].get(k) == v for k,v in identity.items())
          and reply["data"]["domain"] == ready["base"] and reply["data"]["ticket"] == ticket,
          "Helper returned a different delegated session")
    save(root / "helper-bootstrap.json", dict(identity, base=ready["base"], initial="Credential not found",
         wrongTargetRejected=True, saved=True, verifiedTicket=True))


def software_peer(ready):
    value = helper_request(ready, "/getTicket", {"software": SOFTWARE, "softwareVersion": VERSION})
    check(value["code"] == 0 and value["data"]["domain"] == ready["base"]
          and value["data"]["software"] == SOFTWARE and value["data"]["softwareVersion"] == VERSION
          and isinstance(value["data"]["ticket"], str) and value["data"]["ticket"], "Invalid local helper session")
    client = LocalPeer(ready["apiPort"])
    client.ticket = value["data"]["ticket"]
    return client


def scene_and_catalogs(inputs, ready, root):
    client = software_peer(ready)
    catalogs = {}
    for direction in ("download", "upload"):
        models = client.call("GET", "/resource/modelResources?upload=" + ("true" if direction == "upload" else "false"))
        actual = by_code(models)
        expected = {code: g["typeId"] for code, g in inputs.items() if g[direction]}
        check({code: m["typeId"] for code, m in actual.items()} == expected, f"Incorrect {direction} grants")
        catalogs[direction] = sorted(expected)
    save(root / "catalogs.json", catalogs)
    platform = LocalPeer(ready["apiPort"])
    platform.login()
    batch_query = "/pushDataMsg/resourceList?pushDataBachId=" + SCENE_BATCH
    check(platform.call("POST", batch_query) == [], "Expected an empty scene batch")
    def dto(group):
        return {"id": group["resourceId"], "typeId": group["typeId"], "inputFormat": group["format"]}
    def listing(group):
        scope = {"bot": group["bot"], "bos": [group["bo"]], "types": [group["typeId"]],
                 "current": 1, "size": 50, "packageId": PACKAGE, "projectId": PROJECT}
        page = client.call("POST", "/exchange/getResourceList", scope)
        ids = [r["resourceId"] for r in page["records"]]
        check(page["total"] == len(ids) == len(set(ids)), f"{group['typeCode']}: incomplete scoped listing")
        return group["resourceId"] in ids
    context = {"dataSource": "sim-source", "scenarioId": SCENARIO, "projectId": PROJECT, "software": SOFTWARE}
    mixed = [dto(next(g for g in inputs.values() if g["scene"])), dto(next(g for g in inputs.values() if not g["scene"]))]
    platform.call("POST", "/exchangeResource/oioToSoftware", dict(context, dtoList=mixed), expect_rejection=True)
    check(platform.call("POST", batch_query) == [], "Rejected scene batch was partially published")
    scene_ids = {}
    rejected = {}
    visibility = {}
    for code, group in inputs.items():
        before = listing(group)
        check(before == (not group["scene"]), f"{code}: wrong visibility before scene delivery")
        request = dict(context, dtoList=[dto(group)])
        if group["scene"]:
            check(platform.call("POST", "/exchangeResource/oioToSoftware", request) is True, f"{code}: push failed")
            scene_ids[group["resourceId"]] = group
        else:
            rejected[code] = platform.call("POST", "/exchangeResource/oioToSoftware", request, expect_rejection=True)
        after = listing(group)
        check(after, f"{code}: published or pre-existing resource unavailable to software")
        visibility[code] = {"before": before, "after": after, "resourceId": group["resourceId"]}
    membership = platform.call("POST", batch_query)
    check(len(membership) == len(scene_ids) == 18 and {v["resourceId"] for v in membership} == scene_ids.keys(),
          "Scene batch contains missing, duplicate or unauthorized resources")
    for row in membership:
        group = scene_ids[row["resourceId"]]
        check(row["status"] == "SUCCESS" and row["pushDataId"] == SCENE_BATCH
              and all(row[k] == group[k] for k in ("typeId", "bo", "bot")), f"Wrong push membership for {group['typeCode']}")
    save(root / "scene.json", {"batch": SCENE_BATCH, "members": membership, "rejections": rejected,
                               "softwareVisibility": visibility})
    return rejected


def platform_audit(root, inputs, received):
    # Observe both systems after the independent receiver has obtained its own file IDs over HTTP.
    uri = (root / "platform" / "simulator.sqlite").resolve().as_uri() + "?mode=ro"
    receipts = {}
    with closing(sqlite3.connect(uri, uri=True)) as db:
        logs = db.execute("SELECT l.direction,l.type,l.resource,l.id,l.files,c.state FROM logs l "
                          "LEFT JOIN conversion_results c ON c.log_id=l.id ORDER BY l.direction,l.type")
        for direction, dataset, resource, log, file_json, state in logs:
            ids = json.loads(file_json)
            key = (dataset, direction)
            check(key not in receipts and state == "SUCCESS" and len(ids) == 1,
                  f"{dataset}: duplicate or incomplete {direction} conversion")
            details = db.execute("SELECT name,sha,size FROM files WHERE id=?", (ids[0],)).fetchone()
            check(details, f"{dataset}: conversion points to a missing file")
            receipts[key] = {"resourceId": resource, "logId": log, "fileId": ids[0],
                             "name": details[0], "sha256": details[1], "bytes": details[2]}
        audit = db.execute("SELECT listener,role,method,route,outcome,count(*) FROM wire_audit "
                           "GROUP BY 1,2,3,4,5 ORDER BY 1,2,3,4,5").fetchall()
    check(len(receipts) == len(inputs) + len(received), "Unexpected number of submitted or downloaded results")
    grouped = {}
    for code, group in inputs.items():
        source = receipts[(group["typeId"], "down")]
        check(source["resourceId"] == group["resourceId"] and source["sha256"] == group["sha256"],
              f"{code}: incorrect source asset or conversion log")
        grouped[code] = {"download": source}
        if group["upload"]:
            sent = receipts[(group["typeId"], "up")]
            remote = received["result-" + code]
            check(all(sent[k] == remote[k] for k in ("fileId", "resourceId", "sha256", "bytes")),
                  f"{code}: platform acceptance and receiver disagree")
            grouped[code]["upload"] = sent
    save(root / "wire.json", {"columns": ["listener", "role", "method", "route", "outcome", "count"], "rows": audit})
    return grouped


def refused_uploads(ready, inputs, work):
    software = software_peer(ready)
    rejections = {}
    for code, group in inputs.items():
        if not group["upload"]:
            resource = {"bo": group["bo"], "bot": group["bot"], "typeId": group["typeId"],
                        "fileIds": work[code]["fileId"], "resourceId": "blocked-result-" + code,
                        "resourceName": "Test of disabled upload direction"}
            rejections[code] = software.call("POST", "/exchange/saveResourceList",
                                             {"resourceList": [resource]}, expect_rejection=True)
    return rejections


def publication_audit(root, work):
    uri = (root / "project" / "data.sqlite").resolve().as_uri() + "?mode=ro"
    with closing(sqlite3.connect(uri, uri=True)) as db:
        journal = dict((str(revision), (clean, stable_crs, renewals)) for revision, clean, stable_crs, renewals
                       in db.execute("SELECT revision,clean,stable_crs,lease_renewals FROM vdb_exchange_publication_journal"))
    check(set(journal) == {entry["revision"] for entry in work.values()}, "Unmatched workstation publication evidence")
    evidence = {}
    for code, entry in work.items():
        clean, stable_crs, renewals = journal[entry["revision"]]
        check(clean == 1 and stable_crs == 1 and renewals >= 1, f"{code}: unverified publication or lease renewal")
        evidence[code] = {"revision": entry["revision"], "leaseRenewals": renewals, "stableProjectCrs": True}
    save(root / "publication.json", evidence)


def record_results(root, inputs, blocked, denied_upload, report, received, platform, readbacks):
    work = by_code(report["groups"])
    check(work.keys() == inputs.keys(), "Incomplete workstation receipt")
    publication_audit(root, work)
    check(readbacks.keys() == received.keys(), "Reopened job set differs from independently downloaded results")
    blocked_keys = {22: "drillingBasics", 162: "sedimentaryFacies", 167: "faciesEvidence", 174: "exchangeMetadata"}
    forbidden = {g["key"]: g for g in report["blockedGroups"] if g["registrationBlocked"]}
    check(set(forbidden) == set(blocked_keys.values()), "Missing checks for groups without an exchange model")
    results = []
    for policy in GROUPS:
        code = policy["code"]
        item = dict(policy)
        if code in inputs:
            group, native = inputs[code], work[code]
            check(native["resourceId"] == group["resourceId"] and native["reopened"] and native["nativeProof"],
                  f"{code}: missing persisted or native proof")
            original = platform[code]["download"]
            check(all(native[k] == original[k] for k in ("fileId", "logId", "sha256")),
                  f"{code}: reopened source IDs differ from platform acceptance")
            item.update(source=original, workstation=native,
                        sceneResult="已推送，批次成员已核对" if group["scene"] else "待确认，模拟平台拒绝推送",
                        receiveResult="已解析入库并重开读回", returnResult="待确认，未发布成果")
            if code in blocked:
                item["sceneRejection"] = blocked[code]
            if group["upload"]:
                check(native["resultId"] == "result-" + code, f"{code}: wrong frozen target")
                outgoing = platform[code]["upload"]
                check(native["frozen"] and native["stage"] == "converted"
                      and native["frozenSha256"] == outgoing["sha256"]
                      and native["resultFileId"] == outgoing["fileId"] and native["conversionLogId"] == outgoing["logId"],
                      f"{code}: receiver file or log differs from frozen job")
                registered = readbacks[native["resultId"]]
                remote = received[native["resultId"]]
                check(registered["stage"] == "read-back" and registered["jobId"] == native["jobId"]
                      and registered["evidence"] == "Receiver verified SHA-256 " + remote["sha256"],
                      f"{code}: reopened job has no matching receiver evidence")
                item.update(submission=outgoing, receiver=remote, readBack=registered,
                            returnResult="独立接收端已下载、核对并登记回读")
            else:
                check(not native["frozen"] and native["stage"] == "upload-blocked", f"{code}: upload was not blocked")
                item["uploadRejection"] = denied_upload[code]
        else:
            reason = {"unregistered": "缺独立数据集编码", "metadata": "交换元数据，随资源与修订核验",
                      "dataset": "附件三方向格式均待确认"}[policy["kind"]]
            registration = forbidden[blocked_keys[policy["sourceRow"]]]
            check(registration["typeCode"] == code and registration["localProof"], "Missing local-only evidence")
            item.update(sceneResult=reason, receiveResult=reason + "；已有本地对象重开读回", returnResult=reason,
                        registration=registration)
            if policy["kind"] == "metadata":
                item["evidence"] = {"resourceAndOwnerPairs": len(work), "independentlyMatchedResultFiles": len(received),
                                    "pushBatchId": SCENE_BATCH, "storeId": report["storeId"], "generation": report["generation"],
                                    "platformVersionMapping": "待确认；本地修订不代作平台版本"}
        results.append(item)
    save(root / "results.json", results)
    record_field_coverage(root, inputs)
    with (root / "逐组验收.csv").open("w", encoding="utf-8-sig", newline="") as out:
        writer = csv.writer(out)
        writer.writerow(["A01行", "数据组", "标准编码", "下载格式", "场景格式", "上传格式", "场景推送",
                         "解析入库与重开", "工区读回依据", "成果回传", "来源资源ID", "来源文件SHA-256",
                         "成果资源ID", "接收文件ID", "接收文件SHA-256"])
        for entry in results:
            source, receiver = entry.get("source", {}), entry.get("receiver", {})
            writer.writerow([f"{entry['sourceRow']}–{entry['lastRow']}", entry["name"], entry["code"],
                             entry["download"], entry["scene"], entry["upload"], entry["sceneResult"],
                             entry["receiveResult"], json.dumps(entry["workstation"]["nativeProof"], ensure_ascii=False)
                             if "workstation" in entry else json.dumps(entry["registration"]["localProof"], ensure_ascii=False),
                             entry["returnResult"], source.get("resourceId"),
                             source.get("sha256"), receiver.get("resourceId"), receiver.get("fileId"), receiver.get("sha256")])


def record_field_coverage(root, inputs):
    groups = {group["sourceRow"]: group for group in GROUPS}
    fields = {(f["group"], f["row"]): f["wire"] for f in STANDARD_FIELDS}
    with (root / "逐字段样本覆盖.csv").open("w", encoding="utf-8-sig", newline="") as out:
        writer = csv.writer(out)
        writer.writerow(["A01行", "数据组", "项目字段", "A01标准码原文", "关联A02字段", "样本实际命中",
                         "本地验证范围", "接收方验证范围"])
        for field in FIELDS:
            group = groups[field["group"]]
            sample = inputs.get(group["code"])
            keys = [fields[(field["group"], row)] for row in field["standardRows"]]
            matched = []
            if sample is None:
                status = "随业务资源核验交换元数据" if group["kind"] == "metadata" else "独立文件交换未开通"
                outgoing = status
            elif sample["format"] != "json":
                status = "原件摘要与指定原生属性（详见逐组验收）"
                outgoing = "接收原件逐字节一致；衍生字段不据此认定"
            else:
                matched = [key for key in keys if any(key in row for row in sample["rows"])]
                status = "样本命中字段已重开逐值核对" if matched else "此行无已核验的标准键或样本值"
                outgoing = ("样本命中字段已回读" if matched else "此行无可比值") if sample["upload"] else "上传方向待确认"
            writer.writerow([field["row"], group["name"], field["label"], field["codeA01"], " / ".join(keys),
                             " / ".join(matched), status, outgoing])


def run(driver, agent, root):
    inputs = prepare_inputs(root)
    grant = secrets.token_urlsafe(32)
    server, ready = start_server(root, 0, 0, lose_first_submit_reply=False, delegated_ticket=grant)
    try:
        provision_helper(ready, grant, root)
        blocked = scene_and_catalogs(inputs, ready, root)
        env = dict(os.environ, PALEO_VDB_SIM_HELPER_PORT=str(ready["helperPort"]), PALEO_VDB_SIM_API_PORT=str(ready["apiPort"]))
        def drive(action, *files):
            subprocess.run([str(driver), action, str(agent), str(root / "project"), *map(str, files)],
                           check=True, env=env, timeout=650)
        receipt = root / "workstation.json"
        drive("--exercise", root / "manifest.json", receipt)
        report = json.loads(receipt.read_text(encoding="utf-8"))
        denied_upload = refused_uploads(ready, inputs, by_code(report["groups"]))
        subprocess.run([sys.executable, "-B", str(Path(__file__).with_name("group_receiver.py")),
                        "--port", str(ready["apiPort"]), "--root", str(root)], check=True, timeout=75)
        received = json.loads((root / "receiver.json").read_text(encoding="utf-8"))
        evidence = {key: "Receiver verified SHA-256 " + item["sha256"] for key, item in received.items()}
        save(root / "ack.json", evidence)
        drive("--ack", receipt, root / "ack.json")
        readbacks = json.loads((root / "workstation-readback.json").read_text(encoding="utf-8"))
        platform = platform_audit(root, inputs, received)
        record_results(root, inputs, blocked, denied_upload, report, received, platform, readbacks)
        print(f"{len(GROUPS)} groups audited; {len(inputs) - len(blocked)} scene pushes, {len(inputs)} reopened, "
              f"{len(received)} independent receiver readbacks")
    finally:
        server.terminate()
        server.wait(timeout=10)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--driver", required=True, type=Path)
    parser.add_argument("--agent", required=True, type=Path)
    parser.add_argument("--output", type=Path, help="new directory in which to keep the acceptance evidence")
    args = parser.parse_args()
    if args.output:
        args.output.mkdir(parents=True, exist_ok=False)
        run(args.driver.resolve(), args.agent.resolve(), args.output.resolve())
    else:
        with tempfile.TemporaryDirectory(prefix="vdb-all-groups-") as tmp:
            run(args.driver.resolve(), args.agent.resolve(), Path(tmp))
