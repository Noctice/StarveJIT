# StarveJIT Architecture Map

Single-stop lookup from any **Opt #**, **VM subsystem**, **Verifier (#1–#8)**, or **tool** to its exact file path (DST Build `765779` 64-bit). All `*.inc` slices are compiled via their thin single-TU `.c` unity driver for zero `.text` diff.

## 1. Top-Level Directory Map

| Path | Role |
|---|---|
| `vm/src/` | LuaJIT 2.1 VM (`-DSTARVEJIT=1`) + StarveJIT unity slices in `mjit/`, `profiler/`, `luac51/` and verifiers `sj_*_verify.h`. |
| `dst/` | DST integration: `inject/`, `opt/` (`linux/`, `win64_engine/`, `win64_client/`), `plugins/`, `telemetry/`, `reporter/`, `oracle/`, `scripts/`. Build artifacts go to `build/dst/`. |
| `tests/` | Domain-grouped tests (`tests/README.md`): `conformance/{core,gc,jit,mjit,rounds}/`, `c_api/{vm,dst_linux,dst_win64,plugins}/`, `dst/`, `fuzz/`, `reporter/`, `upstream/luajit/`, `dst_gameplay/` (incl. `stress/{scripts,analysis}/`). |
| `tools/` | 13 root entries: CLIs (`sjprof.py`, `sjcode.py`, `verify_bin_cfg.py`, `verify_win64_rvas.py`, `check_repo_invariants.py`, `oracle_{diff,run}.py`, `install.{sh,ps1}`, `starvejit-prof`) + packages `bin_cfg/`, `sjprof_lib/`, `release/`. |
| `docs/` | Architecture & ops guides (`env-vars.md`, `updating-dst-build.md`, `windows-crash-reporting.md`, `machine-code-765779.md`, `oracle-tracing.md`, `stress-765779.md`). |
| `workshop/` | Client-only Steam Workshop companion mod (`modinfo.lua` is the version SSOT). |

## 2. Linux DST Engine Opts (`Opt 1`..`Opt 75D`)
Unity driver: `dst/opt/sj_dst_opt_linux.c` (`dst/opt/sj_dst_opt_linux.h`) → `dst/opt/linux/`:

| Slice (`dst/opt/linux/...`) | Opts / Subsystems |
|---|---|
| `01_rvas_765779.inc` | All Build `765779` ELF64 PIE `DST_OFF_*` RVAs, macros & shared struct layouts |
| `02_patch_infra.inc` | Trampoline/detour/vtable patcher + **Opt 1–3** (base patches, allocator/init) |
| `03_unit_kernels_r22_r34.inc` | Unit-testable kernels Rounds 22–28, 33B, 34B (**Opt 64A–75D**) |
| `04_unit_kernels_r19_r21_r29.inc` | Unit-testable kernels Rounds 19–21, 29 (**Opt 62A–64B, 70A-2, 72A–72D**) |
| `05_entity_postupdate_btadj.inc` | **Opt 4** (`PostUpdateComponents`), **Opt 5** (Bullet adj), **Opt 6** (`SpatialHash::UpdatePosition`), **Opt 38/51A/60C/61C/72B-1/74F-1/75B-2** |
| `06_guid_rm3_vismask.inc` | **Opt 7** (`GetEntityByGUID`), **Opt 8** (64-slot `UpdateReplicaVisibilityMask`/RM3), **Opt 34A/39A/39D/45/50D/71D/74C/75A-2** |
| `07_netvar_dirty_bitset.inc` | **Opt 10** (`cEntity` NetVar dirty bitset + `0x1a9=0x02` re-arm), **Opt 34C/47A/61A-2/75A-1** |
| `08_netvar_rbtree_and_events.inc` | **Opt 74A** side-buffer, **Opt 53D** `net_ushortarray`, RB-tree slabs, dirty-event filters (**Opt 25A/B, 26B, 37, 39C, 43, 47C, 53A/B, 59A/E, 61A-1, 70C**) |
| `09_netvar_dispatch_tiles.inc` | **Opt 52/56** event dispatch, **Opt 11** (`cNetworkTileChunk`), **Opt 12** (headless AnimState), **Opt 31B/47B/59D-4/73C-4** |
| `10_db_core_leaves.inc` | **Opt 13/27/35/39B/40/41/49/50A-B/58/64A/66C-3/68B** Direct-Bridge core kernels & core leaf wrappers |
| `11_db_specs_and_index_cache.inc` | `g_dst_direct_specs[]`, **Opt 41** `PostSpawn`, **Opt 35** `AnimState`, **Opt 61B/62A/64A** `__index` & batch MT cache |
| `12_db_ext_leaves.inc` | Extended Direct-Bridge leaves Rounds 17–34 (**Opt 60D, 62B-2, 63C, 64B/C, 67D, 68D, 69A, 70E, 71A/F-2, 73E, 74E-1, 75D-1**) |
| `13_db_register_and_tvalue.inc` | **Opt 73E** zero-Lua-API TValue hooks + `sj_dst_opt_linux_register_direct()` |
| `14_entity_lifecycle_empu.inc` | **Opt 14** (`FixedUpdate`), **Opt 15/16** (`RM3`/`mAwakeEntities`), **Opt 46B/C, 51B, 57, 59B/D-3, 69C** (`EMPU v6`), **Opt 70B/73C-2/74F-2** |
| `15_spatial_findentities.inc` | **Opt 17/60A/B/61C-D/73B/74D-2** (`SpatialHash`/`FindEntities`), **Opt 44/48B** (`QueryTwoCircles`), **Opt 18** (deferred broadphase), **Opt 20B** |
| `16_luna_proxies_sleep.inc` | **Opt 23/64B/65A–D** proxies, **Opt 66A** Bullet slab, **Opt 66B/67C** 33 Luna thunks, **Opt 20A/46A/54A/70D/71B** sleep pred |
| `17a_wake_pacing.inc` | **Opt 20C** (`OnEntityWake` FIFO burst pacing), **Opt 26C/33/59B-2/62C-D/63D/67A/69D-1/71E/75C** |
| `17b_bt_step_st.inc` | **Opt 21/21A–D/28A/48A/55A/59C-1/67B/68C/69B/69D-2/70A/74B-1** Bullet single-thread step/narrowphase/AABB |
| `18_bullet_mt_narrowphase.inc` | **Opt 42/42C/55B–C/59C-2/59D-2/60B-3/70A-2/72A-1/3/74B-3** worker pool, stackless `btQuantizedBvh`, parallel pairs |
| `19a_bullet_mt_solver.inc` | **Opt 42D/55D/59C-3/71C-2/72A-2/5/73D-2/4** 128-color giant-island parallel constraint solver |
| `19b_bullet_mt_broadphase.inc` | **Opt 59C-4/59D-1/71C-1/72A-4/72D-2/73A** motion sync, parallel `btDbvt`, `phys-mask-inplace`, `updateAabbs` |
| `20a_transform_netvar_nodes.inc` | **Opt 22** (`Transform`), **Opt 24/25/39A/50C/53C/61A-3** (`cNetVar`), **Opt 26–33** (`cNode`/`NetworkIDManager`), **Opt 74E-3** |
| `20b_entity_add_spawn_io.inc` | **Opt 34B** (`Entity:Add*`), **Opt 36/40C/54B-C/60E/61A-4/63A/68A/69E/72C/74E-2** (`SpawnPrefab`/`CreateEntity`), `mmap` ZIP/DiskFS |
| `21_profiler_aba_init.inc` | **Opt 42A** C++ sub-zone profiler, Round 34B (**Opt 74E/75A/75C/75D-2**) installers, `lua_close` ABA hook, `sj_dst_opt_linux_init()` |

## 3. Win64 DST Engine & Client Opts (`Opt 1`..`Opt 32` + Client)
Unified Dual-Profile Engine (runs on **BOTH** Win64 Client & Dedicated Server): `dst/opt/sj_dst_opt_win64_server.c` + `dst/opt/sj_dst_win64_rvas.h` → `dst/opt/win64_engine/`:

| Slice (`dst/opt/win64_engine/...`) | Opts / Subsystems |
|---|---|
| `01_layouts_and_patch.inc` | MSVC x64 struct proofs, `g_srv_rvas`, safe Win64 detour/vtable infra |
| `02_bullet_core_and_math.inc` | **Opt 1A/D/E** (Bullet adj/substep/slab), **Opt 2/28** (JIT budget), **Opt 3** (Mat4), **Opt 4/32** (`StringHash`), **Opt 74E-3** |
| `03_entity_and_spatial.inc` | **Opt 5/30/75B-2** (`PostUpdateComponents`), **Opt 6** (`GetEntityByGUID`), **Opt 7/8/26/29/73B/74D-2/75B-1** (`SpatialHash`/`FindEntities` v5) |
| `04_luna_thunks.inc` | **Opt 9 v3** (33 `Luna<T>::thunk` cached-MT dispatch), **Opt 27/32/72C/74D-1** |
| `05_db_core_leaves.inc` | **Opt 10** core Win64 Direct-Bridge leaves + **Opt 16/20A/61B/62A/64A** kernels |
| `06_db_ext_leaves.inc` | Guarded Physics/Entity/Wave 3–12 Direct-Bridge leaves (**Opt 10/24/32/64A/72D-1/74E-1** + `STARVEJIT-31/63` guards) |
| `07_db_register.inc` | `sj_dst_opt_win64_server_register_direct()` `specs[]` table & client/server registration |
| `08_zip_anim_proxies.inc` | **Opt 11** (Win32 mmap ZIP), **Opt 12** (`FindBuild`/`FindAnim`), **Opt 13** (9 fast C++ proxies), **Opt 73E** |
| `09_rm3_and_netvars.inc` | **Opt 14** (RM3 v4 clean-entity skip + `0x1c1=0x02` re-arm), **Opt 15** (`Update`/`WallUpdate`), **Opt 16** (`nv-lua-set-fast`), **Opt 31/75C** |
| `10_bullet_pipeline_and_vismask.inc` | **Opt 17–22/25/72A-4/72B-2/73A/74B-1** (Bullet pipeline), **Opt 23** (`RM3::SetVisibilityMask`) |
| `11_epochs_and_init.inc` | **Opt 26/29** mutation-safe epoch hooks, client coordination, `sj_dst_opt_win64_engine_init()` |

Client-Exclusive Hooks: `dst/opt/sj_dst_opt_win64.c` (`dst/opt/sj_dst_opt_win64.h`) → `dst/opt/win64_client/`:

| Slice (`dst/opt/win64_client/...`) | Opts / Subsystems |
|---|---|
| `01_host_kernels.inc` | Host-runnable pure-C kernels (Bullet adj, **Opt 7** BloomCull, **Opt 8** UniformCache, **Opt 9A**) |
| `02_client_hooks_base.inc` | Client-only RVAs, detour/trampoline patcher, shared Win64 client hook state |
| `03_opt3_netpace.inc` | **Opt 3** (`OnFramePacket` atomic FIFO NetPace + `PhysDefer` frame-budgeted Bullet wake) |
| `04_opt7_8_bloom_gles2_init.inc` | **Opt 7** (Bloom occluder culling), **Opt 8/8B** (GLES2 UniformCache + BoneTrim), `sj_dst_opt_win64_install()` |

## 4. VM Core StarveJIT Subsystems (`vm/src/`)

| Subsystem | Exact Files |
|---|---|
| **Tier-1 Method JIT (SysV + Win64)** | `vm/src/lj_mjit.{h,c}` → `vm/src/mjit/` (`01_arena_unwind.inc`, `02_runtime_helpers.inc`, `03_x64_emitter.inc`, `04_stubs_table_arith.inc`, `05_stubs_call_dispatch.inc`, `06_stubs_iter_alloc_t2.inc`, `07_bc_compiler.inc`) |
| **SJProf Native Profiler** | `vm/src/sj_profiler.{h,c}` → `vm/src/profiler/` (`01_core_platform.inc`, `02_hooks_zone_gc_jit.inc`, `03_samplers_lifecycle.inc`, `04_writers.inc`, `05_lua_api.inc`) |
| **Lua 5.1 `\x1bLuaQ` Frontend / Dumper** | `vm/src/sj_luac51.{h,c}` → `vm/src/luac51/` (`01_format_reader.inc`, `02_transpiler.inc`, `03_emitter_dump.inc`) |
| **Direct-Bridge VM Intrinsic Core** | `vm/src/luajit_rolling.h` (`SJ_DCALL_*`), `vm/src/lj_ffrecord.{h,c}`, `vm/src/lj_record.c`, `vm/src/lj_opt_mem.c`, `vm/src/vm_x64.dasc` (`vm_jit_ccall_c`) |
| **`6S` / Direct-Bridge Re-Entry Guards** | `vm/src/lj_api.c` (`sj_direct_reentry_guard_top*`, `sj_ccall_reenter_begin/end`), `vm/src/lj_dispatch.h`, `vm/src/lj_state.c` |
| **Pure-C `MSVCR90` `strtod` Parity** | `vm/src/sj_msvcr90_strtod.h` (invoked from `vm/src/lj_lex.c` / `vm/src/lj_strscan.c`; zero external CRT DLL imports) |
| **Win64 SEH / x64 JIT Codegen / Misc** | `vm/src/lj_err.c` (`lj_err_unwind_win`), `vm/src/lj_asm_x86.h`, `vm/src/lj_target_x86.h`, `vm/src/host/buildvm_peobj.c`, `vm/src/sj_dst_core_fast.c`, `vm/src/sj_page_policy.h` |
| **Verifiers #1–#8 (0 release overhead)** | **#1** `vm/src/sj_mcode_verify.h` (x64 MCode) · **#2** `vm/src/lj_mcode.c` (`#ifdef SJ_VERIFIER` High-VA/0xCC) · **#3** `tools/verify_bin_cfg.py` + `tools/bin_cfg/` (Static Binary CFG A/B/C) · **#4** `tests/fuzz/diff_fuzz.py` (Lua 5.1 diff fuzzer) · **#5** `vm/src/sj_gc_verify.h` (GC graph) · **#6** `vm/src/sj_ir_verify.h` (Trace IR/SINK) · **#7** `vm/src/sj_bc_verify.h` (Bytecode) · **#8** `Makefile` `verify-san` (ASan+UBSan+LSan) |

## 5. Injectors, Plugins, Telemetry, Reporter, Oracle & Tooling

| Subsystem | Exact Directories & Entrypoints |
|---|---|
| **Injectors & Win64 `dbghelp` Proxy** | `dst/inject/sj_dst_inject.c` (Linux `LD_PRELOAD`), `dst/inject/sj_dst_inject_win64.c` + `dbghelp_proxy.{S,h}` + `dbghelp.def`, `sj_dst_bindings.{c,h}`, `sj_dst_guid.h` |
| **DST Lua Plugin Host (3.6.x compat)** | `dst/plugins/sj_dst_plugins.{h,c}` → `01_fs_discovery.inc`, `02_json.inc`, `03_io2.inc`, `04_sandbox.inc`, `05_loader.inc` |
| **Telemetry & Crash Recorders** | `dst/telemetry/sj_telemetry{,_vm}.h`, `sj_{linux,win}_crash.h`, `sj_reporter_{linux,win64}.h` |
| **Out-of-Process Crash Reporter** | `dst/reporter/` (`CMakeLists.txt`, `dsn.txt`, `monitor*.{hpp,cpp}`, `report.{hpp,cpp}`, `log.cpp`, `transport.{hpp,cpp}`) |
| **Real-DST Differential Oracle Tracer** | `dst/oracle/sj_dst_oracle_{linux,win64}.c`, `sj_dst_oracle_{sj,trace}.h` + `tools/oracle_{diff,run}.py` |
| **User Scripts & Installers** | `dst/scripts/starvejit-dst-{launch,win64-install,win64-uninstall}` & `starvejit-dst-win64-{install,uninstall,diagnose}.bat`; `tools/install.{sh,ps1}` |
| **Static CFG, RVA & Repo Invariants** | `tools/verify_bin_cfg.py` → `tools/bin_cfg/{c_parser,rva_specs,binary_disasm,check_a_abi,check_b_nofpr,check_c_reentry,runner}.py`; `tools/verify_win64_rvas.py`; `tools/check_repo_invariants.py` (versions, `.bat`/`.ps1` encodings, Workshop BBCode, modularity budgets) |
| **Profiler & Codegen Tooling** | `tools/sjprof.py` (`tools/starvejit-prof`) → `tools/sjprof_lib/{models,parser,analytics,report,cli}.py` + `exporters/`; `tools/sjcode.py` |
| **Release, PGO & Workshop Tooling** | `tools/release/` (`build_pgo.sh`, `build_reporter.ps1`, `stage_reporter.sh`, `package_release.sh`, `package_workshop.sh`, `publish_workshop.py`, `reporter_symbols.py`) |

## 6. Test Suite Hierarchy (`tests/`)

| Path (`tests/...`) | Scope & Runners |
|---|---|
| `conformance/{core,gc,jit,mjit,rounds}/` | Lua 5.1/mod quirks (`core/`), generational/Track A GC (`gc/`), Trace JIT & profiler (`jit/`), split Tier-1 MJIT suites (`mjit/`), per-round regressions `r1`–`r34` (`rounds/`); discovered recursively by `tests/run_tests.py` & `tests/run_tests_win64.py` |
| `c_api/vm/` | Embedded VM/JIT/GC/verifier/Direct-Bridge C-API tests (`make test` · `make verify-vm` · `make verify-san`) |
| `c_api/dst_linux/` | Linux DST Build 765779 engine optimization unit suites `r4`–`r36` (`make test-dst-opt`) |
| `c_api/dst_win64/` | Win64 engine/client/SEH/gather C suites (`server/01..05_*.inc` slices included by `test_dst_opt_win64_server.c`) |
| `c_api/plugins/` | DST Lua plugin host (`test_dst_plugins.c`) & shared GUID lookup (`test_guid_lookup.c`) |
| `dst/` | Linux/Win64 installer tests (`test_linux_setup.py`, `test_win64_setup.ps1`), Win64 RVA tests (`test_win64_rvas.py`), DST bindings C test |
| `dst_gameplay/` | Live DST E2E suite (`run_gameplay_suite.py`, `scenes/`) + `stress/` (`run.py`, `scripts/*.lua`, `analysis/*.py`, `test_analysis.py`) |
| `fuzz/` · `reporter/` · `upstream/luajit/` | Lua 5.1/FFI diff fuzzer (`diff_fuzz.py`), crash reporter loopback tests (`test_reporter.py`), vendored LuaJIT suite (`run_upstream.py`) |
| Top-level runners & tool tests | `run_tests.py`, `run_tests_win64.py`, `run_diff.py`, `run_upstream.py`, `test_sjprof_cli.py`, `test_sjcode.py` |
