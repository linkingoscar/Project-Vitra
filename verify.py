"""Check pinned sources, adaptation paths and licenses without a Git checkout."""

from hashlib import sha1, sha256
import json
from pathlib import Path
import re
import sys


# Pin each reviewed manifest to its directory. Update only after checking the
# new commit and its Git tree, including the source IDs of partial adaptations.
MANIFESTS = {
    "atrium": "9e9131d8f669b7894d4a735570f784ce35ea8872ac04ce01c375040b35f393a9",
    "atrium-dock": "4c4685a9a7c74e312ad4c35800206134c616c2246f32ad627ec9948cdf2b261a",
}
MODULES_SHA256 = "55faa0f14d3bcda108962e5b1d6b7c2dd8a6cfee77953e62f38e69cfb1ac00c3"


def check_modules(root, expected, errors):
    data = (root / "modules.json").read_bytes()
    if sha256(data).hexdigest() != MODULES_SHA256:
        sys.exit("Unexpected modules.json. Review upstream paths and revisions before updating the pin.")
    inventory = json.loads(data)
    targets = set()
    for name, module in inventory.items():
        copies = adaptations = 0
        for item in module["files"]:
            if "copy" in item:
                target = item["copy"]
                targets.add(target)
                if target.startswith("third-party/"):
                    expected[target.removeprefix("third-party/")] = item["blob"]
                else:
                    check_blob(root.parent / target, item["blob"], errors)
                copies += 1
            if "adapted" in item:
                for target in item["adapted"]:
                    path = root.parent / target
                    if not path.is_file() or path.is_symlink():
                        errors.append(f"Missing or linked adaptation: {target}")
                    targets.add(target)
                adaptations += 1
        print(f"{name} {module['commit']}: {copies} exact copies incl. license, {adaptations} adapted sources")
    for path in (root.parent / "native/modules").rglob("*"):
        if path.is_symlink() or (path.is_file() and path.relative_to(root.parent).as_posix() not in targets):
            errors.append(f"Unlisted module or link: {path}")


def check_blob(path, expected, errors):
    if path.is_symlink() or not path.is_file():
        errors.append(f"Missing or linked copy: {path}")
        return
    data = path.read_bytes()
    blob = sha1(f"blob {len(data)}\0".encode("ascii") + data, usedforsecurity=False)
    if blob.hexdigest() != expected:
        errors.append(f"Git blob mismatch: {path}")


def load_manifest(root, name):
    path = root / f"{name}.json"
    if not path.is_file() or path.is_symlink():
        sys.exit(f"Missing or linked manifest: {path.name}")
    data = path.read_bytes()
    if sha256(data).hexdigest() != MANIFESTS[name]:
        sys.exit(f"Unexpected Atrium source manifest: {path.name}")
    manifest = json.loads(data)
    if manifest["repository"] != "https://github.com/wynter-yaxley/atrium-desktop" or not re.fullmatch(
        r"[0-9a-f]{40}", manifest["commit"]
    ):
        sys.exit(f"Invalid Atrium repository or commit: {name}")
    if manifest["license"] != "MIT" or "LICENSE" not in manifest["blobs"]:
        sys.exit(f"Missing Atrium MIT license entry: {name}")
    if set(manifest.get("adapted_blobs", {})) - manifest["blobs"].keys():
        sys.exit(f"Untracked upstream adaptation: {path.name}")
    return manifest


def main():
    root = Path(__file__).resolve().parent / "third-party"
    snapshots = {name: load_manifest(root, name) for name in MANIFESTS}
    expected = {
        f"{name}/{path}": manifest.get("adapted_blobs", {}).get(path, blob)
        for name, manifest in snapshots.items()
        for path, blob in manifest["blobs"].items()
    }
    files = {}
    errors = []
    check_modules(root, expected, errors)
    manifests = {f"{name}.json" for name in MANIFESTS} | {"modules.json"}
    for path in root.rglob("*"):
        name = path.relative_to(root).as_posix()
        if path.is_symlink():
            errors.append(f"Linked file or directory: {name}")
        elif not path.is_dir() and name not in manifests:
            files[name] = path

    for name in sorted(files.keys() | expected.keys()):
        if name not in expected:
            errors.append(f"Unlisted file: {name}")
        elif name not in files:
            errors.append(f"Missing file: {name}")
        else:
            check_blob(files[name], expected[name], errors)
    dock = snapshots["atrium-dock"]
    for path, shared in dock["shared_blobs"].items():
        if path in dock["blobs"] or expected.get(shared["source"]) != shared["blob"]:
            errors.append(f"Wrong shared Atrium source: {path}")
    # The complete upstream files are absent by design. Their provenance is
    # pinned in the manifest, while the adapted Vitra code can evolve.
    for path, adaptation in dock["adaptations"].items():
        targets = [adaptation["target"], *adaptation.get("additional_targets", [])]
        if path in dock["blobs"] or not all((root.parent / target).is_file() for target in targets):
            errors.append(f"Invalid Atrium adaptation target for {path}")
    if errors:
        sys.exit("\n".join(errors))

    # The EXE resource and portable archive both use the original notice.
    notice = root / dock["shared_license"]["source"]
    if notice.read_bytes() != (root / "atrium-dock/LICENSE").read_bytes():
        sys.exit("Atrium revisions require separate license notices")
    for name, manifest in snapshots.items():
        print(f"{name} {manifest['commit']}: verified {len(manifest['blobs'])} blobs including LICENSE")


if __name__ == "__main__":
    main()
