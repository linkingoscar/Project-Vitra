"""All trials are launched serially by one driver on one Windows runner."""
import argparse
import csv
import json
import os
from pathlib import Path
from statistics import median
import subprocess
import tempfile

from report import offscreen, require
from budget import UNKNOWN


def compare(aa, ab):
    # Relative thresholds must not depend on the runner's absolute speed.
    if any(len(group) != 3 or any(len(pair) != 2 or any(not 0 < x < float("inf") for x in pair)
                                  for pair in group) for group in (aa, ab)):
        return dict(status=UNKNOWN, alert=None)
    noise = max(abs(b-a)/a for a, b in aa)
    a, b = (median(column) for column in zip(*ab))
    delta = (b-a)/a
    alert = delta > max(.10, noise)
    return dict(a_ms=a, b_ms=b, delta_ms=b-a, delta_pct=100*delta, noise_pct=100*noise,
                status="告警" if alert else "未触发告警", alert=alert, faster=delta < -noise)


def run(a, b, config, plan, base_sha):
    require(config == "Release", "same-host comparison requires Release")
    data = {"baseline": base_sha, "candidate": os.getenv("GITHUB_SHA"), "config": config,
            "run": os.getenv("GITHUB_RUN_ID"), "tier": "high", "trace": "v1",
            "scope": "two-builds" if a != b else "one-build-plan-control", "trials": []}
    with tempfile.TemporaryDirectory() as scratch, open("trials.csv", "w", newline="") as raw:
        writer = None

        def trial(exe, scene, group, i, side):
            nonlocal writer
            subprocess.run([exe, scene], cwd=scratch, check=True, timeout=60, stdout=subprocess.DEVNULL)
            path = Path(scratch) / "warp.csv"
            r, = offscreen(path, scene)
            with path.open(newline="") as source:
                reader = csv.reader(source)
                header = next(reader)
                if writer is None:
                    writer = csv.writer(raw)
                    writer.writerow(["group", "round", "side", *header])
                writer.writerows([group, i, side, *row] for row in reader)
            path.unlink()
            p95 = r["stages"]["total"]["p95_ms"]
            data["trials"].append(dict(group=group, round=i, side=side, scene=scene, p95_ms=p95,
                                       copy_bytes=r["copy_bytes"], cache_bytes=r["cache_bytes"]))
            print(f"{group} round={i} {side} {scene} n=160 P95={p95:.3f} ms")
            return p95

        def pairs(group, other, scene, alternate=False):
            rows = []
            for i in range(1, 4):
                sides = [(a, plan, "A"), (other, scene, "B" if alternate else "A")]
                reverse = alternate and i == 2
                pair = [trial(exe, mode, group, i, side)
                        for exe, mode, side in (reversed(sides) if reverse else sides)]
                rows.append(pair[::-1] if reverse else pair)
            return rows

        candidate = "local" if a == b else plan
        aa = pairs("AA", a, plan)
        data["comparison"] = compare(aa, pairs("AB", b, candidate, True))
        if data["comparison"]["alert"]:
            data["repeat"] = compare(pairs("repeat-AA", a, plan), pairs("repeat-AB", b, candidate, True))
    print(json.dumps(data["comparison"], ensure_ascii=False))
    Path("comparison.json").write_text(json.dumps(data, ensure_ascii=False, allow_nan=False), encoding="utf-8")


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--config", required=True)
    parser.add_argument("--matrix", type=Path, required=True)
    parser.add_argument("--baseline", type=Path)
    parser.add_argument("--baseline-sha")
    parser.add_argument("--scene", default="local")
    args = parser.parse_args()
    if args.baseline:
        require(args.baseline_sha and args.baseline.resolve() != args.matrix.resolve(), "missing baseline identity")
    run((args.baseline or args.matrix).resolve(), args.matrix.resolve(), args.config,
        args.scene if args.baseline else "strip", args.baseline_sha or os.getenv("GITHUB_SHA"))
