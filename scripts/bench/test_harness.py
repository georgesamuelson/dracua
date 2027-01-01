#!/usr/bin/env python3
"""Deterministic Tier 1 unit tests for the dracua v0.2.0 benchmark harness."""

from __future__ import annotations

import io
import json
import subprocess
import sys
import tempfile
import unittest
import urllib.error
import urllib.request
from pathlib import Path
from unittest import mock

BENCH_DIR = Path(__file__).resolve().parent
SCRIPT_PATH = BENCH_DIR / "run_v02_gate.py"
if str(BENCH_DIR) not in sys.path:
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
            try:
                self.assertEqual(ctx.exception.code, 404)
            finally:
                ctx.exception.close()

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

    def test_contract_calls_use_batch_queryselector_and_loopback_only(self) -> None:
        with gate.FixtureServer() as srv, tempfile.TemporaryDirectory(prefix="dracua-test-") as tmp:
            driver = gate.DryRunDriver("bench-contract")
            results = gate.run_v02_tasks(driver, srv.base_url, Path(tmp))
            self.assertEqual(len(results), 10)
            self.assertTrue(all(r.passed for r in results))

            computer_calls = [args for tool, args in driver.recorded_calls if tool == "computer"]
            self.assertFalse(any(a.get("action") == "step" for a in computer_calls))
            batch_calls = [a for a in computer_calls if a.get("action") == "batch"]
            self.assertEqual(len(batch_calls), 1)
            self.assertEqual(batch_calls[0]["steps"][0]["element_token"], "el-doc-1")
            snap_calls = [a for a in computer_calls if a.get("action") == "snapshot"]
            self.assertEqual(snap_calls[0].get("tree_format"), "json")

            eval_calls = [
                args for tool, args in driver.recorded_calls
                if tool == "browser" and args.get("action") == "eval_readonly"
            ]
            self.assertEqual(len(eval_calls), 1)
            self.assertTrue(str(eval_calls[0].get("expression", "")).startswith("document.querySelector("))

            status, reason = driver._fetch("https://example.com/")
            self.assertEqual(status, 0)
            self.assertEqual(reason, "non_loopback_blocked")

    def test_normalize_mcp_tool_reply_handles_contract_envelopes(self) -> None:
        err_reply = {
            "jsonrpc": "2.0",
            "id": 1,
            "result": {
                "isError": True,
                "content": [{"type": "text", "text": json.dumps({"code": "navigation_failed", "message": "404"})}],
            },
        }
        norm_err = gate.normalize_mcp_tool_reply(err_reply)
        self.assertEqual(norm_err["outcome"], "refused")
        self.assertEqual(norm_err["refusal_code"], "navigation_failed")

        plain_ok = {
            "jsonrpc": "2.0",
            "id": 2,
            "result": {
                "isError": False,
                "content": [{"type": "text", "text": json.dumps({"target_id": "t1", "url": "http://127.0.0.1/"})}],
            },
        }
        norm_ok = gate.normalize_mcp_tool_reply(plain_ok)
        self.assertEqual(norm_ok["outcome"], "confirmed")
        self.assertEqual(norm_ok["target_id"], "t1")

        noop_reply = {
            "jsonrpc": "2.0",
            "id": 3,
            "result": {
                "isError": False,
                "content": [{"type": "text", "text": json.dumps({"outcome": "suspected_noop"})}],
            },
        }
        self.assertEqual(gate.normalize_mcp_tool_reply(noop_reply)["outcome"], "suspected_noop")

        rpc_err = {"jsonrpc": "2.0", "id": 4, "error": {"code": -32602, "message": "invalid params"}}
        norm_rpc = gate.normalize_mcp_tool_reply(rpc_err)
        self.assertEqual(norm_rpc["outcome"], "refused")
        self.assertEqual(norm_rpc["refusal_code"], "-32602")

    def test_live_driver_env_flags_and_cleanup_on_init_failure(self) -> None:
        seen_runs: list[tuple[list[str], dict[str, str]]] = []

        def fake_run(cmd: list[str], **kwargs: object) -> subprocess.CompletedProcess[str]:
            env = kwargs.get("env")
            assert isinstance(env, dict)
            seen_runs.append((list(cmd), dict(env)))
            if "start" in cmd:
                payload = json.dumps({"caller_token": "unit-test-handle"})
                return subprocess.CompletedProcess(cmd, 0, stdout=payload + "\n", stderr="")
            return subprocess.CompletedProcess(cmd, 0, stdout='{"sessions":1}\n', stderr="")

        class FakeProc:
            def __init__(self) -> None:
                self.stdin = io.StringIO()
                self.stdout = io.StringIO("")
                self.terminated = False

            def poll(self) -> int | None:
                return None if not self.terminated else 0

            def terminate(self) -> None:
                self.terminated = True

            def wait(self, timeout: float | None = None) -> int:
                return 0

            def kill(self) -> None:
                self.terminated = True

        fake_proc = FakeProc()
        with (
            mock.patch.object(gate.subprocess, "run", side_effect=fake_run),
            mock.patch.object(gate.subprocess, "Popen", return_value=fake_proc) as popen_mock,
        ):
            with self.assertRaises(RuntimeError):
                gate.LiveMcpDriver(
                    "dracua",
                    "bench-unit",
                    "com.apple.TextEdit",
                    socket_path="/tmp/dracua-unit.sock",
                )

        self.assertTrue(fake_proc.terminated)
        self.assertEqual(len(seen_runs), 2)
        start_cmd, start_env = seen_runs[0]
        self.assertIn("--mode", start_cmd)
        self.assertIn("background", start_cmd)
        self.assertIn("--json", start_cmd)
        self.assertIn("--socket", start_cmd)
        self.assertEqual(start_env.get("GIT_SSH_COMMAND"), "false")

        popen_kwargs = popen_mock.call_args.kwargs
        self.assertEqual(popen_kwargs["env"].get("GIT_SSH_COMMAND"), "false")
        self.assertEqual(popen_kwargs["env"].get("DRACUA_TOKEN"), "unit-test-handle")

        stop_cmd, stop_env = seen_runs[1]
        self.assertEqual(stop_cmd[:4], ["dracua", "stop", "--session", "bench-unit"])
        self.assertEqual(stop_env.get("GIT_SSH_COMMAND"), "false")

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
