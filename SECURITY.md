# Security Policy

## Security Model

`triage` runs without root privileges and treats host process metadata as untrusted input:

- **Read-only by construction:** The only mutating surface is operator-confirmed process signalling (`x` -> `t`/`s`/`K` and Smart Free) inside `src/app/signal.cpp`.
- **PID-reuse defense:** Signal delivery opens `pidfd_open` *before* checking `(pid, starttime)` in `/proc/<pid>/stat`, then signals via `pidfd_send_signal`, refusing PID 1, PID 2, and the monitor itself.
- **No environment scraping:** Reading `/proc/*/environ` is banned repository-wide and enforced by `tests/test_guardrails.cpp`.
- **Escape sequence confinement:** Process names, command lines, and mount labels are sanitized before terminal width calculation and rendering; only `src/terminal/` emits ANSI control bytes.

## Reporting a Vulnerability

If you discover a security bug (such as an escape-injection vector, signal-verification flaw, or unintended file/process access):

1. Please **do not** open a public GitHub issue with exploit details right away.
2. Open a [GitHub Security Advisory](https://github.com/0xTanzim/triage/security/advisories/new) on this repository or email `tanzimhossain2@gmail.com` with reproduction steps and affected commit/version.
3. Expect an initial response within 72 hours.
