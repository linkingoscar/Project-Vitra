"""Offline analysis. One active interval, one layer and one evidence type per call."""

from dataclasses import dataclass
from math import floor, isfinite

PASS, FAIL, UNKNOWN = "通过", "未通过", "未验证"
LAYERS = ("glass", "icons", "topbar", "clock", "calendar", "panel")
REASONS = ("initial", "damage", "geometry", "material", "retry", "animation", "data", "refresh")
MAX = 2**64 - 1


def percent(a, b):
    return 100 * a / b if b > 0 else None


def budget(hz, p95, complete=True):
    if not hz or not isfinite(hz) or hz <= 0 or not p95 or not isfinite(p95) or p95 <= 0 or not complete:
        return dict(gap_ms=None, reduction_pct=None)
    return dict(gap_ms=max(0, p95 - 1000/hz), reduction_pct=100 * max(0, 1 - (1000/hz)/p95))


def stats(values, hz, *, complete=True):
    ordered = sorted(values)
    n = len(ordered)
    if any(not isfinite(x) or x < 0 for x in ordered):
        raise ValueError("invalid duration")
    if hz is not None and (not isfinite(hz) or hz < 0):
        raise ValueError("invalid frequency")

    def rank(p):
        return ordered[(n*p+99)//100 - 1] if n else None

    t = 1000/hz if hz else None
    over = sum(x > t for x in ordered) if t else None
    long = sum(x > 1.5*t for x in ordered) if t else None
    return dict(n=n, p50_ms=rank(50), p95_ms=rank(95), p99_ms=rank(99), max_ms=rank(100),
                t_ms=t, over=over, over_pct=percent(over, n) if t else None,
                long=long, long_pct=percent(long, n) if t else None,
                **budget(hz, rank(95), complete))


@dataclass(frozen=True)
class Window:
    screen: int
    epoch: int
    round: int
    start_us: int
    end_us: int
    hz: float | None
    # Inclusive range of eligible refresh slots, if a trace provides both bounds.
    first_slot: int | None = None
    last_slot: int | None = None
    fixed: bool = True


@dataclass(frozen=True)
class Event:
    screen: int
    epoch: int
    round: int
    layer: int
    frame: int
    time_us: int
    reasons: int = 0
    copied_bytes: int = 0
    submitted: bool = False
    # Only populate these from a separately attributed display source.
    displayed: bool = False
    slot: int | None = None
    input_us: int | None = None


def uint(x):
    return type(x) is int and 0 <= x <= MAX


def intervals(window, events, layer, kind, *, lost=0, stopped=False):
    """One scene/trace per stream. FrameSample.frame is not a refresh ordinal.

    Display timestamps must already be associated with this layer. A sequence
    hole in source frames is diagnostic, never a count of missed refreshes.
    """
    if kind not in ("submit", "display") or not uint(layer) or not 1 <= layer <= len(LAYERS):
        raise ValueError("unknown evidence or layer")
    w = window
    if not (uint(w.screen) and w.screen and uint(w.epoch) and uint(w.round) and uint(w.start_us) and
            uint(w.end_us) and w.end_us > w.start_us and uint(lost) and type(stopped) is bool and
            type(w.fixed) is bool and (w.hz is None or (type(w.hz) in (int, float) and isfinite(w.hz)))):
        raise ValueError("invalid observation window")
    hz = w.hz if w.fixed and w.hz and w.hz > 0 else None
    previous = None
    valid, selected, issues = [], [], []
    stale = invalid = gaps = 0
    display = kind == "display"
    for e in events:
        if e.layer != layer:
            continue
        if (e.screen, e.epoch, e.round) != (w.screen, w.epoch, w.round):
            stale += 1
            continue
        if not (type(e.displayed) is bool and type(e.submitted) is bool and
                uint(e.frame) and uint(e.time_us) and uint(e.reasons) and e.reasons < 256 and
                uint(e.copied_bytes) and w.start_us <= e.time_us <= w.end_us):
            invalid += 1
            continue
        if previous:
            if e.frame <= previous.frame or e.time_us <= previous.time_us:
                invalid += 1
                continue
            gaps += e.frame - previous.frame - 1
        previous = e
        valid.append(e)
        if (e.displayed if display else e.submitted):
            selected.append(e)
    if invalid:
        issues.append("非法、重复、逆序或越界事件")
    if lost:
        issues.append("观察器丢记录")
    if not hz:
        issues.append("无固定刷新率")
    if len(selected) < 2:
        issues.append("有效事件不足")
    delta = [(b.time_us - a.time_us)/1000 for a, b in zip(selected, selected[1:])]
    metrics = stats(delta, hz, complete=not issues and not stopped)
    first = (selected[0].time_us - w.start_us)/1000 if selected else None
    tail = (w.end_us - selected[-1].time_us)/1000 if selected else None
    exact = longest = estimate = None
    failed = []
    if stopped:
        failed.append("交互内确认停帧")
    if hz and selected and max(first, tail) > 1.5*metrics["t_ms"] and not display:
        issues.append("首尾空档需要核实")
    if display and hz:
        slots = [e.slot for e in selected]
        if (slots and all(uint(v) for v in slots) and uint(w.first_slot) and uint(w.last_slot)
                and w.first_slot <= slots[0] and slots[-1] <= w.last_slot
                and all(a < b for a, b in zip(slots, slots[1:])) and not (lost or invalid)):
            skips = [slots[0]-w.first_slot, w.last_slot-slots[-1]]
            skips.extend(b-a-1 for a, b in zip(slots, slots[1:]))
            exact, longest = sum(skips), max(skips)
            if hz >= 120 and longest > 2:
                failed.append("连续漏刷超过 2 次")
        else:
            issues.append("缺少完整可归属的刷新序号")
            if delta and not (lost or invalid):
                estimate = max(max(0, floor(d*hz/1000 + .5)-1) for d in delta)
        if delta and not (lost or invalid):
            if metrics["p95_ms"] > 1.2*metrics["t_ms"]:
                failed.append("显示 P95 超过容差")
            if hz >= 120 and metrics["long_pct"] > 1:
                failed.append("长间隔超过 1%")
    # Submissions have their own strict diagnostic, no display tolerance.
    if not display and hz and delta and not (lost or invalid) and metrics["p95_ms"] > metrics["t_ms"]:
        failed.append("提交 P95 超周期")
    latency = [(e.time_us-e.input_us)/1000 for e in selected
               if display and uint(e.input_us) and w.start_us <= e.input_us <= e.time_us]
    return dict(layer=LAYERS[layer-1], kind=kind, events=len(selected), samples=len(valid),
                status=FAIL if failed else UNKNOWN if issues else PASS, reasons=failed+issues,
                missing_records=lost, stale=stale, invalid=invalid, frame_gaps=gaps, metrics=metrics,
                first_ms=first, tail_ms=tail, window_ms=(w.end_us-w.start_us)/1000,
                continuity_limit_ms=1.2*metrics["t_ms"] if hz and display else None,
                missed=exact, longest=longest, estimated_longest=estimate,
                latency_ms=stats(latency, None), copied_bytes=sum(e.copied_bytes for e in valid),
                causes={r: sum(bool(e.reasons & 1 << i) for e in valid) for i, r in enumerate(REASONS)})
