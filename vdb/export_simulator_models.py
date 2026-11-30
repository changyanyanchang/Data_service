"""Export only the local workstation registration from the paired simulator checkout."""
import argparse
import json
import sys
from pathlib import Path


def export(simulator, destination):
    sys.path.insert(0, str(simulator.resolve()))
    from fixtures import fixture_manifest
    from store import SOFTWARE, VERSION

    manifest = fixture_manifest()
    fields = ("typeId", "typeCode", "format", "layout", "datePattern", "download", "upload")
    models = []
    for group in manifest["groups"]:
        model = {key: group[key] for key in fields}
        if "offsetReference" in group:
            model.update(offsetReference=group["offsetReference"],
                         offsetReferenceEvidence=group["offsetReferenceEvidence"])
        models.append(model)
    for key in ("typeId", "typeCode"):
        if len({m[key] for m in models}) != len(models):
            raise ValueError(f"Ambiguous simulator model {key}")
    catalog = dict(formatVersion=1, software=SOFTWARE, softwareVersion=VERSION,
                   fixtureVersion=manifest["version"], projectId=manifest["projectId"], models=models)
    destination.write_text(json.dumps(catalog, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("simulator", type=Path)
    parser.add_argument("destination", type=Path)
    args = parser.parse_args()
    export(args.simulator, args.destination)
