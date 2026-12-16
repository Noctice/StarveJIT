<p align="center">
  <img src="docs/logo.png" width="128" alt="StarveJIT logo" />
</p>

<h1 align="center">StarveJIT</h1>

<p align="center">
  用于《饥荒联机版》（Don't Starve Together）的性能优化引擎，主打高帧率与模组兼容性。<br/>
  <a href="README.en.md">English</a> ·
  <a href="https://steamcommunity.com/sharedfiles/filedetails/?id=3853257361">Steam 创意工坊</a> ·
  <a href="https://github.com/f1sherb0y/StarveJIT/releases/latest">下载发布版</a> ·
  <a href="CHANGELOG.md">更新日志</a>
</p>

当前版本：**v1.2.5** · 适配版本：**DST Build 765779（64 位）** — Windows（客户端及自建房）/ Linux & Steam Deck（Proton）/ Linux 专用服务器。

## 性能对比

<p align="center">
  <img src="workshop/media/stress1500_compare.gif" width="540" alt="原版 3.0 TPS 与 StarveJIT 31.7 TPS 实机对比" />
</p>

同屏常驻 1,504 个持续活跃实体（781 只多阵营无敌混战生物、50 座持续开火的眼球炮塔、38 台供电运行的投石机、375 只高频移动生物、50 座龙蝇火炉及浆果丛/花丛；无灭火、无冰冻、零减员）。生成后预热 10 秒，连续采集 20 秒纯稳态数据，同脚本各测 3 轮取中位数：

| 指标 | 原版 | HyperCore | DontStarveLuaJIT2 | StarveJIT |
| --- | --- | --- | --- | --- |
| 服务端帧率 (TPS) | 3.0 FPS | 3.4 FPS | 4.3 FPS | **31.7 FPS** |
| 服务端平均帧耗时 | 332.7 ms | 295.6 ms | 233.8 ms | **31.6 ms** |
| 服务端 P99 耗时 | 378.8 ms | 364.0 ms | 332.4 ms | **45.8 ms** |
| 服务端峰值耗时 | 1000.0 ms | 765.3 ms | 365.8 ms | **49.2 ms** |
| 服务端 >100ms 帧占比 | 100% (61/61) | 100% (69/69) | 100% (87/87) | **0% (0/640)** |
| 客户端平均帧率 | 45.9 FPS | 36.8 FPS | 45.5 FPS | **49.3 FPS** |
| 客户端 P99 / 峰值耗时 | 33.7 / 46.1 ms | 42.0 / 53.1 ms | 32.7 / 38.9 ms | **27.2 / 29.5 ms** |

测试平台：**天选 Air 2025（ASUS TUF Gaming A14）**｜CPU：AMD Ryzen AI 9 HX 370｜内存：32 GB｜显卡：NVIDIA GeForce RTX 4060 Laptop GPU（8 GB）。

对比版本：原版 DST（Build 765779）、HyperCore Server v1.6.0-beta6 + HyperSmooth Pro v3.0.0、DontStarveLuaJIT2 v3.6.1、StarveJIT v1.0.0（均为默认配置）。

## 兼容性

- **加密与大型模组**：无需额外配置即可加载加密/混淆模组与超大型模组，实测可正常运行《岛屿冒险》《登仙》《能力勋章》《热带体验》《行为排队》《连锁采集》等模组。
- **DontStarveLuaJIT2 插件生态兼容**：客户端默认支持常见 LuaJIT 插件（如《快速加载》《中文输入法兼容》《DST动画补帧》《FmodLimit》等，专服默认关闭；可通过 `STARVEJIT_DST_PLUGINS=0|1` 控制）。
- **存档与世界生成**：与原版保持一致，随时安装或卸载均不影响已有存档。
- **联机与自建房**：纯客户端伴生模组，队友无需订阅；单次安装同时加速客户端与本地自建房（地上 + 洞穴）。
- **无侵入与版本回退**：不修改游戏本体文件；游戏更新后若暂未适配，会自动跳过并回退至原版运行。

## 安装与卸载

故障上报默认开启。游戏或专服发生故障时，向 Sentry 发送未经隐私过滤的日志、Lua 局部变量、模组、硬件、运行数据，以及 Windows / Proton 小型转储或 Linux 调用栈。可能包含聊天、个人信息和内存片段。关闭可设置 STARVEJIT_REPORTS=0，Proton 启动选项使用 STARVEJIT_REPORTS=0 %command%。 [上报内容、离线缓存和关闭方法](docs/windows-crash-reporting.md)

### Windows / Linux & Steam Deck（客户端 + 自建房）

**从旧版更新** 请退出游戏和专服，再运行一次新版本的安装脚本。无需先卸载。Steam 更新工坊文件后，游戏目录中的引擎仍需手动更新。

- **方式一（创意工坊本地安装）** 订阅 [StarveJIT](https://steamcommunity.com/sharedfiles/filedetails/?id=3853257361)，等待 Steam 下载完成，退出游戏。在对应 Steam 库的 `steamapps/workshop/content/322330/3853257361/` 下运行安装脚本。也可从 [Releases](https://github.com/f1sherb0y/StarveJIT/releases/latest) 下载 `StarveJIT-*-win64-dst.zip`，完整解压后使用同名脚本。重启游戏，启用伴生模组即可查看运行状态。
  - Windows：双击 `install_windows.bat`（支持自动识别自定义 Steam 库，未找到时可弹窗选择或拖入游戏目录；也可手动将压缩包内的 `dbghelp.dll` 和整个 `StarveJIT/` 目录复制到 `<游戏目录>/bin64/`；卸载：`uninstall_windows.bat`）。若安装或启动异常，可双击 `diagnose_windows.bat` 生成并上传诊断报告（附带诊断编号）；仅本地保存请运行 `diagnose_windows.bat --no-upload`。
  - Linux / Steam Deck (Proton) 需要 Bash 和 Python 3.8+。先用 Proton 启动一次 64 位游戏并退出，再运行 `bash install_proton.sh`。卸载运行 `bash uninstall_proton.sh`。
- **方式二（一行命令）**：
  - Windows PowerShell：`irm https://raw.githubusercontent.com/f1sherb0y/StarveJIT/main/tools/install.ps1 | iex`
  - Linux / Steam Deck：`curl -fsSL https://raw.githubusercontent.com/f1sherb0y/StarveJIT/main/tools/install.sh | bash`

<details>
<summary>Linux 多库、手动选目录和卸载</summary>

一行命令默认处理检测到的 Proton 客户端和 Linux 专服。把末尾的 `| bash` 改成 `| bash -s -- --proton --dry-run` 可只预览客户端路径，不下载也不写入。改成 `| bash -s -- --proton --uninstall` 可只卸载客户端。只处理专服时用 `--server` 替换 `--proton`。

脚本读取 Steam 库和游戏清单，核对 `bin64` 下的程序，优先使用游戏同一库的 `compatdata/322330/pfx/user.reg`。遇到多个匹配项可在终端选择，或加 `--gui` 使用 Zenity 或 KDialog。也可以在解压目录直接指定路径。

```bash
bash install_proton.sh --dry-run
bash install_proton.sh --dst-dir "/path/to/Don't Starve Together" --compat-dir "/path/to/steamapps/compatdata/322330"
bash uninstall_proton.sh
```

若还没有 `user.reg`，用 Proton 启动游戏并退出后再运行一次安装脚本。卸载会恢复安装前的 DLL 和脚本管理的 Wine 设置。若手动添加过 `WINEDLLOVERRIDES="dbghelp=n,b"`，请一并从 Steam 启动选项中移除。
</details>

> 安装完成后重启 64 位《饥荒联机版》即可生效。部分杀毒软件可能对未签名的代理文件 `dbghelp.dll` 误报，可核对发布页 SHA-256 后放行，或从源码自行编译。

### Linux 专用服务器

若要把工具安装到 `~/.local/share/StarveJIT`，在工坊目录或专服解压目录运行 `bash install_linux.sh --server`。SteamCMD 用户可加 `--server-dir "/path/to/server"`。复制脚本输出的启动命令，卸载时去掉启动前缀并运行 `bash install_linux.sh --server --uninstall`。

从 [Releases](https://github.com/f1sherb0y/StarveJIT/releases/latest) 下载并解压 `StarveJIT-*-linux-x64-dst-server.tar.gz`，使用封装脚本或 `LD_PRELOAD` 启动（卸载只需移除该前缀）：

```bash
./starvejit-dst-launch "/path/to/dontstarve_dedicated_server_nullrenderer_x64" -cluster Cluster_1 -shard Master
# 或
LD_PRELOAD="/path/to/libstarvejit_dst.so" ./dontstarve_dedicated_server_nullrenderer_x64 -cluster Cluster_1 -shard Master
```

<details>
<summary>从源码构建与常用环境变量</summary>

依赖：`gcc`、`make`、`python3`（交叉编译 Windows 需 `x86_64-w64-mingw32-gcc`）。

```bash
make            # 构建 Linux 引擎库
make dst        # 构建 Linux DST 专用服注入库
make dst-win64  # 交叉编译 Windows dbghelp.dll 与安装脚本
make test       # 运行自动化测试套件
```

常用调试环境变量（Windows / Linux 通用，完整列表见 [docs/env-vars.md](docs/env-vars.md)）：
- `STARVEJIT_DST_DISABLE=1`：临时跳过注入，直接以原版运行
- `STARVEJIT_DST_JIT=0`：关闭 JIT 编译器，仅使用解释器模式
- `STARVEJIT_REPORTS=0`：关闭本进程故障上报（开发与实机测试务必开启）

开发者与协作文档：[AGENTS.md](AGENTS.md)（架构图、避坑守则与测试矩阵）· [REQUIREMENTS.md](REQUIREMENTS.md) · [docs/updating-dst-build.md](docs/updating-dst-build.md) · [docs/windows-crash-reporting.md](docs/windows-crash-reporting.md)

</details>

## 开源协议与致谢

本项目基于 [MIT License](LICENSE) 开源，基于 [LuaJIT 2.1](https://luajit.org/) 构建（上游版权见 [vm/COPYRIGHT](vm/COPYRIGHT)），自动化实机测试由 [dst-debugger](https://github.com/f1sherb0y/dst-debugger) 驱动。致敬 [DontStarveLuaJIT2](https://github.com/fesily/DontStarveLuaJIT2)、[HyperCore / HyperSmooth](https://github.com/wangxu1428/DST-HyperSmooth-240FPS) 等《饥荒联机版》性能优化模组与社区插件作者，也感谢每一位测试与反馈的玩家。祝大家在饥荒玩得开心！
