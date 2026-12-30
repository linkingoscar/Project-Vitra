"""Check the vendored Atrium snapshot without network access or a Git checkout."""

from hashlib import sha1
import json
from pathlib import Path
import re
import sys


def main():
    third_party = Path(__file__).resolve().parent / "third-party"
    root = third_party / "atrium"
    manifest = json.loads((third_party / "atrium.json").read_text(encoding="utf-8"))
    commit = manifest["commit"]
    if not re.fullmatch(r"[0-9a-f]{40}", commit):
        sys.exit("Atrium requires a full commit ID")
    expected = manifest["blobs"]
    if manifest["license"] != "MIT" or "LICENSE" not in expected:
        sys.exit("Missing Atrium MIT license entry")

    files = {p.relative_to(root).as_posix(): p for p in root.rglob("*") if p.is_file()}
    errors = []
    for name in sorted(files.keys() | expected.keys()):
        if name not in expected:
            errors.append(f"Unlisted file: {name}")
        elif name not in files:
            errors.append(f"Missing file: {name}")
        else:
            data = files[name].read_bytes()
            # Git blob IDs cover the object header as well as the unmodified bytes.
            blob = sha1(f"blob {len(data)}\0".encode("ascii") + data, usedforsecurity=False)
            if blob.hexdigest() != expected[name]:
                errors.append(f"Git blob mismatch: {name}")
    if errors:
        sys.exit("\n".join(errors))
    print(f"Atrium {commit}: verified {len(files)} blobs including LICENSE")


if __name__ == "__main__":
    main()
