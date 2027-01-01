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

from budget import FAIL, PASS, REASONS, Event, Window, budget, intervals, stats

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
        if scene in ("icons", "move"):
            stages["source"] = stats([], hz)
        copies = sum(int(r["copy_bytes"]) for r in rows)
        draws = sum(int(r["redraw"]) for r in rows)
        paints = sum(int(r["paint_bytes"]) > 0 for r in rows)
        require(draws == (160 if scene in (*SCENES[:3], "move") else 0) and paints > 0 and
                (copies > 0) == (scene in (*SCENES[:3], "copy-only")), "work mismatch")
        total = stages["total"]
        require(total["p95_ms"] > 0, "missing WARP timer")
        causes = {name: sum(bool(int(r["reason"]) & (1 << i)) for r in rows)
                  for i, name in enumerate(REASONS)}
        results.append(dict(tier=tier, scene=scene, round=1, warmup=8, stages=stages,
                            sources=0 if scene in ("move", "icons") else 160,
                            glass_draws=draws, icon_paints=paints, copy_bytes=copies, glass_causes=causes,
                            icon_bytes=sum(int(r["paint_bytes"]) for r in rows),
                            upload_bytes=None, submitted=None, displayed=None, missing="WARP offscreen",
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
    build, cpus, width, height, refresh = fields(
        r"Perf environment build=([\d.]+) logical_cpus=(\d+) screen=(\d+)x(\d+) hz=(\d+)", str)
    devices = re.findall(r"vendor=([0-9a-f]+) device=([0-9a-f]+) driver=([\d.]+|unknown-[\d.]+)", text)
    stopped = fields(r"Perf retirement cycles=6 worst_ms=([\d.]+) stopped_delta_since_cycle2 "
                     r"handles=(-?\d+) gdi=(-?\d+) user=(-?\d+)")
    idle_s, cpu, ws, idle_target = fields(
        r"Perf idle seconds=([\d.]+) process_cpu_pct=([\d.]+) machine_cpu_pct=[\d.]+ "
        r"private_ws_mib=([\d.]+) target=(met|missed)", str)
    return dict(layer="icons", round=1, seconds=float(secs), hover=int(h), drag=int(d),
                runner=dict(build=build, logical_cpus=cpus, screen=[width, height], hz=refresh, adapters=devices),
                f4=dict(zip(("worst_ms", "handles_delta", "gdi_delta", "user_delta"), stopped)),
                idle=dict(seconds=float(idle_s), cpu_pct=float(cpu), private_mib=float(ws),
                          status=PASS if idle_target == "met" else FAIL),
                n=count-1, p95_ms=float(p95), hover_ms=hover or None, drag_ms=drag or None,
                hz=hz, over=late, over_pct=100*late/(count-1) if hz and count > 1 else None,
                smoke_limit_ms=20, status=PASS if status == "met" else FAIL,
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
        require(stream["scene"] in (*SCENES, "hover", "drag", "combo", "clock-format", "calendar-page"),
                "unknown trace")
        rows.append(dict(scene=stream["scene"], screen=w.screen, epoch=w.epoch, round=w.round,
                         start_us=w.start_us, end_us=w.end_us, hz=w.hz, **r))
    widgets = [r for r in rows if r["scene"] in ("clock-format", "calendar-page")]
    if widgets:
        expected = {(name, layer, i) for i in (1, 2, 3)
                    for name, layer in (("clock-format", "clock"), ("calendar-page", "calendar"))}
        require(len(widgets) == len(expected) and
                {(r["scene"], r["layer"], r["round"]) for r in widgets} == expected and
                all(r["kind"] == "submit" and r["events"] == r["samples"] == 32 and
                    not (r["stale"] or r["invalid"] or r["missing_records"] or r["frame_gaps"]) and
                    r["hz"] is None for r in widgets), "incomplete widget submissions")
    return rows


def resources():
    counters = ("handles", "gdi", "user", "threads", "private_mib")
    stages = ("idle", "dock", "preview", "topbar", "control", "clock", "calendar", "editor",
              "restore", "close-editor", "close-calendar", "close-clock", "close-control",
              "close-topbar", "stop", "retired")
    with open("resources.csv", newline="") as source:
        rows = [{k: v if k == "stage" else float(v) for k, v in r.items()} for r in csv.DictReader(source)]
    require([(r["round"], r["stage"]) for r in rows] ==
            [(i, s) for i in range(1, 7) for s in stages], "incomplete resource cycle")
    dead = [r for r in rows if r["stage"] == "retired"]
    for r in dead:
        require(not any(r[k] for k in ("windows", "timers", "subscribers")), "resource survived close")
    delta = {k: round(dead[-1][k]-dead[1][k], 5) for k in counters}
    growth = [k for k in counters if all(a[k] < b[k] for a, b in zip(dead[1:], dead[2:]))]
    return dict(samples=rows, delta=delta, monotonic_growth=growth)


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
                 f"输入驱动每步等待 8 ms，运行器周期 {fmt(a['target_ms'])} ms，"
                 f"超周期比例 {fmt(a['over_pct'])}%。此观察器缺少玻璃提交与可关联的显示事件。")
    if not any(s["kind"] == "display" for s in report["streams"]):
        lines.append("五档显示间隔、精确漏刷与输入到显示时延均未测。")
    if any(s["scene"] in ("clock-format", "calendar-page") for s in report["streams"]):
        lines.append("时钟切换时制和月历翻页使用自有分层窗口，按 125% 缩放绘制，每轮预热 4 次，"
                     "再连续输入 32 次。只测提交间隔，无固定刷新率，不能推断显示帧率或档位达标。")
    for r in report["streams"]:
        lines.append(f"- {r['scene']} {r['layer']} {r['kind']} · 第 {r['round']} 轮 · "
                     f"{r['events']} 帧 · P95 {fmt(r['metrics']['p95_ms'])} ms · "
                     f"首尾 {fmt(r['first_ms'])}/{fmt(r['tail_ms'])} ms · "
                     f"漏刷 {fmt(r['missed'])}，最长 {fmt(r['longest'])}，估计最长 {fmt(r['estimated_longest'])} · "
                     f"{r['status']} {'、'.join(r['reasons'])}")
    idle, f4 = a["idle"], a["f4"]
    lines += ["", "### 回落与组合负载", "",
              f"合成 Dock · {idle['seconds']} 秒空闲冒烟 · CPU {idle['cpu_pct']}% · 私有工作集 "
              f"{idle['private_mib']} MiB · {idle['status']}。标准三轮空闲门槛未验证。"
              f"六轮 F4 最慢 {f4['worst_ms']} ms，句柄/GDI/USER 增量 "
              f"{f4['handles_delta']:g}/{f4['gdi_delta']:g}/{f4['user_delta']:g}。", "",
              "以下为自有窗口与内存表面替身，含 Genie 区域和虚拟时间订阅。第 6 轮逐步开关，"
              "其他轮次保留回落点。产品组合负载与长期稳定性未验证。", "",
              "轮次 | 阶段 | 窗口/订阅/计时器 | 句柄/GDI/USER/线程 | 私有 MiB",
              "---:|---|---:|---:|---:"]
    res = report["resources"]
    for r in res["samples"]:
        if r["round"] == 6 or r["stage"] == "retired":
            lines.append(f"{r['round']:g} | {r['stage']} | {r['windows']:g}/{r['subscribers']:g}/{r['timers']:g} | "
                         f"{r['handles']:g}/{r['gdi']:g}/{r['user']:g}/{r['threads']:g} | {r['private_mib']:.3f}")
    d = report["d01"]
    c = report["comparison"]
    ab = c["comparison"]
    lines += ["", "第 6 轮减第 2 轮 · " + " · ".join(f"{k} {v:+g}" for k, v in res["delta"].items()),
              "连续增长项 · " + ("、".join(res["monotonic_growth"]) or "未发现"), "",
              "### D01 新装默认沉浸 · 自有窗口模拟", "",
              f"- 首屏就绪（Dock 与顶栏内存首绘） {fmt(d['ready_ms'])} ms",
              f"- 接管（可见性仲裁至自有子窗口隐藏复核） {fmt(d['takeover_ms'])} ms",
              f"- 异常恢复（子进程异常退出被观察到至自有窗口复核） {fmt(d['recovery_ms'])} ms",
              f"- 空闲守护（测试进程一次等待） {fmt(d['idle_ms'])} ms，CPU {fmt(d['cpu_ms'])} ms，"
              f"含替身的私有工作集 {fmt(d['private_mib'])} MiB，句柄 {d['handles']:g}", "",
              "真实 Explorer 接管、产品首屏与独立 Guard 开销均未测。", "",
              "### 同机 4K 160 Hz · 对照", "",
              ("每侧交替三轮，先 A/A 条带，再 A/B 条带与局部复制。对照使用同一输入。跨版本未测。"
               if c["scope"] == "one-build-plan-control" else
               f"同一场景 · {c['trials'][0]['scene']} · {c['baseline']} 与 {c['candidate']} 各三轮。"),
              f"三轮 P95 中位数 {fmt(ab['a_ms'])} / {fmt(ab['b_ms'])} ms，"
              f"A/A 最大成对差 {fmt(ab['noise_ms'])} ms，{ab['status']}。"]
    if "repeat" in c:
        lines.append("复跑结果 · " + c["repeat"]["status"])
    return "\n".join(lines)+"\n"


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--config", required=True)
    source = parser.add_mutually_exclusive_group(required=True)
    source.add_argument("--perf", type=Path)
    source.add_argument("--observer-log", type=Path)
    parser.add_argument("--events", type=Path)
    args = parser.parse_args()
    env = os.environ
    url = f"https://github.com/{env.get('GITHUB_REPOSITORY')}/actions/runs/{env.get('GITHUB_RUN_ID')}"
    data = dict(sha=env.get("GITHUB_SHA"), url=url, config=args.config, windows=platform.version(),
                workflow=env.get("GITHUB_WORKFLOW"), strategy="fixed fixture", trace="v1", input=inputs(),
                offscreen=offscreen(), historical_i6={scene: dict(p95_ms=value, **budget(160, value))
                                                      for scene, value in I6.items()})
    if args.perf:
        perf = args.perf.resolve()
        result = subprocess.run([perf, perf.with_name("VitraDockSynthetic.exe"), "--smoke"],
                                check=True, stdout=subprocess.PIPE, timeout=70)
        data["submission"] = observer(result.stdout.decode("ascii", errors="ignore"))
    else:
        data["submission"] = observer(args.observer_log.read_text(encoding="utf-8", errors="ignore"))
    data["resources"] = resources()
    with open("immersive.csv", newline="") as source:
        sample, = csv.DictReader(source)
        data["d01"] = {k: float(v) for k, v in sample.items()}
    data["comparison"] = json.loads(Path("comparison.json").read_text(encoding="utf-8"))
    extra = json.loads(args.events.read_text(encoding="utf-8")) if args.events else {}
    require(not args.events or extra.get("streams"), "empty layer trace")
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
