# CLAUDE.md

Read [AGENTS.md](AGENTS.md) before making any changes to this repository.

## Instant Safety Reminders

- **Sequential builds only:** Never run `make dst` and `make dst-win64` in parallel — both build in-place inside `vm/src/` using `vm/src/.target`.
- **Protect live Sentry:** `dst/reporter/dsn.txt` points to the live production Sentry project. Always set `STARVEJIT_REPORTS=0` for dev/live DST runs, and never run `dst/scripts/starvejit-dst-win64-diagnose.bat` without `--no-upload` or a `127.0.0.1` loopback `SENTRY_DSN`.
- **Win64 engine naming:** `dst/opt/sj_dst_opt_win64_server.c` is the **unified dual-profile** engine for both Client/Self-Hosted and Dedicated Server; `dst/opt/sj_dst_opt_win64.c` contains only Client-exclusive hooks (Opt 3 `NetPace`, Opt 7 BloomCull, Opt 8 GLES2 UniformCache).
- **Script encodings:** `.bat` scripts require strict CRLF, no BOM, and ASCII-only launchers; `tools/install.ps1` and `tests/dst/test_win64_setup.ps1` require UTF-8 with BOM for PowerShell 5.1. Verify with `python3 tools/check_repo_invariants.py`.
