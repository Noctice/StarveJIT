#!/usr/bin/env bash
# Package StarveJIT GitHub Release archives + SHA256SUMS.txt.
#
# Usage:
#   tools/release/package_release.sh [VERSION] [--pgo-dir DIR] [--out DIR]
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT_DIR="$(cd "$SCRIPT_DIR/../.." && pwd)"

VERSION="v$(awk -F'"' '/^version = / {print $2; exit}' "$ROOT_DIR/workshop/modinfo.lua")"
if [[ -z "${VERSION#v}" ]]; then
    echo "Error: failed to parse version from $ROOT_DIR/workshop/modinfo.lua" >&2
    exit 1
fi
PGO_DIR=""
OUT_DIR=""

if [[ $# -gt 0 && "$1" != --* ]]; then
    VERSION="$1"
    shift
fi

while [[ $# -gt 0 ]]; do
    case "$1" in
        --pgo-dir) PGO_DIR="$2"; shift 2 ;;
        --out)     OUT_DIR="$2"; shift 2 ;;
        -h|--help)
            sed -n '2,6p' "$0"
            exit 0
            ;;
        *)
            echo "Unknown option: $1" >&2
            exit 2
            ;;
    esac
done

if [[ -z "$PGO_DIR" && -s "$ROOT_DIR/pgo_out/StarveJIT/reporter.version" && -f "$ROOT_DIR/pgo_out/libstarvejit_dst.so" ]]; then
    PGO_DIR="$ROOT_DIR/pgo_out"
fi

if [[ -z "$OUT_DIR" ]]; then
    OUT_DIR="$ROOT_DIR/dist/release/$VERSION"
fi

# Resolve Linux binaries (prefer PGO+LTO artifacts when present)
if [[ -n "$PGO_DIR" ]]; then
    SJ_REPORTER_LINUX_DIR="${SJ_REPORTER_LINUX_DIR:-$PGO_DIR/StarveJIT}"
    LINUX_VM_SO="$PGO_DIR/libstarvejit.so"
    LINUX_DST_SO="$PGO_DIR/libstarvejit_dst.so"
    LINUX_BIN="$PGO_DIR/starvejit"
    echo "[package_release] Using Linux PGO/LTO binaries from $PGO_DIR"
else
    LINUX_VM_SO="$ROOT_DIR/lib/libstarvejit.so"
    LINUX_DST_SO="$ROOT_DIR/lib/libstarvejit_dst.so"
    LINUX_BIN="$ROOT_DIR/bin/starvejit"
    echo "[package_release] Using standard Linux binaries from $ROOT_DIR/lib and $ROOT_DIR/bin"
fi

WIN64_DLL="$ROOT_DIR/lib/win64/dbghelp.dll"
source "$SCRIPT_DIR/stage_reporter.sh"
check_windows_imports "$WIN64_DLL"
WIN64_EXE="$ROOT_DIR/bin/starvejit.exe"
check_windows_imports "$WIN64_EXE"

for req in "$LINUX_VM_SO" "$LINUX_DST_SO" "$LINUX_BIN" "$WIN64_DLL" "$WIN64_EXE"; do
    if [[ ! -f "$req" ]]; then
        echo "Error: required binary missing: $req" >&2
        echo "Run 'make dst && make dst-win64' (or tools/release/build_pgo.sh) first." >&2
        exit 1
    fi
done

STAGE_DIR="$(mktemp -d "${TMPDIR:-/tmp}/starvejit_release_XXXXXX")"
trap 'rm -rf "$STAGE_DIR"' EXIT

rm -rf "$OUT_DIR"
mkdir -p "$OUT_DIR"

# 1. Windows x64 DST Client + Hosted/Dedicated Server + Proton bundle (.zip)
W_NAME="StarveJIT-${VERSION}-win64-dst"
W_DIR="$STAGE_DIR/$W_NAME"
mkdir -p "$W_DIR"
cp -f "$WIN64_DLL" "$W_DIR/dbghelp.dll"
stage_reporter "$W_DIR" "${VERSION#v}" win64
cp -f "$ROOT_DIR/tools/install.ps1" "$W_DIR/install.ps1"
install -m 755 "$ROOT_DIR/tools/install.sh" "$W_DIR/install_linux.sh"
cp -f "$ROOT_DIR/dst/scripts/starvejit-dst-win64-install.bat" "$W_DIR/install_windows.bat"
cp -f "$ROOT_DIR/dst/scripts/starvejit-dst-win64-uninstall.bat" "$W_DIR/uninstall_windows.bat"
# Keep the direct download and bundled copy identical.
cp -f "$ROOT_DIR/dst/scripts/starvejit-dst-win64-diagnose.bat" "$OUT_DIR/diagnose_windows.bat"
cp -f "$OUT_DIR/diagnose_windows.bat" "$W_DIR/diagnose_windows.bat"
cp -f "$ROOT_DIR/dst/scripts/starvejit-dst-win64-install" "$W_DIR/install_proton.sh"
cp -f "$ROOT_DIR/dst/scripts/starvejit-dst-win64-uninstall" "$W_DIR/uninstall_proton.sh"
chmod +x "$W_DIR/install_proton.sh" "$W_DIR/uninstall_proton.sh"
cat > "$W_DIR/README.txt" <<EOF
StarveJIT ${VERSION} — Windows & Proton Installation Guide / 安装说明
========================================================================

[中文说明]
本安装包适用于《饥荒联机版》（Build 765779，64位）客户端与自建房：

1. Windows 客户端 / 自建房 / 专用服：
   - 安装：双击运行 install_windows.bat（支持自动识别自定义 Steam 库，未找到时可弹窗选择或拖入游戏目录）
   - 卸载：双击运行 uninstall_windows.bat
   - 安装或启动失败时，可双击 diagnose_windows.bat。它会自动向 Sentry 上传系统信息和日志，可能包含个人信息。上传成功后，请分享诊断编号。仅在本地保存报告请运行 diagnose_windows.bat --no-upload。
   - 手动方式：将本目录中的 dbghelp.dll 和整个 StarveJIT/ 目录复制到游戏根目录的 bin64\\ 文件夹

2. Linux / Steam Deck (Proton) 客户端：
   - 需要 Bash 和 Python 3.8+。先用 Proton 启动游戏一次并退出。
   - 运行 bash install_proton.sh 安装或更新，运行 bash uninstall_proton.sh 卸载。
   - 加 --dry-run 只预览路径，或用 --dst-dir "游戏目录" --compat-dir "库目录/steamapps/compatdata/322330" 手动指定。

------------------------------------------------------------------------

[English]
This archive targets Don't Starve Together (Build 765779, 64-bit):

1. Windows Client / Self-Hosted / Dedicated Server:
   - Install:   Double-click install_windows.bat (auto-detects custom Steam libraries or prompts for the DST folder)
   - Uninstall: Double-click uninstall_windows.bat
   - If installation or startup fails, double-click diagnose_windows.bat. It uploads system details and logs to Sentry automatically. These may contain personal data. Share the Report ID after a successful upload. To save a local report only, run diagnose_windows.bat --no-upload.
   - Manual:    Copy dbghelp.dll and the StarveJIT/ folder from this folder into <DST>\\bin64\\

2. Linux / Steam Deck (Proton):
   - Requires Bash and Python 3.8+. Start DST once with Proton, then quit.
   - Run bash install_proton.sh to install or update and bash uninstall_proton.sh to remove.
   - Add --dry-run to preview paths or --dst-dir "game directory" --compat-dir "library/steamapps/compatdata/322330" to select them.

GitHub: https://github.com/f1sherb0y/StarveJIT
License: MIT
EOF
cat >> "$W_DIR/README.txt" <<EOF

默认开启故障上报，包含真实日志、Lua 局部变量、运行数据及崩溃现场，可能包含个人信息。
Crash reporting is enabled by default. Logs, Lua locals, runtime data and Windows minidumps can contain private information.
关闭 / Disable: bin64/StarveJIT/StarveJITReporter.exe --disable
仅本进程关闭 / Disable for this process: STARVEJIT_REPORTS=0
https://github.com/f1sherb0y/StarveJIT/blob/main/docs/windows-crash-reporting.md
EOF
cp -f "$ROOT_DIR/LICENSE" "$W_DIR/LICENSE"

python3 - "$STAGE_DIR" "$W_NAME" "$OUT_DIR/${W_NAME}.zip" <<'PY'
import os, sys, zipfile
base, folder, out_zip = sys.argv[1], sys.argv[2], sys.argv[3]
src = os.path.join(base, folder)
with zipfile.ZipFile(out_zip, "w", compression=zipfile.ZIP_DEFLATED, compresslevel=9) as zf:
    for root, _, files in os.walk(src):
        for fn in sorted(files):
            full = os.path.join(root, fn)
            rel = os.path.relpath(full, base)
            zf.write(full, rel)
PY

# 2. Linux x64 DST Dedicated Server bundle (.tar.gz)
L_NAME="StarveJIT-${VERSION}-linux-x64-dst-server"
L_DIR="$STAGE_DIR/$L_NAME"
mkdir -p "$L_DIR"
stage_reporter "$L_DIR" "${VERSION#v}" linux
install -m 755 "$ROOT_DIR/tools/install.sh" "$L_DIR/install_linux.sh"
cp -f "$LINUX_VM_SO" "$L_DIR/libstarvejit.so"
cp -f "$LINUX_DST_SO" "$L_DIR/libstarvejit_dst.so"
cp -f "$ROOT_DIR/dst/scripts/starvejit-dst-launch" "$L_DIR/starvejit-dst-launch"
chmod +x "$L_DIR/starvejit-dst-launch"
cat > "$L_DIR/README.txt" <<EOF
StarveJIT ${VERSION} — Linux x64 Dedicated Server Guide / 专用服安装说明
========================================================================

[中文说明]
Linux x86-64《饥荒联机版》专用服务器（Build 765779，64位）：
- 运行 bash install_linux.sh --server 安装到 ~/.local/share/StarveJIT，卸载时加 --uninstall。SteamCMD 可加 --server-dir "专服目录"。
- 使用封装脚本启动：./starvejit-dst-launch "<服务器可执行文件路径>" -cluster Cluster_1 -shard Master
- 或设置环境变量：LD_PRELOAD="<本目录>/libstarvejit_dst.so" ./dontstarve_dedicated_server_nullrenderer_x64 ...
- 卸载：移除上述启动前缀即可恢复原版。

------------------------------------------------------------------------

[English]
Linux x86-64 Don't Starve Together Dedicated Server (Build 765779, 64-bit):
- Run bash install_linux.sh --server to install in ~/.local/share/StarveJIT. Add --uninstall to remove. For SteamCMD use --server-dir "server directory".
- Wrapper:    ./starvejit-dst-launch "<path-to-server-bin>" -cluster Cluster_1 -shard Master
- LD_PRELOAD: LD_PRELOAD="<this-dir>/libstarvejit_dst.so" ./dontstarve_dedicated_server_nullrenderer_x64 ...
- Uninstall:  Remove the wrapper / LD_PRELOAD prefix.

GitHub: https://github.com/f1sherb0y/StarveJIT
License: MIT
EOF
cat >> "$L_DIR/README.txt" <<EOF

默认开启故障上报，包含真实日志、Lua 局部变量、运行数据及崩溃现场，可能包含个人信息。
Crash reporting is enabled by default. Logs, Lua locals, runtime data and Linux backtraces and hang stacks can contain private information.
关闭 / Disable: StarveJIT/starvejit-reporter --disable
仅本进程关闭 / Disable for this process: STARVEJIT_REPORTS=0
https://github.com/f1sherb0y/StarveJIT/blob/main/docs/windows-crash-reporting.md
EOF
cp -f "$ROOT_DIR/LICENSE" "$L_DIR/LICENSE"
tar -C "$STAGE_DIR" -czf "$OUT_DIR/${L_NAME}.tar.gz" "$L_NAME"

# 3. Linux x64 Standalone CLI + Profiler tools (.tar.gz)
T_NAME="StarveJIT-${VERSION}-linux-x64-tools"
T_DIR="$STAGE_DIR/$T_NAME"
mkdir -p "$T_DIR/bin" "$T_DIR/lib" "$T_DIR/tools"
cp -f "$LINUX_BIN" "$T_DIR/bin/starvejit"
cp -f "$ROOT_DIR/tools/starvejit-prof" "$T_DIR/bin/starvejit-prof"
chmod +x "$T_DIR/bin/starvejit" "$T_DIR/bin/starvejit-prof"
cp -f "$ROOT_DIR/tools/sjprof.py" "$T_DIR/tools/sjprof.py"
chmod +x "$T_DIR/tools/sjprof.py"
cp -R "$ROOT_DIR/tools/sjprof_lib" "$T_DIR/tools/sjprof_lib"
find "$T_DIR/tools/sjprof_lib" -type d -name '__pycache__' -prune -exec rm -rf {} +
find "$T_DIR/tools/sjprof_lib" -type f -name '*.py[co]' -delete
cp -f "$LINUX_VM_SO" "$T_DIR/lib/libstarvejit.so"
cp -f "$ROOT_DIR/LICENSE" "$T_DIR/LICENSE"
tar -C "$STAGE_DIR" -czf "$OUT_DIR/${T_NAME}.tar.gz" "$T_NAME"

# 4. Windows x64 Standalone CLI (.zip)
WS_NAME="StarveJIT-${VERSION}-win64-standalone"
WS_DIR="$STAGE_DIR/$WS_NAME"
mkdir -p "$WS_DIR"
cp -f "$WIN64_EXE" "$WS_DIR/starvejit.exe"
cp -f "$ROOT_DIR/LICENSE" "$WS_DIR/LICENSE"
python3 - "$STAGE_DIR" "$WS_NAME" "$OUT_DIR/${WS_NAME}.zip" <<'PY'
import os, sys, zipfile
base, folder, out_zip = sys.argv[1], sys.argv[2], sys.argv[3]
src = os.path.join(base, folder)
with zipfile.ZipFile(out_zip, "w", compression=zipfile.ZIP_DEFLATED, compresslevel=9) as zf:
    for root, _, files in os.walk(src):
        for fn in sorted(files):
            full = os.path.join(root, fn)
            rel = os.path.relpath(full, base)
            zf.write(full, rel)
PY

# 5. SHA256SUMS.txt
(
    cd "$OUT_DIR"
    sha256sum \
        diagnose_windows.bat \
        "${W_NAME}.zip" \
        "${L_NAME}.tar.gz" \
        "${T_NAME}.tar.gz" \
        "${WS_NAME}.zip" > SHA256SUMS.txt
)

echo "[package_release] Release artifacts ready in $OUT_DIR:"
ls -lh "$OUT_DIR"
echo ""
cat "$OUT_DIR/SHA256SUMS.txt"
