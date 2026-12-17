# Changelog

All notable changes to **StarveJIT** will be documented in this file.

## [1.2.7] - 2026-12-17

Giant DST Cave / modded save-file support (20 MB – 100+ MB `map_fn` chunks with millions of array literals at zero constant-pool cost + 4× `2,097,152`-entry extended constant pool), full 17-parameter **DST Official Lua 5.1.4 (Build `765779`) hardcoded limits parity** (including 250-slot `.lua`/`.luac`/`string.dump` parity, `LUAI_MAXCCALLS = 200` C-stack overflow protection, and 4,096-deep `string.match`), *《DST动画补帧》* (`workshop-3844633071`) out-of-the-box prologue yield, local `bin64/` conflicting proxy DLL auto-detection & Main Menu warning dialog, and `Transform` `mFollowers` Direct-Bridge re-entry guards (`STARVEJIT-AY`) for **Don't Starve Together Build `765779` (64-bit)**.

- **Upgrade note**: Recommended for all Windows and Linux users — fixes `"has more than 524288 constants"` when loading 20 MB+ late-game Cave/modded world saves, aligns all hardcoded VM/compiler limits with Klei's shipped Lua 5.1 engine, enables out-of-the-box *《DST动画补帧》* (`workshop-3844633071`) compatibility, and automatically detects & warns if leftover proxy DLLs (such as old 240FPS / HyperSmooth `bin64\dinput8.dll`) are present. Quit DST and run `install_windows.bat` (or `bash install_proton.sh` / `bash install_linux.sh --server`) to overwrite in place; no need to uninstall first.
- **Giant Save Files & 2.22M Extended Constant Pool (`vm/src/lj_parse.c`, `vm/src/lj_bc.h`, `vm/src/vm_x64.dasc`, `vm/src/mjit/07_bc_compiler.inc`, `vm/src/lj_record.c`, `vm/src/luac51/{02_transpiler,03_emitter_dump}.inc`)**:
  - **Zero-Constant Running Register Counter for Giant Table Constructors:** Synthesizes sequential array indices `narr >= 32,768` via a lazy 2-register counter (`BC_KSHORT 1` + `BC_ADDVV` + `BC_TSETV`) in both `.lua` source (`expr_table`) and `.luac` bytecode (`OP_SETLIST`, also fixing `SETLIST C=0, B=0` >25,550-element trailing multret indexing), consuming **0** constant-pool entries for million-element flat/nested tables (`0` bytecode change for normal `< 32,768`-element tables).
  - **4× Expanded Extended Constant Pool (`BC_KEXT0..BC_KEXT31`):** Expanded `SJ_KEXT_MAX` / `TR_KEXT_MAX` from `524,288` to `2,097,152` (>2.22M genuinely unique constants per function — 8.5× PUC-Rio Lua 5.1's `262,143` limit) across interpreter, Tier-1 MJIT, Tier-2 Trace JIT, `string.dump()`, and bytecode verifier, plus generalized `kpinned` for high-pool numbers.
- **Full DST Official Lua 5.1 (Build `765779`) Limits Parity (`vm/src/luaconf.h`, `vm/src/lj_def.h`, `vm/src/lib_string.c`, `vm/src/lj_parse.c`, `vm/src/lj_api.c`, `vm/src/lj_err.c`, `vm/src/vm_x64.dasc`, `vm/src/luac51/`)**:
  - **Full `MAXSTACK = 250` Slot Parity:** Raised internal `LJ_MAX_SLOTS` to `254` (keeping `LJ_MAX_JSLOTS = 250` and strict `.luac` `maxstacksize <= 250` / Lua 5.1 register `<= 250` validation) with lazy scratch-register sizing in `02_transpiler.inc` and `03_emitter_dump.inc`, so 250-slot functions compile, transpile, and `string.dump()` cleanly.
  - **`LUAI_MAXCCALLS = 200` (`+25` `xpcall` Headroom) C-Stack Protection:** Enforced exact Lua 5.1 `"C stack overflow"` at 200 nested C/resume/callback calls (`"error in error handling"` at 225) with DWARF/SEH unwind recovery and a 64-frame MJIT C-helper recursion threshold (`sj_mjit_cdepth`) that gracefully drops deep `NEEDSARG`/metamethod recursion to the zero-C-stack interpreter up to `LUAI_MAXCALLS = 20,000`.
  - **Deep Pattern Matching & Parameter Error Line Parity:** Raised `string.match` recursion cap from `200` to `LJ_MAX_PATDEPTH = 4,096` to match Lua 5.1.4 on long-text mod patterns, and initialized `fs->minline` prior to `parse_params` so `> 200`-parameter errors report exact function definition lines.
- **Mod Compatibility, Conflict Detection & Direct-Bridge Hardening (`dst/inject/sj_dst_inject_win64.c`, `dst/opt/`, `dst/plugins/`, `vm/src/lj_debug.c`, `workshop/modmain.lua`)**:
  - **Local `bin64/` Conflicting Proxy DLL Detection & Main Menu Alert:** Detects local `bin64\` proxy injectors (`dinput8.dll` from old 240FPS/HyperSmooth, `winmm.dll`/`Injector.dll`/`frida-gum.dll`, `iphlpapi.dll`, `version.dll` — never flagging `System32` DLLs), bypasses colliding Win64 C++ engine/render detours, and displays a Main Menu dialog guiding removal.
  - ***《DST动画补帧》* (`workshop-3844633071`) Prologue Yield:** Automatically restores `DrawAnimFrame` (`0x0f30e0`)'s 5-byte prologue right before dispatching client FFI plugins so `dst_animation_tween`'s 10-byte prologue check succeeds out of the box while keeping Opt 8B `BoneTrim` active whenever no FFI animation plugin is used.
  - **`Transform` `mFollowers` Direct-Bridge Guard (`STARVEJIT-AY`):** Added `ent->mFollowers` non-empty bailout guards on `SetScale`, `UpdateTransform`, `SetPosition`, and `SetRotation` across Win64 (`ent+0xd8..0xe0`) and Linux (`ent+0xb0..0xb8`), plus a `tvisfunc(pframe - 1)` frame-walk guard in `lj_debug_funcname`.

## [1.2.6] - 2026-12-17

Gameplay & simulation fixes (2×/high-speed projectile substep scaling, lag-compensation `NetPace` responsiveness, and *True Range+* polymorphic loop hang fix), deep multi-round VM/JIT & DST engine stability hardening, verified *【璇儿】Xuaner* (`workshop-3014076942`) server+client compatibility, and zero-overhead codebase modularization for **Don't Starve Together Build `765779` (64-bit)**.

- **Upgrade note**: Recommended for all Windows and Linux users — fixes Ice Flingomatic / projectile landing offsets at `>= 2x` game speed, eliminates sluggish movement prediction ("heavy character feel") when lag compensation is enabled, fixes *True Range+* infinite-loop hangs, and hardens Direct-Bridge / Tier-1 MJIT / NetVar / Bullet edge cases at zero hot-path overhead. Quit DST and run the updated `install_windows.bat` (or `bash install_proton.sh` / `bash install_linux.sh --server`) to overwrite in place; no need to uninstall first.
- **Gameplay, Simulation & Mod Compatibility Fixes (`dst/opt/linux/`, `dst/opt/win64_engine/`, `dst/opt/win64_client/`, `vm/src/mjit/`)**:
  - **2× / High-Speed Bullet Substep Scaling:** Scaled the dynamic Bullet physics `maxSubSteps` cap with `dt / (1/30)` on both Linux and Win64 so `TheSim:SetTimeScale(2+)` (and fast-ticking mods) step projectiles accurately without Ice Flingomatic snowball landing drift.
  - **Lag-Compensation (`NetPace`) Movement Responsiveness:** Tuned Win64 Client `Opt 3` `NetPace` packet pacing so local movement-prediction (`locomotor`) acknowledgements never queue behind deferred construction slices, eliminating sluggish character feel (e.g., Wolfgang / Mighty form) with lag compensation enabled.
  - ***True Range+* Polymorphic Hang Fix & *【璇儿】Xuaner* Compatibility:** Fixed a Tier-1 MJIT polymorphic call/loop interaction triggered by *True Range+* (`0` hangs across all 7 reproduction cases under `MJIT=1/0`), and verified full end-to-end compatibility with *【璇儿】Xuaner* (`workshop-3014076942` v6.2.5, character `moyuxuanli` + 208 prefabs) across Linux Dedicated Server and live Windows 64-bit Server + Steam Client multiplayer.
- **VM, Direct-Bridge & Engine Stability Hardening (`vm/src/`, `dst/opt/`, `dst/reporter/`)**:
  - **Direct-Bridge (`IR_CALLXS`) & Tier-1 MJIT Safety:** Synchronized `L->base = jb` across frameless C-API re-entry slow paths (`lj_api.c`, `lj_state.c`), added cold black-table tombstone write-barrier protection (`mjit_h_anybarriert`) in inline `FF_rawset`, emitted exact SysV DWARF CFA transitions around `STUB_CALL_IC`, added zero-hot-cost cold snapshot frame recovery (`sj_ccall_recover_frames`) while skipping synthetic `vm_jit_ccall_c` frames during `xpcall`/unwind, and guarded `lj_err_mem` `trace_exit_cp` OOM and cross-coroutine `sj_ccall_reenter_end` stack sweeps.
  - **GC-Free Engine Probes & Win64 Error Parity:** Added zero-allocation `starvejit_find_interned_str_pin` so `EntityManager::WallUpdate` dirty-event filtering and `OnPhysicsWake` probes never trigger GC inside `IR_CALLXS` / raw pointer spans; delegated Win64 `SimProxy:SpawnPrefab` Luna errors through `cSimulation::CallLuaFunction`; hardened `Class(props)` / `strict.lua` metatable guards, out-of-band tile invalidation, and 512-item Bullet DBVT frontier preservation.
  - **Crash Reporter Noise Filtering (`dst/reporter/log.cpp`):** Filtered interactive console typo `LUA ERROR` traces (`STARVEJIT-6S`) from telemetry noise.
- **Zero-Overhead Codebase Modularization (`vm/src/{mjit,profiler,luac51}/`, `dst/opt/{linux,win64_engine,win64_client}/`, `dst/plugins/`, `tools/{bin_cfg,sjprof_lib,release}/`, `docs/ARCHITECTURE_MAP.md`)**:
  - Split monolithic C/Python modules and test suites into domain-organized `< 3,000`-line slices enforced by `tools/check_repo_invariants.py` with bit-identical `.text` machine code.

## [1.2.5] - 2026-12-16

Full **Windows x64 ↔ Linux x64 StarveJIT VM parity** (enabling the Tier-1 Baseline Method JIT `SJ_HAS_MJIT=1` and the lean Tier-2 fast C-call trampoline `lj_vm_jit_ccall_c` on Win64 via a unified internal ABI + Win64 SEH), self-contained pure-C zero-dependency `MSVCR90` `strtod` literal parity, Klei DST Lua 5.1.4 `luaO_chunkid`/bytecode parity, and crash-reporter `LogUpLoad` filtering (`STARVEJIT-6J`) for **Don't Starve Together Build `765779` (64-bit)**.

- **Upgrade note**: Recommended for all Windows and Linux users — brings full Tier-1 Baseline Method JIT and fast C-call trampoline parity to Windows 64-bit Clients, Self-Hosted worlds, and Dedicated Servers, cutting Trace JIT pressure by ~16% and lowering P95/peak frame spikes with native Win64 SEH exception unwinding. Quit DST and run the updated `install_windows.bat` (or `bash install_proton.sh` / `bash install_linux.sh --server`) to overwrite in place; no need to uninstall first.
- **Full Win64 ↔ Linux StarveJIT VM Parity (`vm/src/lj_mjit.{h,c}`, `vm/src/vm_x64.dasc`, `vm/src/lj_frame.h`, `vm/src/lj_asm.c`, `vm/src/lj_ffrecord.c`, `vm/src/lj_vm.h`, `vm/src/host/buildvm_peobj.c`)**:
  - **Tier-1 Baseline Method JIT on Win64 (`SJ_HAS_MJIT=1`):** Ported the entire Tier-1 Method JIT from a single shared source of truth with zero duplicated bytecode lowering — keeping MJIT's unified internal register ABI (`r14/r15/rbx/rbp`, `xmm0..2` only) by saving `r14`/`r15` in `X64WIN` `saveregs`/`restoreregs`, routing all outgoing C-helper calls through a single per-arena 12-instruction `STUB_WIN64_CCALL` adapter (preserving compiler-generated `.seh_proc` on every C helper), registering 4 non-overlapping `RUNTIME_FUNCTION`/`UNWIND_INFO` entries per arena via `RtlAddFunctionTable`/`RtlDeleteFunctionTable`, adapting slab fast allocators (`e_call_vm_slab`) and Win64 positional float Direct-Bridge calls in `STUB_CALL_IC`, and fixing `STUB_TSETS` CFA alignment on both Linux and Win64.
  - **Tier-2 Fast C-Call Trampoline on Win64 (`lj_vm_jit_ccall_c`):** Eliminated the final `!LJ_ABI_WIN`-gated StarveJIT VM optimization by porting `->vm_jit_ccall_c` / `->vm_jit_ccall_fallback` to `X64WIN` with exact shadow-space/16B-aligned stack handling and a dedicated personality-free `.pdata`/`.xdata` entry in `buildvm_peobj.c` so `err_unwind_win_jit` cleanly unwinds throwing traced C calls back to Tier-2 side exits.
  - **Verification (`tests/c_api/test_embed.c`, native Windows 11 `winvm` + real Steam DST Client & Server E2E):** Added automated 8-GPR + 10-XMM callee-saved sentinel & SEH/pcall/OSR/T2→T1/traced-C-error unwind tests; verified 39/39 conformance, 731/731 upstream LuaJIT, 37/37 native Win64 C-API & DST unit suites, real Win64 DST Dedicated Server (8,904 Tier-1 functions compiled, `failed=0`), real Win64 Steam DST Client + Server live multiplayer (`252/253` Client Direct-Bridge, `1,326` in-world Client Tier-1 functions, `failed=0`), and unmodified *Colorful Helper* (`workshop-2845329337`, `1,138` Client Tier-1 functions, `0` errors).
- **Zero-Dependency Pure-C `MSVCR90` `strtod` & Real-DST Lua 5.1.4 Parity (`vm/src/sj_msvcr90_strtod.h`, `vm/src/lj_lex.c`, `vm/src/lj_debug.{c,h}`, `vm/src/lj_err.c`, `vm/src/lj_load.c`, `dst/sj_dst_inject*.c`, `AGENTS.md`)**:
  - Replaced runtime `MSVCR90.dll!strtod` delegation with a self-contained pure-C99 VS2008 `_fltin2`/`__strgtold12_l`/`_ld12tod` implementation (`vm/src/sj_msvcr90_strtod.h`, 0 external imports, `0 / 257,161` mismatches against real WinSxS `MSVCR90.dll`), and codified the permanent zero-external-CRT-delegation rule in `AGENTS.md` §2.4.
  - Aligned `luaO_chunkid` truncation (`43`/`52`/`MAXSRC=80` + `\n\r`) and Klei DST's `"Disallowed functionality in precompiled chunk"` rejection inside DST (overrideable via `STARVEJIT_DST_ALLOW_BYTECODE=1`; standalone `.luac` CLI unchanged), verified 3-way `MATCH` against untouched Klei DST via `tests/dst/test_oracle_tracer.py` (7/7).
- **Crash Reporter (`dst/reporter/log.cpp`, `tests/reporter/test_reporter.py`)**:
  - Fixed `STARVEJIT-6J` by suppressing `----ErrorTraceStart By LogUpLoad---` mod diagnostic blocks and resetting `prev_stamped_body` on unstamped log lines (30/30 Linux reporter tests passing).

## [1.2.4] - 2026-12-16

Critical Win64 Direct-Bridge stability fix (`STARVEJIT-63`), Win64 `MSVCR90.dll` `strtod()` literal parity (`STARVEJIT-62`, *Colorful Helper* `workshop-2845329337`), zero-overhead defensive guard against Klei's same-tick `Entity:Retire` double-free crash (`STARVEJIT-2R`), static CFG sleep-predicate devirtualization, diagnostic/reporter fixes (`STARVEJIT-66` / `STARVEJIT-X`), and a transparent C-level Real-DST Differential Oracle Tracer for **Don't Starve Together Build `765779` (64-bit)**.

- **Upgrade note**: Recommended for all users — fixes a Win64 `Transform:SetPosition` / `Physics:Teleport` re-entrancy crash (`STARVEJIT-63`), fixes MSVCR90/Prometheus-obfuscated mods (`STARVEJIT-62`), and prevents a vanilla Klei `Entity:Retire` double-free crash (`STARVEJIT-2R`) at zero runtime hot-path overhead. Quit DST and run the updated `install_windows.bat` (or `bash install_proton.sh` / `bash install_linux.sh --server`) to overwrite in place; no need to uninstall first.
- **Win64 & Linux Engine Stability (`dst/sj_dst_opt_win64_server.c`, `dst/sj_dst_opt_linux.c`, `vm/src/lj_api.c`)**:
  - **Fix `STARVEJIT-63` (`sj_srv_setpos_safe` world-position guard):** Changed Win64 `sj_srv_setpos_safe` (guarding `Transform:SetPosition` and `Physics:Teleport` Direct-Bridge leaves on both Client and Server) to measure displacement against `mWorldPos` (`tr+0x50`) instead of `mLocalPos` (`tr+0x38`), matching Linux and Klei's `cTransformComponent::SetPosition` so post-`SetParent(nil)` calls never trigger `TrySleepEntity -> OnEntityWake/Sleep` Lua re-entrancy inside `IR_CALLXS`.
  - **VM Direct-Reentry Defense-in-Depth (`vm/src/lj_api.c`):** Armed `g->sj_ccall_need_flush = 1` and emitted a one-shot diagnostic warning on unexpected `was_direct == 1` Lua C-API re-entry in `sj_ccall_reenter_begin/end` instead of silently resuming traces.
  - **Prevent `STARVEJIT-2R` (Vanilla Klei `Entity:Retire` Same-Tick Double-Free):** Added zero-overhead `ent->mGUID != proxy->expected_guid` guards across Win64 and Linux `Entity:Retire` LunaThunk (`top >= base + 1`, popping `L->top = L->base` after the call) and Direct-Bridge paths, plus `mGUID == 0xffffffff` guards in `Opt 30` / `Opt 75B-2` `PostUpdateComponents`.
- **Win64 CRT & Vanilla `bit` Compatibility (`vm/src/lj_lex.c`, `dst/sj_dst_inject*.c`)**:
  - **Fix `STARVEJIT-62` (`MSVCR90.dll!strtod` parse-time parity):** On Win64 when `MSVCR90.dll` is loaded, parse-time non-hex decimal float literals `>= 16` chars in `vm/src/lj_lex.c` delegate to `MSVCR90.dll!strtod` (0% runtime hot-path overhead, zero effect on Linux or standalone `starvejit.exe`), matching Klei Win64 DST's exact tie-breaking (e.g. `1.3663645140947707e16 -> 13663645140947706.0`) and fixing Prometheus/MSVCR90-obfuscated mods including *Colorful Helper* (`workshop-2845329337`).
  - **Vanilla `bit` Library Parity:** Removed `{ LUA_BITLIBNAME, luaopen_bit }` from `sj_dst_openlibs()` on Linux and Win64 so `package.loaded["bit"]` / `require("bit")` no longer leaks LuaJIT's signed 32-bit `bit` while Klei's native unsigned `Luna<Bit>` remains in `_G.bit`.
- **Static CFG Verifier & Differential Oracle Tracer (`tools/verify_bin_cfg.py`, `dst/sj_dst_oracle_*`, `tools/oracle_{diff,run}.py`)**:
  - **Sleep-Predicate Vtable Devirtualization (`tools/verify_bin_cfg.py`):** Structurally discovers Klei's sleep-predicate vtables (`0x1405faaf0` / `0x140564400` / `0x57dda8`) and `UpdateEntityPosition` distance-pos offset (`+0x50`) across all 3 Build `765779` binaries with zero hardcoded RVAs, statically catching `STARVEJIT-63` with 0 false positives (`tests/dst/test_verify_bin_cfg.py`).
  - **Transparent C-Level Differential Oracle Tracer (`make dst-oracle`, `make dst-trace`, `make dst-oracle-win64`, `make dst-trace-win64`):** Added standalone obfuscator-invisible C passthrough tracing against real untouched Klei PUC-Rio Lua 5.1.4 alongside schema-identical StarveJIT tracing, `.luac` bytecode/constant-pool structural diffing (`tools/oracle_diff.py`), 3-way automated bisect (`tools/oracle_run.py`), crash-safe ring buffer, and callstack/locals forensics (`docs/oracle-tracing.md`; isolated dev targets with zero production binary impact).
- **Crash Reporter & Windows Diagnostic Tool (`dst/reporter/log.cpp`, `dst/starvejit-dst-win64-diagnose.bat`)**:
  - Suppressed Klei missing/invalid-token startup-refusal exits (`!!!! Your Server Will Not Start !!!!`, `STARVEJIT-66`) from false `UnexpectedExit` reporting.
  - Fixed `starvejit-dst-win64-diagnose.bat` (`STARVEJIT-X`) to prioritize DST Client installs (`322330`) over Dedicated-Server-only installs (`343050`) regardless of Steam `buildid`, and anchored the `Version:` regex so numeric mod versions do not overwrite `dst.build`.

## [1.2.3] - 2026-12-15

Klei VFS parity fix for `dofile()`, `loadfile()`, and `package` (`STARVEJIT-3D` / `STARVEJIT-3F`) unlocking full Steam Workshop UGC compatibility with *Island Adventures* (`3435352667` + `1467214795`) and all VFS-loading mods, plus stricter IR operand-type verifier hardening for **Don't Starve Together Build `765779` (64-bit)**.

- **Upgrade note**: Recommended for all users (essential for *Island Adventures* and any Steam Workshop UGC mod that calls `dofile()`/`loadfile()` or relies on Klei's VFS `package.loaders`). Quit DST and run the updated `install_windows.bat` (or `bash install_proton.sh` / `bash install_linux.sh --server`) to overwrite in place; no need to uninstall first.
- **Klei VFS & Stdlib Sandbox Parity (`dst/sj_dst_bindings.{c,h}`, `dst/sj_dst_inject*.c`, `dst/sj_dst_win64_rvas.h`)**:
  - **VFS `dofile()` & `loadfile()` Routing (`STARVEJIT-3D` / `STARVEJIT-3F`):** Routed `_G.dofile` and `_G.loadfile` through Klei's native VFS `luaL_loadfile` (via zero-upvalue `what=="C"` wrappers in `starvejit_dst_install_vfs_file_funcs`) across Linux Server, Win64 Client, and Win64 Server so Steam UGC virtual paths (`../mods/workshop-<id>/...`), `.zip` archives, and `unsafedata/` resolve identically to Vanilla DST while compiling loaded chunks through StarveJIT's hooked `lua_load` (zero hot-path overhead).
  - **Native Klei `luaopen_package` & Preload Sync:** Restored Klei's native `luaopen_package` in `sj_dst_openlibs()` (fixing VFS `package.loaders[2]` lookup, `package.path`/`package.cpath`, and Klei's native DLL `package.loadlib` sandbox) and synchronized `package.preload -> _PRELOAD` via `starvejit_dst_sync_package_preload()` so internal StarveJIT modules (`starvejit.util`, `table.new`, `string.buffer`, etc.) remain available via `require()`.
  - **Win64 Stdlib RVA Consolidation & Verification:** Consolidated all 6 stdlib RVAs (`luaopen_io`, `luaopen_os`, `luaopen_package`, `db_errorfb`, `lua_geterror`, `lual_loadfile`) into `dst/sj_dst_win64_rvas.h` with attach-time prologue verification (`verify-rvas` `828/828`, `0` errors) and added Section 6 VFS regression tests in `tests/dst/test_dst_bindings.c`. Verified end-to-end with *Island Adventures* (`3435352667` v1.0.83 + `1467214795` v1.0.66) in true Steam UGC virtual VFS layout across Linux Dedicated Server, Win64 Dedicated Server, and Win64 graphical Client (worldgen, boat sailing, ocean/shore shaders, HUD, save/reload — `0` errors).
- **Zero-Release-Overhead Verifier Hardening (`vm/src/sj_ir_verify.h`, `vm/src/lj_record.c`, `vm/src/lj_ffrecord.c`)**:
  - Added exhaustive operand-type checks across all 33 `IRFL_*` fields on `IR_FLOAD`/`IR_FREF`, `GG_State` offset bounds on `IR_FLOAD(REF_NIL, ofs)`, `IR_UREFO`/`IR_UREFC`/`IR_HREF`/`IR_NEWREF`/`IR_HREFK` operand checks (`#ifdef SJ_VERIFIER` only), `getcurrf()` frame-slot assertions (`lj_assertJ` only), and negative recall unit tests (`tests/c_api/test_verifiers_c.c` Cases F–J; `103,933` fuzzed traces verified with `0` failures and `0` false positives).

## [1.2.2] - 2026-12-15

Critical Trace JIT `recff_metacall` stability fix (`STARVEJIT-4A` / `STARVEJIT-4B`), `DontStarveLuaJIT2` co-load protection, and Crash Reporter accuracy improvements for **Don't Starve Together Build `765779` (64-bit)**.

- **Upgrade note**: Recommended for all users — fixes rare Trace JIT crashes when tracing C/fast `__tostring`/`__pairs`/`__ipairs` metamethods (such as DST userdata entities during world loading) with zero performance overhead. Quit DST and run the updated `install_windows.bat` (or `bash install_proton.sh` / `bash install_linux.sh --server`) to overwrite in place; no need to uninstall first.
- **VM Trace Recorder Stability (`vm/src/lj_record.{h,c}`, `vm/src/lj_ffrecord.c`)**:
  - **In-place `recff_metacall_cp` tail-call frame collapse (`STARVEJIT-4A` & `STARVEJIT-4B`):** Split `lj_record_tailcall()` into `lj_record_tailcall()` (`preserve_c_frame=1` for `BC_CALLT`/`BC_CALLMT`) and `lj_record_ff_tailcall()` (`preserve_c_frame=0` for `recff_metacall_cp`), matching `vm_call_tail` in the interpreter and eliminating the phantom frame (`framedepth +1`, `baseslot +2`) previously pushed when tracing `tostring()`/`pairs()`/`ipairs()` on C/fast metamethods (e.g. DST userdata `__tostring` during `PopulateWorld`). Fixes both `canonicalize_slots` `0xffffffff` underflow crashes (`lj_record_stop`) and shifted `L->base`/`KBASE` side-exit crashes (`lj_BC_GGET`) with zero hot-path instructions added.
  - **Defensive Recorder Guards:** Fixed `LJ_FR2=1` off-by-one guards in `recff_c()` and `lj_ffrecord_mjitcall()`, added zero-cost release bounds guards before `baseslot` decrements in `lj_record_ret()` and `canonicalize_slots()`, and cleared stale `TREF_FRAME` slots above `J->maxslot` after `record_tailcall()` `memmove`. Added `tests/conformance/test_metacall_tailcall.lua`, `test_edge_cases.lua` Section 13, and `diff_fuzz.py` Generator 27.
- **Plugin Co-Load Protection (`dst/sj_dst_inject_win64.c`, `dst/sj_dst_plugins.c`)**:
  - Added cold-path-only detection for co-loaded `DontStarveLuaJIT2` (`Injector.dll` / `frida-gum.dll`), logging a single warning in `starvejit.log` and skipping StarveJIT's `plugin_main.lua` dispatch so native plugins (e.g. *Fast Loading*) are never double-executed on the same `lua_State`.
- **Crash Reporter Accuracy (`dst/reporter/`)**:
  - Fixed reversed `LUA ERROR stack traceback:` log parsing by requiring a matching timestamp before adopting the prior line and capturing unstamped post-header error lines (`STARVEJIT-48/49/4E/4F/4G/4J/4K`).
  - Excluded no-dump external `TerminateProcess(-1)` (`0xffffffff`) from `fatal NativeCrash` classification (`STARVEJIT-50/51`), eliminated `inCaseOfPanic` and *Insight* `Text:` duplicate LuaError splits (`STARVEJIT-4N/4P`, `STARVEJIT-4C/4D`), and surfaced `iphlpapi.dll` / `Injector.dll` / `frida-gum.dll` in `third_party_dlls`.

## [1.2.1] - 2026-12-15

Zero-regression VM throughput, GC pause-spike reduction, C-API/Direct-Bridge acceleration, and 5 new compile/runtime verifier upgrades for **Don't Starve Together Build `765779` (64-bit)**.

- **Upgrade note**: Recommended for all users — delivers faster late-game combat/megabase simulation, faster burst spawns, and up to `-42%` lower GC major/atomic frame spikes with zero regressions. Quit DST and run the updated `install_windows.bat` (or `bash install_proton.sh` / `bash install_linux.sh --server`) to overwrite in place; no need to uninstall first.
- **VM Execution, GC Pause & Trace Engine Optimizations (`vm/src/`, `dst/`)**:
  - **Incremental GC Trace-Tree Marking (`#5a`, `vm/src/lj_gc.c`):** Added incremental `GCStrmark` phase with bounded work hops (`64`) and safe evicted-trace white re-marking, cutting `GC:major` max spikes up to **`-42%`** (`12.26 -> 7.14 ms`) and `GC:atomic` max spikes **`-13% to -20%`** across heavy combat and megabase worlds.
  - **Tier-1 Method JIT & Trace Tiering Refinements (`#1b/#1c`, `#8`, `vm/src/lj_mjit.c`, `lj_trace.c`, `lj_record.c`):** Added surgical `trace_hotside` auto-demotion for thrashing `BC_JFUNCF` roots, guarded `BC_CALL` `cut_lim=1500` / `maxrec=1650` / `side_lim=320` with `>= 2 ms` cold-burst deferral (eliminating `TRACEOV` aborts), 256-slot Luna `MJIT_DCACHE`, inline `LOOP_T2`, zero-push `STUB_TAILCALL_REC`, `rax_slot` carry, and compact `e_branch8` inline `TGETS`/`TSETS` ICs with `has_loop`-gated `cold_buf` outlining.
  - **Trace IR & OOP Fast-Path Slimming (`#3`, `#4`, `vm/src/lj_record.c`, `lj_opt_mem.c`, `lj_ircall.h`):** Enabled `CCI_NOFPRCLOBBER` under `LJ_HASFFI=1`, tightened `IR_CALLXS` alias precision (`SJ_CALLXS_SENTINEL` / `sj_callxs_xmem_lim`), added fused boolean `TEST` lowering, and slimmed OOP instance/metatable IR guards (`U8` `FBSLOT`, constant-MT elision, per-key `IRFL_STR_HASHALG` guard).
  - **Closure Sinking, C-API & `FindEntities` Direct-Bridge (`#7c`, `#9`, `vm/src/lj_opt_sink.c`, `lj_api.c`, `lj_tab.c`, `dst/sj_dst_opt_*.c`):** Added 0-byte closure/upvalue allocation sinking, faster `lua_rawseti`/`lua_rawgeti` & `clearapart` `memset`, and table-returning (`SJ_DRET_TAB`) Direct-Bridge bindings for `Sim:FindEntities` and `Sim:FindEntities_Registered` on both Linux (`270` bindings) and Win64 (`252` bindings).
- **Strengthened Automated Verification Suite (`vm/src/sj_*_verify.h`, `tests/`, `Makefile`, `.github/`)**:
  - Added 5 zero-release-overhead verifiers (`nm=0` & `strings=0` verified on all release & PGO artifacts): `#ifdef SJ_VERIFIER` GC invariant checker (`sj_gc_verify.h`), IR SSA/alias/guard verifier (`sj_ir_verify.h`), bytecode/prototype verifier (`sj_bc_verify.h`) + 18-case malformed bytecode negative suite, expanded differential fuzzer + 3-way FFI oracle (`tests/fuzz/diff_fuzz.py`), and ASan+UBSan+LSan sanitizer gate (`make verify-san`).

## [1.2.0] - 2026-12-15

`DontStarveLuaJIT2` 3.6.x plugin ecosystem compatibility (Layer 1 + Layer 2), DST Lua 5.1 long-jump parity for giant mods (`STARVEJIT-3Z`), and Verifier #3 strict hardening for **Don't Starve Together Build `765779` (64-bit)**.

- **Upgrade note**: Recommended for all users — unlocks drop-in compatibility with popular `DontStarveLuaJIT2` plugins and fixes giant content mods such as *Tropical Experience* (`workshop-1505270912`). Quit DST and run the updated `install_windows.bat` (or `bash install_proton.sh` / `bash install_linux.sh --server`) to overwrite in place; no need to uninstall first.
- **`DontStarveLuaJIT2` 3.6.x Plugin Compatibility — Layer 1 + Layer 2 (`dst/sj_dst_plugins.{c,h}`, `dst/sj_dst_inject*.c`, `vm/src/`)**:
  - **Isolated Private-Registry Runtime Surface (Layer 1):** Exposes `ffi`, `bit`, `jit`, `table.new`, `table.clear`, and `string.buffer` strictly inside the private plugin registry with **zero `_G` / `package.loaded` / `package.preload` leakage** into ordinary DST or mod Lua scripts (preserving strict Lua 5.1 stealth parity).
  - **Plugin Host (Layer 2):** Loads Workshop `plugin.json` / `plugin_main.lua` plugins with `ctx`, `io2`, and `DS_LUAJIT_get_workshop_dir` support; enabled by default on Client and disabled by default on Dedicated Servers (configurable via `STARVEJIT_DST_PLUGINS=0|1`).
  - **Runtime Safety & Compatibility:** Added `WorldGen` thread guard (0-dispatch on worldgen states) and Tier-1 MJIT `LJ_TCDATA` equality & GC root safety — unlocking ~98% of the `DontStarveLuaJIT2` plugin ecosystem including *快速加载* (`3833494568`), *中文输入法兼容* (`3809326873`), *DST动画补帧* (`3844633071`), and *FmodLimit* (`3850992122`), while gracefully skipping incompatible plugins (*无卡顿加载* `3809121160`).
- **DST Lua 5.1 Long-Jump Parity (`STARVEJIT-3Z`, `vm/src/lj_parse.c`, `vm/src/sj_luac51.c`)**:
  - Implemented exact overflow-triggered Jump-Island relaxation in both the source parser (`lj_parse.c`) and the `\x1bLuaQ` bytecode transpiler (`sj_luac51.c`) with **zero overhead on normal functions**, resolving `control structure too long` / jump-offset overflow failures in giant mods such as *Tropical Experience* (`workshop-1505270912`).
- **Verifier #3 Strict Hardening (`vm/src/lj_ircall.h`, `tools/verify_bin_cfg.py`)**:
  - Cleared `CCI_NOFPRCLOBBER` on `lj_vm_errno` under `#ifdef STARVEJIT` (Win64 calls external `msvcrt.dll!_errno`, which is not guaranteed XMM-pure) and upgraded `tools/verify_bin_cfg.py` to parse `CCI_NOFPRCLOBBER` entries directly from `vm/src/lj_ircall.h` (`--require-dst --strict` 100% clean across all 5 binaries).

## [1.1.8] - 2026-12-14

PUC-Rio Lua 5.1 `load(reader)` parity & unwind-safe streaming `.luac` loader fix, plus dedicated-server crash-reporter deduplication for **Don't Starve Together Build `765779` (64-bit)**.

- **Upgrade note**: Recommended for all `v1.1.7` users (essential if using encrypted mods with chunked `load()` decryption such as *Xuaner* `workshop-3014076942`). Quit DST and run the updated `install_windows.bat` (or `bash install_proton.sh` / `bash install_linux.sh --server`) to overwrite in place; no need to uninstall first.
- **VM DST Lua 5.1 Parity & Streaming Bytecode Hardening (`vm/src/`)**:
  - **`load(reader)` PUC-Rio Lua 5.1 call-count parity (`STARVEJIT-3J`):** Matched PUC-Rio Lua 5.1's `f_parser()` (`luaZ_lookahead` + `luaX_setinput`) behavior in `vm/src/lj_lex.c` (`lj_lex_setup`) so empty-stream `load(reader)` calls invoke the reader twice in text mode without re-checking `\x1b`/BOM/`#!` (fixing `workshop-3014076942` *Xuaner* v6.2.5 hanging 150s -> 5.8 GiB OOM; now loads cleanly in `~0.055s` with zero hot-path overhead).
  - **Demand-driven & unwind-safe `\x1bLuaQ` streaming loader (`vm/src/sj_luac51.c`, `lj_lex.h`, `lj_load.c`):** Switched `sj_luac51_read` to demand-driven `l51_ensure()` matching PUC-Rio `luaU_undump` reader call counts (supporting split `\x1bLuaQ` headers and infinite bytecode readers), reused `&ls->sb` with `LexState` `sj_l51_root`/`sj_l51_tr` cleanup in `lj_lex_cleanup`, heap-allocated `TrCtx` with embedded `dbg_sb`, and linked child `L51Proto` slots immediately on allocation — eliminating native heap leaks if a streaming reader throws mid-bytecode.
  - **`debug.sethook` `LUA_MASKCALL` hotcall/JIT suppression parity (`vm/src/lj_dispatch.c`, `vm/src/lj_trace.c`):** Routed `BC_FUNCF`/`BC_FUNCV` (and `BC_JFUNCF`/`BC_JFUNCV`) to non-hotcounting `BC_IFUNCF`/`BC_IFUNCV` inside `lj_dispatch_call` whenever `(g->hookmask & HOOK_EVENTMASK) != 0` and folded `HOOK_EVENTMASK` into `lj_trace_hot`/`trace_hotside`/`lj_trace_stitch` (zero hot-path overhead), preventing Trace JIT from compiling mid-call-hook and swallowing `"c"` hook events (fixing intermittent `cx:d` load failures in encrypted mods such as `workshop-3783735406` *Info Card*).
  - Added `tests/conformance/test_encrypted_mod_quirks.lua` Section 12 (`test_load_reader_lua51_parity_3j`) and Section 13 (`test_call_hook_hotcall_suppression_cxd`) covering `load(reader)` parity, split headers, mid-stream throws, bounded-RSS, and call-hook hotcall suppression.
- **Crash Reporter Accuracy (`dst/reporter/`)**:
  - **Dedicated-server post-`LuaError` `exit(6)` deduplication (`STARVEJIT-3H`):** Suppressed duplicate `UnexpectedExit: 0x00000006` reports on dedicated servers in `dst/reporter/monitor.cpp` when a `LuaError` was already reported in the same session (Klei's intentional 2s `DisplayError()` shutdown timer), while continuing to report standalone server `exit(6)` and all client `exit(6)` events.

## [1.1.7] - 2026-12-14

VM SJPIC & side-trace argument-preservation fixes, Win64/Linux Direct-Bridge ABI & Lua re-entry hardening, and permanent adoption of 4 automated VM/binary verifiers for **Don't Starve Together Build `765779` (64-bit)**.

- **Upgrade note**: Strongly recommended for all `v1.1.6` users. Quit DST and run the updated `install_windows.bat` (or `bash install_proton.sh` / `bash install_linux.sh --server`) to overwrite in place; no need to uninstall first.
- **VM Stability & Codegen Fixes (`vm/src/`)**:
  - **SJPIC side-trace `sj_pic_reg` clobber (`STARVEJIT-3B`):** Excluded `parent->snap[E].sj_pic_reg` from `pallow` in `asm_head_side` so pre-vmstate `asm_stack_check` never overwrites the parent PIC dispatch register before exiting to `exitstub(E)` (fixing `0xC0000005` crashes in `sj_pic_closure_capped` when wide polymorphic children run on fresh stacks), gated `asm_stack_check`/`asm_calldepth_check` PIC disqualification properly, added `!irref_isk(lref)` on `pk == 1`, preserved active PIC hubs on stack-check exits (`sj_pic_has_key`), and added cold-path pointer/tag validation in `lj_trace_exit` (zero hot-path overhead).
  - **`BC_FUNCC`/`BC_FUNCF` side-trace unloaded-slot fix (`STARVEJIT-3C`):** Materialized unloaded `J->base[0..maxslot-1]` slots via `lj_record_sload` (`getslot`) in `lj_ffrecord_func`, `lj_ffrecord_mjitcall`, and `rec_func_vararg`, and added `arg != 0` assertions/runtime guards in `lj_ffrecord_post_ccall` and `sj_record_direct_ccall` so omitted unmodified `IR_SLOAD` arguments on side traces never silently degrade to `nil` (fixing mod errors such as `dychealthbar` `bad argument #1 to '?' (Transform expected, got nil)`).
- **Win64 & Linux Engine Direct-Bridge Fixes — Zero Performance Compromise (`dst/`)**:
  - Fixed Win64 Client & Server `AnimState:SetHaunted` (`sj_srv_dir_anim_set_haunted`) calling convention from `void (*)(void *, uint8_t)` to `void (*)(void *, float)` passing `1.0f`/`0.0f` in `xmm1` (matching Build `765779` `ucomiss`/`movss`).
  - Guarded `Transform:SetRotation` and `Transform:SetNoFaced`/`SetTwoFaced`/`SetFourFaced`/`SetSixFaced`/`SetEightFaced` on Win64 & Linux against `mPlatformChildren` and active `cPhysicsWaker` Lua re-entry paths (with fast zero-call no-op when facing mode is unchanged).
  - Guarded Linux `Entity:FlushLocalDirtyNetVars` (`sj_dir_ent_flush_local_dirty_nv_r30`) so clean entities return in O(1) while dirty local netvars (`ent[0x1b3] != 0`) cleanly fall back to Lua for `cSimulation::PushEntityEvent`.
- **Permanent Automated Verification & CI Guardrails**:
  - Adopted all 4 zero-production-overhead verifiers into the repository and GitHub Actions CI: `#ifdef SJ_VERIFIER` post-assembly x86-64 MCode verifier (`vm/src/sj_mcode_verify.h`) & 4-region `>2 GiB` High-VA / `0xCC` poison / contract assertions (`make verify-vm`), Build `765779` binary ABI / `NOFPRCLOBBER` XMM purity / transitive `lua_pcall` CFG verifier (`tools/verify_bin_cfg.py`, `make verify-bin-cfg`), and 22-generator differential Lua 5.1 fuzzer (`tests/fuzz/diff_fuzz.py`, `make fuzz-diff`).

## [1.1.6] - 2026-12-14

Win64/Linux Direct-Bridge re-entry safety, `Follower:StopFollowing` ABI fix, encrypted-mod tail-call depth parity, and crash-reporter accuracy release for **Don't Starve Together Build `765779` (64-bit)**.

- **Upgrade note**: Strongly recommended for all `v1.1.5` users. Quit DST and run the updated `install_windows.bat` (or `bash install_proton.sh` / `bash install_linux.sh --server`) to overwrite in place; no need to uninstall first.
- **VM Stability & Encrypted Mod Parity (`vm/src/`)**:
  - Added VM Direct-Bridge re-entry defense-in-depth (`sj_ccall_depth` in `sj_ccall_reenter_begin`/`end`, `luaSJ_in_jit` C API, deferred `lj_trace_flushall` on `vm_exit_interp` with `SAVE_PC` + safe `L->top` preservation for active `TRACE` vmevent listeners, and GC/stack/snapshot latent guards), preventing trace-stack corruption if an engine callback re-enters Lua.
  - Added Lua 5.1 `LUAI_MAXCALLS` tail-call depth parity across the interpreter (`BC_CALLT_Z` / `vm_callt_depth`), trace recorder (`lj_record_tailcall`), and Linux Method JIT (`lj_mjit.c`), fixing deeply tail-recursive encrypted mods such as `workshop-3783735406` (*信息卡片* `cx:s0101`).
- **Win64 & Linux Engine Fixes — Zero Performance Compromise (`dst/`)**:
  - Fixed `Follower:StopFollowing` (`sj_srv_dir_fol_stop`) Win64 7-argument `cFollowerComponent::FollowSymbol` ABI mismatch (plus 16-byte prologue verification), eliminating `0xC0000005` crashes in `cFollowerComponent::SetOffset`.
  - Guarded Win64 and Linux Direct-Bridge fast paths for `Entity:Retire` (`cPhysicsWaker`), `Transform:SetPosition` / `Physics:Teleport` (platform children / 1-level subtree), `Entity:SetParent` (`mPlatform`, `mPlatformChildren`, `mRetired`, same-tick spawn), and `cPhysicsComponent::UpdateActiveState` (`!luaSJ_in_jit`) so Lua callbacks never re-enter while a JIT trace is active on the C stack.
  - Added a `LUAI_MAXCCALLS=200` TLS C-call recursion guard to Win64 `sj_dst_lua_pcall`/`sj_dst_lua_xpcall` while preserving Klei `debug.traceback` / `_TRACEBACK` output.
- **Crash Reporter (`dst/sj_reporter_win64.h`, `dst/reporter/`)**:
  - Resolved Klei's `APP:Klei/` `-persistent_storage_root` prefix to `<Documents>\Klei\` on Win64 so `client_log.txt`/`server_log.txt` attach reliably.
  - Switched third-party DLL detection to loaded-module inspection (`CreateToolhelp32Snapshot` / `EnumProcessModulesEx`), eliminating false `dinput8.dll` tags on dedicated servers that never load it.
  - Added `~ShardLuaProxy()` / `~NetworkLuaProxy()` teardown lookback suppression for clean shard shutdowns and extended `[CRSM]` summary deduplication to vanilla `scripts/` error headers.

## [1.1.5] - 2026-12-14

Win64 JIT codegen hotfix, engine `SJShape` parity, and crash-reporter grouping release for **Don't Starve Together Build `765779` (64-bit)**.

- **Upgrade note**: Strongly recommended for all `v1.1.4` users. Quit DST and run the updated `install_windows.bat` (or `bash install_proton.sh` / `bash install_linux.sh --server`) to overwrite in place; no need to uninstall first.
- **VM & Win64 `>2 GiB` JIT Codegen Fixes (`vm/src/`)**:
  - Fixed Win64 `asm_fuseloadk64` (`vm/src/lj_asm_x86.h`) using `as->mctop` instead of `as->mctoporig` (matching `emit_loadk64`), resolving all 12/12 `v1.1.4` high-VA JIT crashes and silent 64-bit constant-pool corruption (including encrypted mod decryption errors such as *Harvest Mysterious Realm* `poly_block` nil arithmetic).
  - Fixed Win64 `>2 GiB` traced `table.remove` register clobber (`vm_tab_remove_shift_fast` / `asm_tab_remove_shift_stub`) by passing `len` in `r8d` instead of `eax`, keeping the fast shift stub active across `>2 GiB` MCode slabs with zero stack traffic.
  - Hardened `asm_href` (`lj_vm_href_str_nil_{fast,probe}`, `lj_vm_href_str_shape_fast`) `jmprel_ok` boundary checks against `as->mcp - 64` / `-32`, updated `luaSJ_find_trace_by_pc` and `sj_prof_mcode` to span `T->sj_mcode_alloc_sz` (covering per-trace cold stubs), preserved `SJ_DCALL_NO_TAB_MUT` in `starvejit_register_direct_cfunc`, and saved `PC` before `sj_tailcall_record` in `BC_CALLT_Z`.
- **Win64 & Linux Engine `SJShape` Parity — Zero Performance Compromise (`dst/`)**:
  - Added O(1) `SJShape` lookup/iteration support across `sj_srv_lj_tab_getstr_fast` / `sj_lj_tab_getstr_fast`, `sj_lj_tab_is_empty_fast`, Opt 64A read-only `OnPhysicsWake` proofs, `Pathfinder:IsClear` options parsing, `Entity:HasAnyTag`/`HasAllTags`, and Linux `EntitySleep`/`EntityWake` component scans so callbacks and flags on shaped tables are never missed.
- **Crash Reporter (`dst/sj_win_crash.h`, `dst/reporter/`)**:
  - Switched dynamic JIT crash fingerprints (`jit_trace_mcode`, `jit_mjit`, `jit_estub`) from volatile `+0x<slab_offset>` to stable `<region>:<crash_trace_loc>` grouping (preserving exact `crash_code_range` in context) and added `tags["crash.trace"]`.
  - Added `>8 MiB` (>64 slabs) MCode range-table overflow fallback so `g_sj_trace_lookup` still classifies `jit_trace_mcode`, records the slab range, and triggers the out-of-process JIT minidump handshake.

## [1.1.4] - 2026-12-14

Stability, Lua 5.1 mod compatibility, crash-reporter accuracy, and installer/CI guardrail release for **Don't Starve Together Build `765779` (64-bit)**.

- **Upgrade note**: Quit DST and run the updated `install_windows.bat` (or `bash install_proton.sh` / `bash install_linux.sh --server`) to overwrite an existing installation; no need to uninstall first.
- **VM & Lua 5.1 Mod Compatibility (`vm/src/`)**:
  - Restored Lua 5.1 string literal escape parity (`\c` evaluates to literal `c` under `!LJ_52`), fixing Workshop mods such as *Status Announcements* (`workshop-343753877`) and *Too Many Items* that contain non-Lua-5.2 escape sequences.
  - Hardened encrypted/obfuscated mod tail-call and call-frame handling (`LUAI_MAXCALLS` / `sj_tc`) and added lock-free `luaSJ_find_trace_by_pc` for crash telemetry.
  - Fixed Win64 SEH exception unwinding (`lj_err_unwind_win`) so hardware exceptions (`0xC0000005`, `0xC0000409`, etc.) immediately return `ExceptionContinueSearch` without touching Lua frame state.
- **Win64 Engine Fixes — Zero Performance Compromise (`dst/`)**:
  - Fixed Win64 Client `NetPace` (Opt 3) so `CONSTRUCT..SERIALIZE` always execute atomically within one frame while keeping `PhysDefer` frame-budgeted, eliminating `container_classified.lua:10` (`assert(inst._slottasks == nil)`) during large container bursts.
  - Fixed `Follower:SetOffset` Win64 ABI (`const float[3]` pointer in `RDX`) and ported full Opt 64A / Opt 64A-Fix (`UpdateActiveState` detour + zero-Lua-API read-only `OnPhysicsWake` proof + `!isfinite` `Teleport` guard) so all 5 Physics Direct-Bridge methods stay on `IR_CALLXS`.
- **Crash Reporter & `diagnose_windows.bat` (`dst/reporter/`, `dst/sj_*.h`)**:
  - Added `-ownerdir` / `-clouddir` shard log resolution on Win64 & Linux, clean `"Parent process is dead, exiting"` shutdown handling, active-session `log_attached` tagging, and log-growth `GameHang` suppression with heavy-load headroom.
  - Added Win64 JIT crash telemetry (`fault_addr`, GPRs, RIP mcode, trace location, out-of-process JIT minidump handshake), third-party proxy DLL tagging, assertion-site titles, non-hex Win64 fingerprints, post-`lua_close` exit-1 suppression, and `[CRSM]` / `ModSafeStartup` Lua-error deduplication.
  - Upgraded `diagnose_windows.bat` with locale-independent Event `1000`/`1001` (`P3:`) parsing, stale WER filtering, `%TEMP%\starvejit_install.log` attachment, Workshop `3853257361` AV-survival checks, and multi-library highest `buildid` selection.
- **Installers, Build & CI Guardrails (`tools/`, `Makefile`, `dst/Makefile`, `.github/`)**:
  - Hardened `tools/install.sh` (clean Proton uninstall even when `dbghelp.dll` is missing/replaced, `#time=`-only Wine `user.reg` cleanup, repo-layout `bin/install_linux.sh --server`, `--server-dir` conflict handling), `tools/install.ps1` (fail-closed exact-token `SHA256SUMS.txt`, highest `buildid` ranking, `libssp-0.dll`/`libgomp-1.dll` rejection, `%TEMP%\starvejit_install.log`), and Windows `.bat` installers (full `:basic` rollback, trailing-backslash `:normalize`, highest `buildid` scan, install log).
  - Added dynamic version reading in `tools/package_release.sh`, `-MMD -MP` header auto-dependencies in `dst/Makefile`, automatic `check_windows_imports` in `make dst-win64`, `tools/check_repo_invariants.py`, new `Makefile` targets (`verify-rvas`, `test-reporter`, `test-invariants`, `test-dst-opt`), and native `windows-latest` CI jobs.

## [1.1.3] - 2026-12-13

Windows startup and compatibility fixes for **Don't Starve Together Build `765779` (64-bit)**.

- Quit DST and run the new installer again to update an existing installation. Steam updates the Workshop files separately from the installed engine.
- Link the Windows runtime dependencies statically. A missing `libwinpthread-1.dll` could stop v1.1.2 before the game window opened. Check imports in CI and when packaging releases.
- Fix the Win64 client spatial query target and verify the visitor call to distinguish functions with identical prologues. Check client and server function pairs, hook signatures and Lua methods against the current engine profiles.
- Improve setup on custom Steam libraries and paths containing Chinese characters or punctuation. Preserve existing third-party DLLs and backups during upgrades and repeated uninstalls.
- Bundle `diagnose_windows.bat` with the Windows installer and offer it separately. Use `--no-upload` for local-only diagnostics.
- Include the updated Win64 client and server optimizations and crash reporter. Crash reporting defaults to on. Read [what is collected and how to opt out](docs/windows-crash-reporting.md) before starting the game. Set `STARVEJIT_REPORTS=0` to disable automatic reports.

## [1.1.2] - 2026-12-13

Workshop companion update for **Don't Starve Together Build `765779` (64-bit)**.

- Show the loaded engine version next to the main menu build number. Click the text to see details.
- Offer setup on supported builds when the runtime is inactive. Choosing “Don't show again” keeps the manual link available across restarts.
- Compare numeric version components so an older Workshop download never offers an engine downgrade. Keep the download address visible after requesting the browser.
- Existing v1.1.x engines can keep running. The native version strings and packages are aligned with the companion.

## [1.1.1] - 2026-12-12

Patch release for **Don't Starve Together Build `765779` (64-bit)**.

- Fixed a Linux dedicated server replication issue that could leave the client with a washed-out screen or missing inventory after changing characters in a crowded world. Update the dedicated server to get the fix.
- Removed the 256-entity and 1.8 ms cutoffs that could separate a player from dependent entities across replication updates. Bulk merging stays enabled. The server now ignores `STARVEJIT_DST_SERVER_REPLICA_BUDGET`. Large bursts may take longer in a single update.
- Added a character swap regression test and checks for invalid parent warnings and missing player or inventory links in the gameplay suite.
- Fixed profiler CLI verification in Linux PGO builds from a clean checkout.

## [1.1.0] - 2026-12-12

Engine stability, performance, and installer update targeting **Don't Starve Together Build `765779` (64-bit)**.

### Engine & Runtime Improvements
- **DST Callback & Entity Rebinding Soundness (`dst/`)**:
  - Removed native replacements for game Lua methods so mod hooks and callbacks are always preserved.
  - Resolve current entity and component bindings before native mutations, and dispatch queued removals cleanly once per entry.
  - Added fast GUID lookup helper (`dst/sj_dst_guid.h`), Win64 gather & RM3 `PostSerialize` NetVar re-arm fixes (`ed8aaa3`), and `SJ_STR_IN_OOP_INST` Trace JIT soundness fix (`b7d8f30`).
- **VM, JIT & Profiler Updates (`vm/`, `tools/sjprof.py`)**:
  - Updated MJIT budget/re-arm handling, GC & table reserved-growth tuning, `debug` frame PC handling, and expanded profiler / machine-code inspection tooling.
  - Expanded regression coverage (`make test`, `make diff-test`, `make test-upstream` 731/731, `make test-win64` under Wine).

### Windows Installer & Workshop UX Fixes
- **Reliable Custom Steam Library Detection (`install_windows.bat`, `uninstall_windows.bat`, `tools/install.ps1`)**:
  - Fixed `cmd.exe` quoting/pipe failures in the batch installers by moving the PowerShell detector cleanly to an embedded UTF-8 block with CRLF line endings.
  - Added direct `Steam App 322330` / `343050` Uninstall registry detection, running `steam.exe` path discovery, forced UTF-8 `libraryfolders.vdf` + `appmanifest_*.acf` parsing (fixes Chinese custom library paths on PowerShell 5.1), all-drive scan, 32-bit DST diagnostic warning, and interactive folder picker / drag-and-drop fallback.
  - Enabled TLS 1.2 and `-UseBasicParsing` in `tools/install.ps1` for fresh Windows 10 PowerShell 5.1 environments.
- **Documentation & Localization Parity**:
  - Explicitly named `StarveJIT-*-win64-dst.zip` and documented manual `dbghelp.dll` copy fallback across Workshop descriptions, `modinfo.lua`, `modmain.lua`, and READMEs.
  - Added Traditional Chinese (`zht`) and Korean (`ko`) translations to the in-game status badge and popup in `workshop/modmain.lua`.
  - Generated archive-accurate `README.txt` per GitHub Release bundle in `tools/package_release.sh`.

## [1.0.0] - 2026-12-09

Initial public release targeting **Don't Starve Together Build `765779` (64-bit)**.

### Highlights
- **StarveJIT Lua 5.1 VM & JIT Engine (`vm/`)**:
  - Custom LuaJIT 2.1 engine with full PUC-Rio Lua 5.1 language, stdlib, `debug`, tail-call, `pairs()`/`next()` iteration order, `math.random`, and 260k-constant / 160-upvalue parity.
  - Native `\x1bLuaQ` bytecode loader/transpiler (supporting standard, obfuscated, and anti-decompiler `.luac` mods) and `\x1bLuaQ` `string.dump()` emitter.
  - Stealth isolation (`starvejit` namespace only; zero `jit.*`/`ffi` leakage).
  - Extensive pure-generic VM/JIT breakthroughs (Rounds 1–34): generational/budgeted GC, boot-only 2MB THP slab & MCode/MJIT pools, inline caches, polymorphic `pairs()`/HREF optimizations, and `vm_fnew_imm_fast` slab stubs.
- **DST Engine Integration & Native C++ Optimizations (`dst/`)**:
  - **Linux x86-64 Dedicated Server (`libstarvejit_dst.so`)**: GNU Build-ID verified `LD_PRELOAD` injector with 115 hooked Lua/Klei/Profiler entrypoints, 271 Direct-Bridge C++ leaves, spatial-hash & `FindEntities` v5.5, Bullet physics, RM3 dirty-only replication, and 3-stage multi-scene GCC LTO+PGO pipeline (`tools/build_pgo.sh`).
  - **Windows x86-64 / Proton Client & Hosted/Dedicated Server (`dbghelp.dll`)**: Non-destructive lazy-forwarding `dbghelp.dll` proxy supporting both `dontstarve_steam_x64.exe` and `dontstarve_dedicated_server_nullrenderer_x64.exe`, PE header + prologue verified, with Win64 Client optimizations and Win64 Server Waves 1–8 (251 Direct-Bridge leaves).
- **Advanced Native Profiler (`starvejit.profiler` & `tools/sjprof.py`)**:
  - Lock-free Wall+CPU zone timelines hooking Klei `cProfiler::Push/Pop` and `TheSim:ProfilerPush/Pop`, zero-allocation Lua+JIT stack sampling, JIT trace/abort/exit & GC pause diagnostics, Perfetto/Speedscope/Tracy/HTML5 flamegraph exports.
- **Verification & Distribution**:
  - Full VER-1 conformance, 6-mode PUC-Rio Lua 5.1 differential suite, Win64 Wine/Proton suite, and 35-scene live Master+Caves DST gameplay verification suite.
  - Native Windows (`install_windows.bat` / `uninstall_windows.bat`) & Linux/Proton installers, GitHub Release packager (`tools/package_release.sh`), and Steam Workshop companion mod (`workshop/` + `tools/package_workshop.sh`).
