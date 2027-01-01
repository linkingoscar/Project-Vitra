"""Produce a whitelisted numeric report from the P fixtures and dock.performance."""
import argparse
import csv
import json
import os
import platform
import re
import subprocess
from collections import defaultdict
from pathlib import Path

from budget import FAIL, PASS, UNKNOWN, Event, Window, budget, intervals, stats

SCENES = ("full-control", "strip", "local", "outside", "copy-only", "icons", "move")
I6 = dict(zip(SCENES, (22.203, 19.191, 16.931, 3.241)))
TIERS = {"standard": (2560, 1440, 1.25, 60), "basic": (1920, 1080, 1, 60),
         "smooth": (2560, 1440, 1.25, 120), "high": (3840, 2160, 2, 160),
         "extreme": (3840, 2160, 2, 240), "cross": (3840, 2160, 2, 120)}


def require(ok, message):
    if not ok:
        raise ValueError(message)


def inputs():
    rows = []
    with open("input.csv", newline="") as source:
        for r in csv.DictReader(source):
            tier, hz = r["tier"], int(r["hz"])
            require((int(r["width"]), int(r["height"]), float(r["scale"]), hz) == TIERS[tier]
                    and int(r["points"]) == hz*60 and float(r["wall_ms"]) > 0, "trace mismatch")
            rows.append(dict(tier=tier, round=int(r["round"]), virtual_s=60, n=hz*60,
                             wall_ms=float(r["wall_ms"]), t_ms=1000/hz, display_limit_ms=1200/hz))
    require([(r["tier"], r["round"]) for r in rows] == [(t, i) for t in TIERS for i in (1, 2, 3)],
            "missing or duplicate round")
    return rows


def offscreen(filename="warp.csv", trial=None):
    groups = defaultdict(list)
    with open(filename, newline="") as source:
        for row in csv.DictReader(source):
            groups[row["tier"], row["scene"]].append(row)
    expected = {("high", trial)} if trial else {(t, s) for t in TIERS for s in SCENES}
    require(set(groups) == expected, "incomplete WARP matrix")
    results = []
    for (tier, scene), rows in groups.items():
        hz = TIERS[tier][-1]
        steps = [1 + i//20*(hz*60//8) + i%20 for i in range(160)]
        require([int(r["step"]) for r in rows] == steps, "missing or duplicate WARP sample")
        stages = {key: stats([float(r[key+"_ms"]) for r in rows], hz)
                  for key in ("source", "glass_cpu", "icons", "wait", "total")}
        copies = sum(int(r["copy_bytes"]) for r in rows)
        draws = sum(int(r["redraw"]) for r in rows)
        paints = sum(int(r["paint_bytes"]) > 0 for r in rows)
        require(draws == (160 if scene in (*SCENES[:3], "move") else 0) and paints > 0 and
                (copies > 0) == (scene in (*SCENES[:3], "copy-only")), "work mismatch")
        total = stages["total"]
        results.append(dict(tier=tier, scene=scene, round=1, warmup=8, stages=stages,
                            sources=0 if scene in ("move", "icons") else 160,
                            glass_draws=draws, icon_paints=paints, copy_bytes=copies,
                            cache_bytes=int(rows[0]["cache_bytes"]), gpu_ms=None,
                            status=PASS if total["p95_ms"] <= total["t_ms"] else FAIL))
    return results


def observer(text):
    # Consume only known numeric fields. Never persist stdout, titles or paths.
    def fields(pattern, convert=float):
        match = re.search(pattern, text)
        require(match, "incomplete perf_observer smoke output")
        return [convert(s) for s in match.groups()]

    hover, drag = fields(r"Perf split hover_p95_ms=([\d.]+) drag_p95_ms=([\d.]+)")
    secs, h, d, p95, status = fields(
        r"Perf animation round=1 seconds=([\d.]+) hover=(\d+) drag=(\d+) overlay_submit_p95_ms=([\d.]+) target=(met|missed)", str)
    mode = re.search(r"Perf animation mode_hz=(\d+) submit_budget_ms=[\d.]+ late=(\d+) intervals=(\d+)", text)
    hz = late = None
    count = int(h)+int(d)
    if mode:
        hz, late, n = map(int, mode.groups())
        require(hz and n == count-1 and 0 <= late <= n, "invalid QPC counters")
    require("Perf teardown active_processes=0 surviving_dock_windows=0" in text, "incomplete Dock teardown")
    return dict(layer="icons", round=1, seconds=float(secs), hover=int(h), drag=int(d),
                n=count-1, p95_ms=float(p95), hover_ms=hover or None, drag_ms=drag or None,
                hz=hz, over=late, smoke_limit_ms=20, status=PASS if status == "met" else FAIL,
                target_ms=1000/hz if hz else None, display_ms=None, input_latency_ms=None)


def layer_streams(streams):
    # I supplies bounded numeric events per contiguous interaction and
    # evidence type. Never merge idle gaps, different traces or generations.
    rows = []
    for stream in streams:
        w = Window(**stream["window"])
        events = [Event(**e) for e in stream["events"]]
        r = intervals(w, events, stream["layer"], stream["kind"],
                      lost=stream.get("lost", 0), stopped=stream.get("stopped", False))
        require(stream["scene"] in (*SCENES, "hover", "drag", "combo"), "unknown trace")
        rows.append(dict(scene=stream["scene"], screen=w.screen, epoch=w.epoch, round=w.round,
                         start_us=w.start_us, end_us=w.end_us, hz=w.hz, **r))
    return rows


def fmt(x):
    return "未测" if x is None else f"{x:.3f}"


def summary(report):
    lines = ["## E15 P · 合成性能", "", f"`{report['sha']}` · [Actions]({report['url']}) · "
             f"{report['config']} · {report['windows']} · WARP · 轨迹 v1", "",
             "### 输入回放", "", "每轮虚拟 60 秒，悬停与取消拖动各 30 秒。cross 是 4K 120 Hz 交叉对照。", "",
             "档位 | 分辨率 | 缩放 | Hz | T / 显示容差 ms | 每轮点数 | 三轮实耗 ms",
             "---|---|---:|---:|---:|---:|---:"]
    for t, (w, h, scale, hz) in TIERS.items():
        times = " / ".join(fmt(r["wall_ms"]) for r in report["input"] if r["tier"] == t)
        lines.append(f"{t} | {w}×{h} | {scale:.0%} | {hz} | {1000/hz:.4f} / {1200/hz:.3f} | {60*hz} | {times}")
    lines += ["", "### WARP 离屏 · 第 1 轮", "",
              "每组预热 8 帧，等距取 8 段各 20 帧。总耗时从来源就绪计至绘制与等待结束。"
              "分段 P95 不相加。降幅仅针对同一串行离屏预算。GPU 分段、实际上传与物理显示未测。", "",
              "档位 | 场景 | 复制 B/帧 | 玻璃/图标绘制 | 来源/玻璃 CPU/图标/等待 P95 ms | "
              "总 P50/P95/P99/最大 ms | 超 T / 超 1.5T % | 需降 % | 预算",
              "---|---|---:|---:|---:|---:|---:|---:|---"]
    for r in report["offscreen"]:
        s = r["stages"]
        stages = " / ".join(fmt(s[k]["p95_ms"]) for k in ("source", "glass_cpu", "icons", "wait"))
        v = s["total"]
        pct = " / ".join(fmt(v[k+"_ms"]) for k in ("p50", "p95", "p99", "max"))
        lines.append(f"{r['tier']} | {r['scene']} | {r['copy_bytes']//v['n']} | {r['glass_draws']}/{r['icon_paints']} | "
                     f"{stages} | {pct} | {v['over_pct']:.2f} / {v['long_pct']:.2f} | {fmt(v['reduction_pct'])} | {r['status']}")
    lines += ["", "[I6 连续 160 帧](https://github.com/linkingoscar/Project-Vitra/actions/runs/53174902834/job/164665169233)"
              " · 4K 160 Hz 历史 P95 ms · " + " · ".join(f"{k} {v}" for k, v in I6.items()),
              "", "### 提交与显示", ""]
    a = report["submission"]
    lines.append(f"图标层 perf_observer · {a['seconds']} 秒 · {a['n']} 个间隔 · P95 {a['p95_ms']} ms"
                 f"（悬停 {fmt(a['hover_ms'])}、拖动 {fmt(a['drag_ms'])}）· 20 ms 冒烟目标{a['status']}。"
                 "输入驱动每步等待 8 ms。玻璃提交、五档呈现与输入到显示时延未测，缺少可关联的显示事件。")
    for r in report["streams"]:
        lines.append(f"- {r['scene']} {r['layer']} {r['kind']} · 第 {r['round']} 轮 · "
                     f"{r['events']} 帧 · P95 {fmt(r['metrics']['p95_ms'])} ms · "
                     f"{r['status']} {'、'.join(r['reasons'])}")
    return "\n".join(lines)+"\n"


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--config", required=True)
    parser.add_argument("--perf", type=Path, required=True)
    parser.add_argument("--events", type=Path)
    args = parser.parse_args()
    env = os.environ
    url = f"https://github.com/{env.get('GITHUB_REPOSITORY')}/actions/runs/{env.get('GITHUB_RUN_ID')}"
    data = dict(sha=env.get("GITHUB_SHA"), url=url, config=args.config, windows=platform.version(),
                workflow=env.get("GITHUB_WORKFLOW"), strategy="fixed fixture", trace="v1", input=inputs(),
                offscreen=offscreen(), historical_i6={scene: dict(p95_ms=value, **budget(160, value))
                                                      for scene, value in I6.items()})
    perf = args.perf.resolve()
    result = subprocess.run([perf, perf.with_name("VitraDockSynthetic.exe"), "--smoke"],
                            check=True, stdout=subprocess.PIPE, timeout=70)
    data["submission"] = observer(result.stdout.decode("ascii", errors="ignore"))
    extra = json.loads(args.events.read_text(encoding="utf-8")) if args.events else {}
    data["streams"] = layer_streams(extra.get("streams", []))
    md = summary(data)
    Path("performance.json").write_text(json.dumps(data, indent=2, ensure_ascii=False, allow_nan=False), encoding="utf-8")
    Path("performance.md").write_text(md, encoding="utf-8")
    print(md)
    if env.get("GITHUB_STEP_SUMMARY"):
        with open(env["GITHUB_STEP_SUMMARY"], "a", encoding="utf-8") as file:
            file.write(md)


if __name__ == "__main__":
    main()
