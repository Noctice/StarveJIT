# StarveJIT 故障上报 / Crash reporting

## 上报内容与关闭方法

安装包含上报程序的引擎后，Windows 64 位客户端、自建房、专服，Linux / Steam Deck 上的 Proton 客户端及原生 Linux 64 位专服均**默认开启故障上报**。仅订阅工坊伴生模组不会启动上报程序。游戏启动和安装时没有授权弹窗。StarveJIT 的上报独立于 Klei 的崩溃报告。

故障发生时，独立进程会向本构建指定的 StarveJIT Sentry 项目发送诊断信息。**日志和错误文本未做隐私过滤**，可能包含聊天、账号标识、本机路径、模组打印的内容及其他个人信息。Windows 小型转储还可能包含内存片段。接收方可见来源 IP。请在启动游戏或专服前决定是否关闭。

| 环境 | 关闭方式 |
|---|---|
| Windows | 双击游戏目录下的 `bin64\StarveJIT\StarveJITReporter.exe`，选择「否」。也可在终端执行该程序并加 `--disable`。 |
| Proton / Steam Deck | 在 Steam 的游戏启动选项里填写 `STARVEJIT_REPORTS=0 %command%`。已有启动参数时，请在原命令前加环境变量。 |
| 原生 Linux 专服 | 在专服安装包目录运行 `./StarveJIT/starvejit-reporter --disable`，或在专服服务配置中设置 `STARVEJIT_REPORTS=0`。 |

两个上报程序都支持 `--status`、`--enable`、`--disable`。Windows 的设置窗口显示当前状态，「是」开启，「否」关闭，「取消」保持原值。建议重启游戏或相关分片。环境变量优先级最高，`0/false/off/no` 禁用，`1/true/on/yes` 强制开启，忽略大小写。没有覆盖设置且不存在关闭标记时自动开启。

- Windows 和 Proton 使用该 Windows 用户的 `%LOCALAPPDATA%\StarveJIT\reporting.disabled`。Proton 的这个路径在游戏前缀中。
- Linux 使用 `$XDG_CONFIG_HOME/StarveJIT/reporting.disabled`，未设置时使用 `~/.config/StarveJIT/reporting.disabled`。
- 关闭后停止发送及重试。卸载和关闭均保留设置和离线缓存。若不希望以后重试，请在游戏和上报程序退出后删除相应的缓存目录。

### 一次报告的内容

- 运行环境包括系统、CPU、可用与总内存、客户端 GPU 与驱动、Wine 版本、游戏和引擎版本、角色、分片、加载阶段、模组名及版本（最多 512 项）。
- 运行状态包括运行时长、内存和 CPU 使用情况、已启用补丁、GC、跟踪编译和方法编译统计、最近跟踪位置、异常状态与故障代码区。
- Lua 错误保留错误文本、调用栈、函数名及日志中可见的局部变量。断言保留表达式。错误文本中的地址和长编号只在分组键中归一化。
- 附件包括本次会话的 `client_log.txt` 或 `server_log.txt`（折叠后的开头 80 行和最近至多 256 KiB）、存在时的当前进程 `starvejit.log`（最多 64 KiB）。连续重复和 2–3 行循环只保留计数及末次时间。
- Windows / Proton 优先使用匹配进程的游戏小型转储（最多 16 MiB）。上报器只在日志所在目录查找，优先读取日志列出的文件，再按客户端或 Master、Caves 分片探测。文件时间和转储内的进程 ID 必须匹配。窗口卡死或断言后仍在运行且无可用转储时，尝试现场捕获。Linux 专服原生崩溃使用信号、调用栈、模块及 ELF Build ID。卡死时另附线程内核栈和可执行映射摘要。系统权限或缺少展开信息可导致部分栈缺失。

### 离线缓存

仅网络故障、HTTP 429 和 5xx 进入重试队列。下次启用状态启动时重试。每个环境最多保留 20 件、32 MiB、7 天，启动和写入时清理。Windows 缓存位于 `%LOCALAPPDATA%\StarveJIT\<环境>\cache`，Linux 位于 `$XDG_CACHE_HOME/StarveJIT/<环境>/cache`，缺省为 `~/.cache/StarveJIT/<环境>/cache`。环境为 `production` 或 `development`。

## Operation and event contract

**Enabled by default** for installations that include the reporter. Use `STARVEJIT_REPORTS=0` before starting the game or server. On Proton set Steam launch options to `STARVEJIT_REPORTS=0 %command%`. For persistent settings run `bin64\StarveJIT\StarveJITReporter.exe --disable` on Windows or `./StarveJIT/starvejit-reporter --disable` in the Linux server package. Use `--enable` to restore reporting and `--status` to inspect the effective setting. An explicit environment setting overrides the per-user marker. The single Windows settings dialog appears only on manual launch.

Reports sent to Sentry can include **unfiltered game logs, paths, chat, identifiers, mod names, Lua locals, runtime and hardware information, Windows memory fragments and Linux stacks**. Network failures, HTTP 429 and server errors are cached locally for up to seven days as described above. Disabled processes never send or replay events. Healthy sessions may retry earlier failures.

The monitor starts at the first Lua state. It cannot report a power loss or a fault before it starts. It waits up to three seconds for related evidence. An assertion takes precedence over a native fault, followed by Lua errors and an unexplained nonzero exit. A terminal event includes pending Lua failures once. A standalone Lua error carries the original message and bottom-to-top stack. Repeated errors in one collection window carry a count. Later repeats with the same fingerprint are suppressed. Up to six Lua events, one suspected hang and one terminal report can be sent per process. Each envelope has one event and its attachments. Native stacks come from the dump when present. No synthetic duplicate, transaction, log event or separate timeline is sent.

On Windows the observer checks the logged dump name and the client or Master/Caves filenames in the log directory. It verifies the dump time and the process ID from MiscInfoStream. It passes exceptions on to the existing game handlers. If no dump is available and the exit status matches a recorded hardware fault, the reporter uses the fault address, any available frames and cached module identities. Handled exceptions alone generate no event.

A visible client window must stop responding for 60 seconds after a 90-second startup grace period. A ready, unpaused Linux server must have a valid heartbeat that stops advancing for 90 seconds. A long load can look like a hang. The reporter does not terminate the game. Live dump capture or reading Linux kernel stacks can fail under platform restrictions. Linux stack depth depends on available unwind information and frame pointers. Static symbol files cannot resolve dynamically compiled Lua to source automatically.

## Build and verify

Use C++17. Linux uses dynamically loaded libcurl 4 for HTTPS. The x86-64 signal recorder loads libunwind.so.8 at runtime, including when built without development headers. If the runtime is missing, only the fault PC and a best-effort frame-pointer walk are available. MinGW builds use static C++ runtime libraries and system WinHTTP. Windows builds can also use Visual Studio 2022 x64, CMake 3.24+ and `./tools/build_reporter.ps1`. No Sentry SDK download is needed.

```sh
make dst
make dst-win64
make package-release
make package-workshop
```

The PGO/LTO build stages the matching Linux helper under `<output>/StarveJIT`. A pre-v2 `pgo_out` without a reporter is skipped by automatic packaging. Rebuild it before selecting it explicitly with `--pgo-dir`.

The standalone targets are `make reporter-linux` and `make reporter-win64`. Packagers take matching production directories from `lib/StarveJIT` and `lib/win64/StarveJIT` or the overrides `SJ_REPORTER_LINUX_DIR` and `SJ_REPORTER_DIR`. Keep the whole StarveJIT directory next to the installed DLL or Linux libraries. A public client DSN is staged as `dsn.txt`. Only when absent will the reporter use `SENTRY_DSN`. Never use an auth token as a project DSN. HTTPS is required except for a development receiver on 127.0.0.1. The test build rejects all other destinations.

Generate one Breakpad symbol file per matching DLL or ELF build with LLVM tools. Preserve the original unstripped binaries. Stripped shared objects may expose only dynamic symbols.

```sh
python3 tools/reporter_symbols.py lib/win64/dbghelp.dll build/dbghelp.sym
python3 tools/reporter_symbols.py lib/libstarvejit.so build/starvejit.sym
python3 tools/reporter_symbols.py lib/libstarvejit_dst.so build/starvejit_dst.sym
```

The integration suite uses disposable child processes and an isolated HTTP receiver. Use a dedicated Wine prefix when cross-testing. Never distribute fixture builds.

```sh
cmake -S dst/reporter -B build/reporter-tests -DSJ_REPORTER_TESTS=ON
cmake --build build/reporter-tests --config RelWithDebInfo --parallel 4
python3 tests/reporter/test_reporter.py
cmake -S dst/reporter -B build/reporter-wine -DSJ_REPORTER_TESTS=ON -DCMAKE_SYSTEM_NAME=Windows -DCMAKE_CXX_COMPILER=x86_64-w64-mingw32-g++
cmake --build build/reporter-wine --parallel 4
WINEPREFIX="$PWD/build/test-prefix" SJ_REPORTER_TEST_BIN=build/reporter-wine SJ_REPORTER_WINE=1 python3 tests/reporter/test_reporter.py
```

For native Windows, select the x64 generator and RelWithDebInfo configuration and run `py tests/reporter/test_reporter.py`.
