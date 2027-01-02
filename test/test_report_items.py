# SPDX-License-Identifier: MIT
import contextlib
import csv
import io
import os
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

from report_items import load_plan, report


class TestReadmePlan(unittest.TestCase):
    def test_examples_match_plan(self):
        root = Path(__file__).resolve().parents[1]
        plan = load_plan(root / "test" / "test_items.txt")
        for path, language, suite, prefix in (
            ("README.md", "cpp", "test_readme", ""),
            ("bindings/python/README.md", "python", "python", "test_readme_"),
            ("bindings/ruby/README.md", "ruby", "ruby", "test_readme_"),
        ):
            with self.subTest(path=path):
                lines = (root / path).read_text(encoding="utf-8").splitlines()
                expected = [f"<!-- example: {item[len(prefix):]} -->" for item in plan[suite] if item.startswith(prefix)]
                markers = [line for line in lines if line.startswith("<!-- example:")]
                labels = [lines[i - 1] if i else "" for i, line in enumerate(lines) if line.strip() == "```" + language]
                self.assertCountEqual(markers, expected)
                self.assertCountEqual(labels, expected)


class TestItemReport(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.logs = Path(folder.name)
        self.plan = self.register("[test_multi]\none\ntwo\n")

    def register(self, content):
        path = self.logs / "plan.txt"
        path.write_text(content, encoding="utf-8")
        return load_plan(path)

    def check(self, events, success, states, groups=("core",)):
        for group, data in events.items():
            (self.logs / f"{group}-items.log").write_text(data, encoding="utf-8")
        with contextlib.redirect_stdout(io.StringIO()), patch.dict(os.environ, GITHUB_STEP_SUMMARY=""):
            self.assertEqual(report(self.plan, groups, self.logs, "test-items"), success)
        with (self.logs / "test-items.csv").open(encoding="utf-8", newline="") as stream:
            self.assertEqual([row["status"] for row in csv.DictReader(stream)], states)

    def test_single_item_exit_and_explicit_skip(self):
        self.plan = {"test_a": ["main"], "test_b": ["main"], "test_c": ["main"]}
        self.check({"core": "exit\ttest_a\t0\nskipped\ttest_b\tmain\nexit\ttest_b\t0\nexit\ttest_c\t124\n"},
                   False, ["passed", "skipped", "failed"])

    def test_early_exit(self):
        self.check({"core": "started\ttest_multi\tone\nexit\ttest_multi\t1\n"}, False, ["failed", "not_run"])

    def test_missing_item_despite_zero_exit(self):
        self.check({"core": "passed\ttest_multi\tone\nexit\ttest_multi\t0\n"}, False, ["passed", "not_run"])

    def test_skipped_is_not_passed(self):
        self.check({"core": "started\ttest_multi\tone\nskipped\ttest_multi\tone\npassed\ttest_multi\ttwo\nexit\ttest_multi\t0\n"},
                   True, ["skipped", "passed"])

    def test_missing_log_and_incomplete_process(self):
        self.check({}, False, ["not_run", "not_run"])
        self.check({"core": "passed\ttest_multi\tone\npassed\ttest_multi\ttwo\n"}, False, ["passed", "passed"])

    def test_invalid_events(self):
        for invalid in ("bad", "passed\ttest_multi\tone", "passed\ttest_multi\tthree", "passed\ttest_unknown\tone"):
            with self.subTest(event=invalid):
                self.check({"core": f"passed\ttest_multi\tone\n{invalid}\npassed\ttest_multi\ttwo\nexit\ttest_multi\t0\n"},
                           False, ["passed", "passed"])

    def test_item_failure_even_when_process_succeeds(self):
        self.check({"core": "failed\ttest_multi\tone\npassed\ttest_multi\ttwo\nexit\ttest_multi\t0\n"},
                   False, ["failed", "passed"])

    def test_invalid_plans(self):
        for text in ("", "[test_multi]\n", "[a]\nx\nx", "[a]\nx\n[a]\ny", "x\n"):
            with self.subTest(plan=text), self.assertRaises(ValueError):
                self.register(text)

    def test_component_selection_and_csv_quoting(self):
        self.plan = {"python": ["case[a=1, b=2]"], "ruby": ["case"], "test_a": ["main"]}
        self.check({"python": "passed\tpython\tcase[a=1, b=2]\nexit\tpython\t0\n",
                    "ruby": "skipped\truby\tcase\nexit\truby\t0\n"}, True, ["passed", "skipped"], ("python", "ruby"))


if __name__ == "__main__":
    unittest.main()
