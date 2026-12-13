# Changelog

All notable changes to **StarveJIT** will be documented in this file.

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
