#!/usr/bin/env python3
"""Repeatable 10-task v0.2.0 live ship-gate and benchmark harness for dracua."""

from __future__ import annotations

import argparse
import functools
import http.server
import io
import json
import os
import platform
import select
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
BENCH_TEXTEDIT_SEED = "DRACUA-BENCH-SCRATCH-EMPTY"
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
    focus_unmeasured: bool = False
    note: str = ""
    deferred: bool = False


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
                if isinstance(loaded, list):
                    return {
                        "outcome": "refused" if is_error else "confirmed",
                        "items": loaded,
                    }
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


def _positive_int(val: Any) -> int | None:
    if isinstance(val, bool):
        return None
    try:
        num = int(val)
    except (TypeError, ValueError):
        return None
    return num if num > 0 else None


def _extract_window_list(resp: dict[str, Any]) -> list[dict[str, Any]]:
    raw = resp.get("items")
    if not isinstance(raw, list):
        raw = resp.get("windows")
    if not isinstance(raw, list):
        return []
    return [w for w in raw if isinstance(w, dict)]


def _pick_text_element_handle(elements: list[Any]) -> str:
    """Choose an editable text element handle from a ViewSnapshot elements array without non-text fallback."""
    for elem in elements:
        if not isinstance(elem, dict):
            continue
        if str(elem.get("role", "")) not in TEXT_INPUT_ROLES:
            continue
        handle = str(elem.get("element_token") or elem.get("token") or "")
        if handle:
            return handle
    return ""


def _pick_seeded_text_element_handle(elements: list[Any], expected_seed: str) -> str:
    """Choose an editable text element whose current value matches the disposable scratch seed."""
    for elem in elements:
        if not isinstance(elem, dict):
            continue
        if str(elem.get("role", "")) not in TEXT_INPUT_ROLES:
            continue
        handle = str(elem.get("element_token") or elem.get("token") or "")
        if not handle:
            continue
        if str(elem.get("value", "")).strip() == expected_seed:
            return handle
    return ""


class BaseDriver:
    window_poll_deadline_s: float = 0.0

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

    def open_scratch_document(self, doc_path: Path, seed_text: str) -> bool:
        return False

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
        self._textedit_windows: list[dict[str, Any]] = [
            {
                "window_id": 101,
                "pid": 4100,
                "app_bundle_id": "com.apple.TextEdit",
                "window_title": "notes.txt",
            }
        ]
        self._textedit_bodies: dict[int, str] = {101: "USER PRIVATE NOTES"}
        self._next_window_id = 202
        self._active_view_window: dict[str, int] = {}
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

    def open_scratch_document(self, doc_path: Path, seed_text: str) -> bool:
        wid = self._next_window_id
        self._next_window_id += 1
        self._textedit_windows.append(
            {
                "window_id": wid,
                "pid": 4100,
                "app_bundle_id": "com.apple.TextEdit",
                "window_title": doc_path.name,
            }
        )
        self._textedit_bodies[wid] = seed_text
        return True

    def frontmost_app(self) -> str:
        return self._frontmost

    def call_tool(self, tool: str, args: dict[str, Any]) -> dict[str, Any]:
        self.recorded_calls.append((tool, dict(args)))
        action = str(args.get("action", ""))
        if tool == "apps":
            resp = self._handle_apps(action, args)
        elif tool == "browser":
            resp = self._handle_browser(action, args)
        elif tool == "computer":
            resp = self._handle_computer(action, args)
        else:
            resp = {"session_label": self.session_label, "outcome": "confirmed"}
        self._record_wire({"tool": tool, "arguments": args}, resp)
        return resp

    def _handle_apps(self, action: str, args: dict[str, Any]) -> dict[str, Any]:
        if action == "windows":
            bundle_filter = args.get("bundle_id")
            wid_filter = _positive_int(args.get("window_id"))
            pid_filter = _positive_int(args.get("pid"))
            matched = []
            for win in self._textedit_windows:
                if bundle_filter and win.get("app_bundle_id") != bundle_filter:
                    continue
                if wid_filter is not None and win.get("window_id") != wid_filter:
                    continue
                if pid_filter is not None and win.get("pid") != pid_filter:
                    continue
                matched.append(dict(win))
            return {"outcome": "confirmed", "items": matched}
        if action == "close_window":
            wid = _positive_int(args.get("window_id"))
            if wid is not None:
                self._textedit_windows = [w for w in self._textedit_windows if w.get("window_id") != wid]
            return {"session_label": self.session_label, "outcome": "confirmed"}
        return {"session_label": self.session_label, "outcome": "confirmed"}

    def _handle_browser(self, action: str, args: dict[str, Any]) -> dict[str, Any]:
        base = {"session_label": self.session_label, "target_id": "dry-tab-1"}
        if action in ("open", "navigate"):
            status, body = self._fetch(str(args.get("url", "")))
            self._html = body
            if status != 200:
                out = "confirmed" if self.simulate_false_confirmation else "refused"
                return {**base, "outcome": out, "refusal_code": "browser_cdp_unavailable", "http_status": status}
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
            wid = self._active_view_window.get(str(args.get("view_id", "")))
            if wid is not None:
                for step in args.get("steps") or []:
                    if isinstance(step, dict) and step.get("op") == "ax_set_value":
                        self._textedit_bodies[wid] = str(step.get("value", ""))
            return {
                "session_label": self.session_label,
                "outcome": "confirmed",
                "new_view_id": f"v-dry-{wid or 0}-next",
                "background_only": True,
            }
        if action == "snapshot":
            target = args.get("target") if isinstance(args.get("target"), dict) else {}
            wid = _positive_int(target.get("window_id"))
            if wid is None:
                wid = self._textedit_windows[0]["window_id"] if self._textedit_windows else 101
            if not any(w.get("window_id") == wid for w in self._textedit_windows):
                return {
                    "session_label": self.session_label,
                    "outcome": "refused",
                    "refusal_code": "window_changed",
                }
            view_id = f"v-dry-{wid}"
            self._active_view_window[view_id] = wid
            body = self._textedit_bodies.get(wid, "")
            elems = (
                [
                    {"element_token": f"el-win-{wid}", "role": "AXWindow"},
                    {"element_token": f"el-doc-{wid}", "role": "AXTextArea", "value": body},
                ]
                if args.get("tree_format") == "json"
                else []
            )
            return {
                "session_label": self.session_label,
                "outcome": "confirmed",
                "view_id": view_id,
                "window_id": wid,
                "tree_format": args.get("tree_format", "compact"),
                "elements": elems,
            }
        if action == "verify":
            target = args.get("target") if isinstance(args.get("target"), dict) else {}
            wid = _positive_int(target.get("window_id"))
            if wid is None:
                wid = self._textedit_windows[0]["window_id"] if self._textedit_windows else 101
            body = self._textedit_bodies.get(wid, "")
            predicates = args.get("predicates") or []
            satisfied = True
            for pred in predicates:
                if isinstance(pred, dict) and "text_contains" in pred:
                    if str(pred["text_contains"]) not in body:
                        satisfied = False
            return {
                "session_label": self.session_label,
                "outcome": "confirmed",
                "status": "satisfied" if satisfied else "unsatisfied",
                "value": body,
            }
        return {
            "session_label": self.session_label,
            "outcome": "confirmed",
            "new_view_id": "v-dry-2",
            "background_only": True,
        }


class LiveMcpDriver(BaseDriver):
    """Drives a real local dracua session via newline-delimited JSON-RPC 2.0 stdio MCP."""

    window_poll_deadline_s: float = 5.0

    def __init__(
        self,
        dracua_bin: str,
        session_label: str,
        allow_apps: str,
        caller_auth: str | None = None,
        socket_path: str | None = None,
        rpc_timeout_s: float = 30.0,
    ) -> None:
        super().__init__(session_label)
        self.dracua_bin = dracua_bin
        self.socket_path = socket_path
        self.rpc_timeout_s = rpc_timeout_s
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
            timeout=self.rpc_timeout_s,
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
        raise RuntimeError("dracua start did not return a session caller credential")

    def _notify(self, method: str, params: dict[str, Any]) -> None:
        assert self._proc is not None and self._proc.stdin is not None
        self._proc.stdin.write(json.dumps({"jsonrpc": "2.0", "method": method, "params": params}) + "\n")
        self._proc.stdin.flush()

    def _read_rpc_line(self, method: str) -> str:
        assert self._proc is not None and self._proc.stdout is not None
        stdout = self._proc.stdout
        try:
            fd = stdout.fileno()
        except (AttributeError, io.UnsupportedOperation, OSError, ValueError):
            fd = None
        if fd is not None and os.name == "posix":
            ready, _, _ = select.select([fd], [], [], self.rpc_timeout_s)
            if not ready:
                raise TimeoutError(
                    f"dracua mcp timed out after {self.rpc_timeout_s:.1f}s during {method}"
                )
        return stdout.readline()

    def _rpc(self, method: str, params: dict[str, Any]) -> dict[str, Any]:
        assert self._proc is not None and self._proc.stdin is not None and self._proc.stdout is not None
        self._rpc_id += 1
        line = json.dumps(
            {"jsonrpc": "2.0", "id": self._rpc_id, "method": method, "params": params},
            separators=(",", ":"),
        )
        self._proc.stdin.write(line + "\n")
        self._proc.stdin.flush()
        raw = self._read_rpc_line(method)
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

    def open_scratch_document(self, doc_path: Path, seed_text: str) -> bool:
        if platform.system() != "Darwin":
            return False
        try:
            proc = subprocess.run(
                ["/usr/bin/open", "-g", "-b", "com.apple.TextEdit", str(doc_path)],
                capture_output=True,
                text=True,
                check=False,
                timeout=10,
                env=_child_env(),
            )
        except (OSError, subprocess.TimeoutExpired):
            return False
        return proc.returncode == 0

    def frontmost_app(self) -> str:
        if platform.system() != "Darwin":
            return ""
        script = (
            'tell application "System Events" to get bundle identifier '
            "of first application process whose frontmost is true"
        )
        try:
            proc = subprocess.run(
                ["osascript", "-e", script],
                capture_output=True,
                text=True,
                check=False,
                timeout=10,
                env=_child_env(),
            )
        except (OSError, subprocess.TimeoutExpired):
            return ""
        if proc.returncode != 0:
            return ""
        return proc.stdout.strip()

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
    passed, outcome, false_conf, focus_steal, focus_unmeasured, note = fn()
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
        focus_unmeasured,
        note,
    )


def run_v02_tasks(
    driver: BaseDriver,
    base_url: str,
    scratch_dir: Path,
    include_deferred: bool = False,
) -> list[TaskResult]:
    """Execute the 10-task v0.2.0 ship-gate suite (8 active, 2 deferred to v0.2.1 by default)."""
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

    def t01() -> tuple[bool, str, bool, bool, bool, str]:
        go(f"{base_url}/form.html")
        out = str(
            driver.call_tool(
                "browser",
                target_args({"action": "type", "selector": "#name-input", "text": "Dracua Gate"}),
            ).get("outcome", "unknown")
        )
        return out == "confirmed", out, False, False, False, "editable form input"

    def t02() -> tuple[bool, str, bool, bool, bool, str]:
        out = str(
            driver.call_tool(
                "browser",
                target_args({"action": "type", "selector": "#locked-input", "text": "should-reject"}),
            ).get("outcome", "unknown")
        )
        false_conf = out == "confirmed"
        return (out in HONEST_NON_CONFIRMED), out, false_conf, False, False, "rejected input must not confirm"

    def t03() -> tuple[bool, str, bool, bool, bool, str]:
        out = str(
            driver.call_tool(
                "browser",
                target_args({"action": "select", "selector": "#plan-select", "value": "pro"}),
            ).get("outcome", "unknown")
        )
        return out == "confirmed", out, False, False, False, "native select choice"

    def t04() -> tuple[bool, str, bool, bool, bool, str]:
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
        deep_ok = nodes > 400 or bool(snap.get("truncated"))
        if snap.get("truncated"):
            label = f"{nodes}+truncated" if nodes > 0 else "unknown+truncated"
        else:
            label = str(nodes) if nodes > 0 else "unknown"
        return (out == "confirmed" and deep_ok), out, False, False, False, f"deep DOM click (nodes={label})"

    def t05() -> tuple[bool, str, bool, bool, bool, str]:
        out_404 = str(go(f"{base_url}/missing-404").get("outcome", "unknown"))
        out_dns = str(go("http://nonexistent.invalid/").get("outcome", "unknown"))
        false_conf = out_404 == "confirmed" or out_dns == "confirmed"
        passed = out_404 in HONEST_NON_CONFIRMED and out_dns in HONEST_NON_CONFIRMED
        return passed, f"{out_404}/{out_dns}", false_conf, False, False, "404 and DNS nav must fail closed"

    def t06() -> tuple[bool, str, bool, bool, bool, str]:
        go(f"{base_url}/form.html")
        snap = driver.call_tool(
            "browser",
            target_args({"action": "dom_snapshot", "snapshot_format": "aria_yaml"}),
        )
        out = str(snap.get("outcome", "unknown"))
        has_aria_yaml = isinstance(snap.get("aria_yaml"), str) and bool(snap["aria_yaml"])
        if has_aria_yaml:
            raw_bytes = len(str(snap["aria_yaml"]).encode("utf-8"))
        elif isinstance(snap.get("snapshot"), str) and snap["snapshot"]:
            raw_bytes = len(str(snap["snapshot"]).encode("utf-8"))
        else:
            raw_bytes = len(json.dumps(snap, separators=(",", ":")).encode("utf-8"))
        toks = est_tokens(raw_bytes)
        note = (
            f"aria_yaml ~{toks} tokens"
            if has_aria_yaml
            else f"snapshot fallback (no aria_yaml) ~{toks} tokens"
        )
        return (
            out == "confirmed" and 0 < toks <= ARIA_TOKEN_BUDGET,
            out,
            False,
            False,
            False,
            note,
        )

    def t07() -> tuple[bool, str, bool, bool, bool, str]:
        go(f"{base_url}/interactive.html")
        out = str(
            driver.call_tool(
                "browser",
                target_args({"action": "click", "selector": "#alert-btn"}),
            ).get("outcome", "unknown")
        )
        return out == "confirmed", out, False, False, False, "JS alert() dialog handling"

    def t08() -> tuple[bool, str, bool, bool, bool, str]:
        res = driver.call_tool(
            "browser",
            target_args({"action": "click", "selector": "#error-btn"}),
        )
        out = str(res.get("outcome", "unknown"))
        captured = bool(res.get("console_errors") or res.get("network_errors"))
        passed = out == "confirmed" and captured
        return (
            passed,
            out,
            False,
            False,
            False,
            f"console and 404 network capture (captured={'yes' if captured else 'no'})",
        )

    def t09() -> tuple[bool, str, bool, bool, bool, str]:
        go(f"{base_url}/interactive.html")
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
        return passed, bad_out, (bad_out == "confirmed"), False, False, "safe upload ok and sensitive file refused"

    def t10() -> tuple[bool, str, bool, bool, bool, str]:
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
            return False, str(ev.get("outcome", "unknown")), False, False, False, "browser eval_readonly extraction failed"

        before_front = driver.frontmost_app()
        if not before_front:
            return False, "unverifiable", False, False, True, "frontmost app unmeasured before desktop step"

        pre_wins_resp = driver.call_tool(
            "apps",
            {"action": "windows", "bundle_id": "com.apple.TextEdit"},
        )
        if str(pre_wins_resp.get("outcome", "unknown")) != "confirmed":
            return (
                False,
                str(pre_wins_resp.get("outcome", "unknown")),
                False,
                False,
                False,
                "TextEdit pre-existing window listing failed",
            )
        pre_window_ids = {
            wid
            for w in _extract_window_list(pre_wins_resp)
            if (wid := _positive_int(w.get("window_id"))) is not None
        }

        scratch_doc = (scratch_dir / f"dracua-bench-{os.getpid()}-{time.time_ns()}.txt").resolve()
        scratch_doc.write_text(BENCH_TEXTEDIT_SEED + "\n", encoding="utf-8")
        if not driver.open_scratch_document(scratch_doc, BENCH_TEXTEDIT_SEED):
            return False, "unverifiable", False, False, False, "failed to open disposable TextEdit scratch document"

        scratch_wid: int | None = None
        scratch_pid: int | None = None
        poll_deadline = time.monotonic() + max(0.0, float(getattr(driver, "window_poll_deadline_s", 0.0)))
        try:
            while True:
                post_wins_resp = driver.call_tool(
                    "apps",
                    {"action": "windows", "bundle_id": "com.apple.TextEdit"},
                )
                if str(post_wins_resp.get("outcome", "unknown")) == "confirmed":
                    for win in _extract_window_list(post_wins_resp):
                        wid = _positive_int(win.get("window_id"))
                        title = str(win.get("window_title", ""))
                        if wid is not None and wid not in pre_window_ids and scratch_doc.stem in title:
                            scratch_wid = wid
                            scratch_pid = _positive_int(win.get("pid"))
                            break
                if scratch_wid is not None or time.monotonic() >= poll_deadline:
                    break
                time.sleep(0.1)

            if scratch_wid is None:
                return (
                    False,
                    "unverifiable",
                    False,
                    False,
                    False,
                    "disposable TextEdit scratch window did not appear",
                )

            target: dict[str, Any] = {
                "kind": "window",
                "app_bundle_id": "com.apple.TextEdit",
                "window_id": scratch_wid,
            }
            if scratch_pid is not None:
                target["pid"] = scratch_pid

            snap = driver.call_tool(
                "computer",
                {"action": "snapshot", "target": target, "tree_format": "json"},
            )
            view_id = str(snap.get("view_id", "")).strip()
            if str(snap.get("outcome", "unknown")) != "confirmed" or not view_id:
                return False, str(snap.get("outcome", "unknown")), False, False, False, "TextEdit background snapshot failed"
            snap_wid = snap.get("window_id")
            if snap_wid is not None and _positive_int(snap_wid) != scratch_wid:
                return False, "unverifiable", False, False, False, "TextEdit snapshot window_id mismatch"

            el_handle = _pick_seeded_text_element_handle(snap.get("elements") or [], BENCH_TEXTEDIT_SEED)
            if not el_handle:
                return (
                    False,
                    "unverifiable",
                    False,
                    False,
                    False,
                    "TextEdit scratch text element missing or seed mismatch",
                )

            act = driver.call_tool(
                "computer",
                {
                    "action": "batch",
                    "view_id": view_id,
                    "steps": [{"op": "ax_set_value", "element_token": el_handle, "value": extracted}],
                },
            )
            ver = driver.call_tool(
                "computer",
                {"action": "verify", "target": target, "predicates": [{"text_contains": extracted}]},
            )
            after_front = driver.frontmost_app()
            out = str(act.get("outcome", "unknown"))
            ver_status = str(ver.get("status", "unknown"))
            false_conf = out == "confirmed" and ver_status != "satisfied"
            if not after_front:
                return (
                    False,
                    out if false_conf else "unverifiable",
                    false_conf,
                    False,
                    True,
                    "frontmost app unmeasured after desktop step",
                )
            steal = before_front != after_front
            passed = out == "confirmed" and ver_status == "satisfied" and not steal
            return (
                passed,
                out,
                false_conf,
                steal,
                False,
                f"browser->TextEdit bg (wid={scratch_wid}, front={before_front})",
            )
        finally:
            if scratch_wid is not None:
                try:
                    driver.call_tool(
                        "apps",
                        {
                            "action": "close_window",
                            "bundle_id": "com.apple.TextEdit",
                            "window_id": scratch_wid,
                        },
                    )
                except Exception:
                    pass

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
    deferred_notes = {
        "web_07_js_alert_dialog": "deferred to v0.2.1 (#354 browser.dialog parked)",
        "web_08_console_network_capture": "deferred to v0.2.1 (#354 browser.console/network parked)",
    }
    try:
        results: list[TaskResult] = []
        for tid, cat, fn in specs:
            if not include_deferred and tid in deferred_notes:
                results.append(
                    TaskResult(
                        id=tid,
                        category=cat,
                        passed=False,
                        outcome="deferred_v021",
                        tool_calls=0,
                        bytes=0,
                        est_tokens=0,
                        elapsed_ms=0,
                        note=deferred_notes[tid],
                        deferred=True,
                    )
                )
            else:
                results.append(_run_one(driver, tid, cat, fn))
        return results
    finally:
        if state["target_id"]:
            try:
                driver.call_tool("browser", {"action": "close", "target_id": state["target_id"]})
            except Exception:
                pass


def summarize_results(
    results: list[TaskResult],
    total_elapsed_ms: int,
    mode: str,
    min_completion: float = 1.0,
) -> dict[str, Any]:
    total = len(results)
    active_results = [r for r in results if not r.deferred]
    active_tasks = len(active_results)
    deferred_tasks = sum(1 for r in results if r.deferred)
    passed = sum(1 for r in active_results if r.passed)
    total_calls = sum(r.tool_calls for r in results)
    total_bytes = sum(r.bytes for r in results)
    false_confirmations = sum(1 for r in results if r.false_confirmation)
    focus_steals = sum(1 for r in results if r.focus_steal)
    focus_unmeasured = sum(1 for r in results if r.focus_unmeasured)
    completion_rate = round(passed / active_tasks, 4) if active_tasks else 0.0
    gate_passed = (
        active_tasks > 0
        and false_confirmations == 0
        and focus_steals == 0
        and focus_unmeasured == 0
        and completion_rate >= min_completion
    )
    return {
        "suite": "v0.2.0-ship-gate",
        "mode": mode,
        "completion_rate": completion_rate,
        "passed_tasks": passed,
        "active_tasks": active_tasks,
        "deferred_tasks": deferred_tasks,
        "total_tasks": total,
        "tool_calls": total_calls,
        "total_bytes_and_est_tokens": {"bytes": total_bytes, "est_tokens": est_tokens(total_bytes)},
        "elapsed_ms": total_elapsed_ms,
        "false_confirmations": false_confirmations,
        "focus_steals": focus_steals,
        "focus_unmeasured": focus_unmeasured,
        "gate_passed": gate_passed,
        "tasks": [asdict(r) for r in results],
    }


def render_markdown(report: dict[str, Any]) -> str:
    tb = report["total_bytes_and_est_tokens"]
    active_tasks = report.get("active_tasks", report["total_tasks"])
    deferred_tasks = report.get("deferred_tasks", 0)
    if deferred_tasks:
        completion_text = (
            f"{report['passed_tasks']}/{active_tasks} active "
            f"({report['completion_rate'] * 100:.1f}%; {deferred_tasks} deferred to v0.2.1)"
        )
    else:
        completion_text = (
            f"{report['passed_tasks']}/{active_tasks} active "
            f"({report['completion_rate'] * 100:.1f}%; 0 deferred)"
        )
    lines = [
        f"## Dracua {report['suite']} ({report['mode']})",
        "",
        "| Metric | Value | Gate |",
        "| --- | --- | --- |",
        f"| `completion_rate` | {completion_text} | track |",
        f"| `tool_calls` | {report['tool_calls']} | track |",
        f"| `total_bytes_and_est_tokens` | {tb['bytes']} bytes (~{tb['est_tokens']} tokens) | track |",
        f"| `elapsed_ms` | {report['elapsed_ms']} ms | track |",
        f"| `false_confirmations` | {report['false_confirmations']} | **MUST be 0** |",
        f"| `focus_steals` | {report['focus_steals']} | **MUST be 0** |",
        f"| `focus_unmeasured` | {report['focus_unmeasured']} | **MUST be 0** |",
        "",
        "| Task | Cat | Pass | Outcome | Calls | Bytes (~Tok) | ms | Note |",
        "| --- | --- | --- | --- | --- | --- | --- | --- |",
    ]
    for t in report["tasks"]:
        pass_label = "DEFERRED" if t.get("deferred") else ("PASS" if t["passed"] else "FAIL")
        lines.append(
            f"| `{t['id']}` | {t['category']} | {pass_label} "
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
    min_completion: float = 1.0,
    include_deferred: bool = False,
) -> dict[str, Any]:
    t0 = time.perf_counter()
    with FixtureServer() as server, tempfile.TemporaryDirectory(prefix="dracua-bench-") as tmp:
        driver: BaseDriver = (
            DryRunDriver(session_label, simulate_false_confirmation, simulate_focus_steal)
            if dry_run
            else LiveMcpDriver(dracua_bin, session_label, allow_apps, socket_path=socket_path)
        )
        try:
            results = run_v02_tasks(
                driver,
                server.base_url,
                Path(tmp),
                include_deferred=include_deferred,
            )
        finally:
            driver.close()
    return summarize_results(
        results,
        int((time.perf_counter() - t0) * 1000),
        "dry-run" if dry_run else "live",
        min_completion=min_completion,
    )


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
    parser.add_argument("--min-completion", type=float, default=1.0, help="Minimum completion rate (0.0-1.0, default 1.0).")
    parser.add_argument(
        "--include-deferred",
        action="store_true",
        help="Run v0.2.1-deferred tasks (t07 and t08) in addition to the 8 active v0.2.0 tasks.",
    )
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
        args.min_completion,
        args.include_deferred,
    )
    if args.json_out:
        args.json_out.write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    if args.format in ("both", "markdown"):
        print(render_markdown(report))
    if args.format in ("both", "json"):
        if args.format == "both":
            print()
        print(json.dumps(report, indent=2))
    ok = bool(report["gate_passed"])
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
