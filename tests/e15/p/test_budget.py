import unittest

from budget import FAIL, PASS, UNKNOWN, MAX, Event, Window, budget, intervals, stats
from compare import compare
from report import layer_streams, observer


class BudgetTests(unittest.TestCase):
    def test_pair_noise_and_incomplete_rounds(self):
        aa = [(5, 5.2), (5, 5.6), (4.95, 5)]
        self.assertFalse(compare(aa, [(5, 5.55)]*3)["alert"])
        self.assertFalse(compare(aa, [(10, 11)]*3)["alert"])
        self.assertTrue(compare(aa, [(5, 5.7), (5, 6.1), (9, 3)])["alert"])
        self.assertIsNone(compare(aa, [(5, 8)]*2)["alert"])
        self.assertIsNone(compare(aa, [(0, 1)]*3)["alert"])

    def test_smoke_success_does_not_hide_missed_target(self):
        text = """Perf environment build=1.2 logical_cpus=4 screen=800x600 hz=0
Perf idle seconds=6.0 process_cpu_pct=0.6 machine_cpu_pct=1 private_ws_mib=10 target=missed
Perf split hover_p95_ms=18 drag_p95_ms=23
Perf animation round=1 seconds=8.00 hover=220 drag=200 overlay_submit_p95_ms=22 target=missed
Perf animation mode_hz=unknown over_budget_pct=unverified
Perf retirement cycles=6 worst_ms=101 stopped_delta_since_cycle2 handles=-1 gdi=0 user=0
Perf teardown active_processes=0 surviving_dock_windows=0"""
        r = observer(text)
        self.assertEqual((r["status"], r["idle"]["status"], r["n"]), (FAIL, FAIL, 419))
        self.assertIsNone(r["display_ms"])
        self.assertIsNone(r["over"])
        with self.assertRaises(ValueError):
            observer(text.replace("mode_hz=unknown", "mode_hz=60 submit_budget_ms=16.67 late=3 intervals=420"))

    def test_split_windows(self):
        def stream(start):
            return dict(scene="combo", kind="submit", layer=3,
                        window=dict(screen=1, epoch=2, round=1, start_us=start, end_us=start+10000, hz=120),
                        events=[dict(screen=1, epoch=2, round=1, layer=3, frame=i,
                                     time_us=start+i*8000, submitted=True) for i in (0, 1)])
        results = layer_streams([stream(0), stream(10000000)])
        self.assertEqual([(r["metrics"]["n"], r["status"]) for r in results], [(1, PASS)]*2)

    def test_nearest_rank_and_exact_limits(self):
        result = stats(range(100, 0, -1), 160)
        self.assertEqual([result[key+"_ms"] for key in ("p50", "p95", "p99", "max")], [50, 95, 99, 100])
        result = stats([6.25, 6.251, 9.375, 9.376], 160)
        self.assertEqual((result["over"], result["long"]), (3, 1))
        self.assertEqual(stats([16.668], 60)["over"], 1)
        self.assertEqual(stats([16.668], 59.94)["over"], 0)
        self.assertAlmostEqual(budget(160, 16.931)["gap_ms"], 10.681)

    def test_empty_and_zero(self):
        for values, hz in (([], 160), ([0], 0), ([1], None)):
            result = stats(values, hz)
            self.assertIsNone(result["over_pct"])
            self.assertIsNone(result["reduction_pct"])
        self.assertIsNone(stats([42], 160, complete=False)["reduction_pct"])
        self.assertIsNone(stats([], 160)["p95_ms"])
        self.assertEqual(stats([0], 160)["p95_ms"], 0)
        with self.assertRaises(ValueError):
            stats([float("nan")], 160)

    def test_partition_and_submission(self):
        w = Window(1, 8, 2, 0, 20000, 160)
        data = [Event(1, 8, 2, 1, 0, 0, 3, 8192),
                Event(1, 8, 2, 2, 0, 123, submitted=True),
                Event(1, 8, 2, 1, 1, 1000, 16, submitted=True),
                Event(1, 7, 2, 1, 2, 2000, submitted=True),
                Event(1, 8, 1, 1, 2, 3000, submitted=True),
                Event(2, 8, 2, 1, 2, 4000, submitted=True),
                Event(1, 8, 2, 1, 4, 8000, submitted=True)]
        result = intervals(w, data, 1, "submit")
        self.assertEqual((result["stale"], result["samples"], result["events"]), (3, 3, 2))
        self.assertEqual((result["copied_bytes"], result["frame_gaps"]), (8192, 2))
        self.assertEqual(result["metrics"]["p95_ms"], 7)
        self.assertEqual(result["status"], FAIL)
        self.assertEqual(sum(result["causes"].values()), 3)
        self.assertIsNone(result["missed"])
        self.assertEqual(intervals(w, data, 1, "display")["status"], UNKNOWN)

    def test_exact_misses_and_boundaries(self):
        w = Window(1, 1, 1, 0, 62500, 160, 1, 10)
        data = [Event(1, 1, 1, 2, i, 6250*i, displayed=True, slot=i, input_us=6250*i-750)
                for i in (2, 3, 6, 7)]
        r = intervals(w, data, 2, "display")
        self.assertEqual((r["first_ms"], r["tail_ms"]), (12.5, 18.75))
        self.assertEqual((r["missed"], r["longest"], r["status"]), (6, 3, FAIL))
        self.assertEqual(r["latency_ms"]["p95_ms"], .75)
        r = intervals(w, data, 2, "display", lost=1)
        self.assertIsNone(r["longest"])
        self.assertEqual(r["status"], UNKNOWN)

    def test_tolerance_and_missing_slots(self):
        events = [Event(1, 1, 1, 2, i, i*7000, displayed=True, slot=i) for i in range(3)]
        w = Window(1, 1, 1, 0, 15000, 160, 0, 2)
        result = intervals(w, events, 2, "display")
        self.assertEqual((result["status"], result["metrics"]["over_pct"]), (PASS, 100))
        partial = Window(1, 1, 1, 0, 24000, 160)
        result = intervals(partial, events, 2, "display")
        self.assertEqual((result["status"], result["estimated_longest"]), (UNKNOWN, 0))
        events.append(Event(1, 1, 1, 2, 3, 24000, displayed=True))
        result = intervals(partial, events, 2, "display")
        self.assertEqual((result["status"], result["estimated_longest"]), (FAIL, 1))
        self.assertIsNone(result["longest"])
        vrr = Window(1, 1, 1, 0, 24000, 160, fixed=False)
        self.assertIsNone(intervals(vrr, events, 2, "display")["estimated_longest"])

    def test_wrap_duplicates_loss_and_stoppage(self):
        w = Window(1, 1, 1, 0, MAX, 160)
        data = [Event(1, 1, 1, 2, 1, MAX-6250, submitted=True),
                Event(1, 1, 1, 2, 2, MAX, submitted=True),
                Event(1, 1, 1, 2, 3, 0, submitted=True)]
        r = intervals(w, data + [data[1]], 2, "submit")
        self.assertEqual((r["invalid"], r["status"], r["metrics"]["n"]), (2, UNKNOWN, 1))
        self.assertEqual(intervals(w, [], 2, "display", stopped=True, lost=6)["status"], FAIL)
        self.assertIsNone(intervals(w, [], 2, "display")["first_ms"])
        with self.assertRaises(ValueError):
            intervals(Window(1, 1, 1, MAX, 1, 60), data, 2, "submit")


if __name__ == "__main__":
    unittest.main(verbosity=2)
