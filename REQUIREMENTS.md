# StarveJIT requirements

StarveJIT accelerates *Don't Starve Together* (DST) on the client and server while preserving the behavior of the official game, its Lua 5.1 runtime, mods and saves. It builds on LuaJIT 2.1 and runs both Lua source and PUC-Rio Lua 5.1 bytecode.

**Compatibility is mandatory.** A faster run only counts if it performs equivalent simulation, rendering and network work. Never edit Klei’s Lua scripts or patch the installed game executables on disk. Prefer improvements that benefit many mods and workloads, and reduce memory use where practical.

This document defines required behavior and how to evaluate it. Performance targets describe the desired outcome. See the [README](README.en.md) for published measurements and the [changelog](CHANGELOG.md) for release history.

## 1. Supported platforms and delivery

The current release baseline is **StarveJIT 1.2.6 for DST build 765779, 64-bit**. Each release must identify its supported game build and process roles.

| ID | Platform | Required coverage |
| --- | --- | --- |
| PLAT-1 | Native Linux x86-64 | Standalone CLI, embeddable library and dedicated server, including Master and Caves |
| PLAT-2 | Windows x86-64 | Standalone VM and library, client, self-hosted worlds and dedicated server |
| PLAT-3 | Linux and Steam Deck using Proton | Win64 client and self-hosted worlds, including Master and Caves |

The same observable behavior is required across execution tiers. The available tiers can differ by platform. The current baseline method JIT targets Linux x86-64. Win64 supports tracing without that tier.

- **DIST-1 — Installation.** Players must be able to install once for the client and self-hosted shards, restart and launch normally through Steam. Provide Windows and Proton install and uninstall paths. Provide a reversible launcher or preload option for native Linux dedicated servers.
- **DIST-2 — Workshop.** The optional client-only companion must show runtime status and version compatibility and offer a main-menu link to the installer. Subscription alone does not install the native runtime. Players must be able to find the installer without locating a Workshop directory. Other players and remote servers need no companion mod.
- **DIST-3 — Updates and recovery.** Verify the game build and target process before activating native changes. On mismatched or unsupported builds, leave the affected process running vanilla. Support bypassing integration (`STARVEJIT_DST_DISABLE=1`) separately from running StarveJIT with compilation disabled (`STARVEJIT_DST_JIT=0`). Uninstall must preserve unrelated files and settings.
- **DIST-4 — Release artifacts.** Publish versioned GitHub release packages and SHA-256 checksums. Keep the Workshop, installers and release metadata consistent. Provide setup instructions in Chinese and English, with Chinese as the primary language. Use profile-guided optimization (PGO) and link-time optimization (LTO) for the Linux release build. Identify the build configuration used for comparisons.

## 2. Lua and mod compatibility

### FR-1 — Source execution

Compile and run Lua 5.1 source from files, strings and streaming readers. Eligible code must be able to reach the JIT. Unsupported operations must retain correct interpreter behavior.

### FR-2 — Lua 5.1 bytecode

Load and JIT-compile standard PUC-Rio `\x1bLuaQ` chunks through every supported source loading path, regardless of filename extension. Preserve loader errors, chunk names, environments and sandbox behavior.

| Entry point | Required coverage |
| --- | --- |
| C API | `lua_load`, `luaL_loadbuffer`, `luaL_loadfile`, `luaL_loadstring` |
| Lua | `load`, `loadstring`, `loadfile`, `dofile`, `require`, `package.loaders` |
| DST | `kleiloadlua`, `modimport`, `modinfo.lua`, `modmain.lua`, `modworldgenmain.lua`, `PrefabFiles` / `LoadPrefabFile`, `LoadScript` / `RunScript`, `ExecuteConsoleCommand` |

### FR-3 — Encrypted and obfuscated mods

Support bytecode embedded in assets or decrypted by mods at runtime, stripped debug data, legal noncanonical control flow, and pure Lua interpreters used by obfuscators. Cover unusual `LOADBOOL`, `TEST` / `JMP`, `FORPREP` and `CLOSURE` sequences. Reject malformed input cleanly. Preserve the debug, environment and serialization behavior used by mod compatibility checks. Add regression fixtures for newly observed DST and encrypted-mod quirks.

### FR-4 — Lua-visible runtime identity

Report `_VERSION == "Lua 5.1"`. Keep StarveJIT controls and diagnostics under `starvejit`. Keep `jit`, `jit.*` and `ffi` out of script-visible globals and standard package tables, including `package.loaded` and `package.preload`.

## 3. Mandatory behavioral parity

Official DST on the same build and platform is the reference for game-specific behavior. Use stock PUC-Rio Lua 5.1 for portable semantics. Apply these requirements to source, bytecode, cold and warmed execution, JIT on and off, and the optimization settings actually enabled in game.

| ID | Contract |
| --- | --- |
| PR-1 | Preserve Lua 5.1 semantics with Lua 5.2 compatibility disabled, a single double-precision number type, implicit vararg `arg` when required, nil holes and multiple returns. Support `getfenv` / `setfenv` by function and stack level, `newproxy(true)` with `__gc` and `__len`, `module`, global `unpack`, `table.getn`, `math.atan2`, `math.pow` and LuaBitOp `bit.*`. |
| PR-2 | Support the full 18-bit constant index range (262,144 constants per function), 200 locals, the 250-slot Lua 5.1 frame limit, and **DST's 160 upvalues** per function. Repeated references to one global must not exhaust the constant pool. |
| PR-3 | Match stack depth, tail-call frames (including `func == nil`), `debug.getinfo` classifications, tracebacks and available source lines. Preserve local scopes and names through `debug.getlocal` / `debug.setlocal` and upvalue order, identity and mutation through `debug.getupvalue` / `debug.setupvalue`. Call, return, line and count hooks must work, including DST's sandbox timeout. Preserve protected calls, coroutine yields, resume and error unwinding across optimized calls. |
| PR-4 | `string.dump` must emit standard Lua 5.1 chunks. Verify serialization of source and translated functions, including nested closures, and cross-runtime loading within the target VM's limits. Exercise DST's `strict.lua` and `dumper.lua`. |
| PR-5 | Match `math.random` and `math.randomseed` on the target platform. In game, preserve the random stream shared with Klei's world generator. Identical seeds, settings, mods and inputs must produce equivalent worlds. |
| PR-6 | Match official `pairs()` and `next()` order for the same table history. Test construction, deletion, reinsertion and resizing after repeated calls, including table pre-sizing and other enabled optimizations. This applies during gameplay as well as world generation. |
| PR-7 | Preserve the Lua 5.1 C ABI used by DST, Klei bindings including `kleiloadlua`, `kleifileexists` and `kleiregistermods`, the game data sandbox for `io.open`, and the game's crash-reporting and traceback behavior. |

### Native execution and multiplayer

- **GAME-1 — Mod changes take effect.** Respect changes to functions, upvalues, metatables, registry bindings and globals after warmup. Preserve component, prefab, state graph and brain post-init hooks. If an optimization's assumptions cease to hold, use the current behavior without repeating or losing side effects.
- **GAME-2 — Simulation.** Preserve query membership and order, entity validity and retirement within a tick, event and listener ordering, prefab creation from coroutines, AI, state graphs and physics. A cached `FindEntities` query must return the same ordered GUIDs as its uncached equivalent, including large sparse GUIDs.
- **GAME-3 — Replication and saves.** Preserve vanilla network and save compatibility. NetVars that change after clean frames must reach the client. Verify movement, pickup, HUD values, equipment and effects, reconnects, shard travel and save/reload with the expected state on both sides. A player must be able to return to vanilla with the same saves and mods.

## 4. Performance and diagnostics

| ID | Target | Evaluation |
| --- | --- | --- |
| PERF-1 | Typical **3×–50×** JIT speedup over PUC-Rio Lua 5.1 on representative compilable workloads | Report source and precompiled bytecode separately. Include entity updates, branching, recursion, tables and VM-in-Lua workloads alongside numeric loops. |
| PERF-2 | Faster fallback execution than stock Lua 5.1, targeting **2×–4×** | Measure interpreter-only execution separately from mixed execution with trace exits. |
| PERF-3 | Smooth 60 FPS client operation and stable long-running servers | Report client frame time and server milliseconds per tick separately. Include allocation, GC, first compilation, code-cache growth and eviction. Track resident memory and Lua heap across repeated loads and gameplay cycles. |
| PERF-4 | **Every server tick and client frame under 30 ms** in the 1,060-entity spike scenario | Evaluate the entire run, including the first five seconds. Report the maximum and count at or above 30 ms on each side. Any such sample misses this scenario's target. |
| PERF-5 | Sustain higher server throughput and client FPS than vanilla under persistent load | Use the separate 1,504-entity scenario below. Report server TPS, client FPS and timing distributions. |

**PERF-4 is an outstanding stress target.** The original optimization campaign stopped with server spikes still above 30 ms. An improved average, a low p99 or a warm steady-state result cannot establish that every tick met the target.

### Measurement rules

- **Burst and recovery (PERF-4).** Use the 1,060-entity scene (seed 1337), including 60 lit fire pits and 40 active Ice Flingomatics. Capture synchronous spawn, snowball flight and impact, mass freezing and recovery. Report cold and warm peaks for spawn and impact separately. Measure visible snowball **position changes** from launch through impact, including the longest gap. Target at least 10 position updates per second while moving. Animation FPS alone cannot establish movement smoothness.
- **Sustained load (PERF-5).** Use the 1,504-entity scene (seed 2026) with 781 invincible combatants, 50 Houndius Shootius turrets, 38 powered catapults, 375 critters and 260 batteries, furnaces and plants. Keep the action on screen. Check entity counts and activity at the start and end. For the published comparison use 10 seconds of warmup, 20 seconds of capture and the median of three runs.
- **Comparability.** Record build, platform, hardware, CPU affinity, compiler settings, mods, network conditions, enabled optimizations and profiler state. Use matching worlds and workloads. Report unpinned results separately from affinity experiments. For frame and tick durations report mean, p95, p99, maximum, overruns and sample size. Distinguish time spent processing a tick from the interval between ticks, which can include deliberate pacing. Separate fresh-process latency from warmed VM throughput. Verify the intended execution tier ran before attributing a speedup to it.
- **Work equivalence.** Compare simulation progress over the same number of ticks, ordered results, callback effects, replication and final state against vanilla. Dropped entities, skipped updates, broken rendering or stale client data invalidate the comparison.

### PROF-1 — Profiling

Provide low-overhead, opt-in profiling through `starvejit.profiler` and offline analysis with [SJProf](tools/sjprof.py). Capture wall and CPU time, native and Lua stacks, engine zones, allocations, GC pauses, compilation, trace aborts, exits and evictions. Include startup and individual spikes. Support flamegraphs and timeline analysis with Perfetto, Speedscope and Tracy. Compare against profiling disabled when reporting performance.

## 5. Verification and acceptance

Record the exact VM, game build and configuration for each run. Distinguish passes, failures, intentional differences, skips and untested combinations. The following are acceptance criteria, independent of which checks CI currently runs.

### VER-1 — Standalone VM and embedding

- Run `make test`, `make diff-test`, `make test-upstream`, `make test-win64` and `make bench` in their supported environments. Exercise both method-JIT settings where available, debug assertions, relevant native C API and engine tests, and profiler capture and export. Record upstream exclusions and the reasons for them.
- Compare identical source, compiled and stripped chunks, obfuscation fixtures and cross-VM dumps. Retain PUC-Rio **5.1.4** as the specified reference and report the exact interpreter and compiler versions used if substituting another 5.1 build.
- Test warmed mutations, trace aborts, eviction, flush, JIT disable and re-enable, GC and memory pressure. When a frame compilation budget is enabled, account for both method and trace compilation, including first use. Report overruns separately.

### VER-2 — Live DST and mod compatibility

- Verify the active runtime on each process. Compare vanilla and accelerated runs for clean boot, seeded world generation, existing saves, joining, reconnecting, Master and Caves, self-hosting and dedicated servers.
- Use [the live gameplay suite](tests/dst_gameplay/README.md) with `dst-debugger` and a visible client. Move the player and camera to the relevant locations and shards. Cover survival, crafting, seasons, bosses, ocean and lunar content, caves, ruins, rifts and endgame progression. Check visuals, controls, replication and both logs for crashes, Lua errors and stale references.
- Run the ActionQueue Neo offline suite. Run its live scenarios under both `good` and `medium` network profiles, including combinations with **登仙** (Dengxian). Check encrypted mod loading, fresh and warm joins, modded prefab creation and reconnects. Exercise representative heavy modpacks and mods that wrap functions or edit upvalues.
- Reproduce both performance scenarios with a vanilla control. Report each target independently and identify any missed target or incomplete run.

### VER-3 — Distribution

Verify package checksums, installation, ordinary Steam launch, companion status, self-hosted shard activation, dedicated launch, bypass, interpreter mode, unsupported-build fallback and uninstall. Confirm that game files, existing saves and unrelated installation settings remain usable.
