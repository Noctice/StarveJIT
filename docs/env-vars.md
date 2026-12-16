# StarveJIT Environment Variables Reference

This document catalogs the supported runtime, VM, engine, crash-reporter, diagnostic, and build/test environment variables in StarveJIT.

Boolean toggles generally treat `"0"` (or case-insensitive `0`/`false`/`off`/`no` for `STARVEJIT_REPORTS`) as disabled and `"1"` as enabled.

---

## 1. Core Injector, Recovery & Safety Toggles (Windows & Linux)

| Variable | Default | Scope | Description |
|---|---|---|---|
| `STARVEJIT_DST_DISABLE` | unset (`0`) | Injectors | Set to `1` to completely bypass StarveJIT injection and run Vanilla DST without uninstalling. |
| `STARVEJIT_DST_JIT` | `1` (ON) | Injectors | Set to `0` to run StarveJIT in interpreter-only mode (disables Trace JIT and MJIT). |
| `STARVEJIT_REPORTS` | `1` (ON) | Injectors & Reporter | Controls automatic Sentry crash reporting (`0`/`false`/`off`/`no` disables; `1`/`true`/`on`/`yes` forces on). Overrides per-user `reporting.disabled` marker. **Always set `STARVEJIT_REPORTS=0` during local dev/live testing.** |
| `STARVEJIT_DST_ENGINE_OPT` | `1` (ON) | Injectors & Engine Opts | Master switch for all native C++ DST engine hooks (`0` disables all C++ engine opts while keeping the StarveJIT Lua VM active). |
| `STARVEJIT_DST_DIRECT_BRIDGE` | `1` (ON) | Injectors & Engine Opts | Set to `0` to disable Direct-to-Native C++ JIT leaf intrinsics (271 Linux / 251 Win64). |
| `STARVEJIT_DST_PLUGINS` | Client: `1`, Server: `0` | Injectors | Controls the `DontStarveLuaJIT2`-compatible Lua plugin host (`plugin.json` / `plugin_main.lua` with isolated `ffi`/`jit`/`io2` surface). Set to `0` to disable on Client; set to `1` to opt in on Dedicated Server. |
| `STARVEJIT_DST_OWN_ALLOC` | `1` (ON) | Injectors | Use StarveJIT's allocator instead of DST's allocator (`0` reverts to Klei's allocator). |
| `STARVEJIT_DST_AUTO_GC` | `0` (OFF) | Injectors | By default DST drives GC explicitly via Klei's `lua_gc(L, 8, flag)` extension; set `1` to keep automatic GC enabled. |
| `STARVEJIT_DST_ALLOW_BYTECODE` | `0` (OFF) | Injectors | By default DST injection rejects precompiled (`\x1b`) bytecode chunks identically to Vanilla DST (`"<name>: Disallowed functionality in precompiled chunk"`); set `1` to allow loading precompiled Lua 5.1 bytecode inside DST. |
| `STARVEJIT_DST_DEBUG` | `0` (OFF) | Injectors | Set to `1` for verbose panic/pcall and hook diagnostics in the StarveJIT log. |
| `STARVEJIT_DST_LOG` | platform default | Injectors, Reporter, Diagnose | Override log file path (default on Win64: `<bin64>\starvejit_dst.log` or `%TEMP%`; on Linux: stderr / temp log). |
| `STARVEJIT_NO_MALLOPT` | `0` (OFF) | Linux Injector | Set to `1` to skip glibc `mallopt()` arena/trim tuning on Linux dedicated servers. |

---

## 2. VM, JIT, Method JIT, GC & Memory Toggles (`vm/src/`)

| Variable | Default | Scope | Description |
|---|---|---|---|
| `STARVEJIT_MJIT` | `1` (ON, Linux x64 only) | `lj_mjit.c` | Set to `0` to disable Tier-1 Baseline Method JIT (falls back to interpreter + Tier-2 Trace JIT). |
| `STARVEJIT_MJIT_HOTFUNC` | `4` | `lj_mjit.c` | Call-count threshold before compiling a function with Tier-1 MJIT. |
| `STARVEJIT_MJIT_T2_HOTFUNC` | `48` | `lj_mjit.c` | Promotion countdown from Tier-1 MJIT to Tier-2 Trace JIT for hot fixed-arg functions (`0` disables promotion). |
| `STARVEJIT_MJIT_MAX_MB` | `128` (max `4096`) | `lj_mjit.c` | Maximum MJIT machine-code pool size in MiB. |
| `STARVEJIT_MJIT_STATS` | `0` | `lj_mjit.c` | Set to `1` to print Tier-1 MJIT compile statistics on VM shutdown. |
| `STARVEJIT_JIT_FRAME_BUDGET_US` | `0` (disabled) | `lj_trace.c` / `lj_mjit.c` | Per-frame combined trace + method compilation budget in microseconds (opt-in). |
| `STARVEJIT_GC_DEFER_FRAME_US` | `10000` (10 ms) | `lj_state.c` | Heavy-frame GC deferral threshold in microseconds (capped at a 12-frame streak). |
| `STARVEJIT_SLAB_RESERVE_MB` | `32` (max `128`) | `lj_gc.c` | Boot-time GC slab superblock reserve size in MiB (`0` disables pre-reserve). |
| `STARVEJIT_TNEW_PRESIZE` | `0` (OFF in DST) | `lj_state.c` | Adaptive table capacity pre-sizing. **Kept OFF by default in DST** for strict PR-6 `pairs()`/`next()` order parity. |
| `STARVEJIT_TNEW_TEMPLATE` | `1` (when presize ON) | `lj_state.c` | Kill switch (`0`) for `SJProtoTpl` table-template cloning when `STARVEJIT_TNEW_PRESIZE=1`. |
| `STARVEJIT_SHAPE` / `STARVEJIT_NO_SHAPE` | `SHAPE=0` (opt-in) | `lj_state.c` | Experimental hidden-class (`SJShape`) table optimization. Opt-in via `STARVEJIT_SHAPE=1`; force off via `STARVEJIT_NO_SHAPE=1`. |
| `STARVEJIT_EAGER_THP` | `0` (OFF) | `sj_page_policy.h` | Set to `1` to enable eager 2 MiB transparent huge page pools on managed Linux hosts. |
| `STARVEJIT_MCODE_LOG` | unset | `sj_profiler.c` | Output path for binary emitted-code captures (only active when VM is built with `-DSTARVEJIT_MCODE_DIAGNOSTICS=1`; decoded by `tools/sjcode.py`). |

---

## 3. DST Engine Optimization Toggles (`dst/`)

### Win64 Client-Exclusive (`dst/sj_dst_opt_win64.c`)

| Variable | Default | Description |
|---|---|---|
| `STARVEJIT_DST_CLIENT_NET_BUDGET_MS` | `5.0` | Per-frame millisecond budget for Client Opt 3 (`NetPace` packet-boundary pacing & `PhysDefer` 16-body Bullet wake slices). Set to `0` to disable Opt 3 pacing. Note: `CONSTRUCT..SERIALIZE` within a single packet always completes atomically regardless of budget. |
| `STARVEJIT_DST_OPT_BLOOM_CULL` | `1` (ON) | Set to `0` to disable Opt 7 bit-identical bloom occluder culling. |
| `STARVEJIT_DST_OPT_UNIFORM_CACHE` | `1` (ON) | Set to `0` to disable Opt 8 GLES2 uniform value/hash cache and `fastanim_bones` trim. |
| `STARVEJIT_DST_OPT_ANIM_MESH_CACHE` | `0` (OFF) | Set to `1` to try the experimental Win64 client animation mesh cache on Build 765779. Works independently of the uniform cache. |

When enabled, StarveJIT skips native FastAnim lookup and construction. It copies the primary vertex stream when DST uploads a Build, even if DST keeps no CPU copy. The first eligible draw bakes a local-space mesh for that Build and animation frame. Subsequent instances reuse the GPU buffer with their own world transform and colour. This reduces submissions within one instance. It does not batch separate entities.

Ordinary world frames with 2–512 elements and up to 8,190 input vertices are eligible. The cache supports up to 32 plain `OverrideSymbol` mappings per state. It compares the original symbol, replacement Build and replacement symbol on every lookup, so identical outfits can share a mesh. A missing replacement frame is skipped as in DST. The world shader uses slots 0 and 1 for up to two single-atlas Builds actually drawn in the frame. A third Build, multi-atlas Builds, per-symbol effects, attachments, special shaders or unsupported passes send the whole frame through DST's per-element loop without splitting it into batches. Disabling the option restores native FastAnim. Workloads already accelerated by FastAnim can slow down if many frames fall back.

For standard quads the CPU copy stores two opposite corners. The baker can combine a symbol's trimmed strips into one rectangle (two triangles) if the UV mapping agrees within 0.005 local units and the rectangle does not overlap other quads in the Build's atlas. This samples extra transparent pixels and may affect edges or increase GPU load. If those checks fail or the per-frame scan budget runs out, the baker keeps the original strips.

The CPU cache uses up to 64 MiB. If full, new Builds fall back until reloaded with space available. Unloading the owning asset frees its copy. Unloads and replacement uploads invalidate frame keys. The GPU cache holds up to 512 entries and less than 64 MiB of vertex data, with a soft 0.5 ms construction budget per engine animation tick. After 60 seconds without a hit, frame entries expire on the renderer thread. A sweep covers all sets over 16 active animation ticks. If drawing stops entirely, cleanup resumes on the next draws or at renderer shutdown. The CPU copies stay available for rebuilding expired meshes. Capacity eviction still applies.

For a local comparison, set `STARVEJIT_REPORTS=0`, restart with the mesh switch set to `0` and then `1`, and compare the same camera and animation. Check `starvejit.log` for `AnimMeshCache=ON` and the first successful upload. Renderer shutdown logs peak source bytes, skipped allocations, hits, uploads, rejected frames, budget deferrals and estimated saved submissions relative to the per-element loop. Verify layering, opacity, snow and symbol changes before evaluating frame times.

### Win64 Unified Dual-Profile Engine (`dst/sj_dst_opt_win64_server.c`)

Master switch is `STARVEJIT_DST_ENGINE_OPT=0`. Individual subsystem switches (all default `1`, set `0` to disable):

- **Physics / Bullet:** `STARVEJIT_DST_BULLET_OPT` (master), `STARVEJIT_DST_BULLET_SLAB`, `STARVEJIT_DST_BT_STEP_FAST_OPT`, `STARVEJIT_DST_BT_INTEG_FAST_OPT`, `STARVEJIT_DST_PHYS_SETSHAPE_OPT`, `STARVEJIT_DST_BT_PHYS_W5_OPT`, `STARVEJIT_DST_PHYS_MASK_INPLACE_OPT`, `STARVEJIT_DST_BT_SYNC_MOTION_OPT`, plus `STARVEJIT_DST_BT_MAX_SUBSTEPS` (integer substep cap).
- **Spatial / Entity / Core:** `STARVEJIT_DST_SPATIAL_OPT`, `STARVEJIT_DST_FINDENTS_V5_OPT`, `STARVEJIT_DST_MAT4_OPT`, `STARVEJIT_DST_STRHASH_OPT`, `STARVEJIT_DST_POSTUPDATE_OPT`, `STARVEJIT_DST_POSTUPD_ENT_OPT`, `STARVEJIT_DST_GETENT_OPT`, `STARVEJIT_DST_EM_UPDATE_OPT`, `STARVEJIT_DST_LUNA_THUNK_OPT`, `STARVEJIT_DST_DIRECT_BRIDGE`, `STARVEJIT_DST_PROXY_FAST_OPT`, `STARVEJIT_DST_IDLE_PREFAULT_OPT`, `STARVEJIT_DST_JIT_FRAME_BUDGET`.
- **Assets / Anim:** `STARVEJIT_DST_LOADLUA_OPT`, `STARVEJIT_DST_ANIM_CACHE_OPT`.
- **Networking / RM3 / NetVars:** `STARVEJIT_DST_RM3_CLEAN_OPT` (master), `STARVEJIT_DST_RM3_SER_V3_OPT`, `STARVEJIT_DST_RM3_FULL_OPT`, `STARVEJIT_DST_RM3_VISMASK_OPT`, `STARVEJIT_DST_RM3_PRESER_OPT`, `STARVEJIT_DST_CLIENT_VIS_OPT`, `STARVEJIT_DST_NV_SET_FAST_OPT`.

### Linux Dedicated Server (`dst/sj_dst_opt_linux.c`)

Master switch is `STARVEJIT_DST_ENGINE_OPT=0`. Individual optimizations follow two legacy naming conventions (checked via `env_opt_enabled(opt_var, no_var)`):
- Descriptive toggle: `STARVEJIT_DST_OPT_<FEATURE>=0` (e.g. `STARVEJIT_DST_OPT_PHYS_SLEEP_SKIP=0`, `STARVEJIT_DST_OPT_MULTITAG_FAST=0`, `STARVEJIT_DST_OPT_PREFAULT_IDLE_R33=0`).
- Historical per-round kill switch: `STARVEJIT_NO_OPT<NN><LETTER>=1` (covering Rounds 19–34 / Opts `60A`–`75D`, plus `STARVEJIT_NO_PREFAULT_IDLE=1`).

To list every active toggle for a specific optimization, grep `env_opt_enabled` in `dst/sj_dst_opt_linux.c`.

---

## 4. Crash Reporter, Diagnostics, Packaging & Test Harness Variables

| Variable | Scope | Description |
|---|---|---|
| `SENTRY_DSN` | Reporter & `diagnose.bat` | Fallback DSN when `dsn.txt` is absent (or override in test fixtures). **Test builds reject non-`127.0.0.1` endpoints.** Never pass an auth token as a DSN. |
| `SENTRY_ENVIRONMENT` | Reporter & `diagnose.bat` | Set to `development` for local test captures (default: `production`). |
| `SJ_DIAG_LANG`, `SJ_DIAG_KLEI_DIR`, `SJ_DIAG_STEAM_ROOT`, `SJ_DIAG_INSTALL_LOG`, `SJ_DIAG_FB_URL` | `diagnose.bat` | Override language (`en`/`zh-CN`), Klei log dir, Steam root, installer log path, or fallback upload URL in automated tests. |
| `SJ_REPORTER_DIR` / `SJ_REPORTER_LINUX_DIR` | `tools/stage_reporter.sh` | Override production reporter staging directories (`lib/win64/StarveJIT` / `lib/StarveJIT`) during `package_release.sh` / `package_workshop.sh`. |
| `STARVEJIT_DST_BIN_DIR` / `STARVEJIT_PGO_EXTRA_LUA` | `tools/build_pgo.sh` | Override Linux DST Dedicated Server `bin64/` path or add extra Lua training scripts during 3-stage PGO+LTO builds. |
| `STARVEJIT_SERVER_DIR` | `tools/install.sh` | Override Linux dedicated server install directory. |
| `DST_WIN64_SERVER` / `DST_WIN64_CLIENT` | `tools/verify_win64_rvas.py`, `tests/dst/test_win64_rvas.py` | Paths to Build 765779 Win64 Server and Client executables for PE64 RVA & disassembly verification. |
| `STARVEJIT_WINE` | `tests/run_tests_win64.py` | Explicit path to `wine64`/`wine` binary for standalone Win64 VM smoke tests. |
| `SJ_REPORTER_TEST_BIN` / `SJ_REPORTER_WINE` | `tests/reporter/test_reporter.py` | Override reporter test build dir and opt into Wine execution for reporter fixtures. |
