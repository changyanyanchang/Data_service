"""Independent receiving application for the all-dataset loopback acceptance test."""
import argparse
import hashlib
import json
from decimal import Decimal
from pathlib import Path
from urllib.parse import quote, urlencode

from acceptance import LocalPeer, check
from store import SOFTWARE


def pages(peer, endpoint, **filters):
    # Keep page size below the number of fixture packages to exercise pagination.
    seen = 0
    current = 1
    while True:
        query = urlencode(dict(filters, current=current, size=5))
        page = peer.call("GET", endpoint + "?" + query)
        records = page["records"]
        check(page["current"] == current and len(records) <= 5, f"Invalid page at {endpoint}")
        yield from records
        seen += len(records)
        if seen == page["total"]:
            return
        check(records and seen < page["total"], f"Incomplete or overlapping pages at {endpoint}")
        current += 1


def json_records(data):
    def unique_fields(fields):
        obj = dict(fields)
        check(len(obj) == len(fields), "Duplicate field in result file")
        return obj

    def invalid_number(token):
        raise ValueError(f"Non-finite JSON number {token}")

    return json.loads(data, object_pairs_hook=unique_fields, parse_float=Decimal,
                      parse_int=Decimal, parse_constant=invalid_number)


def compare_values(expected, actual, location):
    check(type(expected) is type(actual), f"{location}: JSON value type changed")
    if isinstance(expected, dict):
        check(expected.keys() == actual.keys(), f"{location}: field set changed")
        for key, value in expected.items():
            compare_values(value, actual[key], f"{location}.{key}")
    elif isinstance(expected, list):
        check(len(expected) == len(actual), f"{location}: record count changed")
        for i, (left, right) in enumerate(zip(expected, actual)):
            compare_values(left, right, f"{location}[{i}]")
    else:
        check(expected == actual, f"{location}: expected {expected!r}, received {actual!r}")


def receive(api_port, root):
    groups = json.loads((root / "manifest.json").read_text(encoding="utf-8"))["groups"]
    expected = {"result-" + g["typeCode"]: g for g in groups if g["upload"]}
    peer = LocalPeer(api_port)
    peer.login()
    receipts = {}
    package_ids = set()
    file_ids = set()
    for package in pages(peer, "/exchange/searchAllPackageList", software=SOFTWARE):
        package_id = package["id"]
        check(package_id not in package_ids, "Duplicate result package")
        package_ids.add(package_id)
        for item in pages(peer, "/exchange/getResourceListBySynergistic", packageId=package_id):
            result_id = item["id"]
            check(result_id in expected and result_id not in receipts, f"Unexpected result {result_id}")
            group = expected[result_id]
            code = group["typeCode"]
            check(all(item[k] == group[k] for k in ("typeCode", "bo", "bot")), f"{code}: wrong owner or dataset")
            file_id = item["vdbFileId"]
            check(file_id and file_id not in file_ids, f"{code}: duplicate or missing receiver file ID")
            file_ids.add(file_id)
            raw = peer.call("GET", "/exchange/downloadFile/" + quote(file_id, safe=""), raw=True)
            source = (root / "inputs" / code / group["fileName"]).read_bytes()
            check(hashlib.sha256(source).hexdigest() == group["sha256"], f"{code}: source digest changed")
            if group["format"] == "json":
                compare_values(json_records(source), json_records(raw), code)
                comparison = "all JSON records, field names, scalar types and values"
            else:
                check(raw == source, f"{code}: original file bytes changed")
                comparison = "byte-for-byte original"
            folder = root / "received" / code
            folder.mkdir(parents=True)
            (folder / group["fileName"]).write_bytes(raw)
            receipts[result_id] = {"typeCode": code, "resourceId": item["id"], "bo": item["bo"], "bot": item["bot"],
                                   "packageId": package_id, "fileId": file_id, "bytes": len(raw),
                                   "sha256": hashlib.sha256(raw).hexdigest(), "comparison": comparison}
    check(receipts.keys() == expected.keys(), f"Missing receiver results: {expected.keys() - receipts.keys()}")
    (root / "receiver.json").write_text(json.dumps(receipts, ensure_ascii=False, indent=2), encoding="utf-8")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port", required=True, type=int)
    parser.add_argument("--root", required=True, type=Path)
    args = parser.parse_args()
    receive(args.port, args.root)
