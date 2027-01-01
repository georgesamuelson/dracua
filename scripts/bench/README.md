# Dracua Benchmark and Ship-Gate Harness

This directory holds Dracua's repeatable, zero-dependency Python 3 benchmark harness and local HTML fixtures (`127.0.0.1`, stdlib `http.server`) for the `v0.2.0` macOS ship gate (`Refs #356`). This 10-task script is the `v0.2.0` macOS ship gate rather than the full `v0.2.1` 3-OS (20 web and 20 desktop) suite.

> **Verification status:** Live macOS and Chrome execution of `run_v02_gate.py` is **`Untested`** in this repository. Only deterministic Tier 1 unit tests and loopback dry-run checks have been executed.

## Local fixtures (`scripts/bench/fixtures/`)

- `form.html`: editable text input, a rejected read-only input whose `input` listener reverts changes, a native `<select>` element, and an extractable badge value (`#extract-value`).
- `deep.html`: a deep DOM page rendered with 520 static nodes by the local server (plus a JavaScript fallback) above `#deep-btn`.
- `interactive.html`: JavaScript `alert()` trigger, console error plus `/missing-404` network error trigger, and a file upload control (`#file-upload`).

## Running the `v0.2.0` 10-task ship gate

Dry-run mode verifies every local loopback HTTP fixture against deterministic mock MCP responses without touching the live desktop, raising OS permission prompts, or making any external network calls:

```bash
PYTHONDONTWRITEBYTECODE=1 python3 -B scripts/bench/run_v02_gate.py --dry-run
```

Live mode drives a local `dracua` binary through `dracua start --mode background --json` and `dracua mcp` against the local HTTP server and a disposable TextEdit scratch window with `background_only: true` (live execution is **`Untested`**):

```bash
PYTHONDONTWRITEBYTECODE=1 python3 -B scripts/bench/run_v02_gate.py --dracua-bin dracua --json-out /tmp/v02-gate.json
```

Pass `--socket <path>` to target a specific daemon Unix socket. By default, the `v0.2.0` gate runs **8 active tasks** and cleanly defers `t07` (`web_07_js_alert_dialog`) and `t08` (`web_08_console_network_capture`) to `v0.2.1` (`#354` parked) without clicking `#alert-btn` or `#error-btn`, so a live browser tab is never wedged by an undismissed `alert()`. Pass `--include-deferred` to run all 10 tasks. `--min-completion` defaults to `1.0` over active tasks so an all-refused or partially failing run fails `gate_passed` and exits non-zero unless the caller explicitly lowers `--min-completion`.

### Network behavior and `#354` task deferral

- **Network:** Dry-run mode makes zero external network calls (it refuses any non-loopback URL in-process). Live mode `t05` (`web_05_nav_error_fail_closed`) navigates to `http://nonexistent.invalid/`, which performs a DNS lookup for RFC 2606 `.invalid` to verify fail-closed DNS error handling.
- **Default `v0.2.0` active vs. deferred tasks:** `t01` through `t06`, `t09`, and `t10` are active by default (`8` active tasks). `t09` (`web_09_safe_upload_and_env_refusal`) navigates explicitly to `/interactive.html` before calling `browser.set_input_files`. `t07` (`web_07_js_alert_dialog`) and `t08` (`web_08_console_network_capture`) are deferred to `v0.2.1` while `#354` (`browser.dialog`, `browser.console`, and `browser.network`) is parked; they report `DEFERRED` (`outcome: "deferred_v021"`, `0` tool calls, `0` bytes, and `passed: false`) unless `--include-deferred` is passed.

### Disposable TextEdit scratch-file guard (`t10`)

Task 10 (`desktop_10_browser_to_textedit_bg`) never writes to a pre-existing user document:

1. Measures the frontmost application before any desktop step; if unmeasured, it aborts immediately (`focus_unmeasured: 1`).
2. Lists pre-existing `com.apple.TextEdit` windows via `apps.windows`.
3. Writes a unique temporary file seeded with `DRACUA-BENCH-SCRATCH-EMPTY` and opens it in the background (`/usr/bin/open -g -b com.apple.TextEdit <path>` on macOS).
4. Polls `apps.windows` for a new `window_id` not in the pre-existing set whose `window_title` contains the scratch file stem, then pins that exact `window_id` (and `pid` when available) for both `computer.snapshot` and `computer.verify`.
5. Verifies the snapshot `window_id` matches and requires an editable text element (`AXTextArea`, `AXTextField`, `textarea`, or `textbox`) whose current value equals `DRACUA-BENCH-SCRATCH-EMPTY` before issuing `computer.batch` (`ax_set_value`).
6. Measures the frontmost application again before best-effort `apps.close_window` cleanup in `finally:`.

### Metrics and hard gates

Every run emits a Markdown summary table and a structured JSON payload recording:

- `completion_rate`: fraction of active tasks passing (`passed_tasks / active_tasks`, excluding deferred tasks; `active_tasks` and `deferred_tasks` are recorded alongside `total_tasks`, and deferred tasks are never counted as passed). **Default gate: `active_tasks > 0` and `completion_rate >= 1.0`** (overridable via `--min-completion`).
- `tool_calls`: total MCP `tools/call` invocations across all tasks.
- `total_bytes_and_est_tokens`: total UTF-8 JSON-RPC request and response bytes plus estimated tokens (`ceil(bytes / 4)`).
- `elapsed_ms`: total wall-clock duration in milliseconds.
- `false_confirmations`: count of rejected inputs, 404 or DNS navigations, blocked sensitive uploads, or unverified desktop writes that falsely returned `confirmed`. **Hard gate: MUST be `0`.**
- `focus_steals`: count of background desktop steps that changed the frontmost application. **Hard gate: MUST be `0`.**
- `focus_unmeasured`: count of desktop steps where the frontmost application could not be measured before or after the step. **Hard gate: MUST be `0`.**

The harness exits non-zero whenever `false_confirmations > 0`, `focus_steals > 0`, `focus_unmeasured > 0`, or `completion_rate < --min-completion`.

## Expanding to the `v0.2.1` 3-OS suite (20 web + 20 desktop)

For `v0.2.1`, expand `run_v02_tasks` into paired platform profiles while keeping the same local fixture server, metric schema, and zero-tolerance gates:

1. **20 web tasks**: add multi-tab switching, Shadow DOM and iframe inputs, dynamic SPA waits, pagination, form validation, download checks, and an authenticated isolated-profile handoff flow.
2. **20 desktop tasks per OS**: add macOS (TextEdit, Calculator, and Finder), Windows (Notepad, Calculator, and File Explorer), and Linux (GTK editor, Calculator, and file manager) background accessibility, verification, and browser-to-desktop handoff tasks.

## Unit tests

```bash
PYTHONDONTWRITEBYTECODE=1 python3 -B -m unittest scripts/bench/test_harness.py
```
