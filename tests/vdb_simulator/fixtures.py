"""Versioned synthetic VDB resources. All coordinates and measurements are test data."""
import hashlib
import json
import struct

from geology_fixtures import NO_SCENE, NO_UPLOAD, geology_records

VERSION = "2"


def _strata(bore, layer, level, top, bottom):
    return {
        "Well_Name": "SYN-01",
        "Wellbore_Name": bore,
        "Strata_Name": layer,
        "STRATA_LEVEL": level,
        "MD": top,
        "Bottom_MD": bottom,
        "Longitude": 117.0,
        "Latitude": 30.0,
    }


def _json_file(rows):
    return (json.dumps(rows, ensure_ascii=False, separators=(",", ":")) + "\n").encode("utf-8")


def _las2():
    # Feet, a negative depth, a declared missing marker, and a distinct valid
    # negative gamma reading exercise four independent pieces of LAS semantics.
    lines = (
        "~Version Information",
        "VERS. 2.0 : LAS version",
        "WRAP. NO : One line per depth",
        "~Well Information",
        "STRT.FT -1.0 : Start depth",
        "STOP.FT 1.0 : Stop depth",
        "STEP.FT 1.0 : Depth step",
        "NULL. -999.25 : Null marker",
        "WELL. SYN-01 : Synthetic well name",
        "UWI. SYN-UWI-01 : Synthetic unique well identifier",
        "~Curve Information",
        "DEPT.FT : Measured depth",
        "GR.API : Synthetic gamma ray",
        "~ASCII",
        "-1.0 -999.25",
        "0.0 -999",
        "1.0 45.5",
    )
    return ("\r\n".join(lines) + "\r\n").encode("ascii")


def _segy_rev1():
    """Big-endian SEG-Y rev 1, IEEE float, four regular traces in inline-major order."""
    descriptions = {
        1: "SYNTHETIC LAND 3-D SURVEY SYN-3D",
        2: "COORDINATE REFERENCE SYSTEM EPSG:32650; COORDINATE UNITS METRES",
        3: "INLINE 10-11, CROSSLINE 20-21, 25 METRE SPACING",
        4: "4 SAMPLES PER TRACE, 2000 MICROSECOND SAMPLE INTERVAL",
        5: "TRACE SAMPLES ARE SIGNED SYNTHETIC AMPLITUDES, IEEE FLOAT32",
        39: "SEG Y REV1",
        40: "END TEXTUAL HEADER",
    }
    text = "".join(f"C{line:02d} {descriptions.get(line, '')}".ljust(80) for line in range(1, 41))
    out = bytearray(text.encode("ascii")) + bytearray(400)
    struct.pack_into(">HHHHHH", out, 3216, 2000, 2000, 4, 4, 5, 1)
    struct.pack_into(">H", out, 3254, 1)        # measurement system, metres
    struct.pack_into(">HHh", out, 3500, 0x0100, 1, 0)
    for inline in (10, 11):
        for crossline in (20, 21):
            sequence = 1 + 2 * (inline - 10) + crossline - 20
            x = 500000 + 25 * (crossline - 20)
            y = 3319000 + 25 * (inline - 10)
            header = bytearray(240)
            struct.pack_into(">ii", header, 0, sequence, sequence)
            struct.pack_into(">h", header, 28, 1)       # seismic data
            struct.pack_into(">h", header, 70, 1)       # coordinate scalar
            struct.pack_into(">iiii", header, 72, x, y, x, y)
            struct.pack_into(">h", header, 88, 1)       # length units
            struct.pack_into(">HH", header, 114, 4, 2000)
            struct.pack_into(">iiii", header, 180, x, y, inline, crossline)
            out.extend(header)
            out.extend(struct.pack(">ffff", -float(sequence), 0.0, sequence + 0.25, sequence + 0.5))
    return bytes(out)


def _legacy_resources():
    main = _strata("MAIN", "SYN-A", "组", 100.25, 108.75)
    side = _strata("SIDE-1", "SYN-B", "段", 140.5, 155.0)
    definitions = (
        ("90071992547409931", "SYN-01 well stratigraphy", "sim-strata", "VDB_3",
         "json", "SYN-01", "well", "EPSG:4326", "SYN-01-strata.json", _json_file([main, side])),
        ("90071992547409932", "SYN-01 standard gamma", "sim-logs", "VDB_5",
         "las", "SYN-01", "well", "", "SYN-01-standard.las", _las2()),
        ("90071992547409933", "SYN-3D seismic volume", "sim-seismic", "VDB_2067",
         "sgy", "SYN-3D", "survey", "EPSG:32650", "SYN-3D.sgy", _segy_rev1()),
        ("90071992547409934", "SYN-01 side bore stratigraphy", "sim-strata", "VDB_3",
         "json", "SYN-01-SIDE", "wellbore", "EPSG:4326", "SYN-01-SIDE-strata.json", _json_file([side])),
    )
    records = []
    for rid, name, tid, code, fmt, bo, bot, crs, filename, content in definitions:
        records.append({
            "resourceId": rid, "resourceName": name, "typeId": tid, "typeCode": code,
            "dataType": fmt, "bo": bo, "bot": bot, "crs": crs, "packageId": "sim-package-1",
            "fileName": filename, "content": content, "sha256": hashlib.sha256(content).hexdigest(),
        })
    return records


def seed_resources():
    """All 23 resources. Preserve the original four resource IDs, bytes, order and filename contracts."""
    records = _legacy_resources()
    for number, rows in geology_records().items():
        code = f"VDB_{number}"
        survey = number in (301, 303, 308, 313, 314, 315)
        owner, owner_type = "SYN-01", "well"
        if number == 3:
            owner, owner_type = "SYN-01-SIDE-FULL", "wellbore"
        if survey:
            owner, owner_type = ("SYN-2D" if number in (303, 315) else "SYN-3D"), "survey"
        content = _json_file(rows)
        records.append({
            "resourceId": str(90071992547411000 + number),
            "resourceName": f"{owner} {code} synthetic records",
            "typeId": "sim-strata" if number == 3 else f"sim-vdb-{number}", "typeCode": code, "dataType": "json",
            "bo": owner, "bot": owner_type,
            "crs": "EPSG:4326" if number == 3 else ("EPSG:32650" if survey or number in (1, 4) else ""),
            "packageId": "sim-package-1", "fileName": f"{owner}-{code}.json",
            "content": content, "sha256": hashlib.sha256(content).hexdigest(),
        })
    for record in records:
        record.update(download=True, scene=record["typeCode"] not in NO_SCENE, upload=record["typeCode"] not in NO_UPLOAD)
    return records


def group_resources():
    """One representative per enabled dataset, including a separately identified full A02 stratigraphy row."""
    return [r for r in seed_resources() if r["resourceId"] not in ("90071992547409931", "90071992547409934")]


def fixture_manifest():
    """JSON-serializable local profile and expected values, including exact labels and coordinate roles."""
    groups = []
    for resource in group_resources():
        item = {k: v for k, v in resource.items() if k != "content"}
        item["format"] = resource["dataType"]
        item["layout"] = "RecordArray" if resource["dataType"] == "json" else ""
        item["datePattern"] = "yyyy-MM-dd" if resource["typeCode"] in ("VDB_1", "VDB_2034") else ""
        if resource["typeCode"] == "VDB_4":
            item["offsetReference"] = "wellhead"
            item["offsetReferenceEvidence"] = "synthetic VDB_4 model, wellhead-relative E/N metre offsets"
        item["rows"] = json.loads(resource["content"]) if item["layout"] else []
        groups.append(item)
    return {"version": VERSION, "packageId": "sim-package-1", "projectId": "sim-project",
            "workspaceCrs": "EPSG:32650", "workspaceCoordinateUnit": "m", "groups": groups}
