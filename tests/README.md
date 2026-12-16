# StarveJIT Test Suite Layout

All tests are organized by domain so runners (`run_tests.py`, `run_tests_win64.py`, `Makefile`) discover conformance files recursively and C-API suites stay cleanly grouped.

## Directory Map

| Path | Scope | Entry Point |
|---|---|---|
| `conformance/core/` | Lua 5.1 parity, DST/mod quirks, edge cases, metacall/tailcall | `python3 tests/run_tests.py` |
| `conformance/gc/` | Generational & Track A GC barriers, resurrection, remset | `python3 tests/run_tests.py` |
| `conformance/jit/` | Trace JIT PICs, eviction, trace IR, C-API trace opts, profiler | `python3 tests/run_tests.py` |
| `conformance/mjit/` | Tier-1 MJIT split suites (`core_osr`, `tables_ic`, `t2_bridge`, `waves_soundness`), `rearm`, `tree` | `python3 tests/run_tests.py` |
| `conformance/rounds/` | Per-round VM optimization regressions (`r1`–`r34`, `track4a`–`6a`) | `python3 tests/run_tests.py` |
| `c_api/vm/` | Embedded VM/JIT/GC/verifier/Direct-Bridge C-API suites | `make test` · `make verify-vm` · `make verify-san` |
| `c_api/dst_linux/` | Linux DST Build 765779 engine optimization unit suites (`r4`–`r36`) | `make test-dst-opt` |
| `c_api/dst_win64/` | Win64 engine/client/SEH/gather C suites (`server/` holds split `.inc` slices) | CI `windows-win64-tests` · `make test-dst-opt` |
| `c_api/plugins/` | DST Lua plugin host (Layer 1+2) & shared GUID lookup C suites | `make test` · `make verify-vm` |
| `dst/` | Linux/Win64 installer tests, RVA parity checks, DST binding C test | `make test` · `make verify-rvas` |
| `dst_gameplay/` | Live DST gameplay scenes + `stress/` (`scripts/*.lua`, `analysis/*.py`) | `python3 -m unittest tests/dst_gameplay/stress/test_analysis.py` |
| `fuzz/` | Differential Lua 5.1/FFI fuzzer & malformed `.luac` fuzzing | `make fuzz-diff` · `make verify-vm` |
| `reporter/` | Crash reporter C++ fixtures & loopback envelope tests | `make test-reporter` |
| `upstream/luajit/` | Vendored upstream LuaJIT conformance suite (layout preserved) | `make test-upstream` |

## Top-Level Runners & Tool Tests

- `run_tests.py` — Main Linux standalone conformance (recursive), C-API, bytecode, and profiler CLI runner (`make test`).
- `run_tests_win64.py` — Wine/Proton Win64 conformance, proxy, and gather runner (`make test-win64`).
- `run_diff.py` / `run_upstream.py` — PUC-Rio Lua 5.1 differential (`make diff-test`) and upstream LuaJIT (`make test-upstream`) runners.
- `test_sjprof_cli.py` / `test_sjcode.py` — CLI tests for `tools/sjprof.py` and `tools/sjcode.py`.
