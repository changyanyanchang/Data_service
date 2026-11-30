"""Replay an operator-supplied multi-source acceptance manifest in a new work area."""
import argparse
from collections import Counter
import hashlib
import json
import os
from pathlib import Path
import shutil
import sqlite3
import subprocess


def digest(path):
    value = hashlib.sha256()
    with path.open("rb") as stream:
        for block in iter(lambda: stream.read(4 * 1024 * 1024), b""):
            value.update(block)
    return value.hexdigest()


def check(condition, message):
    if not condition:
        raise ValueError(message)


def checked_file(entry, manifest_folder):
    path = (manifest_folder / entry["path"]).resolve(strict=True)
    check(path.is_file(), "Input must be a regular file")
    check(digest(path) == entry["sha256"].lower(), "Input digest differs from the manifest: " + path.name)
    return path


def run_program(program, arguments, runtime, *, json_result=False, expected_code=0):
    env = os.environ.copy()
    env["PATH"] = str(runtime) + os.pathsep + env.get("PATH", "")
    env["QT_PLUGIN_PATH"] = str(runtime)
    freexl = runtime / "freexl.dll"
    if freexl.is_file():
        env["PALEO_FREEXL_LIBRARY"] = str(freexl)
    result = subprocess.run([str(program), *map(str, arguments)], env=env, cwd=runtime, capture_output=True,
                            encoding="utf-8", errors="replace", timeout=1800)
    if result.returncode != expected_code:
        raise RuntimeError(f"{program.name} exited with {result.returncode}: {result.stderr.strip()}")
    return json.loads(result.stdout) if json_result else result.stdout.strip()


def read_project(project, manifest, staged):
    # All producing native processes have exited before this independent reader opens.
    uri = (project / "data.sqlite").resolve().as_uri() + "?mode=ro"
    with sqlite3.connect(uri, uri=True) as db:
        db.execute("PRAGMA query_only=ON")
        check(db.execute("PRAGMA quick_check").fetchall() == [("ok",)], "SQLite quick_check failed")
        check(not db.execute("PRAGMA foreign_key_check").fetchall(), "SQLite reports broken references")
        source_ids = {}
        source_reports = {}
        for key, entry in manifest["inputs"].items():
            rows = db.execute("SELECT id, original_path, hash, kind, status FROM sources WHERE active=1 AND hash=?",
                              (entry["sha256"],)).fetchall()
            check(len(rows) == 1, f"{key}: expected one active source with the original file's digest")
            source_id, original, _, kind, status = rows[0]
            check(Path(original).resolve() == staged[key], f"{key}: unexpected source attribution")
            check((kind, status) == (entry["kind"], entry["status"]), f"{key}: unexpected parser or status")
            issues = sorted(row[0] for row in db.execute("SELECT code FROM issues WHERE source_id=?", (source_id,)))
            expected = entry["issueCounts"] if "issueCounts" in entry else Counter(entry["issueCodes"])
            check(dict(Counter(issues)) == expected, f"{key}: QC findings differ: {dict(Counter(issues))}")
            source_ids[key] = source_id
            source_reports[key] = {"id": source_id, "kind": kind, "status": status, "sha256": entry["sha256"], "issues": issues}
        findings = []
        for rule in manifest["valueChecks"]:
            query = rule["select"]
            check(query.lstrip().upper().startswith("SELECT "), "A value check must be a read-only SELECT")
            actual = [list(row) for row in db.execute(query, source_ids)]
            check(actual == rule["expected"], f"{rule['name']}: expected {rule['expected']!r}, got {actual!r}")
            findings.append({"name": rule["name"], "values": actual})
        return {"sources": source_reports, "values": findings}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--manifest", type=Path, required=True)
    parser.add_argument("--bin", type=Path, required=True, help="directory containing the built programs")
    parser.add_argument("--runtime", type=Path, help="Qt runtime and plugins (defaults to --bin)")
    parser.add_argument("--output", type=Path, required=True, help="new local evidence directory")
    args = parser.parse_args()
    manifest_path = args.manifest.resolve(strict=True)
    manifest = json.loads(manifest_path.read_text(encoding="utf-8-sig"))
    folder = manifest_path.parent
    out = args.output.resolve()
    out.mkdir(parents=True, exist_ok=False)
    runtime = (args.runtime or args.bin).resolve(strict=True)
    def executable(name):
        return (args.bin / (name + (".exe" if os.name=="nt" else ""))).resolve(strict=True)
    staged = {}
    inputs = out / "inputs"
    for key, entry in manifest["inputs"].items():
        check(key.isidentifier() and key.isascii(), "Input labels must be ASCII identifiers")
        origin = checked_file(entry, folder)
        subdir = inputs / key
        levels = entry.get("parentLevels", 0)
        check(type(levels) is int and 0 <= levels <= 3 and levels < len(origin.parent.parts),
              f"{key}: parentLevels must select up to three real parent directory names")
        if levels:
            subdir = subdir.joinpath(*origin.parent.parts[-levels:])
        subdir.mkdir(parents=True)
        target = subdir / origin.name
        shutil.copyfile(origin, target)
        check(digest(target) == entry["sha256"], f"{key}: staging changed the bytes")
        staged[key] = target
    project = out / "project"
    audit = ["audit", inputs, project, "--reference-sources", "--threads", "1", "--verify-all"]
    run_program(executable("paleo_data_cli"), audit, runtime)
    first = read_project(project, manifest, staged)
    run_program(executable("paleo_data_cli"), audit, runtime)
    repeated = read_project(project, manifest, staged)
    check(first == repeated, "Object, source or quality-control values changed on reopen and reimport")
    stats = json.loads((project / "exports" / "import-audit.json").read_text(encoding="utf-8"))
    check(stats["skipped"] == len(staged) and not stats["failed"], "Repeated import is not idempotent")
    report = dict(reopened=True, repeatedSkipped=stats["skipped"], **repeated)
    for key, case in manifest.get("rejectedImports", {}).items():
        check(key.isidentifier() and key.isascii(), "Rejection labels must be ASCII identifiers")
        entry = case["input"]
        raw = checked_file(entry, folder)
        sample_dir = out / ("rejected-input-" + key)
        sample_dir.mkdir()
        target = sample_dir / raw.name
        shutil.copyfile(raw, target)
        check(digest(target) == entry["sha256"], f"{key}: staging changed the bytes")
        rejected_project = out / ("rejected-project-" + key)
        rejection_args = ["audit", sample_dir, rejected_project, "--reference-sources", "--threads", "1", "--verify-all"]
        run_program(executable("paleo_data_cli"), rejection_args, runtime, expected_code=2)
        rejected_stats = json.loads((rejected_project / "exports" / "import-audit.json").read_text(encoding="utf-8"))
        check(rejected_stats["failed"] == 1 and entry["status"] == "failed", f"{key}: expected one rejected source")
        evidence = read_project(rejected_project, {"inputs": {key: entry}, "valueChecks": case["valueChecks"]},
                                {key: target})
        report.setdefault("rejectedImports", {})[key] = evidence
    probe = executable("external_source_probe")
    if "segy" in manifest:
        source = checked_file(manifest["segy"], folder)
        report["segy"] = run_program(probe, ["segy", source, out / "seismic-project"], runtime, json_result=True)
        check(report["segy"]["nonzeroAmplitudes"] > 0, "Choose a seismic sample with a nonzero control amplitude")
    if "vdbRejected" in manifest:
        case = manifest["vdbRejected"]
        raw = checked_file(case, folder)
        rejected = out / "rejected-project"
        report["vdbRejected"] = run_program(probe, ["reject-strata", raw, rejected, case["diagnostic"]], runtime, json_result=True)
        check(report["vdbRejected"]["sha256"] == case["sha256"], "The native receiver checked a different file")
        with sqlite3.connect((rejected/"data.sqlite").as_uri() + "?mode=ro",uri=True) as db:
            counts = {t: db.execute(f"SELECT count(*) FROM {t}").fetchone()[0] for t in
                      ("wells","tracks","intervals","sources","vdb_geo_object","vdb_geo_revision","vdb_geo_member","vdb_exchange_job")}
        check(not any(counts.values()), "Rejected file left a partial publication")
        report["vdbRejected"]["reopenedCounts"] = counts
    report["controlledConflictRegression"] = run_program(executable("prepared_import_tests"), [], runtime)
    (out/"summary.json").write_text(json.dumps(report,ensure_ascii=False,indent=2),encoding="utf-8")
    print(f"{len(staged)} inputs and {len(first['values'])} independent value checks passed. {out/'summary.json'}")


if __name__ == "__main__":
    main()
