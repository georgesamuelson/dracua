# Kickoff prompt for a Phase 1 builder

Paste this into a fresh agent session, and fill in the issue.

```text
Read AGENTS.md, SPEC.md, and the issue <DRC-NN> in docs/ISSUES-BACKLOG.md first. Then read
docs/dracua_blueprint.md, contract/schema.json, and the rule file for the code you will touch.

Before writing code:
1. Run ./scripts/check.sh and report the table. Do not start on a red gate you did not cause.
2. Read the Blood topics you need: blood guide language, packages, ownership, effects, ffi, testing,
   and traps. Blood is pinned at 0.0.26, so do not guess syntax.
3. Say in one line how you will prove the issue is done, and write the failing test first.

While you work:
- Change contract/schema.json and its fixtures before any code that needs a new field.
- Test with fake layers only: std.sys.Clock.Test, std.sys.MemFs, std.tasks.Tasks.Deterministic, and
  std.Tape as a test parameter. Do not touch the live desktop or raise a permission prompt.
- Keep OS types inside ffi/macos. Every new ABI symbol goes in the header, the shim, package.blood, and
  native.blood together.

Finish when ./scripts/check.sh prints FAILS: 0. Then update SPEC.md and docs/DECISIONS.tsv, and report
what you changed, the full table, and anything you could not prove.
```

## Habits that save time

- Log every OS quirk in `docs/action-support.md` the day you see it.
- `blood test` is the fast loop. It can skip code no test reaches, so run `blood --json check` and
  `blood lint` before you call anything done.
- If you edit any gate helper under `scripts/gate/`, run `bash scripts/gate/selftest.sh` to prove the gate
  still fails on bad inputs.
- If the gate itself looks wrong, say so. Do not loosen it.
