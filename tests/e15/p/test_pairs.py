from copy import deepcopy
import json
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

from compare import compare
from pairs import (assess, build_commands, CASES, decide, digest, GROUP_LIMIT, INPUTS, ORDER,
                   replay, report, revision, sample, TRIAL_LIMIT, work)


def group(b=12, noise=10):
    values = (10, noise, 10, 10, 10, 10, 10, b, b, 10, 10, b)
    return [{"side": side, "cases": {key: {"total": x} for key in CASES}} for side, x in zip(ORDER, values)]


class PairTests(unittest.TestCase):
    def test_download_requires_same_run_complete_success_and_all_files(self):
        # Tiny stand-ins for the 42 x 160 frame matrices. Leave the digest,
        # ordering, aggregate recomputation and file checks active.
        ids = {k: dict(sha=k*40, tree="c"*40, exe="d"*64, commands=build_commands(k*40),
                       build_s=120, inputs={name: "e"*64 for name in INPUTS}) for k in "ab"}
        receipt = dict(run="42", attempt="2", base="a"*40, pilot=False)
        cases = {k: dict(total=10, copy_bytes=1, glass_draws=1, icons_sum=2, icons=1)
                 for k in CASES}
        with tempfile.TemporaryDirectory() as tmp, patch("pairs.sample", return_value=cases):
            folder = Path(tmp)
            rows = []
            for i, side in enumerate(ORDER, 1):
                path = folder / f"1-{i:02d}-{side}.csv"
                path.write_text(str(i), encoding="ascii")
                rows.append(dict(trial=i, side=side, group=1, cases=cases, seconds=60,
                                 csv=path.name, sha256=digest(path)))
            result = [assess(rows)]
            data = dict(versions={"A": ids["a"], "B": ids["b"]}, groups=result,
                        decisions=decide(result), run="42", attempt="2", seconds=960,
                        config="Release/x64/WARP", passed=True, order=ORDER, protocol=1,
                        max_group_s=GROUP_LIMIT, max_trial_s=TRIAL_LIMIT, trials=rows)
            (folder / "comparison.md").write_text(report(data), encoding="utf-8")

            def verify(payload, **override):
                (folder / "summary.json").write_text(json.dumps(payload), encoding="utf-8")
                replay(folder, "b"*40, receipt=dict(receipt, **override))

            verify(data)
            for change in (dict(attempt="1"), dict(run="43"), dict(base="f"*40), dict(pilot=True)):
                with self.assertRaises(ValueError):
                    verify(data, **change)
            for change in (dict(passed=False), dict(config="Debug"), dict(trials=rows[:-1])):
                with self.assertRaises(ValueError):
                    verify(dict(data, **change))
            bad = deepcopy(data)
            bad["trials"][0]["seconds"] = TRIAL_LIMIT+1
            with self.assertRaises(ValueError):
                verify(bad)
            bad = deepcopy(data)
            bad["versions"]["B"]["inputs"][INPUTS[0]] = "a"*64
            with self.assertRaises(ValueError):
                verify(bad)
            path.unlink()
            with self.assertRaises(FileNotFoundError):
                verify(data)

    def test_work_is_paired_and_zero_is_not_an_improvement(self):
        rows = group()
        for i, row in enumerate(rows):
            row["cases"]["high/local"]["bytes"] = 999 if i < 6 else int(row["side"] == "B")
        self.assertEqual(work(rows, "high/local", "bytes"),
                         dict(base=0, candidate=1, difference=1, pct=None))

    def test_scale_order_and_noise(self):
        self.assertEqual(ORDER, "AA"*3+"ABBAAB")
        for scale in (.01, 1, 100):
            c = compare([(scale, scale)]*3, [(scale, 1.12*scale)]*3)
            self.assertTrue(c["alert"])
        a = assess(group())
        self.assertTrue(a["high/local"]["alert"])
        self.assertEqual(decide([a, assess(group(noise=13))])["standard/local"], "unconfirmed")
        d = decide([a, a])
        self.assertEqual(d["standard/local"], "block")
        self.assertEqual(d["high/local"], "alert")
        faster = assess(group(8))
        self.assertEqual(decide([faster])["standard/local"], "no-claim")
        self.assertEqual(decide([faster, faster])["standard/local"], "faster")

    def test_no_missing_or_invalid_receipts(self):
        for rows in (group()[:-1], group(0), group(float("nan")), group()[::-1]):
            with self.assertRaises(ValueError):
                assess(rows)
        with self.assertRaises(ValueError):
            decide([assess(group())])
        with tempfile.TemporaryDirectory() as d:
            with self.assertRaises(FileNotFoundError):
                sample(Path(d) / "lost.csv")
        with patch("pairs.subprocess.check_output", return_value="wrong tree"):
            with self.assertRaises(ValueError):
                revision(Path("."), "expected")


if __name__ == "__main__":
    unittest.main()
