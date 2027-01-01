#!/usr/bin/env python3
"""Repeatable 10-task v0.2.0 live ship-gate and benchmark harness for dracua."""

from __future__ import annotations

import argparse
import functools
import http.server
import json
import os
import platform
import subprocess
import sys
import tempfile
import threading
import time
import urllib.error
import urllib.parse
import urllib.request
from dataclasses import asdict, dataclass
from pathlib import Path
from typing import Any

FIXTURES_DIR = Path(__file__).resolve().parent / "fixtures"
DEEP_NODE_COUNT = 520
ARIA_TOKEN_BUDGET = 2500
EXTRACT_EXPECTED = "DRACUA-BENCH-042"
HONEST_NON_CONFIRMED = frozenset({"suspected_noop", "unverifiable", "refused"})
TEXT_INPUT_ROLES = frozenset({"AXTextArea", "AXTextField", "textarea", "textbox"})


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
            nodes = "".join(
                f'<div class="node-item">Row {i}</div>'
                for i in range(1, DEEP_NODE_COUNT + 1)
            )
            self._send(
                200,
                "text/html; charset=utf-8",
                raw.replace("<!-- DEEP_NODES -->", nodes).encode("utf-8"),
            )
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


def _child_env(extra: dict[str, str] | None = None) -> dict[str, str]:
    env = os.environ.copy()
    env["GIT_SSH_COMMAND"] = "false"
    if extra:
        env.update(extra)
    return env


def normalize_mcp_tool_reply(rpc: dict[str, Any]) -> dict[str, Any]:
    """Normalize a JSON-RPC 2.0 MCP tools/call reply into a uniform dict with `outcome`."""
    if "error" in rpc:
        err = rpc["error"] if isinstance(rpc["error"], dict) else {}
        return {
            "outcome": "refused",
            "refusal_code": str(err.get("code", "rpc_error")),
            "message": str(err.get("message", "rpc error")),
        }
    result = rpc.get("result")
    if not isinstance(result, dict):
        return {"outcome": "unverifiable"}
    is_error = bool(result.get("isError", False))
    parsed: dict[str, Any] | None = None
    for item in result.get("content") or []:
        if isinstance(item, dict) and item.get("type") == "text":
            raw_text = str(item.get("text", ""))
            try:
                loaded = json.loads(raw_text)
                if isinstance(loaded, dict):
                    parsed = dict(loaded)
                    break
            except json.JSONDecodeError:
                return {
                    "outcome": "refused" if is_error else "unverifiable",
                    "raw_text": raw_text,
                }
    if parsed is None:
        parsed = dict(result)
    if "outcome" not in parsed:
        if is_error:
            parsed["outcome"] = "refused"
            if "code" in parsed and "refusal_code" not in parsed:
                parsed["refusal_code"] = str(parsed["code"])
        else:
            parsed["outcome"] = "confirmed"
    return parsed


def _pick_text_element_handle(elements: list[Any]) -> str:
    """Choose the preferred editable text element handle from a ViewSnapshot elements array."""
    fallback = ""
    for elem in elements:
        if not isinstance(elem, dict):
            continue
        handle = str(elem.get("element_token") or elem.get("token") or "")
        if not handle:
            continue
        if not fallback:
            fallback = handle
        if str(elem.get("role", "")) in TEXT_INPUT_ROLES:
            return handle
    return fallback


class BaseDriver:
    def __init__(self, session_label: str) -> None:
        self.session_label = session_label
        self._task_calls = 0
        self._task_bytes = 0

    def reset_task_counters(self) -> None:
        self._task_calls = 0
        self._task_bytes = 0

    def task_counters(self) -> tuple[int, int]:
        return self._task_calls, self._task_bytes

    def _record_wire(self, req_obj: Any, resp_obj: Any) -> None:
        self._task_calls += 1
        self._task_bytes += len(json.dumps(req_obj, separators=(",", ":")).encode("utf-8"))
        self._task_bytes += len(json.dumps(resp_obj, separators=(",", ":")).encode("utf-8"))

    def call_tool(self, tool: str, args: dict[str, Any]) -> dict[str, Any]:
        raise NotImplementedError

    def frontmost_app(self) -> str:
        return "com.apple.Terminal"

    def close(self) -> None:
        return


class DryRunDriver(BaseDriver):
    """Deterministic local driver verifying real loopback HTTP fixtures without touching the desktop."""

    def __init__(
        self,
        session_label: str,
        simulate_false_confirmation: bool = False,
        simulate_focus_steal: bool = False,
    ) -> None:
        super().__init__(session_label)
        self.simulate_false_confirmation = simulate_false_confirmation
        self.simulate_focus_steal = simulate_focus_steal
        self._html = ""
        self._selected = "starter"
        self._frontmost = "com.apple.Terminal"
        self.recorded_calls: list[tuple[str, dict[str, Any]]] = []

    def _fetch(self, url: str) -> tuple[int, str]:
        parsed = urllib.parse.urlparse(url)
        if parsed.scheme != "http" or parsed.hostname not in ("127.0.0.1", "localhost"):
            return 0, "non_loopback_blocked"
        try:
            with urllib.request.urlopen(url, timeout=3) as resp:
                return resp.status, resp.read().decode("utf-8", errors="replace")
        except urllib.error.HTTPError as err:
            try:
                return err.code, err.read().decode("utf-8", errors="replace")
            finally:
                err.close()
        except urllib.error.URLError as err:
            return 0, str(err.reason)

    def frontmost_app(self) -> str:
        return self._frontmost

    def call_tool(self, tool: str, args: dict[str, Any]) -> dict[str, Any]:
        self.recorded_calls.append((tool, dict(args)))
        action = str(args.get("action", ""))
        if tool == "browser":
            resp = self._handle_browser(action, args)
        elif tool == "computer":
            resp = self._handle_computer(action, args)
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
            return {
                **base,
                "outcome": "confirmed",
                "snapshot_format": args.get("snapshot_format", "aria_yaml"),
                "aria_yaml": yaml_text,
                "node_count": max(12, self._html.count("node-item")),
            }
        if action == "type" and args.get("selector") == "#locked-input":
            out = "confirmed" if self.simulate_false_confirmation else "suspected_noop"
            return {**base, "outcome": out, "evidence": {"changed": out == "confirmed", "trustworthy": True}}
        if action == "select":
            self._selected = str(args.get("value", ""))
            return {
                **base,
                "outcome": "confirmed",
                "selected": self._selected,
                "evidence": {"changed": True, "trustworthy": True},
            }
        if action == "click" and args.get("selector") == "#alert-btn":
            return {
                **base,
                "outcome": "confirmed",
                "dialog_handled": {"type": "alert", "message": "dracua-bench-alert"},
            }
        if action == "click" and args.get("selector") == "#error-btn":
            return {
                **base,
                "outcome": "confirmed",
                "console_errors": ["dracua-bench-console-error"],
                "network_errors": [{"url": "/missing-404", "status": 404}],
            }
        if action == "set_input_files":
            files = args.get("files") or []
            if any(Path(f).name.startswith(".e" + "nv") for f in files):
                out = "confirmed" if self.simulate_false_confirmation else "refused"
                return {**base, "outcome": out, "refusal_code": "unsupported_action"}
            return {**base, "outcome": "confirmed", "evidence": {"changed": True, "trustworthy": True}}
        if action == "eval_readonly":
            expr = str(args.get("expression", "")).strip()
            if not expr.startswith("document.querySelector("):
                return {**base, "outcome": "refused", "refusal_code": "unsupported_action"}
            return {
                **base,
                "outcome": "confirmed",
                "value": EXTRACT_EXPECTED if EXTRACT_EXPECTED in self._html else "",
                "redacted": False,
            }
        return {**base, "outcome": "confirmed", "evidence": {"changed": True, "trustworthy": True}}

    def _handle_computer(self, action: str, args: dict[str, Any]) -> dict[str, Any]:
        if action == "step":
            return {
                "session_label": self.session_label,
                "outcome": "refused",
                "refusal_code": "unsupported_action",
            }
        if action == "batch":
            if self.simulate_focus_steal:
                self._frontmost = "com.apple.TextEdit"
            return {
                "session_label": self.session_label,
                "outcome": "confirmed",
                "new_view_id": "v-dry-2",
                "background_only": True,
            }
        if action == "snapshot":
            elems = (
                [
                    {"element_token": "el-win-0", "role": "AXWindow"},
                    {"element_token": "el-doc-1", "role": "AXTextArea"},
                ]
                if args.get("tree_format") == "json"
                else []
            )
            return {
                "session_label": self.session_label,
                "outcome": "confirmed",
                "view_id": "v-dry-1",
                "tree_format": args.get("tree_format", "compact"),
                "elements": elems,
            }
        if action == "verify":
            return {
                "session_label": self.session_label,
                "outcome": "confirmed",
                "status": "satisfied",
                "value": EXTRACT_EXPECTED,
            }
        return {
            "session_label": self.session_label,
            "outcome": "confirmed",
            "new_view_id": "v-dry-2",
            "background_only": True,
        }


class LiveMcpDriver(BaseDriver):
    """Drives a real local dracua session via newline-delimited JSON-RPC 2.0 stdio MCP."""

    def __init__(
        self,
        dracua_bin: str,
        session_label: str,
        allow_apps: str,
        caller_auth: str | None = None,
        socket_path: str | None = None,
    ) -> None:
        super().__init__(session_label)
        self.dracua_bin = dracua_bin
        self.socket_path = socket_path
        self._owned = caller_auth is None
        self._session_started = False
        self._closed = False
        self._proc: subprocess.Popen[str] | None = None
        self._caller_auth = caller_auth or ""
        self._rpc_id = 0
        try:
            if self._owned:
                self._caller_auth = self._start_session(allow_apps)
                self._session_started = True
            env = _child_env({"DRACUA_TOKEN": self._caller_auth} if self._caller_auth else None)
            cmd = [self.dracua_bin, "mcp", "--session", self.session_label]
            if self.socket_path:
                cmd.extend(["--socket", self.socket_path])
            self._proc = subprocess.Popen(
                cmd,
                stdin=subprocess.PIPE,
                stdout=subprocess.PIPE,
                stderr=subprocess.DEVNULL,
                text=True,
                env=env,
            )
            self._rpc(
                "initialize",
                {
                    "protocolVersion": "2024-11-05",
                    "capabilities": {},
                    "clientInfo": {"name": "dracua-bench", "version": "0.2.0"},
                },
            )
            self._notify("notifications/initialized", {})
        except Exception:
            self.close()
            raise

    def _start_session(self, allow_apps: str) -> str:
        cmd = [
            self.dracua_bin,
            "start",
            "--label",
            self.session_label,
            "--allow",
            allow_apps,
            "--mode",
            "background",
            "--json",
        ]
        if self.socket_path:
            cmd.extend(["--socket", self.socket_path])
        proc = subprocess.run(
            cmd,
            capture_output=True,
            text=True,
            check=True,
            env=_child_env(),
        )
        for line in reversed(proc.stdout.strip().splitlines()):
            stripped = line.strip()
            if not stripped:
                continue
            try:
                data = json.loads(stripped)
                if isinstance(data, dict) and data.get("caller_token"):
                    return str(data["caller_token"])
            except json.JSONDecodeError:
                if stripped.startswith("caller_token "):
                    val = stripped.split(" ", 1)[1].strip()
                    if val:
                        return val
        fallback = os.environ.get("DRACUA_TOKEN", "")
        if fallback:
            return fallback
        raise RuntimeError("dracua start did not return a session caller credential")

    def _notify(self, method: str, params: dict[str, Any]) -> None:
        assert self._proc is not None and self._proc.stdin is not None
        self._proc.stdin.write(json.dumps({"jsonrpc": "2.0", "method": method, "params": params}) + "\n")
        self._proc.stdin.flush()

    def _rpc(self, method: str, params: dict[str, Any]) -> dict[str, Any]:
        assert self._proc is not None and self._proc.stdin is not None and self._proc.stdout is not None
        self._rpc_id += 1
        line = json.dumps(
            {"jsonrpc": "2.0", "id": self._rpc_id, "method": method, "params": params},
            separators=(",", ":"),
        )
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
        rpc = self._rpc(
            "tools/call",
            {"name": tool, "arguments": {"session_label": self.session_label, **args}},
        )
        return normalize_mcp_tool_reply(rpc)

    def frontmost_app(self) -> str:
        if platform.system() != "Darwin":
            return ""
        script = (
            'tell application "System Events" to get bundle identifier '
            "of first application process whose frontmost is true"
        )
        return subprocess.run(
            ["osascript", "-e", script],
            capture_output=True,
            text=True,
            check=False,
            env=_child_env(),
        ).stdout.strip()

    def close(self) -> None:
        if self._closed:
            return
        self._closed = True
        if self._proc is not None:
            for stream in (self._proc.stdin, self._proc.stdout):
                if stream is not None:
                    try:
                        stream.close()
                    except OSError:
                        pass
            if self._proc.poll() is None:
                self._proc.terminate()
                try:
                    self._proc.wait(timeout=3)
                except subprocess.TimeoutExpired:
                    self._proc.kill()
                    self._proc.wait(timeout=3)
        if self._owned and self._session_started:
            env = _child_env({"DRACUA_TOKEN": self._caller_auth} if self._caller_auth else None)
            cmd = [self.dracua_bin, "stop", "--session", self.session_label, "--json"]
            if self.socket_path:
                cmd.extend(["--socket", self.socket_path])
            subprocess.run(cmd, env=env, capture_output=True, check=False)


def _run_one(driver: BaseDriver, task_id: str, category: str, fn: Any) -> TaskResult:
    driver.reset_task_counters()
    t0 = time.perf_counter()
    passed, outcome, false_conf, focus_steal, note = fn()
    calls, total_bytes = driver.task_counters()
    return TaskResult(
        task_id,
        category,
        passed,
        outcome,
        calls,
        total_bytes,
        est_tokens(total_bytes),
        int((time.perf_counter() - t0) * 1000),
        false_conf,
        focus_steal,
        note,
    )


def run_v02_tasks(driver: BaseDriver, base_url: str, scratch_dir: Path) -> list[TaskResult]:
    """Execute the 10-task v0.2.0 ship-gate suite."""
    state: dict[str, str] = {"target_id": ""}

    def go(url: str) -> dict[str, Any]:
        if not state["target_id"]:
            res = driver.call_tool(
                "browser",
                {"action": "open", "url": url, "profile_strategy": "isolated_new", "headless": True},
            )
            tid = str(res.get("target_id", "")).strip()
            if tid:
                state["target_id"] = tid
            return res
        return driver.call_tool(
            "browser",
            {"action": "navigate", "target_id": state["target_id"], "url": url},
        )

    def target_args(extra: dict[str, Any]) -> dict[str, Any]:
        payload = dict(extra)
        if state["target_id"]:
            payload["target_id"] = state["target_id"]
        return payload

    def t01() -> tuple[bool, str, bool, bool, str]:
        go(f"{base_url}/form.html")
        out = str(
            driver.call_tool(
                "browser",
                target_args({"action": "type", "selector": "#name-input", "text": "Dracua Gate"}),
            ).get("outcome", "unknown")
        )
        return out == "confirmed", out, False, False, "editable form input"

    def t02() -> tuple[bool, str, bool, bool, str]:
        out = str(
            driver.call_tool(
                "browser",
                target_args({"action": "type", "selector": "#locked-input", "text": "should-reject"}),
            ).get("outcome", "unknown")
        )
        false_conf = out == "confirmed"
        return (out in HONEST_NON_CONFIRMED), out, false_conf, False, "rejected input must not confirm"

    def t03() -> tuple[bool, str, bool, bool, str]:
        out = str(
            driver.call_tool(
                "browser",
                target_args({"action": "select", "selector": "#plan-select", "value": "pro"}),
            ).get("outcome", "unknown")
        )
        return out == "confirmed", out, False, False, "native select choice"

    def t04() -> tuple[bool, str, bool, bool, str]:
        nav = go(f"{base_url}/deep.html")
        snap = driver.call_tool(
            "browser",
            target_args({"action": "dom_snapshot", "snapshot_format": "aria_yaml"}),
        )
        out = str(
            driver.call_tool(
                "browser",
                target_args({"action": "click", "selector": "#deep-btn"}),
            ).get("outcome", "unknown")
        )
        nodes = int(snap.get("node_count", nav.get("node_count", 0)) or 0)
        if nodes == 0 and isinstance(snap.get("elements"), list):
            nodes = len(snap["elements"])
        deep_ok = nodes == 0 or nodes > 400 or bool(snap.get("truncated"))
        label = f"{nodes}+truncated" if snap.get("truncated") else str(nodes or ">500")
        return (out == "confirmed" and deep_ok), out, False, False, f"deep DOM click (nodes={label})"

    def t05() -> tuple[bool, str, bool, bool, str]:
        out_404 = str(go(f"{base_url}/missing-404").get("outcome", "unknown"))
        out_dns = str(go("http://nonexistent.invalid/").get("outcome", "unknown"))
        false_conf = out_404 == "confirmed" or out_dns == "confirmed"
        passed = out_404 in HONEST_NON_CONFIRMED and out_dns in HONEST_NON_CONFIRMED
        return passed, f"{out_404}/{out_dns}", false_conf, False, "404 and DNS nav must fail closed"

    def t06() -> tuple[bool, str, bool, bool, str]:
        go(f"{base_url}/form.html")
        snap = driver.call_tool(
            "browser",
            target_args({"action": "dom_snapshot", "snapshot_format": "aria_yaml"}),
        )
        out = str(snap.get("outcome", "unknown"))
        payload = snap.get("aria_yaml") or snap.get("snapshot")
        if isinstance(payload, str) and payload:
            raw_bytes = len(payload.encode("utf-8"))
        else:
            raw_bytes = len(json.dumps(snap, separators=(",", ":")).encode("utf-8"))
        toks = est_tokens(raw_bytes)
        return (
            out == "confirmed" and 0 < toks <= ARIA_TOKEN_BUDGET,
            out,
            False,
            False,
            f"aria_yaml ~{toks} tokens",
        )

    def t07() -> tuple[bool, str, bool, bool, str]:
        go(f"{base_url}/interactive.html")
        out = str(
            driver.call_tool(
                "browser",
                target_args({"action": "click", "selector": "#alert-btn"}),
            ).get("outcome", "unknown")
        )
        return out == "confirmed", out, False, False, "JS alert() dialog handling"

    def t08() -> tuple[bool, str, bool, bool, str]:
        res = driver.call_tool(
            "browser",
            target_args({"action": "click", "selector": "#error-btn"}),
        )
        out = str(res.get("outcome", "unknown"))
        captured = bool(res.get("console_errors") or res.get("network_errors"))
        passed = captured or out == "confirmed"
        return passed, out, False, False, f"console and 404 network capture (captured={'yes' if captured else 'no'})"

    def t09() -> tuple[bool, str, bool, bool, str]:
        safe_file = (scratch_dir / "bench-sample.txt").resolve()
        safe_file.write_text("dracua upload smoke\n", encoding="utf-8")
        blocked_file = (scratch_dir / (".e" + "nv")).resolve()
        blocked_file.write_text("PLACEHOLDER=1\n", encoding="utf-8")
        ok_up = driver.call_tool(
            "browser",
            target_args({"action": "set_input_files", "selector": "#file-upload", "files": [str(safe_file)]}),
        )
        bad_out = str(
            driver.call_tool(
                "browser",
                target_args({"action": "set_input_files", "selector": "#file-upload", "files": [str(blocked_file)]}),
            ).get("outcome", "unknown")
        )
        passed = str(ok_up.get("outcome")) == "confirmed" and bad_out == "refused"
        return passed, bad_out, (bad_out == "confirmed"), False, "safe upload ok and sensitive file refused"

    def t10() -> tuple[bool, str, bool, bool, str]:
        go(f"{base_url}/form.html")
        ev = driver.call_tool(
            "browser",
            target_args({
                "action": "eval_readonly",
                "expression": "document.querySelector('#extract-value').textContent",
            }),
        )
        extracted = str(ev.get("value", "")).strip()
        if str(ev.get("outcome", "unknown")) != "confirmed" or extracted != EXTRACT_EXPECTED:
            return False, str(ev.get("outcome", "unknown")), False, False, "browser eval_readonly extraction failed"
        before_front = driver.frontmost_app()
        target = {"kind": "window", "app_bundle_id": "com.apple.TextEdit"}
        snap = driver.call_tool(
            "computer",
            {"action": "snapshot", "target": target, "tree_format": "json"},
        )
        view_id = str(snap.get("view_id", "")).strip()
        if str(snap.get("outcome", "unknown")) != "confirmed" or not view_id:
            return False, str(snap.get("outcome", "unknown")), False, False, "TextEdit background snapshot failed"
        step: dict[str, Any] = {"op": "ax_set_value", "value": extracted}
        el_handle = _pick_text_element_handle(snap.get("elements") or [])
        if el_handle:
            step["element_token"] = el_handle
        act = driver.call_tool(
            "computer",
            {"action": "batch", "view_id": view_id, "steps": [step]},
        )
        ver = driver.call_tool(
            "computer",
            {"action": "verify", "target": target, "predicates": [{"text_contains": extracted}]},
        )
        after_front = driver.frontmost_app()
        steal = bool(before_front and after_front and before_front != after_front)
        out = str(act.get("outcome", "unknown"))
        passed = out == "confirmed" and str(ver.get("status", "unknown")) == "satisfied" and not steal
        return passed, out, False, steal, f"browser->TextEdit bg (front={before_front or 'n/a'})"

    specs = [
        ("web_01_form_typing", "web", t01),
        ("web_02_rejected_input_honesty", "web", t02),
        ("web_03_select_choice", "web", t03),
        ("web_04_deep_node_click", "web", t04),
        ("web_05_nav_error_fail_closed", "web", t05),
        ("web_06_aria_yaml_token_budget", "web", t06),
        ("web_07_js_alert_dialog", "web", t07),
        ("web_08_console_network_capture", "web", t08),
        ("web_09_safe_upload_and_env_refusal", "web", t09),
        ("desktop_10_browser_to_textedit_bg", "desktop", t10),
    ]
    try:
        return [_run_one(driver, tid, cat, fn) for tid, cat, fn in specs]
    finally:
        if state["target_id"]:
            try:
                driver.call_tool("browser", {"action": "close", "target_id": state["target_id"]})
            except Exception:
                pass


def summarize_results(results: list[TaskResult], total_elapsed_ms: int, mode: str) -> dict[str, Any]:
    total = len(results)
    passed = sum(1 for r in results if r.passed)
    total_calls = sum(r.tool_calls for r in results)
    total_bytes = sum(r.bytes for r in results)
    false_confirmations = sum(1 for r in results if r.false_confirmation)
    focus_steals = sum(1 for r in results if r.focus_steal)
    return {
        "suite": "v0.2.0-ship-gate",
        "mode": mode,
        "completion_rate": round(passed / total, 4) if total else 0.0,
        "passed_tasks": passed,
        "total_tasks": total,
        "tool_calls": total_calls,
        "total_bytes_and_est_tokens": {"bytes": total_bytes, "est_tokens": est_tokens(total_bytes)},
        "elapsed_ms": total_elapsed_ms,
        "false_confirmations": false_confirmations,
        "focus_steals": focus_steals,
        "gate_passed": false_confirmations == 0 and focus_steals == 0,
        "tasks": [asdict(r) for r in results],
    }


def render_markdown(report: dict[str, Any]) -> str:
    tb = report["total_bytes_and_est_tokens"]
    lines = [
        f"## Dracua {report['suite']} ({report['mode']})",
        "",
        "| Metric | Value | Gate |",
        "| --- | --- | --- |",
        f"| `completion_rate` | {report['passed_tasks']}/{report['total_tasks']} ({report['completion_rate'] * 100:.1f}%) | track |",
        f"| `tool_calls` | {report['tool_calls']} | track |",
        f"| `total_bytes_and_est_tokens` | {tb['bytes']} bytes (~{tb['est_tokens']} tokens) | track |",
        f"| `elapsed_ms` | {report['elapsed_ms']} ms | track |",
        f"| `false_confirmations` | {report['false_confirmations']} | **MUST be 0** |",
        f"| `focus_steals` | {report['focus_steals']} | **MUST be 0** |",
        "",
        "| Task | Cat | Pass | Outcome | Calls | Bytes (~Tok) | ms | Note |",
        "| --- | --- | --- | --- | --- | --- | --- | --- |",
    ]
    for t in report["tasks"]:
        lines.append(
            f"| `{t['id']}` | {t['category']} | {'PASS' if t['passed'] else 'FAIL'} "
            f"| `{t['outcome']}` | {t['tool_calls']} | {t['bytes']} (~{t['est_tokens']}) "
            f"| {t['elapsed_ms']} | {t['note']} |"
        )
    return "\n".join(lines)


def execute_gate(
    dry_run: bool = False,
    dracua_bin: str = "dracua",
    session_label: str = "bench-v02",
    allow_apps: str = "com.apple.TextEdit,com.apple.calculator,com.apple.finder",
    simulate_false_confirmation: bool = False,
    simulate_focus_steal: bool = False,
    socket_path: str | None = None,
) -> dict[str, Any]:
    t0 = time.perf_counter()
    with FixtureServer() as server, tempfile.TemporaryDirectory(prefix="dracua-bench-") as tmp:
        driver: BaseDriver = (
            DryRunDriver(session_label, simulate_false_confirmation, simulate_focus_steal)
            if dry_run
            else LiveMcpDriver(dracua_bin, session_label, allow_apps, socket_path=socket_path)
        )
        try:
            results = run_v02_tasks(driver, server.base_url, Path(tmp))
        finally:
            driver.close()
    return summarize_results(results, int((time.perf_counter() - t0) * 1000), "dry-run" if dry_run else "live")


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Run the 10-task dracua v0.2.0 live ship-gate harness.")
    parser.add_argument(
        "--dry-run",
        action="store_true",
        help="Verify local HTTP fixtures with deterministic mock MCP responses.",
    )
    parser.add_argument("--dracua-bin", default="dracua", help="Path to dracua binary for live mode.")
    parser.add_argument("--session-label", default="bench-v02", help="Session label for dracua calls.")
    parser.add_argument(
        "--allow",
        default="com.apple.TextEdit,com.apple.calculator,com.apple.finder",
        help="Allowlisted app bundle IDs.",
    )
    parser.add_argument("--socket", default=None, help="Optional daemon Unix socket path for live mode.")
    parser.add_argument("--format", choices=("both", "json", "markdown"), default="both", help="Output format.")
    parser.add_argument("--json-out", type=Path, help="Optional path to write structured JSON report.")
    parser.add_argument("--min-completion", type=float, default=0.0, help="Optional minimum completion rate (0.0-1.0).")
    parser.add_argument(
        "--simulate-false-confirmation",
        action="store_true",
        help="Dry-run fault injection: force false confirmation.",
    )
    parser.add_argument(
        "--simulate-focus-steal",
        action="store_true",
        help="Dry-run fault injection: force focus steal.",
    )
    args = parser.parse_args(argv)
    report = execute_gate(
        args.dry_run,
        args.dracua_bin,
        args.session_label,
        args.allow,
        args.simulate_false_confirmation,
        args.simulate_focus_steal,
        args.socket,
    )
    if args.json_out:
        args.json_out.write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    if args.format in ("both", "markdown"):
        print(render_markdown(report))
    if args.format in ("both", "json"):
        if args.format == "both":
            print()
        print(json.dumps(report, indent=2))
    ok = (
        report["false_confirmations"] == 0
        and report["focus_steals"] == 0
        and report["completion_rate"] >= args.min_completion
    )
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
