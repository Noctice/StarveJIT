# Real-DST Transparent C-Level Oracle Tracer

StarveJIT includes an isolated, C-level differential tracing and forensics suite for **Don't Starve Together Build `765779`** (Linux Dedicated Server + Win64 Client & Dedicated Server) that compares **real untouched Klei PUC-Rio Lua 5.1.4** against **StarveJIT (`JIT=OFF` and `JIT=ON`)** with **zero impact on production release binaries**.

## Architecture & Guarantees

- **Zero production overhead:** Production `make dst`, `make dst-win64`, and `tools/release/build_pgo.sh` never define `STARVEJIT_ORACLE_TRACE` and contain zero extra instructions or bytes. All oracle/trace binaries compile exclusively into `build/` and are never packaged into `dist/release` or `dist/workshop`.
- **100% invisible to Lua obfuscators by default:**
  - The Vanilla Oracle (`build/libdst_oracle.so` / `build/win64/dbghelp_oracle.dll`) uses verified stolen-prologue trampolines to pass straight through to Klei's unmodified PUC-Rio Lua 5.1.4 VM — never replacing the VM, never wrapping Lua functions in Lua, never mutating `_G` / metatables / C closure identities.
  - `lua_sethook` is **never installed** unless explicitly opted in via `STARVEJIT_ORACLE_HOOK=1` (so `debug.gethook()` returns `nil`, `debug.getinfo(pcall).what == "C"`, and `pcall(string.dump, pcall)` fails identically).
  - Internal helper reads (`lua_type`, `lua_tolstring`, `lua_getstack`, `lua_getinfo`, `lua_getlocal`, `lua_getupvalue`) invoke Klei's unhooked native APIs without mutating non-string stack values or changing stack top.

## Building

Build Linux and Win64 targets sequentially (never run `make dst-trace` and `make dst-trace-win64` in parallel — see `AGENTS.md` Footgun #1):

```bash
# Linux Dedicated Server (Build 765779)
make dst-oracle        # -> build/libdst_oracle.so (standalone, zero libstarvejit dep)
make dst-trace         # -> build/libstarvejit_dst_trace.so

# Windows x86-64 Client & Dedicated Server (Build 765779)
make dst-oracle-win64  # -> build/win64/dbghelp_oracle.dll (zero MinGW DLL imports)
make dst-trace-win64   # -> build/win64/dbghelp_trace.dll  (zero MinGW DLL imports)
```

## Quick Start: One-Command 3-Way Bisect (`tools/oracle_run.py`)

Run any Lua file, inline snippet, or DST mod across **Vanilla** vs **StarveJIT (`JIT=OFF`)** vs **StarveJIT (`JIT=ON`)** and automatically classify divergences (`MATCH`, `JIT_OR_DIRECT_BRIDGE_BUG`, `VM_LUA51_SEMANTIC_BUG`, `VANILLA_OR_MOD_ERROR`):

```bash
# 3-way bisect of a Lua reproducer with chunk dumping & error locals snapshot
python3 tools/oracle_run.py \
  --lua repro.lua \
  --events load,pcall,err,compat \
  --filter MY_REPRO \
  --dump-chunks --snap-on-err \
  --out-dir /tmp/oracle_out

# 3-way bisect of a Workshop mod on Linux DST Dedicated Server
python3 tools/oracle_run.py \
  --mod workshop-123456789 \
  --events load,pcall,err,compat,tick \
  --dump-chunks --snap-on-err --ring 4096 \
  --out-dir /tmp/oracle_mod

# Fast 2-way check (Vanilla vs StarveJIT JIT=ON)
python3 tools/oracle_run.py --mode 2way --lua "assert(1+1==2)"

# Generate Win64 Client/Server differential plan (for native Windows / winvm)
python3 tools/oracle_run.py --platform win64 --win64-target client --out-dir /tmp/oracle_win64
```

## Manual Usage

### Linux DST Dedicated Server

Always set `STARVEJIT_REPORTS=0` during local testing so crash telemetry is never sent to production Sentry.

```bash
DST_BIN="/path/to/Don't Starve Together Dedicated Server/bin64"

# 1. Vanilla PUC-Rio Lua 5.1.4 trace
LD_PRELOAD="$PWD/build/libdst_oracle.so" \
STARVEJIT_REPORTS=0 \
STARVEJIT_ORACLE_LOG=/tmp/vanilla.jsonl \
STARVEJIT_ORACLE_DUMP_CHUNKS=/tmp/chunks_vanilla \
STARVEJIT_ORACLE_SNAP_ON_ERR=1 \
  "$DST_BIN/dontstarve_dedicated_server_nullrenderer_x64" \
  -persistent_storage_root /tmp/dst_run -cluster MyCluster -shard Master -offline -console

# 2. StarveJIT trace (JIT=OFF or JIT=ON)
LD_PRELOAD="$PWD/build/libstarvejit_dst_trace.so" \
STARVEJIT_REPORTS=0 \
STARVEJIT_DST_JIT=1 \
STARVEJIT_ORACLE_LOG=/tmp/starvejit.jsonl \
STARVEJIT_ORACLE_DUMP_CHUNKS=/tmp/chunks_sj \
STARVEJIT_ORACLE_SNAP_ON_ERR=1 \
  "$DST_BIN/dontstarve_dedicated_server_nullrenderer_x64" \
  -persistent_storage_root /tmp/dst_run -cluster MyCluster -shard Master -offline -console

# 3. Diff traces & dumped chunks
python3 tools/oracle_diff.py /tmp/vanilla.jsonl /tmp/starvejit.jsonl \
  --chunks-a /tmp/chunks_vanilla --chunks-b /tmp/chunks_sj
```

### Windows x86-64 Client & Dedicated Server

Both `build/win64/dbghelp_oracle.dll` and `build/win64/dbghelp_trace.dll` forward all 200 real `System32\dbghelp.dll` exports cleanly and match both `dontstarve_steam_x64.exe` and `dontstarve_dedicated_server_nullrenderer_x64.exe` (Build `765779`). `dbghelp_oracle.dll` never spawns `CrashReporter.exe`.

1. Copy `build/win64/dbghelp_oracle.dll` to `<DST>\bin64\dbghelp.dll` (back up any existing `dbghelp.dll` first).
2. Launch DST with `STARVEJIT_REPORTS=0`, `STARVEJIT_ORACLE_LOG=C:\Temp\vanilla.jsonl` (and optional `STARVEJIT_ORACLE_DUMP_CHUNKS=C:\Temp\chunks_v`).
3. Swap in `build/win64/dbghelp_trace.dll` as `<DST>\bin64\dbghelp.dll`, set `STARVEJIT_ORACLE_LOG=C:\Temp\starvejit.jsonl` (with `STARVEJIT_DST_JIT=0` or `1`), and repeat.
4. Diff with `python3 tools/oracle_diff.py vanilla.jsonl starvejit.jsonl --chunks-a chunks_v --chunks-b chunks_sj`.

## Environment Variables

| Variable | Default | Description |
|---|---|---|
| `STARVEJIT_ORACLE_LOG` | *(unset)* | Output JSONL path. Tracing is disabled unless this or `STARVEJIT_ORACLE_DUMP_CHUNKS` is set. |
| `STARVEJIT_ORACLE_EVENTS` | `load,pcall,err` | Comma-separated event groups: `load`, `pcall`, `err`, `call`, `dump`, `field`, `compat`, `tick`, `overlay`, `all` (excludes `hook`), `hook`. |
| `STARVEJIT_ORACLE_DUMP_CHUNKS` | *(unset)* | Directory to auto-save every `LOADBUF`/`lua_load`/`DUMP` payload as `<seq>_<fnv1a64>.lua`, `.luac`, or `_dump.luac`. |
| `STARVEJIT_ORACLE_FILTER` | *(empty)* | Substring filter matching chunk name, filename, sanitized error/message, or field key. |
| `STARVEJIT_ORACLE_SNAP_ON_ERR` | `0` | Set `1` to snapshot top-Lua-frame `locals` and `upvals` on every `ERROR` and failing `PCALL_OUT`. |
| `STARVEJIT_ORACLE_NO_BT` | `0` | Set `1` to disable automatic Lua callstack (`bt`) capture on error (enabled by default). |
| `STARVEJIT_ORACLE_RING` | `0` | Flight-recorder ring buffer capacity (`64..131072` events). Buffers in memory and flushes automatically on `ERROR`, crash (`SIGSEGV`/`SIGABRT`/VEH), or clean exit. |
| `STARVEJIT_ORACLE_TICK_EVERY` | `64` | Top-level `pcall` cadence for `TICK` rolling checksum checkpoints when `tick` group is enabled. |
| `STARVEJIT_ORACLE_HOOK` | `0` | Opt-in C-level `lua_sethook` tracing (**OFF by default** because `debug.gethook()` detects it). |
| `STARVEJIT_ORACLE_HOOK_MASK` | `cr` | Hook mask (`c`=call, `r`=return, `l`=line) when `STARVEJIT_ORACLE_HOOK=1`. |
| `STARVEJIT_ORACLE_HOOK_FILTER` | *(empty)* | Source substring filter scoping `HOOK` events to target files/chunks. |
| `STARVEJIT_ORACLE_OVERLAY` | `1` *(trace)* | StarveJIT-only diagnostic overlay channel (`SJ_REENTRY`, `SJ_JIT_TRACE`). Set `0` to disable. |
| `STARVEJIT_ORACLE_OVERLAY_EXITS` | `0` | Set `1` to also include JIT `TEXIT` side-exit events in the StarveJIT overlay channel. |
| `STARVEJIT_ORACLE_FLUSH` | `0` | Set `1` to `fflush` after every single event. |
| `STARVEJIT_ORACLE_DISABLE` | `0` | Set `1` to completely bypass oracle attachment. |

## Normalized JSONL Schema

Volatile hex pointers (`0x[0-9a-fA-F]+` and Win64 MSVC `%p` addresses) in errors and backtraces are normalized to `0xPTR` so diffs stay clean across processes and platforms.

- **`load`**:
  - `LOADBUF`: `name`, `len`, `hash` (FNV-1a 64-bit), `is_bytecode`, `rc`, `err` *(when `rc != 0`)*
  - `LOADFILE`: `filename`, `rc`, `err` *(when `rc != 0`)*
- **`pcall`**:
  - `PCALL_IN`: `depth`, `nargs`, `nresults`, `errfunc`
  - `PCALL_OUT`: `depth`, `nargs`, `nresults`, `errfunc`, `rc`, `err` *(when `rc != 0`)*, `bt`, optional `locals`/`upvals`
- **`err`**:
  - `ERROR`: `depth`, `msg`, `bt`, optional `locals`/`upvals`
- **`call`**: `CALL_IN` / `CALL_OUT` (`depth`, `nargs`, `nresults`)
- **`dump`**: `DUMP` (`len`, `hash`, `rc`)
- **`field`**: `GETFIELD` / `SETFIELD` (`key`, `val_type`)
- **`compat`**: `SETFENV`, `GETFENV`, `SETMT`, `GETMT`, `RESUME_IN`, `RESUME_OUT`, `GC`, `REQUIRE`
- **`tick`**: `TICK` (`tick`, `reason`, `pcalls`, `loads`, `errs`, `checksum`)
- **`hook`** *(opt-in)*: `HOOK` (`what`, `src`, `line`, `name`)
- **StarveJIT Diagnostic Overlay (`"overlay": true`)**:
  - `SJ_REENTRY`: flags Lua C-API re-entry while a JIT trace is active (`api`, `last_trace`, `last_loc`, `bt`)
  - `SJ_JIT_TRACE`: JIT trace lifecycle (`kind`: `stop`/`abort`/`flush`, `trace`, `src`, `line`, `detail`)
  - `SJ_JIT_EXIT`: JIT trace exit (`trace`, `exit`)
  - `RING_FLUSH`: flight-recorder ring flush header (`trigger`, `events`, `dropped`)

## Analyzing & Diffing (`tools/oracle_diff.py`)

```bash
# Pinpoint first divergence with StarveJIT overlay annotations & chunk diffs
python3 tools/oracle_diff.py vanilla.jsonl starvejit.jsonl \
  --chunks-a chunks_vanilla --chunks-b chunks_sj

# Directly parse and structurally diff two Lua 5.1 .luac binary chunks
python3 tools/oracle_diff.py --diff-luac vanilla_chunk.luac sj_chunk.luac

# Strict callstack comparison or JSON output for automation
python3 tools/oracle_diff.py vanilla.jsonl starvejit.jsonl --strict-bt --json
```
