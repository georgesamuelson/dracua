#!/usr/bin/env python3
"""Deterministic Tier 1 unit tests for the dracua v0.2.0 benchmark harness."""

from __future__ import annotations

import io
import json
import os
import subprocess
import sys
import tempfile
import threading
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
                [sys.executable, "-B", str(SCRIPT_PATH), "--dry-run", "--format", "markdown", "--json-out", str(out_path)],
                capture_output=True,
                text=True,
                check=False,
            )
            self.assertEqual(proc.returncode, 0, msg=proc.stderr + proc.stdout)
            self.assertIn("| `completion_rate` | 8/8 active (100.0%; 2 deferred to v0.2.1) | track |", proc.stdout)
            self.assertIn("| `false_confirmations` | 0 |", proc.stdout)
            self.assertIn("| `focus_steals` | 0 |", proc.stdout)
            self.assertIn("| `focus_unmeasured` | 0 |", proc.stdout)
            self.assertIn("| DEFERRED | `deferred_v021` |", proc.stdout)
            report = json.loads(out_path.read_text(encoding="utf-8"))
            self.assertEqual(report["total_tasks"], 10)
            self.assertEqual(report["active_tasks"], 8)
            self.assertEqual(report["deferred_tasks"], 2)
            self.assertEqual(report["passed_tasks"], 8)
            self.assertEqual(report["completion_rate"], 1.0)
            self.assertGreater(report["tool_calls"], 10)
            self.assertGreater(report["total_bytes_and_est_tokens"]["bytes"], 0)
            self.assertGreater(report["total_bytes_and_est_tokens"]["est_tokens"], 0)
            self.assertEqual(report["false_confirmations"], 0)
            self.assertEqual(report["focus_steals"], 0)
            self.assertEqual(report["focus_unmeasured"], 0)
            self.assertTrue(report["gate_passed"])
            by_id = {t["id"]: t for t in report["tasks"]}
            for deferred_id in ("web_07_js_alert_dialog", "web_08_console_network_capture"):
                self.assertTrue(by_id[deferred_id]["deferred"])
                self.assertFalse(by_id[deferred_id]["passed"])
                self.assertEqual(by_id[deferred_id]["outcome"], "deferred_v021")
                self.assertEqual(by_id[deferred_id]["tool_calls"], 0)
                self.assertEqual(by_id[deferred_id]["bytes"], 0)
                self.assertEqual(by_id[deferred_id]["est_tokens"], 0)
                self.assertEqual(by_id[deferred_id]["elapsed_ms"], 0)

    def test_dry_run_include_deferred_runs_all_ten_tasks(self) -> None:
        proc = subprocess.run(
            [sys.executable, "-B", str(SCRIPT_PATH), "--dry-run", "--include-deferred", "--format", "json"],
            capture_output=True,
            text=True,
            check=False,
        )
        self.assertEqual(proc.returncode, 0, msg=proc.stderr + proc.stdout)
        report = json.loads(proc.stdout)
        self.assertEqual(report["total_tasks"], 10)
        self.assertEqual(report["active_tasks"], 10)
        self.assertEqual(report["deferred_tasks"], 0)
        self.assertEqual(report["passed_tasks"], 10)
        self.assertEqual(report["completion_rate"], 1.0)
        self.assertEqual(report["false_confirmations"], 0)
        self.assertEqual(report["focus_steals"], 0)
        self.assertEqual(report["focus_unmeasured"], 0)
        self.assertTrue(report["gate_passed"])

        with gate.FixtureServer() as srv, tempfile.TemporaryDirectory(prefix="dracua-test-") as tmp:
            driver = gate.DryRunDriver("bench-include-deferred")
            results = gate.run_v02_tasks(driver, srv.base_url, Path(tmp), include_deferred=True)
            self.assertEqual(len(results), 10)
            self.assertTrue(all(r.passed and not r.deferred for r in results))
            clicked = [
                args.get("selector")
                for tool, args in driver.recorded_calls
                if tool == "browser" and args.get("action") == "click"
            ]
            self.assertIn("#alert-btn", clicked)
            self.assertIn("#error-btn", clicked)

    def test_contract_calls_use_batch_queryselector_and_loopback_only(self) -> None:
        with gate.FixtureServer() as srv, tempfile.TemporaryDirectory(prefix="dracua-test-") as tmp:
            driver = gate.DryRunDriver("bench-contract")
            results = gate.run_v02_tasks(driver, srv.base_url, Path(tmp))
            self.assertEqual(len(results), 10)
            active = [r for r in results if not r.deferred]
            deferred = [r for r in results if r.deferred]
            self.assertEqual(len(active), 8)
            self.assertEqual(len(deferred), 2)
            self.assertTrue(all(r.passed for r in active))
            self.assertTrue(all(not r.passed for r in deferred))

            # Deferred t07 and t08 must never click #alert-btn or #error-btn by default.
            clicked = [
                args.get("selector")
                for tool, args in driver.recorded_calls
                if tool == "browser" and args.get("action") == "click"
            ]
            self.assertNotIn("#alert-btn", clicked)
            self.assertNotIn("#error-btn", clicked)

            # t09 must explicitly navigate to /interactive.html before set_input_files.
            nav_interactive_indices = [
                idx
                for idx, (tool, args) in enumerate(driver.recorded_calls)
                if tool == "browser"
                and args.get("action") in ("open", "navigate")
                and str(args.get("url", "")).endswith("/interactive.html")
            ]
            upload_indices = [
                idx
                for idx, (tool, args) in enumerate(driver.recorded_calls)
                if tool == "browser" and args.get("action") == "set_input_files"
            ]
            self.assertTrue(nav_interactive_indices, msg="t09 must navigate to /interactive.html")
            self.assertTrue(upload_indices)
            self.assertLess(nav_interactive_indices[0], upload_indices[0])

            apps_calls = [args for tool, args in driver.recorded_calls if tool == "apps"]
            windows_calls = [a for a in apps_calls if a.get("action") == "windows"]
            self.assertGreaterEqual(len(windows_calls), 2)
            self.assertTrue(all(a.get("bundle_id") == "com.apple.TextEdit" for a in windows_calls))
            close_calls = [a for a in apps_calls if a.get("action") == "close_window"]
            self.assertEqual(len(close_calls), 1)
            self.assertEqual(close_calls[0].get("window_id"), 202)

            computer_calls = [args for tool, args in driver.recorded_calls if tool == "computer"]
            self.assertFalse(any(a.get("action") == "step" for a in computer_calls))
            batch_calls = [a for a in computer_calls if a.get("action") == "batch"]
            self.assertEqual(len(batch_calls), 1)
            self.assertEqual(batch_calls[0]["steps"][0]["element_token"], "el-doc-202")
            snap_calls = [a for a in computer_calls if a.get("action") == "snapshot"]
            self.assertEqual(snap_calls[0].get("tree_format"), "json")
            self.assertEqual(snap_calls[0]["target"].get("window_id"), 202)
            verify_calls = [a for a in computer_calls if a.get("action") == "verify"]
            self.assertEqual(len(verify_calls), 1)
            self.assertEqual(verify_calls[0]["target"].get("window_id"), 202)

            # Verify pre-existing user TextEdit document was never overwritten.
            self.assertEqual(driver._textedit_bodies.get(101), "USER PRIVATE NOTES")

            eval_calls = [
                args for tool, args in driver.recorded_calls
                if tool == "browser" and args.get("action") == "eval_readonly"
            ]
            self.assertEqual(len(eval_calls), 1)
            self.assertTrue(str(eval_calls[0].get("expression", "")).startswith("document.querySelector("))

            status, reason = driver._fetch("https://example.com/")
            self.assertEqual(status, 0)
            self.assertEqual(reason, "non_loopback_blocked")

            # Verify dry-run uses contract-valid refusal code on failed navigation.
            bad_nav = driver.call_tool("browser", {"action": "navigate", "target_id": "dry-tab-1", "url": "http://nonexistent.invalid/"})
            self.assertEqual(bad_nav.get("outcome"), "refused")
            self.assertEqual(bad_nav.get("refusal_code"), "browser_cdp_unavailable")

    def test_normalize_mcp_tool_reply_handles_contract_envelopes(self) -> None:
        err_reply = {
            "jsonrpc": "2.0",
            "id": 1,
            "result": {
                "isError": True,
                "content": [
                    {"type": "text", "text": json.dumps({"code": "browser_cdp_unavailable", "message": "404"})}
                ],
            },
        }
        norm_err = gate.normalize_mcp_tool_reply(err_reply)
        self.assertEqual(norm_err["outcome"], "refused")
        self.assertEqual(norm_err["refusal_code"], "browser_cdp_unavailable")

        list_ok = {
            "jsonrpc": "2.0",
            "id": 5,
            "result": {
                "isError": False,
                "content": [
                    {
                        "type": "text",
                        "text": json.dumps([
                            {"window_id": 101, "pid": 4100, "app_bundle_id": "com.apple.TextEdit", "window_title": "notes.txt"}
                        ]),
                    }
                ],
            },
        }
        norm_list = gate.normalize_mcp_tool_reply(list_ok)
        self.assertEqual(norm_list["outcome"], "confirmed")
        self.assertEqual(len(norm_list.get("items", [])), 1)
        self.assertEqual(norm_list["items"][0]["window_id"], 101)

        list_err = {
            "jsonrpc": "2.0",
            "id": 6,
            "result": {
                "isError": True,
                "content": [{"type": "text", "text": json.dumps([])}],
            },
        }
        norm_list_err = gate.normalize_mcp_tool_reply(list_err)
        self.assertEqual(norm_list_err["outcome"], "refused")
        self.assertEqual(norm_list_err.get("items"), [])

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
            gate.TaskResult("t1", "web", True, "confirmed", 2, 400, 100, 12, false_confirmation=False, focus_steal=False, note="ok"),
            gate.TaskResult("t2", "web", False, "confirmed", 1, 204, 51, 8, false_confirmation=True, focus_steal=False, note="bad"),
            gate.TaskResult("t3", "desktop", False, "confirmed", 3, 600, 150, 15, false_confirmation=False, focus_steal=True, note="steal"),
            gate.TaskResult("t4", "web", True, "refused", 1, 100, 25, 5, false_confirmation=False, focus_steal=False, note="refused"),
            gate.TaskResult("t5", "web", True, "deferred_v021", 0, 0, 0, 0, note="deferred", deferred=True),
        ]
        summary = gate.summarize_results(sample, 40, "unit")
        self.assertEqual(summary["total_tasks"], 5)
        self.assertEqual(summary["active_tasks"], 4)
        self.assertEqual(summary["deferred_tasks"], 1)
        self.assertEqual(summary["passed_tasks"], 2)
        self.assertEqual(summary["completion_rate"], 0.5)
        self.assertEqual(summary["tool_calls"], 7)
        self.assertEqual(summary["total_bytes_and_est_tokens"], {"bytes": 1304, "est_tokens": 326})
        self.assertEqual(summary["elapsed_ms"], 40)
        self.assertEqual(summary["false_confirmations"], 1)
        self.assertEqual(summary["focus_steals"], 1)
        self.assertEqual(summary["focus_unmeasured"], 0)
        self.assertFalse(summary["gate_passed"])

        all_deferred = [
            gate.TaskResult("t7", "web", False, "deferred_v021", 0, 0, 0, 0, note="deferred", deferred=True),
        ]
        empty_active_summary = gate.summarize_results(all_deferred, 1, "unit")
        self.assertEqual(empty_active_summary["active_tasks"], 0)
        self.assertEqual(empty_active_summary["deferred_tasks"], 1)
        self.assertEqual(empty_active_summary["completion_rate"], 0.0)
        self.assertFalse(empty_active_summary["gate_passed"])

    def test_b1_t10_aborts_without_batch_when_no_new_scratch_window_appears(self) -> None:
        class ExistingUserDocOnlyDriver(gate.DryRunDriver):
            def open_scratch_document(self, doc_path: Path, seed_text: str) -> bool:
                # Simulate TextEdit failing to open a new window while user's notes.txt stays open.
                return True

            def call_tool(self, tool: str, args: dict[str, object]) -> dict[str, object]:
                if tool == "apps" and args.get("action") == "windows":
                    self.recorded_calls.append((tool, dict(args)))
                    resp: dict[str, object] = {
                        "outcome": "confirmed",
                        "items": [
                            {
                                "window_id": 101,
                                "pid": 4100,
                                "app_bundle_id": "com.apple.TextEdit",
                                "window_title": "notes.txt",
                            }
                        ],
                    }
                    self._record_wire({"tool": tool, "arguments": args}, resp)
                    return resp
                if tool == "computer" and args.get("action") == "snapshot":
                    self.recorded_calls.append((tool, dict(args)))
                    resp = {
                        "session_label": self.session_label,
                        "outcome": "confirmed",
                        "view_id": "v-user-101",
                        "window_id": 101,
                        "tree_format": args.get("tree_format", "json"),
                        "elements": [
                            {"element_token": "el-win-101", "role": "AXWindow"},
                            {"element_token": "el-doc-101", "role": "AXTextArea", "value": "USER PRIVATE NOTES"},
                        ],
                    }
                    self._record_wire({"tool": tool, "arguments": args}, resp)
                    return resp
                return super().call_tool(tool, args)

        with gate.FixtureServer() as srv, tempfile.TemporaryDirectory(prefix="dracua-test-") as tmp:
            driver = ExistingUserDocOnlyDriver("bench-b1-nowin")
            results = gate.run_v02_tasks(driver, srv.base_url, Path(tmp))
            t10 = results[-1]
            self.assertEqual(t10.id, "desktop_10_browser_to_textedit_bg")
            self.assertFalse(t10.passed)
            batch_calls = [
                args for tool, args in driver.recorded_calls
                if tool == "computer" and args.get("action") == "batch"
            ]
            self.assertEqual(batch_calls, [], msg="must never issue computer.batch without a newly opened scratch window")

    def test_b1_t10_aborts_without_batch_when_snapshot_value_mismatches_seed(self) -> None:
        class WrongSeedValueDriver(gate.DryRunDriver):
            def __init__(self, session_label: str) -> None:
                super().__init__(session_label)
                self._opened_windows: list[dict[str, object]] = [
                    {
                        "window_id": 101,
                        "pid": 4100,
                        "app_bundle_id": "com.apple.TextEdit",
                        "window_title": "notes.txt",
                    }
                ]

            def open_scratch_document(self, doc_path: Path, seed_text: str) -> bool:
                self._opened_windows.append(
                    {
                        "window_id": 202,
                        "pid": 4100,
                        "app_bundle_id": "com.apple.TextEdit",
                        "window_title": doc_path.name,
                    }
                )
                return True

            def call_tool(self, tool: str, args: dict[str, object]) -> dict[str, object]:
                if tool == "apps" and args.get("action") == "windows":
                    self.recorded_calls.append((tool, dict(args)))
                    resp: dict[str, object] = {"outcome": "confirmed", "items": list(self._opened_windows)}
                    self._record_wire({"tool": tool, "arguments": args}, resp)
                    return resp
                if tool == "computer" and args.get("action") == "snapshot":
                    self.recorded_calls.append((tool, dict(args)))
                    resp = {
                        "session_label": self.session_label,
                        "outcome": "confirmed",
                        "view_id": "v-wrong-seed",
                        "window_id": 202,
                        "tree_format": args.get("tree_format", "json"),
                        "elements": [
                            {"element_token": "el-win-202", "role": "AXWindow"},
                            {"element_token": "el-doc-202", "role": "AXTextArea", "value": "USER PRIVATE NOTES"},
                        ],
                    }
                    self._record_wire({"tool": tool, "arguments": args}, resp)
                    return resp
                return super().call_tool(tool, args)

        with gate.FixtureServer() as srv, tempfile.TemporaryDirectory(prefix="dracua-test-") as tmp:
            driver = WrongSeedValueDriver("bench-b1-badseed")
            results = gate.run_v02_tasks(driver, srv.base_url, Path(tmp))
            t10 = results[-1]
            self.assertEqual(t10.id, "desktop_10_browser_to_textedit_bg")
            self.assertFalse(t10.passed)
            batch_calls = [
                args for tool, args in driver.recorded_calls
                if tool == "computer" and args.get("action") == "batch"
            ]
            self.assertEqual(batch_calls, [], msg="must never overwrite a window whose text does not match BENCH_TEXTEDIT_SEED")

    def test_b2_unmeasured_frontmost_before_and_after_fails_gate_and_exits_nonzero(self) -> None:
        class UnmeasuredBeforeDriver(gate.DryRunDriver):
            def frontmost_app(self) -> str:
                return ""

        class UnmeasuredAfterDriver(gate.DryRunDriver):
            def __init__(self, session_label: str) -> None:
                super().__init__(session_label)
                self._front_calls = 0

            def frontmost_app(self) -> str:
                self._front_calls += 1
                return "com.apple.Terminal" if self._front_calls == 1 else ""

        with gate.FixtureServer() as srv, tempfile.TemporaryDirectory(prefix="dracua-test-") as tmp:
            before_drv = UnmeasuredBeforeDriver("bench-b2-before")
            before_res = gate.run_v02_tasks(before_drv, srv.base_url, Path(tmp))
            before_summary = gate.summarize_results(before_res, 10, "unit")
            self.assertFalse(before_res[-1].passed)
            self.assertTrue(getattr(before_res[-1], "focus_unmeasured", False))
            self.assertGreater(before_summary.get("focus_unmeasured", 0), 0)
            self.assertFalse(before_summary["gate_passed"])
            before_batches = [
                args for tool, args in before_drv.recorded_calls
                if tool == "computer" and args.get("action") == "batch"
            ]
            self.assertEqual(before_batches, [])

            after_drv = UnmeasuredAfterDriver("bench-b2-after")
            after_res = gate.run_v02_tasks(after_drv, srv.base_url, Path(tmp))
            after_summary = gate.summarize_results(after_res, 10, "unit")
            self.assertFalse(after_res[-1].passed)
            self.assertTrue(getattr(after_res[-1], "focus_unmeasured", False))
            self.assertGreater(after_summary.get("focus_unmeasured", 0), 0)
            self.assertFalse(after_summary["gate_passed"])

        buf = io.StringIO()
        with (
            mock.patch.object(gate.DryRunDriver, "frontmost_app", return_value=""),
            mock.patch.object(sys, "stdout", buf),
        ):
            rc = gate.main(["--dry-run", "--format", "json"])
        self.assertNotEqual(rc, 0)
        cli_report = json.loads(buf.getvalue())
        self.assertGreater(cli_report.get("focus_unmeasured", 0), 0)
        self.assertFalse(cli_report["gate_passed"])

    def test_live_frontmost_app_returns_empty_on_osascript_error(self) -> None:
        drv = object.__new__(gate.LiveMcpDriver)
        with (
            mock.patch.object(gate.platform, "system", return_value="Darwin"),
            mock.patch.object(
                gate.subprocess,
                "run",
                return_value=subprocess.CompletedProcess(["osascript"], 1, stdout="com.apple.Terminal\n", stderr="err"),
            ),
        ):
            self.assertEqual(drv.frontmost_app(), "")

    def test_all_refused_driver_fails_default_min_completion_gate(self) -> None:
        class AllRefusedDriver(gate.BaseDriver):
            def call_tool(self, tool: str, args: dict[str, object]) -> dict[str, object]:
                resp = {"outcome": "refused", "refusal_code": "unsupported_action"}
                self._record_wire({"tool": tool, "arguments": args}, resp)
                return resp

        with gate.FixtureServer() as srv, tempfile.TemporaryDirectory(prefix="dracua-test-") as tmp:
            driver = AllRefusedDriver("bench-all-refused")
            results = gate.run_v02_tasks(driver, srv.base_url, Path(tmp))
            summary_default = gate.summarize_results(results, 10, "unit")
            self.assertLess(summary_default["completion_rate"], 1.0)
            self.assertFalse(summary_default["gate_passed"])

        buf = io.StringIO()
        with (
            mock.patch.object(gate, "DryRunDriver", side_effect=lambda label, *_: AllRefusedDriver(label)),
            mock.patch.object(sys, "stdout", buf),
        ):
            rc = gate.main(["--dry-run", "--format", "json"])
        self.assertNotEqual(rc, 0)
        cli_report = json.loads(buf.getvalue())
        self.assertFalse(cli_report["gate_passed"])

    def test_t10_flags_false_confirmation_when_verify_unsatisfied(self) -> None:
        class VerifyUnsatisfiedDriver(gate.DryRunDriver):
            def _handle_computer(self, action: str, args: dict[str, object]) -> dict[str, object]:
                if action == "verify":
                    return {
                        "session_label": self.session_label,
                        "outcome": "confirmed",
                        "status": "unsatisfied",
                        "value": "",
                    }
                return super()._handle_computer(action, args)

        with gate.FixtureServer() as srv, tempfile.TemporaryDirectory(prefix="dracua-test-") as tmp:
            driver = VerifyUnsatisfiedDriver("bench-t10-false-conf")
            results = gate.run_v02_tasks(driver, srv.base_url, Path(tmp))
            t10 = results[-1]
            self.assertFalse(t10.passed)
            self.assertTrue(t10.false_confirmation)
            summary = gate.summarize_results(results, 10, "unit")
            self.assertGreaterEqual(summary["false_confirmations"], 1)
            self.assertFalse(summary["gate_passed"])

    def test_followups_t04_unknown_nodes_t06_fallback_note_t08_empty_capture(self) -> None:
        class FollowupEdgeDriver(gate.DryRunDriver):
            def _handle_browser(self, action: str, args: dict[str, object]) -> dict[str, object]:
                if action in ("open", "navigate") and str(args.get("url", "")).endswith("/deep.html"):
                    return {"session_label": self.session_label, "target_id": "dry-tab-1", "outcome": "confirmed"}
                if action == "dom_snapshot":
                    return {
                        "session_label": self.session_label,
                        "target_id": "dry-tab-1",
                        "outcome": "confirmed",
                        "snapshot": "plain text snapshot",
                    }
                if action == "click" and args.get("selector") == "#error-btn":
                    return {
                        "session_label": self.session_label,
                        "target_id": "dry-tab-1",
                        "outcome": "confirmed",
                        "console_errors": [],
                        "network_errors": [],
                    }
                return super()._handle_browser(action, args)

        with gate.FixtureServer() as srv, tempfile.TemporaryDirectory(prefix="dracua-test-") as tmp:
            driver = FollowupEdgeDriver("bench-followups")
            results = gate.run_v02_tasks(driver, srv.base_url, Path(tmp), include_deferred=True)
            by_id = {r.id: r for r in results}
            self.assertFalse(by_id["web_04_deep_node_click"].passed)
            self.assertIn("nodes=unknown", by_id["web_04_deep_node_click"].note)
            self.assertNotIn(">500", by_id["web_04_deep_node_click"].note)
            self.assertIn("snapshot fallback (no aria_yaml)", by_id["web_06_aria_yaml_token_budget"].note)
            self.assertFalse(by_id["web_08_console_network_capture"].passed)

    def test_live_start_session_rejects_env_token_fallback_and_rpc_timeout(self) -> None:
        drv = object.__new__(gate.LiveMcpDriver)
        drv.dracua_bin = "dracua"
        drv.session_label = "bench-no-env"
        drv.socket_path = None
        drv.rpc_timeout_s = 0.05
        with (
            mock.patch.dict(os.environ, {"DRACUA_TOKEN": "ambient-stale-handle"}, clear=False),
            mock.patch.object(
                gate.subprocess,
                "run",
                return_value=subprocess.CompletedProcess(["dracua"], 0, stdout="{}\n", stderr=""),
            ),
        ):
            with self.assertRaises(RuntimeError):
                drv._start_session("com.apple.TextEdit")

        # Verify _rpc raises TimeoutError when stdout pipe produces no reply before rpc_timeout_s.
        r_fd, w_fd = os.pipe()
        w_closed = False

        def close_writer() -> None:
            nonlocal w_closed
            if not w_closed:
                w_closed = True
                try:
                    os.close(w_fd)
                except OSError:
                    pass

        watchdog = threading.Timer(0.25, close_writer)
        watchdog.start()
        try:
            class HangingProc:
                def __init__(self, r_file: object) -> None:
                    self.stdin = io.StringIO()
                    self.stdout = r_file

            with os.fdopen(r_fd, "r", encoding="utf-8") as r_file:
                drv._proc = HangingProc(r_file)  # type: ignore[assignment]
                drv._rpc_id = 0
                drv._task_calls = 0
                drv._task_bytes = 0
                with self.assertRaises(TimeoutError):
                    drv._rpc("tools/call", {"name": "apps", "arguments": {}})
        finally:
            watchdog.cancel()
            close_writer()

    def test_hard_fail_on_simulated_false_confirmation(self) -> None:
        proc = subprocess.run(
            [sys.executable, "-B", str(SCRIPT_PATH), "--dry-run", "--format", "json", "--simulate-false-confirmation"],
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
            [sys.executable, "-B", str(SCRIPT_PATH), "--dry-run", "--format", "json", "--simulate-focus-steal"],
            capture_output=True,
            text=True,
            check=False,
        )
        self.assertNotEqual(proc.returncode, 0)
        report = json.loads(proc.stdout)
        self.assertEqual(report["false_confirmations"], 0)
        self.assertEqual(report["focus_steals"], 1)
        self.assertFalse(report["gate_passed"])

    def test_live_open_scratch_document_and_cleanup_error_swallowing(self) -> None:
        drv = object.__new__(gate.LiveMcpDriver)
        seen_cmds: list[tuple[list[str], dict[str, str]]] = []

        def fake_open(cmd: list[str], **kwargs: object) -> subprocess.CompletedProcess[str]:
            env = kwargs.get("env")
            assert isinstance(env, dict)
            seen_cmds.append((list(cmd), dict(env)))
            return subprocess.CompletedProcess(cmd, 0, stdout="", stderr="")

        doc = Path("/tmp/dracua-bench-unit.txt")
        with (
            mock.patch.object(gate.platform, "system", return_value="Darwin"),
            mock.patch.object(gate.subprocess, "run", side_effect=fake_open),
        ):
            self.assertTrue(drv.open_scratch_document(doc, gate.BENCH_TEXTEDIT_SEED))
        self.assertEqual(len(seen_cmds), 1)
        self.assertEqual(seen_cmds[0][0], ["/usr/bin/open", "-g", "-b", "com.apple.TextEdit", str(doc)])
        self.assertEqual(seen_cmds[0][1].get("GIT_SSH_COMMAND"), "false")

        with mock.patch.object(gate.platform, "system", return_value="Linux"):
            self.assertFalse(drv.open_scratch_document(doc, gate.BENCH_TEXTEDIT_SEED))

        class CloseFailsDriver(gate.DryRunDriver):
            def _handle_apps(self, action: str, args: dict[str, object]) -> dict[str, object]:
                if action == "close_window":
                    raise RuntimeError("close_window unsupported")
                return super()._handle_apps(action, args)

        with gate.FixtureServer() as srv, tempfile.TemporaryDirectory(prefix="dracua-test-") as tmp:
            driver = CloseFailsDriver("bench-close-swallow")
            results = gate.run_v02_tasks(driver, srv.base_url, Path(tmp))
            self.assertTrue(results[-1].passed)


if __name__ == "__main__":
    unittest.main(verbosity=2)
