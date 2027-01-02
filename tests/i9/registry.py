"""I9 Windows checks. The reviewed CSV is independent of build/test discovery.

From the source root, prefix commands with registry.py time native|rust|wgc-N.
Use cargo test --color never -- --format pretty. Then run registry.py offscreen
or wgc, even on failure. Only publish build/i9-<job>.json, never raw inputs.
"""

from collections import Counter, defaultdict
import csv
import json
import math
import os
from pathlib import Path
import re
import subprocess
import sys
import time
import xml.etree.ElementTree as ET


BUILD = Path("build")
RUNNERS = {"offscreen": "windows-2022", "wgc": "windows-2025"}
# The first I9 registry inherits the whole I8 compatibility set. New I9 lines
# become mandatory only as their tests land. Never infer them from CTest.
ACTIVE = {"i", "p", "r"}
LAYERS = {
    ("offscreen", "ctest"): (77, 1, "run"),
    ("offscreen", "repeat"): (4, 4, "run"),
    ("offscreen", "rust"): (98, 1, "ok"),
    ("wgc", "process"): (1, 12, "exit0"),
    ("wgc", "ctest"): (1, 1, "run"),
}


def registry(path=Path(__file__).with_suffix(".csv")):
    cases = defaultdict(set)
    inherited = Counter()
    with path.open(encoding="utf-8", newline="") as stream:
        for row in csv.DictReader(stream):
            key = row["job"], row["evidence"]
            name = row["id"]
            if not all(row.values()) or key not in LAYERS:
                raise ValueError(f"invalid registry entry {name}")
            _, runs, result = LAYERS[key]
            if (row["runner"] != RUNNERS[row["job"]] or row["switches"] != "default"
                    or row["runs"] != str(runs) or row["expected"] != result):
                raise ValueError(f"wrong execution policy for {name}")
            if name in cases[key]:
                raise ValueError(f"duplicate {key} {name}")
            cases[key].add(name)
            if row["first"] == "I8":
                inherited[key] += 1
    for key, (count, _, _) in LAYERS.items():
        if inherited[key] != count:
            raise ValueError(f"{key} expected {count} inherited cases, got {inherited[key]}")
    lines = {n.split(".")[1] for n in cases["offscreen", "ctest"] if n.startswith("i9.")}
    if lines != ACTIVE:
        raise ValueError(f"wrong I9 groups: {sorted(lines)} vs {sorted(ACTIVE)}")
    return cases


def rustdoc_cases():
    # Bind stable Host assertions to the source fence lines Rustdoc reports.
    src = Path(__file__).resolve().parents[2] / "crates/vitra-sys/src/lib.rs"
    lines = src.read_text(encoding="utf-8").splitlines()
    cases = {}
    for trait in ("send", "sync"):
        key = f"/// must_be_{trait}::<vitra_sys::Host>();"
        if lines.count(key) != 1 or lines[lines.index(key)-2] != "/// ```compile_fail":
            raise ValueError(f"review the compile_fail assertion for {trait}")
        cases[str(lines.index(key)-1)] = "Host::not_" + trait
    return cases


HOST_CASES = rustdoc_cases()


def rust_case(line):
    match = re.fullmatch(r"test (.+?) \.\.\. (ok|FAILED|ignored)(?:, .*)?", line)
    if not match:
        return None
    name, status = match.groups()
    # Rustdoc embeds a path and source line. Keep only the stable ABI assertion.
    doc = re.fullmatch(r"(?:.*[/\\])?lib\.rs - (?:vitra_sys::)?Host \(line (\d+)\)(?: - compile fail)?", name)
    if doc:
        name = HOST_CASES.get(doc[1], "Host::unknown")
    return {"id": name, "status": status}


def timed(step, command):
    if not re.fullmatch(r"native|rust|wgc-(?:[1-9]|1[0-2])", step):
        raise ValueError("unknown timing step")
    if step.startswith("wgc-") and Path(command[0]).name.lower() != "vitra_wgc_window.exe":
        raise ValueError("expected the WGC test executable")
    start = time.perf_counter()
    record = {"id": step}
    with subprocess.Popen(command, stdout=subprocess.PIPE if step == "rust" else None) as child:
        if child.stdout:
            record.update(cases=[], passed=0, harness_seconds=0.0)
            for raw in child.stdout:
                sys.stdout.buffer.write(raw)
                sys.stdout.buffer.flush()
                line = raw.decode("utf-8", errors="replace").strip()
                case = rust_case(line)
                if case:
                    record["cases"].append(case)
                summary = re.match(r"test result: ok\. (\d+) passed; 0 failed; 0 ignored; 0 measured; "
                                   r"0 filtered out; finished in ([0-9.]+)s", line)
                if summary:
                    record["passed"] += int(summary[1])
                    record["harness_seconds"] += float(summary[2])
        code = child.wait()
    # Preserve signed Windows process exit codes, including native crashes.
    if code >= 2**31:
        code -= 2**32
    record.update(exit=code, seconds=round(time.perf_counter() - start, 6))
    with (BUILD / "i9-times.jsonl").open("a", encoding="utf-8") as stream:
        print(json.dumps(record), file=stream)
    return code


def junit(path):
    for case in ET.parse(path).iter("testcase"):
        status = case.get("status", "missing")
        for tag in ("skipped", "failure", "error"):
            if case.find(tag) is not None:
                status = tag
        seconds = float(case.attrib["time"])
        if not math.isfinite(seconds) or seconds < 0:
            raise ValueError("invalid duration")
        yield {"id": case.attrib["name"], "status": status, "seconds": seconds}


def capture_receipt(path):
    # The two resolutions identify only generated test patterns. A report
    # with a full-area rectangle is not evidence of reduced transfer.
    expected = {"320x180": 0, "384x216": 0}
    reduced = reports = total = 0
    with path.open(encoding="ascii", newline="") as stream:
        for row in csv.DictReader(stream):
            w, h = int(row["width"]), int(row["height"])
            key = f"{w}x{h}"
            expected[key] += 1
            n, size = int(row["frame"]), int(row["bytes"])
            regions = int(row["regions"])
            if (row["parity"] != "1" or n != expected[key] or not 0 < size <= 4*w*h
                    or not 0 <= regions <= 16 or row["redraw"] != "1"):
                raise ValueError("invalid frame, work or parity")
            if regions and (row["enabled"] != "1" or row["sdk"] != "1" or row["arrivals"] != "1"):
                raise ValueError("ambiguous damage report")
            if size < w*h*4:
                if n == 1 or not regions or row["valid"] != "1" or row["reason"] != "partial":
                    raise ValueError("unsafe incremental transfer")
                reduced += 1
            for field in ("acquire_us", "copy_us", "flush_us", "release_us", "take_us", "elapsed_us"):
                value = float(row[field])
                if not math.isfinite(value) or value < 0:
                    raise ValueError("invalid WGC timing")
            reports += int(regions > 0)
            total += size
    if min(expected.values()) < 2:
        raise ValueError("missing window transition")
    return dict(frames=expected, reports=reports, reduced=reduced, copied_bytes=total)


def audit(job, build, cases):
    errors = []
    report = {"job": job, "runner": RUNNERS[job], "errors": errors}
    for field in ("sha", "run_id", "run_attempt"):
        report[field] = os.getenv("GITHUB_" + field.upper())

    def check(label, expected, rows, success):
        counts = Counter()
        report[label] = []
        try:
            for row in rows:
                name = row["id"]
                if name not in expected:
                    safe = name if re.fullmatch(r"[\w.:]+", name) else "<unknown>"
                    errors.append(f"{label}: unregistered {safe}")
                    continue
                counts[name] += 1
                if counts[name] > 1:
                    errors.append(f"{label}: duplicate {name}")
                if row["status"] != success:
                    errors.append(f"{label}: {name} {row['status']}")
                report[label].append(row)
        except (OSError, KeyError, ValueError, TypeError, ET.ParseError) as exc:
            errors.append(f"{label}: {type(exc).__name__}")
        for name in sorted(expected - counts.keys()):
            errors.append(f"{label}: missing {name}")

    rust = []

    def timings():
        with (build / "i9-times.jsonl").open(encoding="utf-8") as stream:
            for line in stream:
                item = json.loads(line)
                if item["id"] == "rust":
                    rust.extend(item.pop("cases"))
                    if item["passed"] != len(rust):
                        errors.append("rust: incomplete libtest summaries")
                item["status"] = "exit0" if item["exit"] == 0 else "failed"
                yield item

    def discovery():
        data = json.loads((build / "discovered.json").read_text(encoding="utf-8-sig"))
        for case in data["tests"]:
            disabled = any(p["name"] == "DISABLED" and p["value"] for p in case.get("properties", []))
            yield {"id": case["name"], "status": "disabled" if disabled else "listed"}

    tests = cases[job, "ctest"]
    if job == "offscreen":
        check("commands", {"native", "rust"}, timings(), "exit0")
        check("rust", cases[job, "rust"], rust, "ok")
        check("discovered", tests, discovery(), "listed")
        check("ctest", tests, junit(build / "checks.xml"), "run")
        for i in range(1, LAYERS[job, "repeat"][1] + 1):
            check(f"repeat-{i}", cases[job, "repeat"], junit(build / f"repeat-{i}.xml"), "run")
    else:
        commands = {f"wgc-{i}" for i in range(1, LAYERS[job, "process"][1] + 1)}
        check("commands", commands, timings(), "exit0")
        check("ctest", tests, junit(build / "wgc.xml"), "run")
    if "i9.p.wgc" in tests:
        try:
            report["capture"] = capture_receipt(build / "i91-wgc.csv")
        except (OSError, KeyError, ValueError, TypeError) as exc:
            errors.append(f"capture: invalid or missing receipt ({type(exc).__name__})")
    report["passed"] = not errors
    return report


if __name__ == "__main__":
    action = sys.argv[1]
    if action == "time":
        sys.exit(timed(sys.argv[2], sys.argv[3:]))
    if action == "self-test":
        import unittest
        unittest.main(module="registry_test", argv=sys.argv[:1], verbosity=2)
    if action not in RUNNERS:
        sys.exit("expected time, self-test, offscreen or wgc")
    result = audit(action, BUILD, registry())
    (BUILD / f"i9-{action}.json").write_text(json.dumps(result, indent=2, allow_nan=False), encoding="utf-8")
    for label, entries in result.items():
        if isinstance(entries, list) and label != "errors":
            seconds = sum(e["seconds"] for e in entries if "seconds" in e)
            print(f"{label}: {len(entries)}" + (f" ({seconds:.3f}s summed)" if seconds else ""))
    if result["errors"]:
        sys.exit("\n".join(result["errors"]))
