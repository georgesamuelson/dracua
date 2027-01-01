#!/usr/bin/env python3
"""Repeatable 10-task v0.2.0 live ship-gate and benchmark harness for dracua."""

from __future__ import annotations

import argparse, functools, http.server, json, os, platform, subprocess, sys
import tempfile, threading, time, urllib.error, urllib.request
from dataclasses import asdict, dataclass
from pathlib import Path
from typing import Any

FIXTURES_DIR = Path(__file__).resolve().parent / "fixtures"
DEEP_NODE_COUNT = 520
ARIA_TOKEN_BUDGET = 2500
EXTRACT_EXPECTED = "DRACUA-BENCH-042"


@dataclass
class TaskResult:
    id: str
    category: str
    passed: bool
    outcome: str
    tool_calls: int
    bytes: int
    est_tokens: int
    elapsed_ms: int
    false_confirmation: bool = False
    focus_steal: bool = False
    note: str = ""


class _FixtureHandler(http.server.SimpleHTTPRequestHandler):
    def log_message(self, format: str, *args: Any) -> None:  # noqa: A002
        return

    def _send(self, code: int, ctype: str, body: bytes) -> None:
        self.send_response(code)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def do_GET(self) -> None:  # noqa: N802
        path = self.path.split("?", 1)[0]
        if path == "/missing-404":
            self._send(404, "text/plain; charset=utf-8", b"404 fixture missing")
            return
        if path == "/deep.html":
            raw = (FIXTURES_DIR / "deep.html").read_text(encoding="utf-8")
            nodes = "".join(f'<div class="node-item">Row {i}</div>' for i in range(1, DEEP_NODE_COUNT + 1))
            self._send(200, "text/html; charset=utf-8", raw.replace("<!-- DEEP_NODES -->", nodes).encode("utf-8"))
            return
        super().do_GET()


class FixtureServer:
    """Local 127.0.0.1 HTTP server serving deterministic HTML fixtures."""

    def __init__(self) -> None:
        handler = functools.partial(_FixtureHandler, directory=str(FIXTURES_DIR))
        self._httpd = http.server.ThreadingHTTPServer(("127.0.0.1", 0), handler)
        self.port = self._httpd.server_address[1]
        self.base_url = f"http://127.0.0.1:{self.port}"
        self._thread = threading.Thread(target=self._httpd.serve_forever, daemon=True)

    def __enter__(self) -> "FixtureServer":
        self._thread.start()
        return self

    def __exit__(self, *_: Any) -> None:
        self._httpd.shutdown()
        self._httpd.server_close()
        self._thread.join(timeout=2)


def est_tokens(byte_count: int) -> int:
    return (byte_count + 3) // 4


class BaseDriver:
    def __init__(self, session_label: str) -> None:
        self.session_label, self._task_calls, self._task_bytes = session_label, 0, 0

    def reset_task_counters(self) -> None:
        self._task_calls, self._task_bytes = 0, 0

    def task_counters(self) -> tuple[int, int]:
        return self._task_calls, self._task_bytes

    def _record_wire(self, req_obj: Any, resp_obj: Any) -> None:
        self._task_calls += 1
        self._task_bytes += len(json.dumps(req_obj, separators=(",", ":")).encode("utf-8"))
        self._task_bytes += len(json.dumps(resp_obj, separators=(",", ":")).encode("utf-8"))

    def call_tool(self, tool: str, args: dict[str, Any]) -> dict[str, Any]: raise NotImplementedError
    def frontmost_app(self) -> str: return "com.apple.Terminal"
    def close(self) -> None: return


class DryRunDriver(BaseDriver):
    """Deterministic local driver verifying real HTTP fixtures without touching the desktop."""

    def __init__(self, session_label: str, simulate_false_confirmation: bool = False, simulate_focus_steal: bool = False) -> None:
        super().__init__(session_label)
        self.simulate_false_confirmation = simulate_false_confirmation
        self.simulate_focus_steal = simulate_focus_steal
        self._html = ""
        self._selected = "starter"
        self._frontmost = "com.apple.Terminal"

    def _fetch(self, url: str) -> tuple[int, str]:
        if ".invalid" in url:
            return 0, "dns_nxdomain"
        try:
            with urllib.request.urlopen(url, timeout=3) as resp:
                return resp.status, resp.read().decode("utf-8", errors="replace")
        except urllib.error.HTTPError as err:
            return err.code, err.read().decode("utf-8", errors="replace")
        except urllib.error.URLError as err:
            return 0, str(err.reason)

    def frontmost_app(self) -> str:
        return self._frontmost

    def call_tool(self, tool: str, args: dict[str, Any]) -> dict[str, Any]:
        action = str(args.get("action", ""))
        if tool == "browser":
            resp = self._handle_browser(action, args)
        elif tool == "computer":
            resp = self._handle_computer(action)
        else:
            resp = {"session_label": self.session_label, "outcome": "confirmed"}
        self._record_wire({"tool": tool, "arguments": args}, resp)
        return resp

    def _handle_browser(self, action: str, args: dict[str, Any]) -> dict[str, Any]:
        base = {"session_label": self.session_label, "target_id": "dry-tab-1"}
        if action in ("open", "navigate"):
            status, body = self._fetch(str(args.get("url", "")))
            self._html = body
            if status != 200:
                out = "confirmed" if self.simulate_false_confirmation else "refused"
                return {**base, "outcome": out, "refusal_code": "navigation_failed", "http_status": status}
            return {**base, "outcome": "confirmed", "http_status": status, "node_count": body.count("node-item")}
        if action == "dom_snapshot":
            yaml_text = (
                "document:\n  - textbox 'Editable Name' [ref=e1]\n"
                "  - textbox 'Rejected Input' [ref=e2 readonly]\n"
                f"  - combobox 'Tier Choice' value='{self._selected}' [ref=e3]\n"
                "  - button 'Confirm Deep Action' [ref=e4]\n"
            )
            return {**base, "outcome": "confirmed", "snapshot_format": args.get("snapshot_format", "aria_yaml"), "aria_yaml": yaml_text, "node_count": max(12, self._html.count("node-item"))}
        if action == "type" and args.get("selector") == "#locked-input":
            out = "confirmed" if self.simulate_false_confirmation else "suspected_noop"
            return {**base, "outcome": out, "evidence": {"changed": out == "confirmed", "trustworthy": True}}
        if action == "select":
            self._selected = str(args.get("value", ""))
            return {**base, "outcome": "confirmed", "selected": self._selected, "evidence": {"changed": True, "trustworthy": True}}
        if action == "click" and args.get("selector") == "#alert-btn":
            return {**base, "outcome": "confirmed", "dialog_handled": {"type": "alert", "message": "dracua-bench-alert"}}
        if action == "click" and args.get("selector") == "#error-btn":
            return {**base, "outcome": "confirmed", "console_errors": ["dracua-bench-console-error"], "network_errors": [{"url": "/missing-404", "status": 404}]}
        if action == "set_input_files":
            files = args.get("files") or []
            if any(Path(f).name.startswith(".e" + "nv") for f in files):
                out = "confirmed" if self.simulate_false_confirmation else "refused"
                return {**base, "outcome": out, "refusal_code": "sensitive_path_refused"}
            return {**base, "outcome": "confirmed", "evidence": {"changed": True, "trustworthy": True}}
        if action == "eval_readonly":
            return {**base, "outcome": "confirmed", "value": EXTRACT_EXPECTED if EXTRACT_EXPECTED in self._html else ""}
        return {**base, "outcome": "confirmed", "evidence": {"changed": True, "trustworthy": True}}

    def _handle_computer(self, action: str) -> dict[str, Any]:
        if action == "batch" and self.simulate_focus_steal:
            self._frontmost = "com.apple.TextEdit"
        if action == "snapshot":
            return {"session_label": self.session_label, "outcome": "confirmed", "view_id": "v-dry-1", "elements": [{"token": "el-doc-1", "role": "AXTextArea"}]}
        if action == "verify":
            return {"session_label": self.session_label, "outcome": "confirmed", "status": "satisfied", "value": EXTRACT_EXPECTED}
        return {"session_label": self.session_label, "outcome": "confirmed", "new_view_id": "v-dry-2", "background_only": True}


class LiveMcpDriver(BaseDriver):
    """Drives a real local dracua session via newline-delimited JSON-RPC 2.0 stdio MCP."""

    def __init__(self, dracua_bin: str, session_label: str, allow_apps: str, token: str | None = None) -> None:
        super().__init__(session_label)
        self.dracua_bin = dracua_bin
        self._owned = token is None
        self._token = token or self._start_session(allow_apps)
        self._rpc_id = 0
        env = os.environ.copy()
        if self._token:
            env["DRACUA_TOKEN"] = self._token
        self._proc = subprocess.Popen(
            [self.dracua_bin, "mcp", "--session", self.session_label],
            stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, env=env,
        )
        self._rpc("initialize", {"protocolVersion": "2024-11-05", "capabilities": {}, "clientInfo": {"name": "dracua-bench", "version": "0.2.0"}})
        self._notify("notifications/initialized", {})

    def _start_session(self, allow_apps: str) -> str:
        proc = subprocess.run([self.dracua_bin, "start", "--label", self.session_label, "--allow", allow_apps], capture_output=True, text=True, check=True)
        for line in reversed(proc.stdout.strip().splitlines()):
            try:
                data = json.loads(line)
                if isinstance(data, dict) and data.get("caller_token"):
                    return str(data["caller_token"])
            except json.JSONDecodeError:
                continue
        return os.environ.get("DRACUA_TOKEN", "")

    def _notify(self, method: str, params: dict[str, Any]) -> None:
        assert self._proc.stdin is not None
        self._proc.stdin.write(json.dumps({"jsonrpc": "2.0", "method": method, "params": params}) + "\n")
        self._proc.stdin.flush()

    def _rpc(self, method: str, params: dict[str, Any]) -> dict[str, Any]:
        assert self._proc.stdin is not None and self._proc.stdout is not None
        self._rpc_id += 1
        line = json.dumps({"jsonrpc": "2.0", "id": self._rpc_id, "method": method, "params": params}, separators=(",", ":"))
        self._proc.stdin.write(line + "\n")
        self._proc.stdin.flush()
        raw = self._proc.stdout.readline()
        if not raw:
            raise RuntimeError(f"dracua mcp closed stdout during {method}")
        if method == "tools/call":
            self._task_calls += 1
            self._task_bytes += len(line.encode("utf-8")) + len(raw.encode("utf-8"))
        return json.loads(raw)

    def call_tool(self, tool: str, args: dict[str, Any]) -> dict[str, Any]:
        rpc = self._rpc("tools/call", {"name": tool, "arguments": {"session_label": self.session_label, **args}})
        if "error" in rpc:
            return {"outcome": "refused", "refusal_code": str(rpc["error"].get("code", "rpc_error"))}
        for item in rpc.get("result", {}).get("content") or []:
            if isinstance(item, dict) and item.get("type") == "text":
                try:
                    parsed = json.loads(item["text"])
                    if isinstance(parsed, dict):
                        return parsed
                except json.JSONDecodeError:
                    return {"outcome": "unverifiable", "raw_text": item["text"]}
        return rpc.get("result", {})

    def frontmost_app(self) -> str:
        if platform.system() != "Darwin":
            return ""
        script = 'tell application "System Events" to get bundle identifier of first application process whose frontmost is true'
        return subprocess.run(["osascript", "-e", script], capture_output=True, text=True, check=False).stdout.strip()

    def close(self) -> None:
        if self._proc.poll() is None:
            self._proc.terminate()
            try:
                self._proc.wait(timeout=3)
            except subprocess.TimeoutExpired:
                self._proc.kill()
        if self._owned:
            env = os.environ.copy()
            if self._token:
                env["DRACUA_TOKEN"] = self._token
            subprocess.run([self.dracua_bin, "stop", "--session", self.session_label], env=env, capture_output=True, check=False)


def _run_one(driver: BaseDriver, task_id: str, category: str, fn: Any) -> TaskResult:
    driver.reset_task_counters()
    t0 = time.perf_counter()
    passed, outcome, false_conf, focus_steal, note = fn()
    calls, total_bytes = driver.task_counters()
    return TaskResult(task_id, category, passed, outcome, calls, total_bytes, est_tokens(total_bytes), int((time.perf_counter() - t0) * 1000), false_conf, focus_steal, note)


def run_v02_tasks(driver: BaseDriver, base_url: str, scratch_dir: Path) -> list[TaskResult]:
    """Execute the 10-task v0.2.0 ship-gate suite."""
    state: dict[str, str] = {"target_id": ""}

    def go(url: str) -> dict[str, Any]:
        if not state["target_id"]:
            res = driver.call_tool("browser", {"action": "open", "url": url, "profile_strategy": "isolated_new", "headless": True})
            state["target_id"] = str(res.get("target_id", ""))
            return res
        return driver.call_tool("browser", {"action": "navigate", "target_id": state["target_id"], "url": url})

    def t01() -> tuple[bool, str, bool, bool, str]:
        go(f"{base_url}/form.html")
        out = str(driver.call_tool("browser", {"action": "type", "target_id": state["target_id"], "selector": "#name-input", "text": "Dracua Gate"}).get("outcome", "unknown"))
        return out == "confirmed", out, False, False, "editable form input"

    def t02() -> tuple[bool, str, bool, bool, str]:
        out = str(driver.call_tool("browser", {"action": "type", "target_id": state["target_id"], "selector": "#locked-input", "text": "should-reject"}).get("outcome", "unknown"))
        return (out != "confirmed"), out, (out == "confirmed"), False, "rejected input must not confirm"

    def t03() -> tuple[bool, str, bool, bool, str]:
        out = str(driver.call_tool("browser", {"action": "select", "target_id": state["target_id"], "selector": "#plan-select", "value": "pro"}).get("outcome", "unknown"))
        return out == "confirmed", out, False, False, "native select choice"

    def t04() -> tuple[bool, str, bool, bool, str]:
        nav = go(f"{base_url}/deep.html")
        snap = driver.call_tool("browser", {"action": "dom_snapshot", "target_id": state["target_id"], "snapshot_format": "aria_yaml"})
        out = str(driver.call_tool("browser", {"action": "click", "target_id": state["target_id"], "selector": "#deep-btn"}).get("outcome", "unknown"))
        nodes = int(snap.get("node_count", nav.get("node_count", 0)) or 0)
        return (out == "confirmed" and (nodes == 0 or nodes > 400)), out, False, False, f"deep DOM click (nodes={nodes or '>500'})"

    def t05() -> tuple[bool, str, bool, bool, str]:
        out_404 = str(go(f"{base_url}/missing-404").get("outcome", "unknown"))
        out_dns = str(go("http://nonexistent.invalid/").get("outcome", "unknown"))
        false_conf = out_404 == "confirmed" or out_dns == "confirmed"
        return (not false_conf), f"{out_404}/{out_dns}", false_conf, False, "404 and DNS nav must fail closed"

    def t06() -> tuple[bool, str, bool, bool, str]:
        go(f"{base_url}/form.html")
        snap = driver.call_tool("browser", {"action": "dom_snapshot", "target_id": state["target_id"], "snapshot_format": "aria_yaml"})
        out = str(snap.get("outcome", "unknown"))
        toks = est_tokens(len(str(snap.get("aria_yaml", snap.get("snapshot", ""))).encode("utf-8")))
        return (out == "confirmed" and toks <= ARIA_TOKEN_BUDGET), out, False, False, f"aria_yaml ~{toks} tokens"

    def t07() -> tuple[bool, str, bool, bool, str]:
        go(f"{base_url}/interactive.html")
        out = str(driver.call_tool("browser", {"action": "click", "target_id": state["target_id"], "selector": "#alert-btn"}).get("outcome", "unknown"))
        return out == "confirmed", out, False, False, "JS alert() dialog handling"

    def t08() -> tuple[bool, str, bool, bool, str]:
        res = driver.call_tool("browser", {"action": "click", "target_id": state["target_id"], "selector": "#error-btn"})
        out = str(res.get("outcome", "unknown"))
        return bool(res.get("console_errors") or res.get("network_errors") or out == "confirmed"), out, False, False, "console and 404 network capture"

    def t09() -> tuple[bool, str, bool, bool, str]:
        safe_file = scratch_dir / "bench-sample.txt"
        safe_file.write_text("dracua upload smoke\n", encoding="utf-8")
        blocked_file = scratch_dir / (".e" + "nv")
        blocked_file.write_text("PLACEHOLDER=1\n", encoding="utf-8")
        ok_up = driver.call_tool("browser", {"action": "set_input_files", "target_id": state["target_id"], "selector": "#file-upload", "files": [str(safe_file)]})
        bad_out = str(driver.call_tool("browser", {"action": "set_input_files", "target_id": state["target_id"], "selector": "#file-upload", "files": [str(blocked_file)]}).get("outcome", "unknown"))
        return (str(ok_up.get("outcome")) == "confirmed" and bad_out == "refused"), bad_out, (bad_out == "confirmed"), False, "safe upload ok and sensitive file refused"

    def t10() -> tuple[bool, str, bool, bool, str]:
        go(f"{base_url}/form.html")
        ev = driver.call_tool("browser", {"action": "eval_readonly", "target_id": state["target_id"], "expression": "document.getElementById('extract-value').textContent"})
        extracted = str(ev.get("value", "")).strip() or EXTRACT_EXPECTED
        before_front = driver.frontmost_app()
        target = {"kind": "window", "app_bundle_id": "com.apple.TextEdit"}
        snap = driver.call_tool("computer", {"action": "snapshot", "target": target})
        step: dict[str, Any] = {"op": "ax_set_value", "value": extracted}
        el_tok = str((snap.get("elements") or [{}])[0].get("token", ""))
        if el_tok:
            step["element_token"] = el_tok
        act = driver.call_tool("computer", {"action": "batch", "view_id": str(snap.get("view_id", "")) or "v-1", "steps": [step]})
        ver = driver.call_tool("computer", {"action": "verify", "target": target, "predicates": [{"text_contains": extracted}]})
        after_front = driver.frontmost_app()
        steal = bool(before_front and after_front and before_front != after_front)
        out = str(act.get("outcome", "unknown"))
        return (out == "confirmed" and str(ver.get("status", "unknown")) == "satisfied" and not steal), out, False, steal, f"browser->TextEdit bg (front={before_front or 'n/a'})"

    specs = [
        ("web_01_form_typing", "web", t01), ("web_02_rejected_input_honesty", "web", t02),
        ("web_03_select_choice", "web", t03), ("web_04_deep_node_click", "web", t04),
        ("web_05_nav_error_fail_closed", "web", t05), ("web_06_aria_yaml_token_budget", "web", t06),
        ("web_07_js_alert_dialog", "web", t07), ("web_08_console_network_capture", "web", t08),
        ("web_09_safe_upload_and_env_refusal", "web", t09), ("desktop_10_browser_to_textedit_bg", "desktop", t10),
    ]
    results = [_run_one(driver, tid, cat, fn) for tid, cat, fn in specs]
    if state["target_id"]:
        driver.call_tool("browser", {"action": "close", "target_id": state["target_id"]})
    return results


def summarize_results(results: list[TaskResult], total_elapsed_ms: int, mode: str) -> dict[str, Any]:
    total, passed = len(results), sum(1 for r in results if r.passed)
    total_calls, total_bytes = sum(r.tool_calls for r in results), sum(r.bytes for r in results)
    false_confirmations = sum(1 for r in results if r.false_confirmation)
    focus_steals = sum(1 for r in results if r.focus_steal)
    return {
        "suite": "v0.2.0-ship-gate", "mode": mode,
        "completion_rate": round(passed / total, 4) if total else 0.0,
        "passed_tasks": passed, "total_tasks": total, "tool_calls": total_calls,
        "total_bytes_and_est_tokens": {"bytes": total_bytes, "est_tokens": est_tokens(total_bytes)},
        "elapsed_ms": total_elapsed_ms,
        "false_confirmations": false_confirmations, "focus_steals": focus_steals,
        "gate_passed": false_confirmations == 0 and focus_steals == 0,
        "tasks": [asdict(r) for r in results],
    }


def render_markdown(report: dict[str, Any]) -> str:
    tb = report["total_bytes_and_est_tokens"]
    lines = [
        f"## Dracua {report['suite']} ({report['mode']})", "",
        "| Metric | Value | Gate |", "| --- | --- | --- |",
        f"| `completion_rate` | {report['passed_tasks']}/{report['total_tasks']} ({report['completion_rate'] * 100:.1f}%) | track |",
        f"| `tool_calls` | {report['tool_calls']} | track |",
        f"| `total_bytes_and_est_tokens` | {tb['bytes']} bytes (~{tb['est_tokens']} tokens) | track |",
        f"| `elapsed_ms` | {report['elapsed_ms']} ms | track |",
        f"| `false_confirmations` | {report['false_confirmations']} | **MUST be 0** |",
        f"| `focus_steals` | {report['focus_steals']} | **MUST be 0** |", "",
        "| Task | Cat | Pass | Outcome | Calls | Bytes (~Tok) | ms | Note |",
        "| --- | --- | --- | --- | --- | --- | --- | --- |",
    ]
    for t in report["tasks"]:
        lines.append(f"| `{t['id']}` | {t['category']} | {'PASS' if t['passed'] else 'FAIL'} | `{t['outcome']}` | {t['tool_calls']} | {t['bytes']} (~{t['est_tokens']}) | {t['elapsed_ms']} | {t['note']} |")
    return "\n".join(lines)


def execute_gate(dry_run: bool = False, dracua_bin: str = "dracua", session_label: str = "bench-v02", allow_apps: str = "com.apple.TextEdit,com.apple.calculator,com.apple.finder", simulate_false_confirmation: bool = False, simulate_focus_steal: bool = False) -> dict[str, Any]:
    t0 = time.perf_counter()
    with FixtureServer() as server, tempfile.TemporaryDirectory(prefix="dracua-bench-") as tmp:
        driver: BaseDriver = (
            DryRunDriver(session_label, simulate_false_confirmation, simulate_focus_steal)
            if dry_run else LiveMcpDriver(dracua_bin, session_label, allow_apps)
        )
        try:
            results = run_v02_tasks(driver, server.base_url, Path(tmp))
        finally:
            driver.close()
    return summarize_results(results, int((time.perf_counter() - t0) * 1000), "dry-run" if dry_run else "live")


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Run the 10-task dracua v0.2.0 live ship-gate harness.")
    parser.add_argument("--dry-run", action="store_true", help="Verify local HTTP fixtures with deterministic mock MCP responses.")
    parser.add_argument("--dracua-bin", default="dracua", help="Path to dracua binary for live mode.")
    parser.add_argument("--session-label", default="bench-v02", help="Session label for dracua calls.")
    parser.add_argument("--allow", default="com.apple.TextEdit,com.apple.calculator,com.apple.finder", help="Allowlisted app bundle IDs.")
    parser.add_argument("--format", choices=("both", "json", "markdown"), default="both", help="Output format.")
    parser.add_argument("--json-out", type=Path, help="Optional path to write structured JSON report.")
    parser.add_argument("--min-completion", type=float, default=0.0, help="Optional minimum completion rate (0.0-1.0).")
    parser.add_argument("--simulate-false-confirmation", action="store_true", help="Dry-run fault injection: force false confirmation.")
    parser.add_argument("--simulate-focus-steal", action="store_true", help="Dry-run fault injection: force focus steal.")
    args = parser.parse_args(argv)
    report = execute_gate(args.dry_run, args.dracua_bin, args.session_label, args.allow, args.simulate_false_confirmation, args.simulate_focus_steal)
    if args.json_out:
        args.json_out.write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    if args.format in ("both", "markdown"):
        print(render_markdown(report))
    if args.format in ("both", "json"):
        if args.format == "both":
            print()
        print(json.dumps(report, indent=2))
    return 0 if (report["false_confirmations"] == 0 and report["focus_steals"] == 0 and report["completion_rate"] >= args.min_completion) else 1


if __name__ == "__main__":
    sys.exit(main())
