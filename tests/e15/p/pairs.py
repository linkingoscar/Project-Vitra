"""I9.1 same-runner protocol. Each invocation samples all six historical tiers."""
import argparse
import csv
from hashlib import sha256
import json
import math
import os
from pathlib import Path
import platform
import subprocess
import time

from compare import compare
from report import SCENES, TIERS, offscreen, require

ORDER = "AAAAAAABBAAB"
CASES = [f"{tier}/{scene}" for tier in TIERS for scene in SCENES]
INPUTS = ("tests/e15/p/trace.h", "tests/e15/p/warp.h", "tests/dock_4k_scene.h",
          "tests/e15/p/matrix.cpp")
FIELDS = ("tier,scene,step,source_ms,glass_cpu_ms,icons_ms,wait_ms,total_ms,"
          "copy_bytes,paint_bytes,redraw,reason,cache_bytes").split(",")
MATRIX = "build/tests/e15/p/Release/vitra_e15_p_matrix.exe"


def digest(path):
    return sha256(path.read_bytes()).hexdigest()


def revision(root, expected):
    def git(*args):
        return subprocess.check_output(["git", "-C", root, *args], text=True).strip()
    commit, tree = git("show", "-s", "--format=%H %T", "HEAD").split()
    require(commit == expected and not git("status", "--porcelain", "--untracked-files=no"),
            "unexpected source revision or changed checkout")
    return dict(sha=commit, tree=tree, inputs={f: digest(root / f) for f in INPUTS})


def build(root, identity):
    start = time.monotonic()
    commands = [
        ["cmake", "-S", ".", "-B", "build", "-G", "Visual Studio 17 2022", "-A", "x64",
         "-DBUILD_TESTING=ON", "-DVITRA_SOURCE_REVISION=" + identity["sha"]],
        ["cmake", "--build", "build", "--config", "Release", "--target", "vitra_e15_p_matrix",
         "--parallel", "4"]]
    require(not (root / "build").exists(), "expected a clean build directory")
    for cmd in commands:
        subprocess.run(cmd, cwd=root, check=True, timeout=600)
    require(revision(root, identity["sha"])["inputs"] == identity["inputs"], "input drift")
    identity.update(build_s=time.monotonic()-start, commands=commands, exe=digest(root / MATRIX))


def sample(path):
    with path.open(encoding="ascii", newline="") as data:
        reader = csv.reader(data)
        require(next(reader) == FIELDS, "unexpected matrix schema")
        # Never archive arbitrary process output. Require the exact ordered trace.
        for case in CASES:
            hz = TIERS[case.split("/")[0]][-1]
            for i in range(160):
                r = next(reader, [])
                require(len(r) == len(FIELDS) and "/".join(r[:2]) == case
                        and int(r[2]) == 1+i//20*(hz*60//8)+i%20
                        and all(math.isfinite(float(v)) and float(v) >= 0 for v in r[3:8])
                        and float(r[7]) > 0 and all(v.isdecimal() for v in r[8:]),
                        "missing, unordered or invalid matrix sample")
        require(next(reader, None) is None, "unexpected rows")
    out = {}
    for row in offscreen(path):
        key = f"{row['tier']}/{row['scene']}"
        out[key] = dict(total=row["stages"]["total"]["p95_ms"],
                        icons=row["stages"]["icons"]["p95_ms"],
                        **{k: row[k] for k in ("glass_draws", "copy_bytes", "cache_bytes",
                                               "icon_paints", "icon_bytes")})
    return out


def assess(rows):
    require("".join(r["side"] for r in rows) == ORDER, "incomplete or reordered group")
    result = {}
    for case in CASES:
        v = [r["cases"][case]["total"] for r in rows]
        c = compare([(v[0], v[1]), (v[2], v[3]), (v[4], v[5])],
                    [(v[6], v[7]), (v[9], v[8]), (v[10], v[11])])
        require(c["alert"] is not None, "invalid duration")
        result[case] = c
    return result


def decide(groups):
    require(len(groups) in (1, 2), "unexpected round count")
    require(len(groups) == 2 or not any(v["alert"] for v in groups[0].values()),
            "required full repeat is missing")
    decisions = {}
    for key in CASES:
        twice = len(groups) == 2
        if twice and all(g[key]["alert"] for g in groups):
            value = "block" if key.startswith("standard/") else "alert"
        elif twice and all(g[key]["faster"] for g in groups):
            value = "faster"
        elif any(g[key]["alert"] for g in groups):
            value = "unconfirmed"
        else:
            value = "no-claim"
        decisions[key] = value
    return decisions


def run(args):
    start = time.monotonic()
    roots = dict(A=args.base.resolve(), B=args.candidate.resolve())
    require(roots["A"] != roots["B"], "two clean checkouts required")
    ids = dict(A=revision(roots["A"], args.base_sha), B=revision(roots["B"], os.environ["GITHUB_SHA"]))
    require(ids["A"]["inputs"] == ids["B"]["inputs"], "trace or assets changed")
    out = Path("paired")
    out.mkdir()
    data = dict(protocol=1, versions=ids, run=os.environ["GITHUB_RUN_ID"],
                attempt=os.environ["GITHUB_RUN_ATTEMPT"], os=platform.version(), cpus=os.cpu_count(),
                image=os.getenv("ImageVersion"), config="Release/x64/WARP", order=ORDER,
                max_trial_s=180, max_group_s=2160, trials=[], groups=[], passed=False)
    def save():
        (out / "summary.json").write_text(json.dumps(data, allow_nan=False, indent=2), encoding="utf-8")
    try:
        for key in roots:
            build(roots[key], ids[key])
        for group in range(2):
            rows = []
            begin = time.monotonic()
            for i, side in enumerate(ORDER, 1):
                exe = roots[side] / MATRIX
                require(digest(exe) == ids[side]["exe"], "binary changed")
                dest = out / f"{group+1}-{i:02d}-{side}.csv"
                t = time.monotonic()
                subprocess.run([exe], cwd=out, check=True, timeout=data["max_trial_s"],
                               stdout=subprocess.DEVNULL)
                elapsed = time.monotonic()-t
                cases = sample(out / "warp.csv")
                (out / "warp.csv").rename(dest)
                r = dict(side=side, group=group+1, trial=i, seconds=elapsed, csv=dest.name,
                         sha256=digest(dest), cases=cases)
                data["trials"].append(r)
                rows.append(r)
                print(f"group={group+1} trial={i} version={side} elapsed_s={elapsed:.2f}", flush=True)
                require(time.monotonic()-begin < data["max_group_s"], "group timed out")
                save()
            result = assess(rows)
            data["groups"].append(result)
            if not args.pilot and not any(c["alert"] for c in result.values()):
                break
        data["decisions"] = decide(data["groups"])
        for key, c in data["groups"][0].items():
            print(f"{key} delta={c['delta_pct']:.2f}% noise={c['noise_pct']:.2f}% "
                  f"decision={data['decisions'][key]}")
        require("block" not in data["decisions"].values(), "repeated standard-tier regression")
        data["passed"] = True
    finally:
        data["seconds"] = time.monotonic()-start
        save()


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--base", type=Path, required=True)
    parser.add_argument("--candidate", type=Path, required=True)
    parser.add_argument("--base-sha", required=True)
    parser.add_argument("--pilot", action="store_true", help="exercise all 24 trials")
    run(parser.parse_args())
