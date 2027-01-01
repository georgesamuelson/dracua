#!/usr/bin/env python3
"""Deterministic unit tests for the dracua v0.2.0 benchmark harness."""

from __future__ import annotations

import json
import subprocess
import sys
import tempfile
import unittest
import urllib.error
import urllib.request
from pathlib import Path

BENCH_DIR = Path(__file__).resolve().parent
SCRIPT_PATH = BENCH_DIR / "run_v02_gate.py"
sys.path.insert(0, str(BENCH_DIR))

import run_v02_gate as gate  # noqa: E402


class BenchHarnessTests(unittest.TestCase):
    def test_fixture_server_routes(self) -> None:
        with gate.FixtureServer() as srv:
            with urllib.request.urlopen(f"{srv.base_url}/form.html", timeout=3) as resp:
                body = resp.read().decode("utf-8")
                self.assertEqual(resp.status, 200)
                self.assertIn("locked-input", body)
                self.assertIn("plan-select", body)
                self.assertIn(gate.EXTRACT_EXPECTED, body)
            with urllib.request.urlopen(f"{srv.base_url}/deep.html", timeout=3) as resp:
                deep = resp.read().decode("utf-8")
                self.assertEqual(resp.status, 200)
                self.assertGreater(deep.count("node-item"), 500)
                self.assertIn("deep-btn", deep)
            with urllib.request.urlopen(f"{srv.base_url}/interactive.html", timeout=3) as resp:
                inter = resp.read().decode("utf-8")
                self.assertEqual(resp.status, 200)
                self.assertIn("alert-btn", inter)
                self.assertIn("file-upload", inter)
            with self.assertRaises(urllib.error.HTTPError) as ctx:
                urllib.request.urlopen(f"{srv.base_url}/missing-404", timeout=3)
            self.assertEqual(ctx.exception.code, 404)

    def test_dry_run_cli_passes_and_writes_json(self) -> None:
        with tempfile.TemporaryDirectory(prefix="dracua-test-") as tmp:
            out_path = Path(tmp) / "report.json"
            proc = subprocess.run(
                [sys.executable, str(SCRIPT_PATH), "--dry-run", "--format", "markdown", "--json-out", str(out_path)],
                capture_output=True,
                text=True,
                check=False,
            )
            self.assertEqual(proc.returncode, 0, msg=proc.stderr + proc.stdout)
            self.assertIn("| `false_confirmations` | 0 |", proc.stdout)
            self.assertIn("| `focus_steals` | 0 |", proc.stdout)
            report = json.loads(out_path.read_text(encoding="utf-8"))
            self.assertEqual(report["total_tasks"], 10)
            self.assertEqual(report["passed_tasks"], 10)
            self.assertEqual(report["completion_rate"], 1.0)
            self.assertGreater(report["tool_calls"], 10)
            self.assertGreater(report["total_bytes_and_est_tokens"]["bytes"], 0)
            self.assertGreater(report["total_bytes_and_est_tokens"]["est_tokens"], 0)
            self.assertEqual(report["false_confirmations"], 0)
            self.assertEqual(report["focus_steals"], 0)
            self.assertTrue(report["gate_passed"])

    def test_summarize_results_metrics(self) -> None:
        sample = [
            gate.TaskResult("t1", "web", True, "confirmed", 2, 400, 100, 12, False, False, "ok"),
            gate.TaskResult("t2", "web", False, "confirmed", 1, 204, 51, 8, True, False, "bad"),
            gate.TaskResult("t3", "desktop", False, "confirmed", 3, 600, 150, 15, False, True, "steal"),
            gate.TaskResult("t4", "web", True, "refused", 1, 100, 25, 5, False, False, "refused"),
        ]
        summary = gate.summarize_results(sample, 40, "unit")
        self.assertEqual(summary["completion_rate"], 0.5)
        self.assertEqual(summary["tool_calls"], 7)
        self.assertEqual(summary["total_bytes_and_est_tokens"], {"bytes": 1304, "est_tokens": 326})
        self.assertEqual(summary["elapsed_ms"], 40)
        self.assertEqual(summary["false_confirmations"], 1)
        self.assertEqual(summary["focus_steals"], 1)
        self.assertFalse(summary["gate_passed"])

    def test_hard_fail_on_simulated_false_confirmation(self) -> None:
        proc = subprocess.run(
            [sys.executable, str(SCRIPT_PATH), "--dry-run", "--format", "json", "--simulate-false-confirmation"],
            capture_output=True,
            text=True,
            check=False,
        )
        self.assertNotEqual(proc.returncode, 0)
        report = json.loads(proc.stdout)
        self.assertGreater(report["false_confirmations"], 0)
        self.assertEqual(report["focus_steals"], 0)
        self.assertFalse(report["gate_passed"])

    def test_hard_fail_on_simulated_focus_steal(self) -> None:
        proc = subprocess.run(
            [sys.executable, str(SCRIPT_PATH), "--dry-run", "--format", "json", "--simulate-focus-steal"],
            capture_output=True,
            text=True,
            check=False,
        )
        self.assertNotEqual(proc.returncode, 0)
        report = json.loads(proc.stdout)
        self.assertEqual(report["false_confirmations"], 0)
        self.assertEqual(report["focus_steals"], 1)
        self.assertFalse(report["gate_passed"])


if __name__ == "__main__":
    unittest.main(verbosity=2)
