StarveJIT v1.2.2 — Installation Guide / 安装说明

故障上报默认开启。游戏或专服发生故障时，向 Sentry 发送未经隐私过滤的日志、Lua 局部变量、模组、硬件、运行数据，以及 Windows / Proton 小型转储或 Linux 调用栈。可能包含聊天、个人信息和内存片段。关闭可设置 STARVEJIT_REPORTS=0，Proton 启动选项使用 STARVEJIT_REPORTS=0 %command%。

Crash reporting is on by default. Sentry receives unfiltered logs, Lua locals, mods, hardware, telemetry and Windows/Proton minidumps or Linux stacks on faults. These may include chat, personal data and memory fragments. Set STARVEJIT_REPORTS=0 to disable. On Proton use STARVEJIT_REPORTS=0 %command% in Steam Launch Options.
https://github.com/f1sherb0y/StarveJIT/blob/main/docs/windows-crash-reporting.md

========================================================================

[中文说明]
等 Steam 下载完成并退出游戏。在 Steam 库目录打开 steamapps/workshop/content/322330/3853257361，直接运行对应脚本。

本模组包含适用于《饥荒联机版》（Build 765779，64位）的原生加速文件：

1. Windows 客户端 / 自建房 / 专用服：
   - 安装：双击运行 install_windows.bat
   - 卸载：双击运行 uninstall_windows.bat
   - 安装或启动失败时，可双击 diagnose_windows.bat。它会自动向 Sentry 上传系统信息和日志，可能包含个人信息。上传成功后，请分享诊断编号。仅在本地保存报告请运行 diagnose_windows.bat --no-upload。
   - （手动方式：将 bin64\dbghelp.dll 和 bin64\StarveJIT 目录复制到游戏根目录的 bin64\ 文件夹）

2. Linux / Steam Deck (Proton) 客户端：
   - 需要 Bash 和 Python 3.8+。先用 Proton 启动游戏一次并退出。
   - 运行 bash install_proton.sh 安装或更新，运行 bash uninstall_proton.sh 卸载。
   - 加 --dry-run 只预览路径，或用 --dst-dir "游戏目录" --compat-dir "库目录/steamapps/compatdata/322330" 手动指定。

3. Linux x86-64 专用服务器：
   - 运行 bash install_linux.sh --server 安装到 ~/.local/share/StarveJIT，卸载时加 --uninstall。SteamCMD 可加 --server-dir "专服目录"。
   - 使用 ./linux64/starvejit-dst-launch <服务器可执行文件路径> [参数...]
   - 或设置 LD_PRELOAD="<本目录>/linux64/libstarvejit_dst.so"

------------------------------------------------------------------------

[English]
After Steam finishes downloading, quit DST and run the script below from steamapps/workshop/content/322330/3853257361 in your Steam library.

This mod bundles StarveJIT native binaries for Don't Starve Together
(Build 765779, 64-bit):

1. Windows Client / Self-Hosted / Dedicated Server:
   - Install:   Double-click install_windows.bat
   - Uninstall: Double-click uninstall_windows.bat
   - If installation or startup fails, double-click diagnose_windows.bat. It uploads system details and logs to Sentry automatically. These may contain personal data. Share the Report ID after a successful upload. To save a local report only, run diagnose_windows.bat --no-upload.
   - (Manual: copy bin64\dbghelp.dll and the bin64\StarveJIT folder into <DST>\bin64\)

2. Linux / Steam Deck (Proton):
   - Requires Bash and Python 3.8+. Start DST once with Proton, then quit.
   - Run bash install_proton.sh to install or update and bash uninstall_proton.sh to remove.
   - Add --dry-run to preview paths or --dst-dir "game directory" --compat-dir "library/steamapps/compatdata/322330" to select them.

3. Linux x86-64 Dedicated Server:
   - Run bash install_linux.sh --server to install in ~/.local/share/StarveJIT. Add --uninstall to remove. For SteamCMD use --server-dir "server directory".
   - Run: ./linux64/starvejit-dst-launch <path-to-server-bin> [args...]
   - Or:  LD_PRELOAD="<this-dir>/linux64/libstarvejit_dst.so"

GitHub: https://github.com/f1sherb0y/StarveJIT
License: MIT
