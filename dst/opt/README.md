# StarveJIT DST C++ Engine Optimizer Slices (`dst/opt/`)

Each `dst/opt/sj_dst_opt_*.c` is a thin **single-TU unity driver** that `#include`s ordered `.inc` slices below. Keeping all slices in one translation unit guarantees bit-identical `.text` machine code (preserving `static` globals, `static inline`/`always_inline`, `-fPIC` RIP-relative addressing, and `target("no-sse")` XMM purity).

## Linux Dedicated Server (`dst/opt/sj_dst_opt_linux.c` -> `dst/opt/linux/`)

| Slice | Lines | Opts / Subsystems |
|---|---:|---|
| `01_rvas_765779.inc` | 1,759 | Includes, macros, all Build 765779 ELF64 PIE `DST_OFF_*` RVAs |
| `02_patch_infra.inc` | 757 | Shared state, trampoline/detour/vtable patcher, Opt 1–3 |
| `03_unit_kernels_r22_r34.inc` | 2,231 | Unit-testable kernels: Rounds 22–28, 33B, 34B (Opts 64A–75D) |
| `04_unit_kernels_r19_r21_r29.inc` | 1,363 | Unit-testable kernels: Rounds 19–21, 29 (Opts 62A–72D) |
| `05_entity_postupdate_btadj.inc` | 1,865 | Opt 4 (`PostUpdateComponents`), Opt 5 (Bullet adj), Opt 6 (`SpatialHash::UpdatePosition`) |
| `06_guid_rm3_vismask.inc` | 1,785 | Opt 7 (`GetEntityByGUID`), Opt 8 (64-slot `UpdateReplicaVisibilityMask` + RM3) |
| `07_netvar_dirty_bitset.inc` | 1,054 | Opt 10 (`cEntity` NetVar dirty bitset + `0x1a9=0x02` re-arm) |
| `08_netvar_rbtree_and_events.inc` | 2,429 | Opt 74A side-buffer, Opt 53D `net_ushortarray`, RB-tree slabs, dirty-event filters |
| `09_netvar_dispatch_tiles.inc` | 1,671 | Opt 52/56 event dispatch, Opt 11 (`cNetworkTileChunk`), Opt 12 (headless AnimState) |
| `10_db_core_leaves.inc` | 2,103 | Opt 13/27/35 Direct-Bridge core kernels & core leaf wrappers |
| `11_db_specs_and_index_cache.inc` | 1,251 | `g_dst_direct_specs[]`, Opt 41 `PostSpawn`, Opt 35 `AnimState`, Opt 62A/64A `__index` cache |
| `12_db_ext_leaves.inc` | 1,696 | Extended Direct-Bridge leaves & specs (Rounds 17–34, Opts 60D–75) |
| `13_db_register_and_tvalue.inc` | 1,431 | Opt 73E zero-Lua-API TValue hooks + `sj_dst_opt_linux_register_direct()` |
| `14_entity_lifecycle_empu.inc` | 2,357 | Opt 14 (`FixedUpdate`), Opt 15/16 (`RM3`/`mAwakeEntities`), Opt 46B/C, Opt 69C (`EMPU v6`) |
| `15_spatial_findentities.inc` | 2,910 | Opt 17/60A (`SpatialHash`/`FindEntities`), Opt 44 (`QueryTwoCircles`), Opt 18 (deferred broadphase) |
| `16_luna_proxies_sleep.inc` | 2,710 | Opt 23/64B/65A–D proxies, Opt 66A Bullet slab, Opt 66B/67C 33 Luna thunks, Opt 20A/46A/71B sleep |
| `17a_wake_pacing.inc` | 2,145 | Opt 20C (`OnEntityWake` FIFO burst pacing) |
| `17b_bt_step_st.inc` | 1,947 | Bullet single-thread step/narrowphase/AABB (Opts 67B/68C/69B/70A/21) |
| `18_bullet_mt_narrowphase.inc` | 1,685 | Opt 42 worker pool, stackless `btQuantizedBvh`, fused narrowphase, Opt 42C parallel pairs |
| `19a_bullet_mt_solver.inc` | 1,658 | Opt 42D/55D/71C-2/72A-5/73D-4 128-color giant-island solver |
| `19b_bullet_mt_broadphase.inc` | 1,285 | Opt 59D-1 motion sync, parallel `btDbvt`, `phys-mask-inplace`, `updateAabbs` |
| `20a_transform_netvar_nodes.inc` | 2,647 | Opt 22 (`Transform`), Opt 24/25/39 (`cNetVar`), Opt 26–33 (`cNode`/`NetworkIDManager`) |
| `20b_entity_add_spawn_io.inc` | 2,569 | Opt 34B (`Entity:Add*`), Opt 36 (`SpawnPrefab`/`CreateEntity`), `mmap` ZIP/DiskFS |
| `21_profiler_aba_init.inc` | 1,554 | Track 16B C++ sub-zone profiler, Round 34B installers, `lua_close` ABA hook, `sj_dst_opt_linux_init()` |

## Win64 Unified Engine (`dst/opt/sj_dst_opt_win64_server.c` -> `dst/opt/win64_engine/`)

| Slice | Lines | Opts / Subsystems |
|---|---:|---|
| `01_layouts_and_patch.inc` | 630 | MSVC x64 struct proofs, `g_srv_rvas`, safe Win64 detour/vtable infra |
| `02_bullet_core_and_math.inc` | 1,099 | Opt 1A/D/E (Bullet adj/substep/slab), Opt 2/28 (JIT budget), Opt 3 (Mat4), Opt 4/32 (`StringHash`) |
| `03_entity_and_spatial.inc` | 1,824 | Opt 5 (`PostUpdateComponents`), Opt 6 (`GetEntityByGUID`), Opt 7/8/26 (`SpatialHash`/`FindEntities` v5) |
| `04_luna_thunks.inc` | 813 | Opt 9 v3 (Zero-Lua-API 33 `Luna<T>::thunk` cached-MT dispatch + Opt 27) |
| `05_db_core_leaves.inc` | 1,665 | Opt 10 core Win64 Direct-Bridge leaves + Opt 64A/62A kernels |
| `06_db_ext_leaves.inc` | 1,952 | Guarded Physics/Entity/Wave 3–12 Direct-Bridge leaves + STARVEJIT-31 guards |
| `07_db_register.inc` | 903 | `sj_dst_opt_win64_server_register_direct()` spec tables & registration |
| `08_zip_anim_proxies.inc` | 1,352 | Opt 11 (Win32 mmap ZIP), Opt 12 (`FindBuild`/`FindAnim`), Opt 13 (9 fast C++ proxies) |
| `09_rm3_and_netvars.inc` | 1,415 | Opt 14 (RM3 v4 11-class clean-entity skip), Opt 15 (`Update`/`WallUpdate`), Opt 16 (`nv-lua-set-fast`) |
| `10_bullet_pipeline_and_vismask.inc` | 1,932 | Opt 17–22 (Bullet pipeline), Opt 23 (`RM3::SetVisibilityMask`) |
| `11_epochs_and_init.inc` | 667 | Opt 26 mutation-safe epoch hooks, client coordination, unified `sj_dst_opt_win64_engine_init()` |

## Win64 Client-Only (`dst/opt/sj_dst_opt_win64.c` -> `dst/opt/win64_client/`)

| Slice | Lines | Opts / Subsystems |
|---|---:|---|
| `01_host_kernels.inc` | 695 | Host-runnable pure-C unit kernels (Bullet adj, Opt 7 BloomCull, Opt 8 UniformCache, Opt 9A) |
| `02_client_hooks_base.inc` | 273 | Client RVAs, detour/trampoline patcher, shared Win64 client hook state |
| `03_opt3_netpace.inc` | 1,537 | Opt 3 (`OnFramePacket` strictly-FIFO NetPace + `PhysDefer` frame-budgeted Bullet wake) |
| `04_opt7_8_bloom_gles2_init.inc` | 1,004 | Opt 7 (Bloom occluder culling), Opt 8 (GLES2 uniform cache + bone trim), framebuffer release, mesh hook installation and plugin handoff |
| `sj_anim_mesh_win64.h` | 1,699 | Build vertex sources, frame mesh cache, attachments, symbol effects and client signatures |
| `sj_anim_mesh_gl_win64.h` | 324 | Multi-atlas rendering and shader state |
| `sj_anim_stencil_win64.h` | 899 | Stencil batching and opacity compositing |
