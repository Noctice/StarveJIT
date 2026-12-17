# Updating StarveJIT for a New DST Build

StarveJIT never patches game executables on disk. Instead, each injector verifies the exact host binary identity before activating any detour — so an unsupported DST patch automatically and safely falls back to Vanilla until the tables below are updated.

This playbook lists every binary identity, offset table, verifier, and test gate required to port StarveJIT from Build `765779` to a new 64-bit DST build.

---

## Step 1: Collect Target Binary Identities

Obtain the three official 64-bit executables for the new DST build:
1. **Linux Dedicated Server:** `dontstarve_dedicated_server_nullrenderer_x64`
   - Extract the 20-byte GNU Build-ID:
     ```bash
     readelf -n /path/to/dontstarve_dedicated_server_nullrenderer_x64 | grep "Build ID"
     ```
2. **Win64 Dedicated Server:** `dontstarve_dedicated_server_nullrenderer_x64.exe`
3. **Win64 Client / Self-Hosted:** `dontstarve_steam_x64.exe`
   - Extract PE64 `TimeDateStamp`, `SizeOfImage`, and `AddressOfEntryPoint` (e.g., via `python3 tools/verify_win64_rvas.py --server <srv> --client <cli>` or `x86_64-w64-mingw32-objdump -p`).

---

## Step 2: Update Linux Dedicated Server Offsets (`dst/`)

1. **`dst/inject/sj_dst_inject.c`**
   - Update the 20-byte `DST_BUILD_ID_*` array (currently `DST_BUILD_ID_765779`).
   - Update Klei helper offsets (`DST_OFF_LUAOPEN_IO`, `DST_OFF_LUAOPEN_OS`, `DST_OFF_DB_ERRORFB`, `DST_OFF_LUA_GETERROR`).
   - Re-locate all 115 Lua 5.1 C API / Klei / Profiler entrypoints in `g_hooks_*[]` and verify each starts with `endbr64` (`f3 0f 1e fa`) or update expected prologue checks.
   - Update the startup log build string.
2. **`dst/opt/sj_dst_opt_linux.c`** *(unity driver for `dst/opt/linux/*.inc`)*
   - Update the PIE RVA `#define DST_OFF_*` block in `dst/opt/linux/01_rvas_765779.inc`, vtable RVAs, and any mid-function patch offsets.
   - Re-verify critical C++ struct field offsets (`cEntity` NetVar dirty byte `0x1a9`, `Replica3` fields, `SpatialHash` / `cTransform` / `cPhysicsComponent` / Bullet layouts) against disassembly — compiler/SDK bumps can shift struct offsets even when function signatures match.
   - Confirm every prologue verification array matches the new ELF bytes.

---

## Step 3: Update Win64 Dual-Profile & Client Offsets (`dst/`)

Win64 offsets live in **three** files — do not miss the injector or client-exclusive file!

1. **`dst/inject/sj_dst_inject_win64.c`**
   - Update both `DstProfile` entries (Client & Server): `name`, `timestamp`, `size_of_image`, `entry_point`, and Klei library/error offsets (`off_luaopen_io`, `off_luaopen_os`, `off_db_errorfb`, etc.).
   - Update all 111 paired `{ client_rva, server_rva, sig[4] }` entries in `g_hooks_*[]`.
2. **`dst/opt/sj_dst_win64_rvas.h`**
   - Update `SJ_DST_WIN64_SRV_TS_*`, `SJ_DST_WIN64_CLI_TS_*`, `g_sj_win64_rvas_srv_*`, and `g_sj_win64_rvas_cli_*`, plus the dispatcher in `sj_win64_find_rvas()`.
   - Re-locate the 33 NULL-terminated `Luna<T>::RegType[]` tables (18 proxy + 15 `net_*`) and vtable RVAs.
   - Double-check **Client-vs-Server behavioral divergences** documented at the top of `dst/opt/sj_dst_win64_rvas.h`:
     - `NetworkProxy:IsDedicated` & `GetIsHosting` (Server folds both to constant `1`; Client must read `g_netmgr + 0x1a58` — never bind `const_true` on Client!).
     - Client-only `KLEI_ASSERT`-expanded prologues (`CLIENT_ASSERT_PROLOGUES` in `tools/verify_win64_rvas.py`).
     - `cEntity` NetVar dirty/re-arm byte (`0x1c1 = 0x02`) and `cNetworkManager` flags (`isServer` `0x309`, `m_doneLoadingMap` `0x500`).
3. **`dst/opt/sj_dst_opt_win64.c`** *(Client-exclusive hooks in `dst/opt/win64_client/*.inc` — NOT checked by `verify_win64_rvas.py`!)*
   - Update all inline `dontstarve_steam_x64.exe` RVAs and byte-patch/prologue signatures for:
     - `g_net_mgr` global pointer (`0x5faaf0UL` in 765779) and `m_doneLoadingMap`/`isServer` offsets.
     - Opt 3 (`NetPace` + `PhysDefer`: `RM3::OnFramePacket`, `RakPeer::Receive`, Bullet `AddRigidBody` / `RemoveRigidBody` / `~PhysicsComponent`).
     - Opt 7 (`BloomCull`: `SetRenderTarget`, `GetMatrix`, `DoesAnimBloom`, Anim/VFX/Image `Render`).
     - Opt 8 (`GLES2` UniformCache + `fastanim_bones` trim).

---

## Step 4: Verify RVAs, Prologues & Function Signatures

1. Update `tools/verify_win64_rvas.py` profile symbol names (if build suffix changed) and `CLIENT_ASSERT_PROLOGUES` / `KNOWN_CLIENT_BODY_DIFF` only after manually inspecting disassembly.
2. Run the full dual-EXE verifier against both new PE64 binaries:
   ```bash
   DST_WIN64_SERVER="/path/to/dontstarve_dedicated_server_nullrenderer_x64.exe" \
   DST_WIN64_CLIENT="/path/to/dontstarve_steam_x64.exe" \
     python3 tools/verify_win64_rvas.py
   ```
   Require **100% pass, 0 errors** (PE headers, section placement, zero RVA collisions, prologue bytes, cross-EXE `.pdata` normalized fingerprints, vtable slots, and all 33 `Luna<T>::RegType[]` tables).
3. Run `python3 tests/dst/test_win64_rvas.py` to confirm metadata completeness and regression checks.
4. Manually verify all 111 hooks in `dst/inject/sj_dst_inject_win64.c` and all Opt 3/7/8 hooks in `dst/opt/sj_dst_opt_win64.c` load with **zero skipped hooks** on the real executables.

---

## Step 5: Update Build Metadata & Documentation

Update the supported DST build number (and release version if bumping) across:
- `workshop/modinfo.lua` (single source of truth for StarveJIT version; also lists DST build in 4 languages)
- `workshop/description_zh.txt`, `workshop/description_en.txt`, `workshop/README.txt`
- `README.md`, `README.en.md`, `REQUIREMENTS.md`, `CHANGELOG.md`
- `tools/release/package_release.sh` (generated `README.txt` build strings)
- `.github/ISSUE_TEMPLATE/bug_report.yml`

Run `python3 tools/check_repo_invariants.py` to confirm zero version or encoding mismatches.

---

## Step 6: Verification Gate (Always Set `STARVEJIT_REPORTS=0`!)

Run builds **sequentially** (never run `make dst` and `make dst-win64` concurrently):

1. **Automated suites:**
   ```bash
   make test-invariants
   make dst && make test && make diff-test && make test-upstream && make test-dst-opt
   make dst-win64 && make verify-rvas
   make test-reporter
   ```
2. **Native Win11 Pro VM checks:**
   - Run `tests/c_api/dst_win64/test_win64_seh_av.c`, `tests/c_api/dst_win64/test_dst_opt_win64_client.c`, `tests/c_api/dst_win64/test_dst_opt_win64_server.c`, `tests/dst/test_win64_setup.ps1`, and `tests/reporter/test_reporter.py` (loopback `127.0.0.1` only).
3. **Live DST E2E (`STARVEJIT_REPORTS=0`):**
   - Confirm **0 skipped hooks** in both `starvejit_dst.log` (Client & Win64 Server) and Linux `server_log.txt`.
   - Run `tests/dst_gameplay/run_gameplay_suite.py` and `tests/dst_gameplay/check_character_swap.py`.
   - On live Win64 Client + Server, spawn a `>16`-entity `treasurechest`/`backpack` burst after join completion to verify `NetPace` atomic `CONSTRUCT..SERIALIZE` produces zero `container_classified.lua:10: assertion failed!` or `LUA ERROR`.
4. **Release builds & packaging:**
   - Run `tools/release/build_pgo.sh` (Linux PGO+LTO) and `make dst-win64`, then `make package-release` and `tools/release/package_workshop.sh --out dist/workshop/v<ver>/StarveJIT` (validates Win64 imports and generates `SHA256SUMS.txt`).

---

## Step 7: Publish to Steam Workshop & Verify Live `version:<ver>` Tag

**Never** upload via raw `steamcmd +login ... +workshop_build_item <vdf>`: VDF uploads cannot set Workshop tags (leaving a stale `version:<old>` tag that causes DST's infinite "Mod Out of Date" loop) and `steamcmd +login` kicks the running Steam desktop client offline (breaking Steam Cloud Sync).

With the Steam desktop client running and logged into the Workshop owner account:

1. **Dry-run preflight** (verifies staged bundle, `libsteam_api.so` symbols, and current live tags with zero mutations):
   ```bash
   python3 tools/release/publish_workshop.py --dry-run
   ```
2. **Publish update** (atomically updates content, title, `workshop/description_zh.txt`, `workshop/icon.png`, and exact tags `["client_only_mod", "tweak", "utility", "version:<ver>"]` via `ISteamUGC_v016`, then automatically queries `https://api.steampowered.com/ISteamRemoteStorage/GetPublishedFileDetails/v1/` and asserts `version:<ver>` is live):
   ```bash
   python3 tools/release/publish_workshop.py --changenote "StarveJIT v<ver>"
   ```
   *(If only repairing stale Workshop tags without re-uploading content, pass `--tags-only`.)*
3. **Local sanity:** Ensure no duplicate `<DST>/mods/StarveJIT` dev copy exists alongside `workshop-3853257361`.
