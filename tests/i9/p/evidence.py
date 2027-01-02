"""Validate observation coverage, sample identity and measured work, even without GPU timestamps."""
import csv
import json
import math
import os
from collections import Counter, defaultdict
from pathlib import Path
import re
import sys

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / "tests/e15/p"))
from budget import Event, Window, intervals, stats

RATES = dict(standard=60, basic=60, smooth=120, high=160, extreme=240, cross=120)
STAGES = ("source", "copy", "backdrop", "prepare", "mips", "draw")
GAPS = {"disjoint-or-invalid", "device-lost", "incomplete", "tail", "slots-full", "unavailable"}


def require(ok, why):
    if not ok:
        raise ValueError(why)


def read(directory, name, labels=()):
    with (directory / f"{name}.csv").open(encoding="utf-8", newline="") as stream:
        reader = csv.DictReader(stream)
        require(len(set(reader.fieldnames)) == len(reader.fieldnames), "duplicate fields")
        rows = []
        for row in reader:
            for key, value in row.items():
                require(key and value is not None, "invalid observation")
                if key not in labels:
                    if not value:
                        row[key] = None
                    else:
                        row[key] = int(value) if value.isdecimal() else float(value)
                        require(math.isfinite(row[key]) and row[key] >= 0, "invalid counter")
            rows.append(row)
        require(rows, f"empty {name}")
        return rows


def percentile(values):
    data = stats([v / 1000 for v in values], None)
    return dict(valid=data["n"], p95_us=data["p95_ms"] * 1000 if data["n"] else None)


def analyze(frames):
    groups = defaultdict(list)
    for row in frames:
        groups[row["tier"], row["scene"], row["marked"]].append(row)
    expected = {(tier, scene, marked) for tier in RATES for scene in ("clear", "sharp") for marked in (0, 1)}
    require(set(groups) == expected, "missing or unexpected tier, scene or marker group")
    results = []
    for (tier, scene, marked), rows in groups.items():
        require(len(rows) == 24, "incomplete frame group")
        events, gaps = [], Counter()
        for i, row in enumerate(rows):
            require(row["frame"] == i+1 and row["step"] == 1+i//3*(60*RATES[tier]//8)+i%3, "wrong trace")
            require(row["copy_bytes"] and row["target_px"] and row["total_us"], "empty work")
            for name in ("producer_flush_wait_us", "flush_us", "icons_us", "wait_us", "paint_bytes"):
                require(row[name] is not None, "missing CPU observation")
            events.append(Event(1, 1, 1, 1, row["frame"], row["time_us"], 2, row["copy_bytes"], True))
            status = row["gpu_status"]
            if marked:
                require(status in GAPS or status == "valid", "GPU sample missing status")
                if status != "valid":
                    gaps[status] += 1
                require(row["roi_bytes"] and row["edge_bytes"] is not None, "missing backdrop counter")
                require(row["mip_calls"] == int(scene == "clear") and
                        (row["mip_levels"] > 1 if scene == "clear" else row["mip_levels"] == 0), "mip work")
                other = groups[tier, scene, 0][i]
                require(all(row[k] == other[k] for k in ("step", "target_px", "paint_bytes", "copy_bytes")),
                        "markers changed workload")
            else:
                require(status == "unmarked" and
                        all(row[name] is None for name in ("roi_bytes", "edge_bytes", "mip_calls", "mip_levels")),
                        "unmarked sample claims marker work")
            for name in STAGES:
                needed = marked and (scene == "clear" or name not in ("prepare", "mips"))
                require((row[f"cpu_{name}_us"] is not None) == bool(needed), "CPU stage coverage")
                if status != "incomplete":
                    require((row[f"gpu_{name}_us"] is not None) == (needed and status == "valid"),
                            "GPU gap counted as time")
        quality = intervals(Window(1, 1, 1, 0, rows[-1]["time_us"], None, fixed=False), events, 1, "submit")
        require(not quality["invalid"] and not quality["stale"] and not quality["frame_gaps"] and
                quality["samples"] == len(rows), "invalid C10 stream")
        result = dict(tier=tier, scene=scene, marked=marked, frames=len(rows),
                      cpu_valid=len(rows), gpu_valid=(len(rows)-sum(gaps.values())) if marked else None,
                      gpu_missing_by_reason=dict(gaps), first_copy_bytes=sum(r["copy_bytes"] for r in rows),
                      useful_draws=len(rows), paint_bytes=sum(r["paint_bytes"] for r in rows))
        if marked:
            result.update({key: sum(row[key] for row in rows) for key in ("roi_bytes", "edge_bytes", "mip_calls")})
        for field in ("producer_flush_wait_us", "flush_us", "icons_us", "wait_us", "total_us"):
            result[field] = percentile(row[field] for row in rows)
        if marked:
            for side in ("cpu", "gpu"):
                result[side] = {name: percentile(r[f"{side}_{name}_us"] for r in rows
                                   if side == "cpu" or r["gpu_status"] == "valid") for name in STAGES
                                if scene == "clear" or name not in ("prepare", "mips")}
        results.append(result)
    return results


def process(directory, name, pair=False, full=0):
    summary, = read(directory, name+"-summary")
    require(summary["round"] == full and summary["satellite"] == int(pair) and summary["exit_clean"] == 1,
            "tree identity or teardown")
    require(summary["guard"] == 1, "missing guard")
    expected = {"dock"} | ({"guard"} if summary["guard"] else set()) | ({"satellite"} if pair else set())
    raw = read(directory, name, {"scene", "role"})
    by_tick = defaultdict(list)
    for row in raw:
        require(row["round"] == full and row["scene"] == ("pair" if pair else "primary"), "mixed tree")
        by_tick[row["index"]].append(row)
    cpus = raw[0]["cpus"]
    total = weighted = peak = last_time = last_mib = 0
    cpu_ticks = Counter()
    satellite_busy = []
    for i, (index, readings) in enumerate(by_tick.items()):
        require(i == index and len(readings) == len(expected) and {r["role"] for r in readings} == expected,
                "missing, replaced or repeated process")
        at = readings[0]["seconds"]
        require(all(r["seconds"] == at and r["cpus"] == cpus and r["private_mib"] > 0 and
                    r["handles"] > 0 and r["threads"] > 0 for r in readings), "bad process counter")
        mib = sum(r["private_mib"] for r in readings)
        delta = sum(r["cpu_delta_100ns"] for r in readings)
        for r in readings:
            cpu_ticks[r["role"]] += r["cpu_delta_100ns"]
        require(0 < at-last_time < 5 if i else at == 0 and delta == 0, "unobserved sampling interval")
        total += delta
        if i:
            if pair:
                # A hidden surface once generated millions of WM_PAINTs.
                # Detect a whole logical core spinning for every interval,
                # independently of the machine-wide long idle measurement.
                sat = next(r for r in readings if r["role"] == "satellite")
                satellite_busy.append(sat["cpu_delta_100ns"] / (1e7*(at-last_time)))
            weighted += .5 * (last_mib + mib) * (at-last_time)
        peak, last_mib, last_time = max(peak, mib), mib, at
    require(summary["off_seconds"] >= (600 if full else 2) and summary["warm_seconds"] >= (120 if full else 2)
            and last_time >= (600 if full else 6) and summary["intervals"] == len(by_tick)-1, "short run")
    for key, value in [("tree_cpu_pct", 100*total/(1e7*cpus*last_time)), ("mean_private_mib", weighted/last_time),
                       ("peak_private_mib", peak), ("seconds", last_time)]:
        require(math.isclose(summary[key], value, rel_tol=1e-7), "tree summary inconsistent")
    if full:
        require(summary["tree_cpu_pct"] <= .5 and summary["mean_private_mib"] <= 150, "idle budget")
    if pair:
        require(min(satellite_busy) < .8, "satellite remained busy for the entire static trace")
    summary["by_role_cpu_pct"] = {k: 100*v/(1e7*cpus*last_time) for k, v in cpu_ticks.items()}
    return summary


def product(directory):
    bitmaps = read(directory, "bitmaps")
    require(len(bitmaps) == 3*5*8, "incomplete bitmap observations")
    for i, row in enumerate(bitmaps):
        count, phase = (8, 16, 32)[i//40], i//8 % 5
        dpi, step = (96, 120, 144, 192, 96)[phase], i%8+1
        misses = count if step == 1 and phase != 4 else 0
        require((row["items"], row["dpi"], row["step"]) == (count, dpi, step) and
                row["hits"] == count-misses and row["misses"] == row["png_verified"] == misses and
                row["cache_bytes"] > 0 and row["lookup_us"] is not None and row["foreground_us"] is not None,
                "unexpected PNG decode, timing or cache reuse")
    widgets = read(directory, "widgets", {"layer"})
    require([(r["round"], r["layer"]) for r in widgets] ==
            [(n, layer) for n in range(1, 7) for layer in ("clock", "calendar")], "missing widget")
    require(all(r["area_px"] and r["frame"] and r["subscribers"] == 3 and
                r["draw_us"] + r["upload_us"] <= r["elapsed_us"] for r in widgets), "widget timing")
    controls, lifetime = (read(directory, name) for name in ("controls", "lifecycle"))
    for rows in (controls, lifetime):
        require([row["round"] for row in rows] == list(range(1,7)), "missing product cycles")
    for key in ("retired_gdi", "retired_user"):
        require(not all(row[key] > prior[key] for row, prior in zip(lifetime[2:], lifetime[1:])),
                "sustained UI object growth")
    return dict(bitmap_paints=len(bitmaps), png_verified=sum(r["png_verified"] for r in bitmaps),
                widget_submissions=len(widgets),
                controls_delta_6_minus_2={k: controls[5][k]-controls[1][k]
                                         for k in ("gdi", "user", "handles", "threads", "private_mib")},
                widgets_delta_6_minus_2={k: lifetime[5][k]-lifetime[1][k] for k in ("retired_gdi","retired_user")})


def main(directory):
    data = read(directory, "stages", {"tier", "scene", "gpu_status"})
    groups = analyze(data)
    # Exercise rejection on real rows without modifying the captured input.
    for invalid in (data[:-1], [data[0], *data], [dict(data[0], gpu_source_us=0), *data[1:]]):
        try:
            analyze(invalid)
        except ValueError:
            continue
        raise ValueError("invalid sample accepted")
    single = process(directory, "tree")
    pair = process(directory, "tree-pair", True)
    sha, run, attempt = [os.environ.get(k, "local") for k in
                         ("GITHUB_SHA", "GITHUB_RUN_ID", "GITHUB_RUN_ATTEMPT")]
    require(all(value == "local" or re.fullmatch(pattern, value) for value, pattern in
                ((sha, "[a-f0-9]{40}"), (run, "[0-9]+"), (attempt, "[0-9]+"))), "build identity")
    result = dict(schema=1, sha=sha, run=run, attempt=attempt, source="synthetic", backend="WARP",
                  trace="v1-local-first-3-of-each-burst", screen=1, epoch=1, round=1, layer="glass",
                  reason="damage", units="microseconds,bytes,physical pixels", completion="offscreen-event",
                  display=None, d2d=None, gpu_note="Nested: mips inside prepare. No GPU duration for host waits.",
                  measurements=groups, product=product(directory), smoke=dict(primary=single, pair=pair),
                  paired_private_mib_delta=pair["mean_private_mib"]-single["mean_private_mib"])
    (directory/"evidence.json").write_text(json.dumps(result, indent=2, allow_nan=False), encoding="utf-8")
    for group in groups:
        if group["marked"]:
            print(group["tier"], group["scene"], "GPU", group["gpu_valid"], "/", group["frames"],
                  group["gpu_missing_by_reason"], "mips", group["mip_calls"], "ROI", group["roi_bytes"])
    print(result["product"], result["smoke"])


if __name__ == "__main__":
    if len(sys.argv) == 3:
        n = int(sys.argv[2])
        require(n in (1, 2, 3), "invalid round")
        print(process(Path(sys.argv[1]), f"tree-{n}", full=n))
    else:
        main(Path(sys.argv[1]))
