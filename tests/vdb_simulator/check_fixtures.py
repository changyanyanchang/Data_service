"""Verify the generated simulator files through the native SDK in a fresh project."""
from pathlib import Path
import subprocess
import sys
import tempfile

from fixtures import VERSION, seed_resources


def verify(executable):
    # A change to these bytes requires an explicit fixture-version decision.
    expected_v1 = {
        "90071992547409931": "5fd4a47f3008e0013cc29545e65ecb3a98e52e269f61aa91ee944a1d5be3a80e",
        "90071992547409932": "7821731ef7fa19499149f6c7e0fe9b0f445691a9f4a878476a4f5973f9d78df7",
        "90071992547409933": "7a627f4daa8cc6652ad9f95373d0872869f22c17e6e7a621901f4d62e6fe6a56",
        "90071992547409934": "718b3ac736785d4af3768b003e652b771c2484b75648363df11ac6b5f167f43b",
    }
    data = seed_resources()
    if VERSION != "1" or {r["resourceId"]: r["sha256"] for r in data} != expected_v1 or len(data) != 4:
        raise ValueError("unexpected fixture version, resource identity or SHA-256")
    with tempfile.TemporaryDirectory(prefix="paleo-vdb-fixtures-") as temp:
        for item in data:
            (Path(temp) / item["fileName"]).write_bytes(item["content"])
        subprocess.run([executable, "--simulator-fixtures", temp], check=True, timeout=60)


if __name__ == "__main__":
    verify(sys.argv[1])
