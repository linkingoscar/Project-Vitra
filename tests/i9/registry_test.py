"""Exercise the evidence checks without building code or starting any processes."""

import json
from pathlib import Path
import tempfile
import unittest

from registry import audit, registry, rust_case, HOST_CASES


class RegistryTests(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.cases = registry()
        self.tests = sorted(self.cases["offscreen", "ctest"])
        self.rust = [rust_case(f"test {name} ... ok") for name in self.cases["offscreen", "rust"]]
        self.write("discovered.json", json.dumps({"tests": [{"name": n} for n in self.tests]}))
        self.junit("checks", self.tests)
        for i in range(1, 5):
            self.junit(f"repeat-{i}", self.cases["offscreen", "repeat"])
        self.cargo()
        self.write("i91-wgc.csv", "width,height,frame,bytes,redraw,regions,parity,acquire_us,"
                   "copy_us,flush_us,release_us,take_us,elapsed_us\n" + "".join(
                       f"{w},{h},{i},{w*h*4},1,0,1,2,1,1,1,6,2000\n"
                       for w, h in [(320, 180), (384, 216)] for i in (1, 2)))

    def test_capture_receipt_requires_both_windows_and_proven_partial_copies(self):
        path = self.root / "i91-wgc.csv"
        content = path.read_text()
        for invalid in ("", content.replace("320,180,2,230400", "320,180,2,128"),
                        content.replace("384,216,2", "384,216,3")):
            self.write("i91-wgc.csv", invalid)
            self.assertTrue(any(e.startswith("capture:") for e in self.errors()))
        path.unlink()
        self.assertTrue(any(e.startswith("capture:") for e in self.errors()))

    def write(self, name, data):
        (self.root / name).write_text(data, encoding="utf-8")

    def junit(self, name, tests, child=""):
        rows = "".join(f'<testcase name="{n}" status="run" time="0.2">{child}</testcase>' for n in tests)
        self.write(name + ".xml", f"<testsuite>{rows}</testsuite>")

    def cargo(self):
        rows = [{"id": "native", "exit": 0, "seconds": 5},
                {"id": "rust", "exit": 0, "seconds": 2, "passed": len(self.rust), "cases": self.rust}]
        self.write("i9-times.jsonl", "\n".join(map(json.dumps, rows)))

    def errors(self, job="offscreen"):
        return audit(job, self.root, self.cases)["errors"]

    def test_independent_discovery_and_execution(self):
        self.assertEqual(self.errors(), [])
        self.write("discovered.json", '{"tests":[]}')
        self.junit("checks", self.tests[1:] + [self.tests[-1]])
        errors = self.errors()
        self.assertIn("discovered: missing i9.i.contracts", errors)
        self.assertIn("ctest: missing " + self.tests[0], errors)
        self.assertIn("ctest: duplicate " + self.tests[-1], errors)

    def test_no_empty_line_or_duplicate_in_registry(self):
        path = Path(__file__).with_name("registry.csv")
        lines = path.read_text(encoding="utf-8").splitlines()
        for bad in (lines + [lines[-1]], [line for line in lines if ",i9.p." not in line]):
            self.write("bad.csv", "\n".join(bad))
            with self.assertRaises(ValueError):
                registry(self.root / "bad.csv")

    def test_skip_error_and_lost_repeat(self):
        self.junit("checks", self.tests, "<skipped/>")
        self.junit("repeat-2", ["dock.grid"], "<error/>")
        (self.root / "repeat-4.xml").unlink()
        errors = self.errors()
        self.assertIn("ctest: desktop.wgc_window skipped", errors)
        self.assertIn("repeat-2: dock.grid error", errors)
        self.assertIn("repeat-4: missing dock.window", errors)

    def test_libtest_ignored_duplicate_and_doctests(self):
        send, sync = HOST_CASES
        self.assertEqual(rust_case(rf"test src\lib.rs - Host (line {send}) - compile fail ... ok")["id"],
                         "Host::not_send")
        self.assertEqual(rust_case(f"test src/lib.rs - Host (line {sync}) ... ok")["id"], "Host::not_sync")
        self.assertEqual(rust_case("test src/lib.rs - Host (line 0) ... ok")["id"], "Host::unknown")
        name = self.rust[0]["id"]
        self.rust[0] = rust_case(f"test {name} ... ignored, unavailable")
        self.rust[-1] = self.rust[0]
        self.cargo()
        errors = self.errors()
        self.assertIn(f"rust: {name} ignored", errors)
        self.assertIn(f"rust: duplicate {name}", errors)

    def test_wgc_exit_and_junit_are_separate(self):
        rows = [{"id": f"wgc-{i}", "exit": 0, "seconds": 1} for i in range(1, 13)]
        self.write("i9-times.jsonl", "\n".join(map(json.dumps, rows)))
        self.junit("wgc", self.cases["wgc", "ctest"])
        self.assertEqual(self.errors("wgc"), [])
        rows[0]["exit"] = 77
        rows[-1] = rows[1]
        self.write("i9-times.jsonl", "\n".join(map(json.dumps, rows)))
        self.junit("wgc", ["desktop.wgc_window"], "<skipped/>")
        errors = self.errors("wgc")
        self.assertIn("commands: wgc-1 failed", errors)
        self.assertIn("commands: duplicate wgc-2", errors)
        self.assertIn("commands: missing wgc-12", errors)
        self.assertIn("ctest: desktop.wgc_window skipped", errors)
