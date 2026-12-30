---
description: Contract-first rules for dracua's MCP tools, daemon RPC, outcomes, tokens, and redaction.
trigger: model_decision
---

# Contract, MCP, and daemon rules

## One contract

`contract/schema.json` defines every request, response, code, and session manifest used by the daemon, the
MCP server, the C ABI (`dracua_abi.h`), SDKs, and the desktop app. Change the schema and its fixtures
first, then the code.

- A valid fixture is named `<Definition>.<case>.json`. An invalid fixture wraps the target payload as
  `{ "expect_fail": { "keyword", "path", "reason" }, "data": ... }` so `schema-check.mjs` proves it fails
  for that exact reason and not by accident.
- Keep contract enums cleanly typed as strings (`DeliveryStatus` is `"delivered"`, `"not_delivered"`, or
  `"unknown"`; `CheckState` is `"unchecked"`, `"checked"`, or `"mixed"`), avoiding mixed boolean and string
  unions across Blood, JSON, and the C ABI.
- Bump `version` on any change. Bump `x-dracua-protocol` when an old client would break.
- The full schema uses draft 2020-12. The MCP server publishes a flattened copy without `$ref`, because
  many clients cannot follow references.

## Three tools

| Tool | Does |
|---|---|
| `apps` | List, launch, inspect windows, and report what each app supports |
| `browser` | Drive a browser through its DevTools channel, in an isolated profile by default |
| `computer` | Snapshot, act, batch, script, verify, and wait on desktop apps |

- Management commands stay in the CLI.
- The whole tool list stays under 18 KB, and each description under 1,800 characters.
- The playbook is served as `skill://dracua/SKILL.md`, with `skill://dracua/action-support.md` beside it.
- `computer` returns text by default. An image comes back only when the tree is too sparse or the caller
  asks for one, and the response says which.

## Outcomes

| Outcome | Earned when | Must carry |
|---|---|---|
| `confirmed` | A fresh, trustworthy read shows the change | `evidence` with `changed: true` and `trustworthy: true` |
| `unverifiable` | Input went out, or may have, and nothing trustworthy can be read | `escalation` |
| `suspected_noop` | Input went out, and two stable reads show no change | `evidence`, `delivery_receipt`, and `escalation` |
| `partial` | A batch did at least one step, then stopped | `completed_steps`, `failed_step_index`, `step_results`, and `escalation` |
| `refused` | Nothing was sent | `refusal_code`, `failure_stage`, and `escalation` |

- `confirmed` is about the action. Whether the user's goal is met is a separate `verify` call that answers
  `satisfied`, `unsatisfied`, or `unknown`. Unknown is never success.
- If the connection drops after sending began, the outcome is `unverifiable`, `delivery_receipt.delivered`
  is `"unknown"`, and `safe_to_retry` is false.
- An app that echoes a written value back proves nothing. Use other evidence, or say `unverifiable`.
- `next_call` in a hint is always a read or a policy-safe call. It never brings an app forward.

## Tokens and sessions

- The first call that uses a `view_id` or `capture_id` spends it, even if that call fails later. A second
  use is refused.
- Every mutating response returns a `new_view_id`, so an agent can go on without another snapshot.
- An element token never moves to a different element. If the tree changed, refuse with
  `stale_element_token`. Do not guess a match by label.
- Every response repeats `session_label` and `session_id`. The label grants nothing. The caller token does,
  and it travels in the connection handshake, never in a tool body.
- Check window identity, bounds, and policy before every step of a batch or script.

## Foreground, browser, and destructive actions

- `background_only` is enforced by the daemon. There is no field that turns it off for one call.
- A foreground grant is minted for one action and spent by it.
- An existing browser profile needs a grant with its own expiry. A true or false flag is not enough.
- Destructive steps need `allow_destructive` in the manifest and a `confirm_token` on the step.

## Redaction

- A value marked `secret` is held in one memory buffer from the moment it is parsed. Responses, errors,
  logs, and recordings show `[redacted]`.
- All writes to disk go through one redaction function. If redaction fails, write nothing and refuse with
  `redaction_failed`.
- Password fields are redacted in every snapshot. Recording images is off by default.
- On the command line, a secret comes in on standard input, never as an argument.
