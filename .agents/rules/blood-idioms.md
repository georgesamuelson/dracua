---
description: Blood 0.0.26 syntax, capability limits, and deterministic testing for dracua.
trigger: glob
globs:
  - "**/*.blood"
---

# Blood idioms for dracua (checked against 0.0.26)

Blood is pre-alpha. When this file and the compiler disagree, the compiler is right; fix this file. Offline
help: `blood guide <topic>` for `language`, `packages`, `ownership`, `effects`, `concurrency`, `ffi`,
`testing`, `traps`, `std`, `style`, and `naming`. The shipped skill is at
`~/.blood/toolchains/v0.0.26/share/skill/`.

## Syntax

- A file starts with `namespace dracua.core`. There are no imports. Prelude names such as `Vec`, `Option`,
  `Result`, `Map`, and `Set` are bare; everything else uses its full dot path (`std.sys.Fs`).
- Order: `fn name(args) -> Return needs { Service } fails { Error }`. The last expression is the result.
- Owned text is `str`; a borrow is `view str`. There is no `String`, no `+` on text, and no `as`. Use
  `"${expr}"`, `.push(...)`, and `.to_u64()`.
- `let` is already mutable, so `let mut` is refused. A parameter is read-only unless it says `mut` or
  `move`, and the caller repeats that word.
- Comments are `//` and `///` only.
- Enum values use a leading dot (`.Confirmed`, `.Some(x)`). A bare `Some(x)` is refused.
- A pattern `{ LIMIT }` always binds a new local. Write `{ LIMIT: LIMIT }` to compare with a constant. The
  wrong form compiles and matches everything.
- Trait methods name their receiver (`fn name(b: Self) -> str`). There is no `self` and no `dyn`.
- Returning borrowed text out of a `match` fails; `.clone()` it.
- `?` passes a failure up, `??` supplies a default, and `try { } catch { }` must cover every failure.
- Use `std.SecureMap` instead of `std.Map` for untrusted keys (such as session or token tables), and
  `std.Redacted` for in-memory secret wrappers.
- Avoid `str.clear()` in pure code (it demotes pure tests to `HostEffectful`); start a fresh `""` or reuse
  `std.bytes.Bytes`.
- In binary packages (`packages/cli`), mark test-only helpers `priv fn` so `blood lint` does not report
  `unwired_export`. Free `priv fn` helpers are visible to sibling files in the same namespace; `priv fn
  Type.method` is file-local.
- In `extern service` signatures, bare flat `@repr(C)` struct `x: S` lowers to `const S *`, `mut x: S` to
  `S *`, `move x: S` passes by value, and `[T]` or `mut [T]` lowers to `(ptr, size_t)`.

## Packages

- `workspace.blood` holds `toolchain` and `members`, and has no `name`. A member manifest never sets
  `toolchain`.
- Using another package needs `Dep { name: "dracua.core" }`, or the check reports `undeclared_dep`.
- A dependency's `caps` must fit inside your own. `dracua.mcp` declares `.Clock` only because
  `dracua.daemon` does.
- Tests live beside the code or in `*_tests.blood`, always inside a member package.

## What keeps the core pure

`caps: []` stops `dracua.core` from providing a host service. It does not stop a function from asking for
one with `needs`, and it does not stop a package from adding its own `ffi:` block. So in `dracua.core`:

1. `caps` stays `[]`.
2. There is no `ffi:` block.
3. No function lists a `std.sys` or `dracua.macos` service in `needs`. Define a service in the core, and
   let the CLI or daemon provide the real layer.

`pkg/verify` offers property tests and model checks. It is not a formal proof; do not call it one.

## Types that carry rules

- Use a refinement type for a bounded number: `type Percent = u64 where self <= 100`. Building one from a
  bad value traps, so use `Percent.check(n)` on input from outside.
- Make single-use tokens linear: `pub linear struct ViewToken { ... }`. Only its own package can build or
  open one, and forgetting to consume one is a compile error (`linear_not_consumed`). This covers tokens
  inside the process. A token that arrives as JSON still needs the daemon's own used-once check.

## Tests

| Need | Write |
|---|---|
| A clock you control | `provide { std.sys.Clock.Test } { ... }` with `std.sys.Clock.TestControl` |
| A frozen clock | `provide { std.sys.Clock.Fixed } { ... }` |
| An in-memory file system | `provide { std.sys.MemFs } { ... }`; create parent folders first |
| Captured output | `provide { std.sys.Stdio.Capture } { ... }` |
| Seeded task order | `provide { std.tasks.Tasks.Deterministic } { ... }` |
| Random input | `test "name" (seed: u64, mut t: std.Tape) { let n = t.pick(10) ... }` |

`blood test` is the fast loop, but it can skip code no test reaches, including `main`. Finish with
`blood --json check` and `blood lint`. A filter that matches no test exits 2. `blood fmt` does not exist in
0.0.26.

## Network

Blood's own networking and TLS are pre-1.0 and unaudited. Bind to a Unix socket or loopback only.
