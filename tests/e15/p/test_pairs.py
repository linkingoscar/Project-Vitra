import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

from compare import compare
from pairs import assess, CASES, decide, ORDER, revision, sample


def group(b=12, noise=10):
    values = (10, noise, 10, 10, 10, 10, 10, b, b, 10, 10, b)
    return [{"side": side, "cases": {key: {"total": x} for key in CASES}} for side, x in zip(ORDER, values)]


class PairTests(unittest.TestCase):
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
