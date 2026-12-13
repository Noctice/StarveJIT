# Windows 故障上报 / Windows crash reporting

## 玩家设置

仅适用于包含上报程序的 Windows 64 位 StarveJIT 安装包。默认关闭。双击游戏目录中的 `bin64\StarveJIT\StarveJITReporter.exe`，选「是」开启，选「否」关闭，选「取消」保持设置。重启游戏后生效。无需管理员权限。无需开启入站网络访问。此选项独立于 Steam 伴生模组和 Klei 的崩溃报告。

开启后，StarveJIT 会为使用该 Windows 用户设置的受支持客户端和专服启动一个独立进程，向构建配置指定的 Sentry 项目发送以下数据。

- Windows 版本、CPU 型号、内存总量、主显示适配器与可用的驱动版本
- DST 构建号、客户端或专服、引擎和伴生模组版本、JIT 状态、运行时长
- 当前日志中识别出的创意工坊模组 ID 和可识别的数字版本号，最多 256 个
- 筛选后的诊断记录、Lua 脚本相对路径和行号、断言位置或 Windows 异常码。有匹配的游戏转储时，可包含故障模块、相对偏移和调试标识符

上报程序不会上传原始日志、转储文件、聊天记录、命令行、存档、截图、Steam ID 或 Klei 账号。脚本文件名和模组列表仍有辨识性。与其他 HTTPS 服务一样，接收方可以看到连接来源 IP。不要在脚本文件名中放敏感内容。

设置和未发送的事件保存在 `%LOCALAPPDATA%\StarveJIT`。网络连接失败时，SDK 会缓存报告并重试。每个环境的缓存限制为 20 项、2 MiB 和 7 天，启动时清理。HTTP 拒绝（例如 403）不保证重试。关闭后不会在下次启动时发送缓存。若要在重新启用前清空缓存，关闭游戏和上报程序后删除该目录下的 `production` 和 `development` 子目录。卸载不删除用户设置。

## What the monitor can detect

The DLL starts one monitor at the first Lua state, outside DllMain. The monitor watches only its parent game process and its client or shard log. It does not replace Klei's crash handler. Launching it without arguments shows the opt-in dialog. Set `STARVEJIT_REPORTS=0` to override consent for a process or `1` to opt in for an automated run. An explicit environment setting takes precedence over the dialog.

| Event | Signal |
| --- | --- |
| LuaError | DST's Lua traceback marker and up to 24 recognized Lua frames |
| DSTAssertion | Engine assertion in the current session log |
| NativeCrash | Fresh dump notification, matching minidump exception record, or an exception exit status |
| UnexpectedExit | Other nonzero exits without a normal shutdown marker or an earlier diagnosis |
| GameHang | A visible client window stops answering for 60 seconds after a 90-second startup grace period |

A hang is a suspicion. A long load can look like one. The monitor does not stop the game. Dedicated servers have no UI hang check. The monitor cannot observe a failure before it starts, a power cut, or every forced termination. A crash outside StarveJIT may have only a Windows exception code. The monitor extracts a fault location from a matching dump of up to 64 MiB, never a complete native stack. Runtime-generated JIT traces are not symbolicated. Reports describe the affected session and do not assign blame to any mod. Duplicate reports in a process are suppressed, with a maximum of eight distinct reports per session.

## Build and package

1. Build the matching MinGW DLL via `make dst-win64`. Keep its build ID and unstripped symbols. The native helper uses MSVC separately.
2. From the same revision on Windows, use Visual Studio 2022 with the C++ workload, CMake 3.24+ and PowerShell. Supply a public project DSN as `SENTRY_DSN` and run `./tools/build_reporter.ps1`. This fetches the pinned, SHA-256-checked Sentry Native SDK, builds it statically with WinHTTP and no crash backend, and stages only the executable, license, public DSN and version in `lib/win64/StarveJIT/`. Use `-SdkSource` for an already verified SDK checkout. Never put an auth token in the DSN or a package.
3. Run `tools/package_release.sh` and `tools/package_workshop.sh`. Both pick up the staged directory. For a separate Linux packaging checkout set `SJ_REPORTER_DIR` to the absolute path of the staged directory. Without a staged reporter both scripts still support runtime-only builds. An explicitly configured missing or mismatched reporter fails packaging. Use the Windows installer or copy the whole StarveJIT directory alongside the DLL. The Windows helper is not installed by the Proton scripts.
4. For each DLL build, use `py tools/reporter_symbols.py lib/win64/dbghelp.dll build/StarveJIT.sym`, then `sentry debug-files upload --no-sources --wait build/StarveJIT.sym` in the intended Sentry organization and project. This uploads names and addresses for symbolication without source files. Requires LLVM tools and authenticated Sentry CLI. Keep the exact DLL and symbols together.

The installed `dsn.txt` takes precedence over the development environment. With no such file, explicitly opt in with `STARVEJIT_REPORTS=1` and set `SENTRY_DSN`. Only HTTPS is accepted except a development loopback receiver. Use `SENTRY_ENVIRONMENT=development` for isolated runs. The default is production. Each detected fault emits an error, a sanitized text attachment and a structured log. Transactions measure report processing only, sampled at 100% in development and 10% in production. Healthy sessions send no routine gameplay events. On networks that block the regional ingest host, validate your project's endpoint with a development event before distribution.

## Isolated tests

```powershell
cmake -S dst/reporter -B build/reporter-tests -G "Visual Studio 17 2022" -A x64 -DSJ_REPORTER_TESTS=ON
cmake --build build/reporter-tests --config RelWithDebInfo --parallel 6
py tests/reporter/test_reporter.py
```

These tests use an HTTP receiver bound to 127.0.0.1, temporary storage and a disposable test process. No game, account, administrator access or live Sentry DSN is required. The test-only build accepts the fixture process and shortens the hang timeout. Do not distribute it. Production builds do not include that path.

