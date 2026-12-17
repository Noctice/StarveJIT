<p align="center">
  <img src="docs/logo.png" width="128" alt="StarveJIT logo" />
</p>

<h1 align="center">StarveJIT</h1>

<p align="center">
  A performance engine replacement for <em>Don't Starve Together</em>, focused on high frame rates and broad mod compatibility.<br/>
  <a href="README.md">简体中文</a> ·
  <a href="https://steamcommunity.com/sharedfiles/filedetails/?id=3853257361">Steam Workshop</a> ·
  <a href="https://github.com/f1sherb0y/StarveJIT/releases/latest">Releases</a> ·
  <a href="CHANGELOG.md">Changelog</a>
</p>

Current release: **v1.2.7** · Supported build: **DST Build 765779 (64-bit)** — Windows (Client & Self-Hosted), Linux / Steam Deck (Proton), and Linux Dedicated Servers.

## Performance Comparison

<p align="center">
  <img src="workshop/media/stress1500_compare.gif" width="540" alt="Vanilla 3.0 TPS vs StarveJIT 31.7 TPS live comparison" />
</p>

Sustained stress test with 1,504 persistent active entities on screen (781 invincible multi-faction fighting mobs, 50 continuously firing Houndius Shootius turrets, 38 powered Winona's Catapults, 375 active critters, and 50 Scaled Furnaces plus bushes/flowers — zero extinguishing, zero freezing, zero deaths). 10s warmup followed by 20s pure steady-state recording using the same probe script (median of 3 runs):

| Metric | Vanilla | HyperCore | DontStarveLuaJIT2 | StarveJIT |
| --- | --- | --- | --- | --- |
| Server Tick Rate (TPS) | 3.0 FPS | 3.4 FPS | 4.3 FPS | **31.7 FPS** |
| Server Avg Tick Time | 332.7 ms | 295.6 ms | 233.8 ms | **31.6 ms** |
| Server P99 Tick Time | 378.8 ms | 364.0 ms | 332.4 ms | **45.8 ms** |
| Server Peak Frame | 1000.0 ms | 765.3 ms | 365.8 ms | **49.2 ms** |
| Server >100ms Frames | 100% (61/61) | 100% (69/69) | 100% (87/87) | **0% (0/640)** |
| Client Avg FPS | 45.9 FPS | 36.8 FPS | 45.5 FPS | **49.3 FPS** |
| Client P99 / Peak | 33.7 / 46.1 ms | 42.0 / 53.1 ms | 32.7 / 38.9 ms | **27.2 / 29.5 ms** |

Test machine: **ASUS TUF Gaming A14 (2025 / Tianxuan Air 2025)** | CPU: AMD Ryzen AI 9 HX 370 | RAM: 32 GB | GPU: NVIDIA GeForce RTX 4060 Laptop GPU (8 GB).

Tested builds (all default settings): Vanilla DST (Build 765779), HyperCore Server v1.6.0-beta6 + HyperSmooth Pro v3.0.0, DontStarveLuaJIT2 v3.6.1, and StarveJIT v1.0.0.

## Compatibility

- **Encrypted & large mods**: Supports encrypted, obfuscated, and giant content mods (such as *Island Adventures* and *Tropical Experience*) out of the box.
- **DontStarveLuaJIT2 plugin compatibility**: Client-side drop-in support for popular DLJ2 plugins (such as *Fast Loading*, *Chinese IME Compat*, *DST Animation Interpolation*, and *FmodLimit*; off by default on dedicated servers, configurable via `STARVEJIT_DST_PLUGINS=0|1`).
- **Saves & worldgen**: Same world generation and save format as Vanilla; safe to install or remove at any time.
- **Client & self-hosted**: Client-only companion mod — teammates do not need to subscribe. A single install covers both the Client and Self-Hosted worlds (Master + Caves).
- **Non-destructive & update-safe**: Does not modify game executables; automatically falls back to Vanilla after DST updates until a matching build is released.

## Install & Uninstall

Crash reporting is on by default. Sentry receives unfiltered logs, Lua locals, mods, hardware, telemetry and Windows/Proton minidumps or Linux stacks on faults. These may include chat, personal data and memory fragments. Set STARVEJIT_REPORTS=0 to disable. On Proton use STARVEJIT_REPORTS=0 %command% in Steam Launch Options. [Report contents, offline cache and controls](docs/windows-crash-reporting.md)

### Windows / Linux & Steam Deck (Client + Self-Hosted)

**Upgrading** Quit DST and the dedicated server, then run the new installer again. Steam updates the Workshop files separately from the engine in the game directory. No need to uninstall first.

- **Option 1 (local Workshop install)** Subscribe to [StarveJIT](https://steamcommunity.com/sharedfiles/filedetails/?id=3853257361), wait for Steam to finish downloading and quit DST. Run the installer in `steamapps/workshop/content/322330/3853257361/` in your Steam library. You can also extract the entire `StarveJIT-*-win64-dst.zip` from [Releases](https://github.com/f1sherb0y/StarveJIT/releases/latest) and run the same script there. Restart DST and enable the companion to see the engine status.
  - Windows: double-click `install_windows.bat` (auto-detects custom Steam libraries with a folder picker / drag-and-drop fallback, or manually copy `dbghelp.dll` and the entire `StarveJIT/` folder into `<DST>/bin64/`; uninstall: `uninstall_windows.bat`). If installation or startup fails, run `diagnose_windows.bat` to collect and upload a diagnostic report (share the printed Report ID), or run `diagnose_windows.bat --no-upload` to save a local-only report.
  - Linux / Steam Deck (Proton) requires Bash and Python 3.8+. Launch 64-bit DST once with Proton, quit, then run `bash install_proton.sh`. To remove it, run `bash uninstall_proton.sh`.
- **Option 2 (One-line installer)**:
  - Windows PowerShell: `irm https://raw.githubusercontent.com/f1sherb0y/StarveJIT/main/tools/install.ps1 | iex`
  - Linux / Steam Deck: `curl -fsSL https://raw.githubusercontent.com/f1sherb0y/StarveJIT/main/tools/install.sh | bash`

<details>
<summary>Multiple Steam libraries, manual paths and removal on Linux</summary>

The one-line command handles both the Proton client and the native dedicated server when detected. Replace the final `| bash` with `| bash -s -- --proton --dry-run` to preview client paths without downloading or writing files. Use `| bash -s -- --proton --uninstall` to remove only the client. Substitute `--server` for `--proton` to target the server alone.

Setup reads Steam library and game manifests, checks the executable in `bin64` and prefers `compatdata/322330/pfx/user.reg` in the game's library. If several locations match, choose in the terminal or pass `--gui` for Zenity or KDialog. You can also specify paths from the extracted folder.

```bash
bash install_proton.sh --dry-run
bash install_proton.sh --dst-dir "/path/to/Don't Starve Together" --compat-dir "/path/to/steamapps/compatdata/322330"
bash uninstall_proton.sh
```

If `user.reg` is missing, start DST with Proton, quit and rerun setup. Uninstall restores the previous DLL and managed Wine values. Remove any `WINEDLLOVERRIDES="dbghelp=n,b"` you added manually to Steam Launch Options.
</details>

> Restart 64-bit Don't Starve Together after installing. Some antivirus tools may flag the unsigned `dbghelp.dll` proxy as a false positive; verify the release SHA-256 checksums or build from source.

### Linux Dedicated Server

To install the tools in `~/.local/share/StarveJIT`, run `bash install_linux.sh --server` in the Workshop folder or extracted server bundle. For SteamCMD add `--server-dir "/path/to/server"`. Use the launch command printed by setup. To uninstall, remove the launch prefix and run `bash install_linux.sh --server --uninstall`.

Download and extract `StarveJIT-*-linux-x64-dst-server.tar.gz` from [Releases](https://github.com/f1sherb0y/StarveJIT/releases/latest), then launch with the wrapper or `LD_PRELOAD` (remove the prefix to uninstall):

```bash
./starvejit-dst-launch "/path/to/dontstarve_dedicated_server_nullrenderer_x64" -cluster Cluster_1 -shard Master
# or
LD_PRELOAD="/path/to/libstarvejit_dst.so" ./dontstarve_dedicated_server_nullrenderer_x64 -cluster Cluster_1 -shard Master
```

<details>
<summary>Build from Source & Environment Toggles</summary>

Requirements: `gcc`, `make`, `python3` (`x86_64-w64-mingw32-gcc` for Win64 cross-compilation).

```bash
make            # Build Linux VM library
make dst        # Build Linux DST dedicated server library
make dst-win64  # Cross-compile Win64 dbghelp.dll + install scripts
make test       # Run automated test suite
```

Useful environment variables (Windows & Linux; see [docs/env-vars.md](docs/env-vars.md) for the full reference):
- `STARVEJIT_DST_DISABLE=1` — bypass injection and run Vanilla without uninstalling
- `STARVEJIT_DST_JIT=0` — disable JIT compilation (interpreter mode only)
- `STARVEJIT_REPORTS=0` — disable crash reporting for this process (required during local dev/testing)

Contributor & agent docs: [AGENTS.md](AGENTS.md) (architecture map, footguns & test matrix) · [REQUIREMENTS.md](REQUIREMENTS.md) · [docs/updating-dst-build.md](docs/updating-dst-build.md) · [docs/windows-crash-reporting.md](docs/windows-crash-reporting.md)

</details>

## License & Acknowledgements

Released under the [MIT License](LICENSE) and built upon [LuaJIT 2.1](https://luajit.org/) (see [vm/COPYRIGHT](vm/COPYRIGHT)); live DST verification is powered by [dst-debugger](https://github.com/f1sherb0y/dst-debugger). Special thanks to [DontStarveLuaJIT2](https://github.com/fesily/DontStarveLuaJIT2), [HyperCore / HyperSmooth](https://github.com/wangxu1428/DST-HyperSmooth-240FPS), and other DST optimization mods & plugin authors, as well as every player who shared feedback. Have a great time playing DST!
