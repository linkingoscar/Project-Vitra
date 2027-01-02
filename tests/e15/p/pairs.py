"""I9.1 same-runner protocol. Each invocation samples all six historical tiers."""
import argparse
import csv
from hashlib import sha256
import json
import math
import os
from pathlib import Path
import platform
import re
from statistics import median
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
# Forced two-group pilot 53306052856: 68.62 s max, 795.49 s slowest group.
# Leave 12 minutes of the hour for the two builds, validation and uploads.
TRIAL_LIMIT, GROUP_LIMIT = 120, 1440


def digest(path):
    return sha256(path.read_bytes()).hexdigest()


def revision(root, expected):
    def git(*args):
        return subprocess.check_output(["git", "-C", root, *args], text=True).strip()
    commit, tree = git("show", "-s", "--format=%H %T", "HEAD").split()
    require(commit == expected and not git("status", "--porcelain", "--untracked-files=no"),
            "unexpected source revision or changed checkout")
    return dict(sha=commit, tree=tree, inputs={f: digest(root / f) for f in INPUTS})


def build_commands(sha):
    return [
        ["cmake", "-S", ".", "-B", "build", "-G", "Visual Studio 17 2022", "-A", "x64",
         "-DBUILD_TESTING=ON", "-DVITRA_SOURCE_REVISION=" + sha],
        ["cmake", "--build", "build", "--config", "Release", "--target", "vitra_e15_p_matrix",
         "--parallel", "4"]]


def build(root, identity):
    start = time.monotonic()
    commands = build_commands(identity["sha"])
    require(not (root / "build").exists(), "expected a clean build directory")
    for cmd in commands:
        subprocess.run(cmd, cwd=root, check=True, timeout=600)
    require(revision(root, identity["sha"])["inputs"] == identity["inputs"], "input drift")
    identity.update(build_s=time.monotonic()-start, commands=commands, exe=digest(root / MATRIX))


def sample(path):
    icon_totals = {}
    with path.open(encoding="ascii", newline="") as data:
        reader = csv.reader(data)
        require(next(reader) == FIELDS, "unexpected matrix schema")
        # Never archive arbitrary process output. Require the exact ordered trace.
        for case in CASES:
            hz = TIERS[case.split("/")[0]][-1]
            icon_totals[case] = 0
            for i in range(160):
                r = next(reader, [])
                require(len(r) == len(FIELDS) and "/".join(r[:2]) == case
                        and int(r[2]) == 1+i//20*(hz*60//8)+i%20
                        and all(math.isfinite(float(v)) and float(v) >= 0 for v in r[3:8])
                        and float(r[7]) > 0 and all(v.isdecimal() for v in r[8:]),
                        "missing, unordered or invalid matrix sample")
                icon_totals[case] += float(r[5])
        require(next(reader, None) is None, "unexpected rows")
    out = {}
    for row in offscreen(path):
        key = f"{row['tier']}/{row['scene']}"
        out[key] = dict(total=row["stages"]["total"]["p95_ms"], icons_sum=icon_totals[key],
                        icons=row["stages"]["icons"]["p95_ms"],
                        **{k: row[k] for k in ("glass_draws", "copy_bytes", "cache_bytes",
                                               "icon_paints", "icon_bytes")})
    return out


def work(rows, case, field):
    # Never pool the six AA samples with the independent comparison trials.
    values = {k: median(r["cases"][case][field] for r in rows[6:] if r["side"] == k)
              for k in "AB"}
    a, b = values["A"], values["B"]
    return {"base": a, "candidate": b, "difference": b-a,
            "pct": 100*(b-a)/a if a else None}


def assess(rows):
    require("".join(r["side"] for r in rows) == ORDER, "incomplete or reordered group")
    result = {}
    for case in CASES:
        v = [r["cases"][case]["total"] for r in rows]
        c = compare([(v[0], v[1]), (v[2], v[3]), (v[4], v[5])],
                    [(v[6], v[7]), (v[9], v[8]), (v[10], v[11])])
        require(c["alert"] is not None, "invalid duration")
        c["work"] = {k: work(rows, case, k) for k in rows[0]["cases"][case] if k != "total"}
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


def report(data):
    ids = data["versions"]
    lines = ["## I9.1 同机 WARP 对照", "",
             f"对照 `{ids['A']['sha']}`，候选 `{ids['B']['sha']}`。每轮独立估计噪声。",
             "总耗时为三轮 P95 中位数，仅用于同机比较。工作量列按对照 → 候选显示。",
             "图标为每轮 CPU 总计和单帧 P95。测试无显示回执，不能换算成实际帧率。"]
    for index, group in enumerate(data["groups"], 1):
        lines += ["", f"### 第 {index} 组", "",
                  "| 档位与场景 | A / B (ms) | 变化 | A/A 噪声 | 每帧复制 (B) | 重绘 / 160 | 图标总计 (ms) | 图标 P95 (ms) | 判定 |",
                  "|---|---:|---:|---:|---:|---:|---:|---:|---|"]
        for case, r in group.items():
            def pair(key, scale=1):
                w = r["work"][key]
                return f"{w['base']/scale:.4g} → {w['candidate']/scale:.4g}"
            lines.append(f"| {case} | {r['a_ms']:.3f} / {r['b_ms']:.3f} | {r['delta_pct']:+.2f}% "
                         f"| {r['noise_pct']:.2f}% | {pair('copy_bytes', 160)} | {pair('glass_draws')} "
                         f"| {pair('icons_sum')} | {pair('icons')} | {data['decisions'][case]} |")
    return "\n".join(lines)+"\n"


def replay(directory, expected, *, receipt=None):
    data = json.loads((directory / "summary.json").read_text(encoding="utf-8"))
    require(data["versions"]["B"]["sha"] == expected, "wrong candidate")
    if receipt is not None:
        check_receipt(data, receipt)
    groups = []
    trials = data["trials"]
    require(len(trials) in (12, 24), "missing trials")
    for offset in range(0, len(trials), 12):
        rows = trials[offset:offset+12]
        for i, row in enumerate(rows, 1):
            name = f"{offset//12+1}-{i:02d}-{ORDER[i-1]}.csv"
            path = directory / name
            require(row["csv"] == name and row["trial"] == i and row["group"] == offset//12+1
                    and digest(path) == row["sha256"] and sample(path) == row["cases"], "receipt mismatch")
        groups.append(assess(rows))
    require(data["groups"] == groups and decide(groups) == data["decisions"], "decision mismatch")
    if receipt is not None:
        require("block" not in data["decisions"].values(), "blocked result")
        require((directory / "comparison.md").read_text(encoding="utf-8") == report(data),
                "missing or inconsistent comparison report")
    return data


def check_receipt(data, receipt):
    # Validate a downloaded run independently of the producer's exit status.
    # No command or file path supplied by the archive is executed or followed.
    def hex_id(value, size):
        return isinstance(value, str) and re.fullmatch(r"[a-f0-9]{%d}" % size, value)

    def seconds(value):
        return type(value) in (int, float) and math.isfinite(value) and value > 0

    require(data["passed"] is True and data["protocol"] == 1 and data["order"] == ORDER
            and data["config"] == "Release/x64/WARP" and seconds(data["seconds"])
            and (data["run"], data["attempt"]) == (receipt["run"], receipt["attempt"]),
            "incomplete, stale or unsuccessful paired receipt")
    ids = data["versions"]
    require(set(ids) == {"A", "B"} and ids["A"]["sha"] == receipt["base"]
            and ids["A"]["inputs"] == ids["B"]["inputs"], "wrong baseline or input mismatch")
    for identity in ids.values():
        require(hex_id(identity["sha"], 40) and hex_id(identity["tree"], 40)
                and hex_id(identity["exe"], 64) and set(identity["inputs"]) == set(INPUTS)
                and all(hex_id(v, 64) for v in identity["inputs"].values())
                and seconds(identity["build_s"])
                and identity["commands"] == build_commands(identity["sha"]), "invalid build identity")
    trials = data["trials"]
    require(not receipt["pilot"] or len(trials) == 24, "missing forced repeat")
    require(data["max_trial_s"] == TRIAL_LIMIT and data["max_group_s"] == GROUP_LIMIT,
            "unexpected time limits")
    for offset in range(0, len(trials), 12):
        durations = [r["seconds"] for r in trials[offset:offset+12]]
        require(all(seconds(v) and v <= TRIAL_LIMIT for v in durations)
                and sum(durations) < GROUP_LIMIT, "invalid or timed-out trial")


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
                max_trial_s=TRIAL_LIMIT, max_group_s=GROUP_LIMIT, trials=[], groups=[], passed=False)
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
        save()
        checked = replay(out, os.environ["GITHUB_SHA"])
        md = report(checked)
        (out / "comparison.md").write_text(md, encoding="utf-8")
        if "GITHUB_STEP_SUMMARY" in os.environ:
            with open(os.environ["GITHUB_STEP_SUMMARY"], "a", encoding="utf-8") as page:
                page.write(md)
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
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument("--base", type=Path)
    mode.add_argument("--replay", type=Path, help="verify a downloaded paired artifact, no execution")
    parser.add_argument("--candidate", type=Path)
    parser.add_argument("--base-sha", required=True)
    parser.add_argument("--pilot", action="store_true", help="exercise all 24 trials")
    args = parser.parse_args()
    if args.replay is not None:
        if args.candidate is not None:
            parser.error("--candidate cannot be used with --replay")
        receipt = dict(base=args.base_sha, run=os.environ["GITHUB_RUN_ID"],
                       attempt=os.environ["GITHUB_RUN_ATTEMPT"], pilot=args.pilot)
        verified = replay(args.replay, os.environ["GITHUB_SHA"], receipt=receipt)
        print(f"Paired receipt verified: {len(verified['trials'])} matrices, {len(CASES)} cases")
    elif args.candidate is None:
        parser.error("--base requires --candidate")
    else:
        run(args)
