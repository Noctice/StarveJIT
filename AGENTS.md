# StarveJIT Agent & Contributor Guide

**StarveJIT** (`v1.2.7`, targeting **Don't Starve Together Build `765779` 64-bit**) is a LuaJIT 2.1–based Lua 5.1 runtime, native DST C++ engine optimizer, and out-of-process crash reporter for Linux x86-64 Dedicated Servers and Windows x86-64 / Proton Clients & Servers.

For mandatory compatibility and performance contracts, see [REQUIREMENTS.md](REQUIREMENTS.md).

> **Core Compatibility Goal:** **Our goal is compatibility with the PUC-Rio Lua 5.1 engine shipped inside DST — NOT compatibility with upstream LuaJIT 2.1.** LuaJIT 2.1 is only our implementation base. Whenever upstream LuaJIT 2.1 diverges from DST's shipped Lua 5.1 behavior — even on subtle parser, runtime, or debug details probed by DST mods or obfuscators — **DST's Lua 5.1 behavior wins**. Never dismiss a divergence as "upstream LuaJIT 2.1 behavior" or "won't fix because LuaJIT does this".

## 1. Repository & Architecture Map

> **First-stop index:** See **[docs/ARCHITECTURE_MAP.md](docs/ARCHITECTURE_MAP.md)** for the 1-screen lookup from any Linux/Win64 `Opt #`, VM subsystem, Verifier (`#1–#8`), or tool to its exact file/slice.

| Path | Role | Size / Notes |
|---|---|---|
| `vm/src/` | Customized LuaJIT 2.1 VM (`-DSTARVEJIT=1`). StarveJIT unity drivers + `.inc` slices: `lj_mjit.c` → `mjit/` (Linux SysV + Win64 Tier-1 Method JIT), `sj_profiler.c` → `profiler/` (native profiler), `sj_luac51.c` → `luac51/` (`\x1bLuaQ` transpiler/dumper), plus `sj_msvcr90_strtod.h` and `#ifdef SJ_VERIFIER` headers (`sj_{mcode,gc,ir,bc}_verify.h`). | Upstream LuaJIT filenames stay flat; zero verifier overhead in release builds. |
| `dst/inject/` | Entry injectors: `sj_dst_inject.c` (Linux `LD_PRELOAD`, GNU Build-ID check + 115 Lua C-API detours), `sj_dst_inject_win64.c` (Win64 `dbghelp.dll` proxy via `dbghelp_proxy.S`/`dbghelp.def` + 111 Lua C-API detours for Client & Server), `sj_dst_bindings.{c,h}`, `sj_dst_guid.h`. | Shared bindings & entrypoints. |
| `dst/opt/sj_dst_opt_linux.c` | Linux Dedicated Server C++ engine optimizations (**Opts 1–75D**, 271 Direct-Bridge leaves). Thin unity driver `#include`ing 24 ordered slices in `dst/opt/linux/01..21_*.inc` (see `dst/opt/README.md`). | Single-TU `.inc` slices (bit-identical `.text`). |
| `dst/opt/sj_dst_opt_win64_server.c` | **Unified Dual-Profile Win64 Engine** (runs on **BOTH** `dontstarve_steam_x64.exe` Client/Self-Hosted/DSA **and** `dontstarve_dedicated_server_nullrenderer_x64.exe` — despite the `*_server.c` filename!). Thin unity driver `#include`ing `dst/opt/win64_engine/01..11_*.inc` + `dst/opt/sj_dst_win64_rvas.h`. | **Opts 1–32** (252 Direct-Bridge leaves, Opt 64A guarded). |
| `dst/opt/sj_dst_opt_win64.c` | Win64 **Client-exclusive** hooks only: Opt 3 (`NetPace` + `PhysDefer`), Opt 7 (BloomCull), Opt 8 (GLES2 UniformCache + BoneTrim). Thin unity driver `#include`ing `dst/opt/win64_client/01..04_*.inc`. | Inline client RVAs live in `win64_client/02_client_hooks_base.inc`. |
| `dst/plugins/` | `DontStarveLuaJIT2` 3.6.x isolated Lua plugin host (`sj_dst_plugins.{h,c}` → `01_fs_discovery.inc`..`05_loader.inc`; client ON / server OFF via `STARVEJIT_DST_PLUGINS`). | Private-registry runtime surface; zero `_G` leakage. |
| `dst/reporter/`, `dst/telemetry/`, `dst/oracle/` | Out-of-process C++17 Sentry crash reporter (`dst/reporter/`), signal/VEH crash recorders & telemetry (`dst/telemetry/sj_{telemetry,reporter_*,*_crash}.h`), and differential oracle tracer (`dst/oracle/`). | Modular C++17 reporter & C headers; build objs live in `build/dst/`. |
| `dst/scripts/` | Launch/Proton wrappers (`starvejit-dst-launch`, `starvejit-dst-win64-{install,uninstall}`) and Windows `.bat` installers + polyglot diagnostic tool (`starvejit-dst-win64-{install,uninstall,diagnose}.bat`). | Strict `.bat` encoding rules (see §2.7). |
| `tools/` | `verify_bin_cfg.py` (`tools/bin_cfg/`), `sjprof.py` (`tools/sjprof_lib/`), `verify_win64_rvas.py`, `check_repo_invariants.py`, `oracle_{diff,run}.py`, `install.{sh,ps1}`, `sjcode.py`, `starvejit-prof`, plus `tools/release/` (`build_pgo.sh`, `build_reporter.ps1`, `stage_reporter.sh`, `package_{release,workshop}.sh`, `publish_workshop.py`, `reporter_symbols.py`). | Release, Workshop, RVA, binary CFG, invariant, oracle & profiler tooling. |
| `workshop/` | Client-only Steam Workshop companion mod (`modinfo.lua` is the single source of truth for version). | Never edits Klei Lua scripts. |
| `tests/` | `conformance/{core,gc,jit,mjit,rounds}/`, `c_api/{vm,dst_linux,dst_win64,plugins}/`, `dst/`, `fuzz/` (`diff_fuzz.py`), `reporter/`, `upstream/luajit/`, `dst_gameplay/` (incl. `stress/{scripts,analysis}/`). | See [tests/README.md](tests/README.md) & §3 Test Matrix. |

---

## 2. Nine Non-Negotiable Footguns (Read Before Editing!)

1. **NEVER run `make dst` and `make dst-win64` in parallel.**
   Top-level `Makefile` builds both Linux (`vm`) and MinGW Win64 (`vm-win64`) in-place inside `vm/src/` using a `.target` sentinel (`linux` vs `win64`). Parallel runs race on `make -C vm/src clean` and mix ELF64/PE64 objects. Always run target builds sequentially.
2. **LIVE PRODUCTION SENTRY DSN (`dst/reporter/dsn.txt`) — protect Sentry during dev/testing!**
   `dst/reporter/dsn.txt` contains the live production Sentry DSN and is staged automatically by `make dst` / `make dst-win64`.
   - Always set **`STARVEJIT_REPORTS=0`** when running live DST, `dbghelp.dll`, or local smoke tests.
   - **NEVER** run `dst/scripts/starvejit-dst-win64-diagnose.bat` without **`--no-upload`** or an isolated `127.0.0.1` loopback `SENTRY_DSN`.
   - Never ship test-fixture reporter builds (`-DSJ_TEST_FIXTURES`).
3. **x64 ABI, JIT Codegen & Win64 SEH Traps (`vm/src/`):**
   - `RID_DISPATCH` is **`rbx`** on Win64 (`LJ_ABI_WIN`) vs **`r14`** on Linux SysV (`vm/src/lj_target_x86.h:47-53`); hand-assembled stubs in `vm/src/lj_asm_x86.h` MUST branch on `LJ_ABI_WIN` (never hardcode `r14`).
   - MCode-to-helper calls may exceed `±2 GiB` (especially on Win64 ASLR): always guard `rel32` calls with `jmprel_ok(...)` and emit a RIP-relative indirect stub fallback (`vm/src/lj_asm_x86.h:814,862-873`).
   - `vm/src/lj_mjit.c` (`vm/src/mjit/`, Tier-1 Method JIT, `SJ_HAS_MJIT`) targets **both** Linux x86-64 SysV and Win64 via a unified internal register ABI (`r14`/`r15` preserved on Win64 + `STUB_WIN64_CCALL` + `RtlAddFunctionTable` SEH).
   - `lj_err_unwind_win` (`vm/src/lj_err.c:264-312`) MUST check `rec->ExceptionCode` (`LJ_EXCODE_CHECK` / C++ / unwind codes) **before** touching `cframe_L(cf)` or `err_unwind`, so hardware exceptions (`0xC0000005`, `0xC00000FD`) return `1` (`ExceptionContinueSearch`) without infinite SEH recursion (`STARVEJIT-1C`).
4. **Win64 Zero MinGW Runtime DLL Imports & Self-Contained VM (Zero External CRT Delegation):**
   - `bin/starvejit.exe`, `lib/win64/dbghelp.dll`, and `lib/win64/StarveJIT/StarveJITReporter.exe` MUST link statically (`-static -static-libgcc`, plus `-static-libstdc++` for C++) and have **zero** imports of `libwinpthread*`, `libgcc_s*`, `libstdc++*`, `libssp*`, or `libgomp*` DLLs. Verify via `check_windows_imports` in `tools/release/stage_reporter.sh` or `x86_64-w64-mingw32-objdump -p`.
   - **NEVER delegate VM/Lua semantics (number parsing, formatting, math, stdlib behavior, etc.) to external or host CRT DLLs via `GetModuleHandle`, `LoadLibrary`, `GetProcAddress`, `dlopen`, or `dlsym` (e.g., never call `MSVCR90.dll!strtod`).** Always implement compatibility behavior in pure, self-contained C inside `vm/src/` so StarveJIT stays dependency-free, deterministic, and cross-platform testable.
5. **DST Engine Soundness & RVA Invariants (`dst/`):**
   - **Never replace game Lua methods with C closures** (`docs/machine-code-765779.md`); closure identity (`debug.getinfo`), mod hooks, and live globals (`Ents`, `SpawnPrefabFromSim`) must be respected.
   - **Win64 Client `NetPace` (`dst/opt/win64_client/03_opt3_netpace.inc`):** `SJ_PHASE_CONSTRUCT -> POST_CONSTRUCT -> DESTRUCT -> SERIALIZE` MUST execute **atomically within one frame** (never yield to `StaticScheduler` tick-0 tasks between `CONSTRUCT` and `SERIALIZE`, or `container_classified` asserts on `_slottasks`). Only `SJ_PHASE_PHYSICS_WAKE` (`PhysDefer`) and packet boundaries may yield across frames.
   - **Opt 64A Direct-Bridge Guard (`dst/opt/win64_engine/`, `dst/opt/linux/`):** Leaf C++ Direct-Bridge calls MUST reject/deopt any path that can re-enter Lua (sleep/wake callbacks, NaN/Inf physics inputs).
   - **RM3 NetVar Re-arm:** When short-circuiting clean `cEntity` serialization, preserve the stock `0x1c1 = 0x02` (Win64) / `0x1a9 = 0x02` (Linux) re-arm so future NetVar changes still replicate.
   - **RVA Verification:** Run `tools/verify_win64_rvas.py` after any change to `dst/opt/sj_dst_win64_rvas.h` or `dst/opt/win64_engine/`. Note that `dst/inject/sj_dst_inject_win64.c` (111 Lua hooks) and `dst/opt/win64_client/` (client-only hooks) hold separate Build 765779 RVAs not yet covered by `verify_win64_rvas.py` — audit their prologues carefully.
6. **DST Lua 5.1 & Encrypted-Mod Parity (`vm/src/`):**
   - **DST's shipped PUC-Rio Lua 5.1 is the behavioral oracle** (never upstream LuaJIT 2.1). Any divergence from DST's Lua 5.1 — including subtle parser, runtime, or debug behavior probed by mods or obfuscators — is a bug to fix, never "expected LuaJIT behavior".
   - `_VERSION == "Lua 5.1"`, zero `jit`/`jit.*`/`ffi` leakage into `_G` or `package.loaded`/`package.preload` (only `starvejit`).
   - Preserve `LUAI_MAXCALLS = 20000` (`luaconf.h`), `pcall`/`xpcall` `LUAI_MAXCCALLS` stack-overflow parity, 262,144 constants & 160 upvalues, `BC_CALLT` Lua-vs-C tail-call depth parity & `L->sj_tc` tail-call stack (`offsetof(lua_State, sj_tc_top) < 128` asserted in `lj_asm_x86.h`), `debug.sethook` / `load()` reader call counts (e.g. `STARVEJIT-3J` empty-reader lookahead), unknown `\c` string escapes (`lj_lex.c`), obfuscated `\x1bLuaQ` loading & `string.dump()` (`sj_luac51.c`), and stock `pairs()`/`next()` order (adaptive `STARVEJIT_TNEW_PRESIZE` stays OFF in DST injectors).
7. **Windows Script Encoding Rules:**
   - `dst/scripts/starvejit-dst-win64-{install,uninstall,diagnose}.bat`: **strict CRLF** (`\r\n`, zero bare LF/CR), **no UTF-8 BOM**, and **strictly ASCII-only** `cmd.exe` launcher (`install.bat` & `uninstall.bat` are 100% ASCII; `diagnose.bat` is ASCII before `#__STARVEJIT_PS__`, valid UTF-8 PowerShell after).
   - `tools/install.ps1` and `tests/dst/test_win64_setup.ps1`: **UTF-8 with BOM** (`\xef\xbb\xbf`) required for Windows PowerShell 5.1.
8. **Native Windows 11 VM (`winvm`) vs Wine:**
   Wine is acceptable only for fast standalone `bin/starvejit.exe` Lua conformance checks (`make test-win64`). Wine skips `TestDiagnose`, lacks real WER / Windows Event Log / PowerShell 5.1, and diverges from native Win64 SEH and minidump behavior. Always verify Win64 SEH, client `NetPace`, reporter, installers, and live DST on a real Windows x64 environment (e.g., native Win11 Pro VM `winvm`, cleaning temp dirs after runs).
9. **Steam Workshop Publishing — `version:<ver>` Tag Sync & `steamcmd` Session-Kick Trap:**
   - **NEVER** publish Workshop `3853257361` via raw `steamcmd +login ... +workshop_build_item <vdf>`:
     1. `steamcmd` VDF uploads **cannot set Workshop tags**, leaving a stale `version:<old>` tag that mismatches `workshop/modinfo.lua` and traps DST subscribers in an **infinite "Mod Out of Date" update loop**.
     2. `steamcmd +login` starts a competing Steam login session that **kicks the running Steam desktop client offline and breaks Steam Cloud Sync**.
   - **ALWAYS** publish through **`python3 tools/release/publish_workshop.py`** (`--dry-run` first; `--tags-only` to repair tags). It uses the Steamworks flat C API (`ISteamUGC_v016` + `ISteamUtils_v010`, `SteamAppId=322330`) via the already-running Steam desktop client, sets exact tags `["client_only_mod", "tweak", "utility", "version:<ver>"]`, and verifies `version:<ver>` live against `GetPublishedFileDetails`.
   - **Workshop BBCode rules (`workshop/description_*.txt`):** NEVER use `[code]` / `[/code]` tags (Steam renders them as full-width block boxes that shatter inline sentences) and keep UTF-8 size `<= 8,000` bytes (Steam's `k_EResultInvalidParam` limit). Enforced by `tools/check_repo_invariants.py`.
   - **NEVER** leave a duplicate `<DST>/mods/StarveJIT` dev copy alongside the subscribed `workshop-3853257361` folder in local DST installations.

---

## 3. Subsystem → Build & Test Matrix

| Subsystem Changed | Build Command(s) | Exact Verification Command(s) |
|---|---|---|
| **Repo invariants (versions, `.bat`/`.ps1` encodings, Workshop BBCode, modularity budgets)** | — | `make test-invariants` (or `python3 tools/check_repo_invariants.py`) |
| **VM core / Lua 5.1 parity / JIT / MJIT / Profiler** | `make vm` | `make test` · `make diff-test` · `make test-upstream` · `make verify-vm` (isolated `build/verifier/starvejit` w/ MCode verifier, 4-region `>2 GiB` High-VA, `0xCC` poison, asserts) · `make fuzz-diff` (`FUZZ_COUNT=500`, differential Lua 5.1 fuzzer vs `lua5.1`) |
| **Win64 VM & SEH unwind (`lj_err.c`, `lj_asm_x86.h`)** | `make vm-win64` | `make test-win64` (Wine smoke) + native Win64 compile/run of `tests/c_api/dst_win64/test_win64_seh_av.c` against `lib/libstarvejit_win64.a` |
| **Linux DST injector & engine opts (`dst/inject/sj_dst_inject.c`, `dst/opt/linux/`)** | `make dst` | `make test` · `make test-dst-opt` (compiles `tests/c_api/dst_linux/test_dst_opt_linux_r*.c` with `-DSTARVEJIT_OPT_UNIT_TEST`) · `make verify-bin-cfg` |
| **Win64 Unified Engine (`dst/opt/win64_engine/`, `dst/opt/sj_dst_win64_rvas.h`)** | `make dst-win64` | `make verify-rvas` (`python3 tests/dst/test_win64_rvas.py` + `tools/verify_win64_rvas.py`) · `make verify-bin-cfg` (ABI, `NOFPRCLOBBER` XMM purity & `lua_pcall` re-entry CFG verifier; auto-skips if DST binaries absent) · compile/run `tests/c_api/dst_win64/test_dst_opt_win64_server.c` (`-DSTARVEJIT_WIN64_SRV_UNIT_TEST`, includes `server/01..05_*.inc`) on Win64 |
| **Win64 Client Opts (`dst/opt/win64_client/`: NetPace, Bloom, GLES2)** | `make dst-win64` | Host: `gcc -O2 -Ivm/src -Idst -Idst/opt tests/c_api/dst_win64/test_dst_opt_win64_r12.c -lm` · Win64 native: `x86_64-w64-mingw32-gcc -O2 -Wall -Wextra -DSTARVEJIT=1 -DSTARVEJIT_WIN64_CLI_UNIT_TEST -Ivm/src -Idst -Idst/opt tests/c_api/dst_win64/test_dst_opt_win64_client.c lib/libstarvejit_win64.a -static-libgcc -lm` |
| **Crash Reporter (`dst/reporter/*`, `dst/telemetry/sj_*_crash.h`, `dst/scripts/*diagnose.bat`)** | `make reporter-linux` / `make reporter-win64` | `make test-reporter` (CMake `-DSJ_REPORTER_TESTS=ON` + `python3 tests/reporter/test_reporter.py`, Linux + native Windows; loopback `127.0.0.1` only!) |
| **Linux / Proton / Win64 Installers (`tools/install.*`, `dst/scripts/*.bat`)** | `make dst-win64` | `python3 tests/dst/test_linux_setup.py` · Windows PS 5.1: `tests/dst/test_win64_setup.ps1 -Package <dir>` |
| **Live DST Server + Client E2E & Stress** | `make dst` then `make dst-win64` (sequential!) | `STARVEJIT_REPORTS=0 python3 tests/dst_gameplay/run_gameplay_suite.py` (see [tests/dst_gameplay/README.md](tests/dst_gameplay/README.md)) |
| **Release & Workshop Packaging / Publish** | `tools/release/build_pgo.sh` + `make dst-win64` | `make package-release` · `make package-workshop` · `python3 tools/release/publish_workshop.py --dry-run` (then `tools/release/publish_workshop.py` via running Steam desktop client — NEVER raw `steamcmd`) |

---

## 4. Deep-Dive Documentation

- [docs/ARCHITECTURE_MAP.md](docs/ARCHITECTURE_MAP.md) — 1-screen index from any Linux/Win64 `Opt #`, VM slice, Verifier (`#1–#8`), or tool to its exact file path.
- [REQUIREMENTS.md](REQUIREMENTS.md) — Mandatory behavioral parity (`PR-1..PR-7`), gameplay (`GAME-1..GAME-3`), and verification criteria (`VER-1..VER-3`).
- [docs/env-vars.md](docs/env-vars.md) — Runtime environment variables, defaults, and engine toggle naming conventions.
- [docs/updating-dst-build.md](docs/updating-dst-build.md) — Step-by-step playbook for porting StarveJIT to a new DST build.
- [docs/windows-crash-reporting.md](docs/windows-crash-reporting.md) — Crash Reporter v2 (Windows/Proton & Linux) and `diagnose_windows.bat` contract, privacy, and testing.
- [docs/machine-code-765779.md](docs/machine-code-765779.md) — Runtime boundary (no native Lua replacements) and `tools/sjcode.py` disassembly workflow.
- [tests/dst_gameplay/README.md](tests/dst_gameplay/README.md) & [tests/dst_gameplay/stress/README.md](tests/dst_gameplay/stress/README.md) — Live DST gameplay and 1,060 / 1,504 stress testing.
