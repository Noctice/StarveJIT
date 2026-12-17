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

### Win64 Client-Exclusive (`dst/opt/sj_dst_opt_win64.c`)

| Variable | Default | Description |
|---|---|---|
| `STARVEJIT_DST_CLIENT_NET_BUDGET_MS` | `5.0` | Per-frame millisecond budget for Client Opt 3 (`NetPace` packet-boundary pacing & `PhysDefer` 16-body Bullet wake slices). Set to `0` to disable Opt 3 pacing. Note: `CONSTRUCT..SERIALIZE` within a single packet always completes atomically regardless of budget. |
| `STARVEJIT_DST_OPT_BLOOM_CULL` | `1` (ON) | Set to `0` to disable Opt 7 bit-identical bloom occluder culling. |
| `STARVEJIT_DST_OPT_UNIFORM_CACHE` | `1` (ON) | Set to `0` to disable Opt 8 GLES2 uniform value/hash cache and `fastanim_bones` trim. |
| `STARVEJIT_DST_OPT_RENDERBUFFER_RELEASE` | `1` (ON) | Fix invalid primary depth/stencil attachments after repeated window resizes or frontend resets on Build 765779. Set to `0` and restart to restore the stock release path. Independent of animation caching. |
| `STARVEJIT_DST_OPT_ANIM_MESH_CACHE` | `1` (ON) | The Win64 client uses the animation mesh cache by default on Build 765779. Set to `0` and restart DST to restore native FastAnim. This switch is independent of the uniform cache. |
| `STARVEJIT_DST_ANIM_MESH_ENTRIES` | `8192` | Maximum frame cache entries when enabled. Accepts `512`, `4096` or `8192`. Other values use the default. Restart DST after changing it. |
| `STARVEJIT_DST_ANIM_MESH_PAGES` | `5` | Atlas page limit for one cached draw. Accepts `2`, `3`, `4` or `5`. Other values use the default. Set to `2` to disable the extended atlas shader. The two fade options below use separate shaders. Restart DST after changing it. |
| `STARVEJIT_DST_ANIM_CHILDREN` | `1` (ON with mesh cache) | Set to `0` to disable parent mesh ranges, recursive child caching and sibling grouping. |
| `STARVEJIT_DST_ANIM_SIBLINGS` | `1` (ON with children) | Set to `0` to keep parent ranges and independent child caching while drawing single-element children individually. |
| `STARVEJIT_DST_ANIM_CHILD_ADVANCE` | `1` (ON with sibling grouping) | Set to `0` to keep the grouped draws and prepare every child individually. Restart DST after changing this setting. |
| `STARVEJIT_DST_ANIM_SYMBOL_EFFECTS` | `1` (ON with mesh cache) | Set to `0` to return frames with independent symbol colour, lighting or bloom flags to the native loop. Plain replacements and hidden symbols can still use the cache. Restart DST after changing this setting. |
| `STARVEJIT_DST_ANIM_SKIP_TRANSPARENT` | `1` (ON with mesh cache) | Skip a fully transparent final colour pass when the stock world shader and render state guarantee no output. Set to `0` and restart DST to retain the final colour pass. |
| `STARVEJIT_DST_ANIM_STENCIL` | `1` (ON with mesh cache) | Batch the stencil writes of eligible faded animation frames with more than 8 elements. Set to `0` and restart DST to use native stencil writes. |
| `STARVEJIT_DST_ANIM_COMPOSITE` | `1` (ON with mesh cache) | Composite eligible faded animation frames with more than 8 elements at full opacity, then fade the result once. This changes how translucent layers overlap. Set to `0` and restart DST to restore native per-element opacity independently of stencil batching. |

The Win64 client logs `RenderbufferRelease=ON` when the fix is active. DST's resource manager owns the GL renderbuffers, including the shared depth/stencil buffer. The fix skips two early deletions that use manager indices as GL names. It preserves deferred cleanup, shutdown and framebuffer status checks. A signature mismatch leaves both calls unchanged and logs `SKIP`. The fix does not address unrelated loading delays or other causes of `GL_FRAMEBUFFER_INCOMPLETE_ATTACHMENT`.

When enabled, StarveJIT skips native FastAnim lookup and construction. It copies the primary vertex stream when DST uploads a Build, even if DST keeps no CPU copy. The first eligible draw bakes a local-space mesh for that Build and animation frame. Subsequent instances reuse the GPU buffer with their own world transform and colour. This reduces submissions within one instance. It does not batch separate entities.

The v1.2.7 client plugin host yields `DrawAnimFrame` before dispatching a `plugin.json` entry such as `dst_animation_tween`. This also restores the child call, re-enables native FastAnim and releases CPU Build copies. BoneTrim and the mesh cache stay off for the rest of that process. Existing GPU buffers are released at renderer shutdown. Look for `yielded DrawAnimFrame` after the initial startup log. Ordinary Lua mods using only `modmain.lua` do not trigger this handoff.

Ordinary world frames with 2–512 elements are eligible. The baker can read up to 65,532 input vertices. Each mesh must fit in 8,190 output vertices after simplification, including any grouped children. The non-skinned world and bloom shaders share geometry and keep their own render state. The cache accepts up to 32 sorted hidden layer hashes (including SNOW) and 32 symbol map entries. It compares hidden layers, hidden symbols and `OverrideSymbol` replacements (Build and symbol) on every lookup. Hidden elements and missing symbol frames are skipped before assigning texture pages. At least two drawable elements must remain.

DST can render a faded animation twice in the world pass. The first draw sequence still writes a stencil reference for each visible element. The second can be skipped only when the final colour matrix is all zero, the original world fragment shader matches, blending preserves the destination, and neither depth nor stencil can change. Child attachments and independent symbol colour prevent the skip. Bloom retains its own coverage even when the world colour is transparent. The shutdown counter `skipped_colour_passes` counts omitted animation passes, each of which can contain many draws.

Both fade options use the frame's total element count before hidden layers, hidden symbols or missing symbol frames are removed. Frames with 9–512 elements qualify even when only one element remains visible. Frames with up to 8 elements keep native stencil writes and per-element opacity. The fully transparent skip above remains independent. Both options require the known Build 765779 world shaders, a single-sample 8-bit stencil and disabled depth testing. Child attachments, custom ordering, independent symbol effects, unsupported states and setup failures fall back to native drawing. Bloom stays separate.

The first pass keeps the original Build triangles, UVs and per-element world transforms. Each Build can contribute up to two pages to this pass, with up to five across all Builds. A private shader writes the visible element IDs in batches of up to 48 into one reusable RGBA8 texture. References begin at 2 and saturate at 255. Up to nine draws restore the IDs in the destination stencil, preserving earlier values outside the covered pixels. The first use or a resize can add one validation draw.

The colour pass reuses the same texture for animation opacity values 1–254 out of 255. It draws the cached mesh over transparent black, keeping the original tint and texture alpha. A second draw scales premultiplied RGB and alpha together and blends the result into the scene using the last visible element's stencil reference. Overlapping translucent layers can appear lighter. Earlier objects with higher stencil values can still occlude the group. A projected scissor limits the clear and draws in both passes whenever possible.

The texture uses four bytes per viewport pixel at a zero viewport origin (3.52 MiB at 1280 × 720), up to 4096 × 2160 pixels in total. One raw vertex stream uses at most 65,532 × 20 bytes each in CPU and GPU memory. These resources are separate from the mesh VBO budget and are released on renderer shutdown. Per-frame stencil plans use at most 4 MiB of CPU memory and expire with their mesh. Check `stencil_passes`, `stencil_saved`, `stencil_fallback`, `peak_stencil_plan_bytes`, `composite_passes`, `composite_saved` and `composite_fallback` in the shutdown log. Fallback counts cover failed submissions after setup. Draw savings can be negative for sparse frames. Switching render targets can cost more time than the draws it saves.

Each draw looks up effects by the original symbol, even when the replacement uses another Build. DST's symbol light sets a minimum brightness. The bloom override applies only when the pass enables it. The renderer multiplies the symbol colour matrix by the animation colour matrix in that order. These parameters can change without rebuilding the mesh. Consecutive visible elements with identical final lighting parameters and the same colour source share one draw in the original order. An attachment always ends the range. DST receives the original animation parameters to draw the anchor and its children.

At shutdown, `effect_frames` counts cached animation calls with at least one active effect in the map, even if the symbol is absent from that frame. `effect_ranges` and `effect_elements` count cached draws with independent effects and the visible elements in those draws. The effect list exists only during the call.

Each distinct Build contributing geometry reserves all its atlas pages once, in first-use order. Two single-page Builds or one two-page Build use the stock shader. Three to five pages use a private GLES2 program derived from the active animation shader at runtime. It keeps the vertex stage and replaces the fragment atlas selector, using units 0, 1, 5, 6 and 7. Units 2, 3 and 4 remain available for effects, lighting and ocean textures. No shader files are modified. First use can incur shader compilation time. The private program copies current uniforms on each draw and restores the stock program afterwards. Shutdown logs count three-, four- and five-page submissions and shader fallbacks.

Parent frames use one vertex buffer. When child caching or symbol effects are enabled, each cached multi-element frame also stores one shared two-byte end offset per element on the CPU. The renderer checks the current attachment points on each draw, submits the intervening ranges in order and lets DST draw each anchor and visit its children. Attaching or removing a child reuses the same parent mesh. A parent entry stays pinned until its children finish. Eligible children can use independent cached meshes up to eight levels including the root. Deeper calls follow DST's own loop.

At one attachment point, 2–32 consecutive plain children with the same single-element frame, Build, colour, depth, filter, lighting and mirror state can share a draw. Hidden layers, symbol overrides, nested attachments and special timing exclude a child from this group. The cache key includes the ordered local X and Y positions. Moving the parent keeps this mesh reusable. Groups never span separate parents or attachment points. Offsets are freed with the mesh. Shutdown logs include the peak offset bytes, parent ranges, child meshes and grouped children.

On Build 765779 the optional child loop optimization advances to the next unsubmitted child after the first child successfully draws a group. It skips repeated frame lookups, transform preparation, sort setup and recursive calls. An unsuccessful submission leaves the ordinary one-child step intact. If the loop optimization is off or cannot be installed, the recursive entry still suppresses duplicate draws. Check `child_advance=ON` at startup and `skipped_preparations` at shutdown. For a full run with this optimization active, the latter equals `grouped_children` minus `sibling_groups`.

If the page limit is exceeded, the program is unavailable, or a frame uses unsupported per-symbol effects, shaders or passes, DST draws that frame through its per-element loop. Disabling the mesh cache restores native FastAnim. Workloads already accelerated by FastAnim can slow down if many frames fall back.

For standard quads the CPU copy stores two opposite corners. The baker can combine a symbol's trimmed strips into one rectangle (two triangles) if the UV mapping agrees within 0.005 local units and the rectangle does not overlap other quads in the Build's atlas. This samples extra transparent pixels and may affect edges or increase GPU load. If those checks fail or the per-frame scan budget runs out, the baker keeps the original strips.

CPU Build copies use up to 64 MiB. If full, new Builds fall back until reloaded with space available. Unloading the owning asset frees its copy. Unloads and replacement uploads invalidate frame keys. The CPU frame index is allocated separately on the first eligible draw (about 6 MiB at 8,192 entries). GPU vertex data has an independent 64 MiB limit, excluding driver overhead. Each four-way set replaces its least recently used entry when full. The global LRU frees space before an upload would exceed the byte limit. The soft construction budget is 0.5 ms per engine animation tick.

After 60 seconds without a hit, frame entries expire on the renderer thread. Cleanup removes at most 32 idle entries per active animation tick. If drawing stops entirely, cleanup resumes on the next draws or at renderer shutdown. The CPU copies stay available for rebuilding expired meshes. Shutdown logs include peak live buffers, peak vertex bytes, set replacements and byte-budget evictions.

For a local comparison, set `STARVEJIT_REPORTS=0`, restart with the mesh switch set to `0` and then `1`, and compare the same camera and animation. Check `starvejit.log` for `AnimMeshCache=ON` and the first successful upload. Renderer shutdown logs peak source bytes, skipped allocations, hits, uploads, rejected frames, budget deferrals and estimated saved submissions relative to the per-element loop. Verify layering, opacity, snow and symbol changes before evaluating frame times.

### Win64 Unified Dual-Profile Engine (`dst/opt/sj_dst_opt_win64_server.c`)

Master switch is `STARVEJIT_DST_ENGINE_OPT=0`. Individual subsystem switches (all default `1`, set `0` to disable):

- **Physics / Bullet:** `STARVEJIT_DST_BULLET_OPT` (master), `STARVEJIT_DST_BULLET_SLAB`, `STARVEJIT_DST_BT_STEP_FAST_OPT`, `STARVEJIT_DST_BT_INTEG_FAST_OPT`, `STARVEJIT_DST_PHYS_SETSHAPE_OPT`, `STARVEJIT_DST_BT_PHYS_W5_OPT`, `STARVEJIT_DST_PHYS_MASK_INPLACE_OPT`, `STARVEJIT_DST_BT_SYNC_MOTION_OPT`, plus `STARVEJIT_DST_BT_MAX_SUBSTEPS` (integer substep cap).
- **Spatial / Entity / Core:** `STARVEJIT_DST_SPATIAL_OPT`, `STARVEJIT_DST_FINDENTS_V5_OPT`, `STARVEJIT_DST_MAT4_OPT`, `STARVEJIT_DST_STRHASH_OPT`, `STARVEJIT_DST_POSTUPDATE_OPT`, `STARVEJIT_DST_POSTUPD_ENT_OPT`, `STARVEJIT_DST_GETENT_OPT`, `STARVEJIT_DST_EM_UPDATE_OPT`, `STARVEJIT_DST_LUNA_THUNK_OPT`, `STARVEJIT_DST_DIRECT_BRIDGE`, `STARVEJIT_DST_PROXY_FAST_OPT`, `STARVEJIT_DST_IDLE_PREFAULT_OPT`, `STARVEJIT_DST_JIT_FRAME_BUDGET`.
- **Assets / Anim:** `STARVEJIT_DST_LOADLUA_OPT`, `STARVEJIT_DST_ANIM_CACHE_OPT`.
- **Networking / RM3 / NetVars:** `STARVEJIT_DST_RM3_CLEAN_OPT` (master), `STARVEJIT_DST_RM3_SER_V3_OPT`, `STARVEJIT_DST_RM3_FULL_OPT`, `STARVEJIT_DST_RM3_VISMASK_OPT`, `STARVEJIT_DST_RM3_PRESER_OPT`, `STARVEJIT_DST_CLIENT_VIS_OPT`, `STARVEJIT_DST_NV_SET_FAST_OPT`.

### Linux Dedicated Server (`dst/opt/sj_dst_opt_linux.c`)

Master switch is `STARVEJIT_DST_ENGINE_OPT=0`. Individual optimizations follow two legacy naming conventions (checked via `env_opt_enabled(opt_var, no_var)`):
- Descriptive toggle: `STARVEJIT_DST_OPT_<FEATURE>=0` (e.g. `STARVEJIT_DST_OPT_PHYS_SLEEP_SKIP=0`, `STARVEJIT_DST_OPT_MULTITAG_FAST=0`, `STARVEJIT_DST_OPT_PREFAULT_IDLE_R33=0`).
- Historical per-round kill switch: `STARVEJIT_NO_OPT<NN><LETTER>=1` (covering Rounds 19–34 / Opts `60A`–`75D`, plus `STARVEJIT_NO_PREFAULT_IDLE=1`).

To list every active toggle for a specific optimization, grep `env_opt_enabled` in `dst/opt/linux/`.

---

## 4. Crash Reporter, Diagnostics, Packaging & Test Harness Variables

| Variable | Scope | Description |
|---|---|---|
| `SENTRY_DSN` | Reporter & `diagnose.bat` | Fallback DSN when `dsn.txt` is absent (or override in test fixtures). **Test builds reject non-`127.0.0.1` endpoints.** Never pass an auth token as a DSN. |
| `SENTRY_ENVIRONMENT` | Reporter & `diagnose.bat` | Set to `development` for local test captures (default: `production`). |
| `SJ_DIAG_LANG`, `SJ_DIAG_KLEI_DIR`, `SJ_DIAG_STEAM_ROOT`, `SJ_DIAG_INSTALL_LOG`, `SJ_DIAG_FB_URL` | `diagnose.bat` | Override language (`en`/`zh-CN`), Klei log dir, Steam root, installer log path, or fallback upload URL in automated tests. |
| `SJ_REPORTER_DIR` / `SJ_REPORTER_LINUX_DIR` | `tools/release/stage_reporter.sh` | Override production reporter staging directories (`lib/win64/StarveJIT` / `lib/StarveJIT`) during `package_release.sh` / `package_workshop.sh`. |
| `STARVEJIT_DST_BIN_DIR` / `STARVEJIT_PGO_EXTRA_LUA` | `tools/release/build_pgo.sh` | Override Linux DST Dedicated Server `bin64/` path or add extra Lua training scripts during 3-stage PGO+LTO builds. |
| `STARVEJIT_SERVER_DIR` | `tools/install.sh` | Override Linux dedicated server install directory. |
| `DST_WIN64_SERVER` / `DST_WIN64_CLIENT` | `tools/verify_win64_rvas.py`, `tests/dst/test_win64_rvas.py` | Paths to Build 765779 Win64 Server and Client executables for PE64 RVA & disassembly verification. |
| `STARVEJIT_WINE` | `tests/run_tests_win64.py` | Explicit path to `wine64`/`wine` binary for standalone Win64 VM smoke tests. |
| `SJ_REPORTER_TEST_BIN` / `SJ_REPORTER_WINE` | `tests/reporter/test_reporter.py` | Override reporter test build dir and opt into Wine execution for reporter fixtures. |
