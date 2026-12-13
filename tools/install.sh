#!/usr/bin/env bash
# StarveJIT Linux / Steam Deck (Proton & Dedicated Server) One-Line Installer
# Usage:
#   curl -fsSL https://raw.githubusercontent.com/f1sherb0y/StarveJIT/main/tools/install.sh | bash
#   curl -fsSL https://raw.githubusercontent.com/f1sherb0y/StarveJIT/main/tools/install.sh | bash -s -- --uninstall
set -euo pipefail

REPO="f1sherb0y/StarveJIT"
UNINSTALL=0
MODE="auto"   # auto | proton | server

while [[ $# -gt 0 ]]; do
    case "$1" in
        --uninstall) UNINSTALL=1; shift ;;
        --proton)    MODE="proton"; shift ;;
        --server)    MODE="server"; shift ;;
        -h|--help)
            sed -n '2,5p' "$0"
            exit 0
            ;;
        *) echo "Unknown option: $1" >&2; exit 2 ;;
    esac
done

TMP_DIR="$(mktemp -d "${TMPDIR:-/tmp}/starvejit_inst_XXXXXX")"
trap 'rm -rf "$TMP_DIR"' EXIT

SERVER_INSTALL_DIR="${STARVEJIT_SERVER_DIR:-$HOME/.local/share/StarveJIT}"

if [[ "$UNINSTALL" -eq 1 ]]; then
    if [[ "$MODE" != server ]]; then
        curl -fsSL "https://raw.githubusercontent.com/${REPO}/main/dst/starvejit-dst-win64-uninstall" -o "$TMP_DIR/uninstall_proton.sh"
        bash "$TMP_DIR/uninstall_proton.sh" || true
    fi
    if [[ "$MODE" != proton && -d "$SERVER_INSTALL_DIR" ]]; then
        rm -f "$SERVER_INSTALL_DIR"/{libstarvejit.so,libstarvejit_dst.so,starvejit-dst-launch}
        if [[ -f "$SERVER_INSTALL_DIR/StarveJIT/reporter.version" ]]; then
            rm -f "$SERVER_INSTALL_DIR"/StarveJIT/{starvejit-reporter,dsn.txt,reporter.version}
            rmdir "$SERVER_INSTALL_DIR/StarveJIT" 2>/dev/null || true
        fi
        rmdir "$SERVER_INSTALL_DIR" 2>/dev/null || true
        echo "[OK] Removed Linux Dedicated Server StarveJIT files from $SERVER_INSTALL_DIR"
    fi
    exit 0
fi

# Detect installed DST targets
eval "$(python3 - <<'PY'
import os, re, shlex
roots = [
    os.path.expanduser("~/.local/share/Steam"),
    os.path.expanduser("~/.steam/steam"),
    os.path.expanduser("~/.var/app/com.valvesoftware.Steam/.local/share/Steam"),
]
libs, seen = [], set()
def add(p):
    if p and p not in seen and os.path.isdir(p):
        seen.add(p); libs.append(p)
for r in roots:
    add(r)
    vdf = os.path.join(r, "steamapps", "libraryfolders.vdf")
    if os.path.isfile(vdf):
        for m in re.finditer(r'"path"\s+"([^"]+)"', open(vdf, encoding="utf-8", errors="ignore").read()):
            add(m.group(1).replace("\\\\", "\\"))
client_dir = ""
server_dir = ""
ws_dir = ""
for l in libs:
    c = os.path.join(l, "steamapps", "common", "Don't Starve Together")
    if not client_dir and os.path.isfile(os.path.join(c, "bin64", "dontstarve_steam_x64.exe")):
        client_dir = c
    s = os.path.join(l, "steamapps", "common", "Don't Starve Together Dedicated Server")
    if not server_dir and os.path.isfile(os.path.join(s, "bin64", "dontstarve_dedicated_server_nullrenderer_x64")):
        server_dir = s
    ugc = os.path.join(l, "steamapps", "workshop", "content", "322330")
    if not ws_dir and os.path.isdir(ugc):
        for entry in os.listdir(ugc):
            d = os.path.join(ugc, entry)
            mi = os.path.join(d, "modinfo.lua")
            if os.path.isfile(mi) and os.path.isfile(os.path.join(d, "bin64", "dbghelp.dll")):
                try:
                    if 'name = "StarveJIT"' in open(mi, encoding="utf-8", errors="ignore").read():
                        ws_dir = d
                        break
                except OSError:
                    pass
print(f"DST_CLIENT_DIR={shlex.quote(client_dir)}")
print(f"DST_SERVER_DIR={shlex.quote(server_dir)}")
print(f"LOCAL_WS_DIR={shlex.quote(ws_dir)}")
PY
)"

fetch_release_asset() {
    local suffix="$1"
    local out_file="$2"
    python3 - "$REPO" "$suffix" "$out_file" <<'PY'
import hashlib, json, sys, urllib.request
repo, suffix, out_file = sys.argv[1], sys.argv[2], sys.argv[3]
req = urllib.request.Request(
    f"https://api.github.com/repos/{repo}/releases/latest",
    headers={"User-Agent": "StarveJIT-Installer"},
)
rel = json.loads(urllib.request.urlopen(req).read().decode("utf-8"))
assets = {a["name"]: a["browser_download_url"] for a in rel.get("assets", [])}
match = [name for name in assets if name.endswith(suffix)]
if not match:
    sys.exit(f"Error: asset ending with {suffix} not found in latest release")
name = match[0]
print(f"[INFO] Downloading {name} ...")
urllib.request.urlretrieve(assets[name], out_file)
if "SHA256SUMS.txt" in assets:
    sums = urllib.request.urlopen(assets["SHA256SUMS.txt"]).read().decode("utf-8")
    for line in sums.splitlines():
        parts = line.split()
        if len(parts) >= 2 and parts[1].lstrip("*") == name:
            got = hashlib.sha256(open(out_file, "rb").read()).hexdigest()
            if got != parts[0].lower():
                sys.exit(f"Error: SHA-256 mismatch for {name} (expected {parts[0]}, got {got})")
            print(f"[OK] SHA-256 verified ({got})")
PY
}

INSTALLED_ANY=0

if [[ ("$MODE" == "auto" || "$MODE" == "proton") && -n "$DST_CLIENT_DIR" ]]; then
    if [[ -n "$LOCAL_WS_DIR" && -x "$LOCAL_WS_DIR/install_proton.sh" ]]; then
        echo "[INFO] Installing Proton Win64 proxy from local Workshop folder: $LOCAL_WS_DIR"
        "$LOCAL_WS_DIR/install_proton.sh" "$DST_CLIENT_DIR"
    else
        fetch_release_asset "-win64-dst.zip" "$TMP_DIR/win64.zip"
        python3 -m zipfile -e "$TMP_DIR/win64.zip" "$TMP_DIR/win64"
        INST_SH="$(find "$TMP_DIR/win64" -maxdepth 2 -name 'install_proton.sh' -o -name 'starvejit-dst-win64-install' | head -n1)"
        chmod +x "$INST_SH"
        "$INST_SH" "$DST_CLIENT_DIR"
    fi
    INSTALLED_ANY=1
fi

if [[ ("$MODE" == "auto" || "$MODE" == "server") && -n "$DST_SERVER_DIR" ]]; then
    mkdir -p "$SERVER_INSTALL_DIR"
    if [[ -n "$LOCAL_WS_DIR" && -f "$LOCAL_WS_DIR/linux64/libstarvejit_dst.so" ]]; then
        SRC_LDIR="$LOCAL_WS_DIR/linux64"
        echo "[INFO] Installing Linux Dedicated Server libraries from local Workshop folder: $LOCAL_WS_DIR"
    else
        fetch_release_asset "-linux-x64-dst-server.tar.gz" "$TMP_DIR/linux_srv.tar.gz"
        tar -xzf "$TMP_DIR/linux_srv.tar.gz" -C "$TMP_DIR"
        SRC_LDIR="$(find "$TMP_DIR" -maxdepth 2 -name 'libstarvejit_dst.so' -exec dirname {} \; | head -n1)"
    fi
    cp -f "$SRC_LDIR"/{libstarvejit.so,libstarvejit_dst.so,starvejit-dst-launch} "$SERVER_INSTALL_DIR/"
    if [[ -f "$SRC_LDIR/StarveJIT/reporter.version" ]]; then
        mkdir -p "$SERVER_INSTALL_DIR/StarveJIT"
        cp -f "$SRC_LDIR"/StarveJIT/{starvejit-reporter,reporter.version,dsn.txt} "$SERVER_INSTALL_DIR/StarveJIT/"
        chmod +x "$SERVER_INSTALL_DIR/StarveJIT/starvejit-reporter"
        echo "Logs, Lua locals, telemetry and stacks are reported by default. Disable via STARVEJIT_REPORTS=0 or $SERVER_INSTALL_DIR/StarveJIT/starvejit-reporter --disable"
    fi
    chmod +x "$SERVER_INSTALL_DIR/starvejit-dst-launch"
    echo "[OK] Installed Linux Dedicated Server StarveJIT -> $SERVER_INSTALL_DIR"
    echo "     Launch with: $SERVER_INSTALL_DIR/starvejit-dst-launch \"$DST_SERVER_DIR/bin64/dontstarve_dedicated_server_nullrenderer_x64\" -cluster Cluster_1 -shard Master"
    INSTALLED_ANY=1
fi

if [[ "$INSTALLED_ANY" -eq 0 ]]; then
    echo "[ERROR] No DST Client (Proton) or Linux Dedicated Server installation detected." >&2
    echo "        Download manually from: https://github.com/${REPO}/releases/latest" >&2
    exit 1
fi
