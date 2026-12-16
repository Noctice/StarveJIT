#!/usr/bin/env bash
# Standalone entry point, also shipped as install_linux.sh. Keep the Python
# here so curl .../tools/install.sh | bash works without a second script fetch.
# Pass flags with bash -s -- --proton --dry-run or bash -s -- --uninstall.
set -euo pipefail
if ! command -v python3 >/dev/null; then
    echo "StarveJIT setup requires Python 3.8 or newer." >&2
    exit 1
fi
exec python3 -I - "${BASH_SOURCE[0]:-}" "$@" <<'PY'
import argparse
import hashlib
import io
import json
import os
from pathlib import Path
import re
import shlex
import stat
import subprocess
import sys
import tarfile
import time
import tempfile
import urllib.request
import zipfile

if sys.version_info < (3, 8):
    sys.exit("StarveJIT setup requires Python 3.8 or newer.")

HOME = Path.home()
CLIENT = "dontstarve_steam_x64.exe"
SERVER = "dontstarve_dedicated_server_nullrenderer_x64"
GAMES = {
    CLIENT: ("322330", "Don't Starve Together", "--dst-dir"),
    SERVER: ("343050", "Don't Starve Together Dedicated Server", "--server-dir"),
}
WORKSHOP = Path("workshop/content/322330/3853257361")
PROXY = "dbghelp.dll"
SERVER_FILES = ("libstarvejit.so", "libstarvejit_dst.so", "starvejit-dst-launch")
REPORTER = "StarveJITReporter.exe"
LINUX_REPORTER = "starvejit-reporter"
REPO = "f1sherb0y/StarveJIT"
DOWNLOAD = object()  # Preview a remote file without fetching it.


def warn(message):
    print("[WARN]", message, file=sys.stderr)


def directories(paths):
    """Deduplicate Steam aliases, retaining discovery order."""
    seen = set()
    for path in paths:
        try:
            if not path or not path.is_dir():
                continue
            real = path.resolve()
        except (OSError, RuntimeError) as exc:
            warn(str(exc))
            continue
        if real not in seen:
            seen.add(real)
            yield real


def text(path):
    try:
        return path.read_text(encoding="utf-8-sig", errors="replace")
    except FileNotFoundError:
        return ""
    except OSError as exc:
        warn(str(exc))
        return ""


def desktop_hints(data_home):
    # Desktop entries are hints only. Never run Exec or interpret shell syntax.
    data_dirs = os.environ.get("XDG_DATA_DIRS") or "/usr/local/share:/usr/share"
    apps = [d / "applications" for d in [data_home, *map(Path, data_dirs.split(":"))] if d.is_absolute()]
    for folder in directories([*apps, HOME / "Desktop"]):
        for entry in sorted(folder.glob("*.desktop")):
            if not entry.is_file():
                continue
            content = text(entry)
            if not re.search(r"(?im)^(?:Name=Steam$|X-Flatpak=com\.valvesoftware\.Steam$|"
                             r"MimeType=.*\bx-scheme-handler/steam(?:;|$)|"
                             r"Exec=.*(?:\bsteam(?:\.sh)?\b|com\.valvesoftware\.Steam)|"
                             r"TryExec=.*\bsteam\b)", content):
                continue
            for field, value in re.findall(r"(?m)^(Path|TryExec|Exec)=(.+)$", content):
                try:
                    words = shlex.split(value) if field == "Exec" else [value]
                except ValueError:
                    continue
                for word in words:
                    p = Path(word)
                    if not p.is_absolute():
                        continue
                    if field == "Path":
                        yield p
                    elif p.name in ("steam", "steam.sh", "steam-native"):
                        yield p.parent
                        if p.is_symlink() and p.is_file():
                            yield p.resolve().parent
                    # A steam://rungameid/... URL by itself gives no path.
                    for parent in p.parents:
                        if parent.name == "steamapps":
                            yield parent.parent
                            break


def steam_roots():
    for key in ("STEAM_COMPAT_CLIENT_INSTALL_PATH", "STEAM_ROOT"):
        if os.environ.get(key):
            yield Path(os.environ[key]).expanduser()
    yield HOME / ".steam/root"
    yield HOME / ".steam/steam"
    data = Path(os.environ.get("XDG_DATA_HOME") or HOME / ".local/share")
    yield data / "Steam"
    yield from desktop_hints(data)
    for rel in (".local/share/Steam", ".steam/debian-installation", "Steam",
                "snap/steam/common/.local/share/Steam", "snap/steam/common/.steam/root"):
        yield HOME / rel
    flatpak = HOME / ".var/app/com.valvesoftware.Steam"
    for rel in (".steam/root", ".steam/steam", ".local/share/Steam", "data/Steam", "data/steam"):
        yield flatpak / rel


def vdf_values(path, key):
    # Modern nested "path" fields and legacy numbered library entries.
    for raw in re.findall(r'(?i)"(?:' + key + r')"\s+"((?:[^"\\]|\\.)*)"', text(path)):
        yield re.sub(r'\\(["\\])', r'\1', raw)


def steamapps_hint(path):
    if path:
        for parent in (path, *path.parents):
            if parent.name == "steamapps":
                return parent


def libraries(package):
    yield steamapps_hint(package)
    for root in directories(steam_roots()):
        yield root / "steamapps"
        for rel in ("steamapps/libraryfolders.vdf", "config/libraryfolders.vdf"):
            for value in vdf_values(root / rel, r"path|[0-9]+"):
                if Path(value).is_absolute():
                    yield Path(value) / "steamapps"


def game_root(path, exe):
    path = Path(path).expanduser().absolute()
    if path.name == exe:
        path = path.parent
    if path.name == "bin64":
        path = path.parent
    if (path / "bin64" / exe).is_file():
        return path


def choose(label, paths, option, interactive, ask_missing=False):
    if len(paths) == 1:
        return paths[0]
    if not paths and not ask_missing:
        return None
    reason = f"Multiple {label} locations" if paths else f"Cannot find {label}"
    print(reason, file=sys.stderr)
    for i, path in enumerate(paths, 1):
        print(f"  {i}. {path}", file=sys.stderr)
    if interactive == "gui":
        for cmd in (["zenity", "--file-selection", "--directory", "--title=Select " + label],
                    ["kdialog", "--title", "Select " + label, "--getexistingdirectory", str(HOME)]):
            try:
                result = subprocess.run(cmd, stdout=subprocess.PIPE, text=True)
            except FileNotFoundError:
                continue
            if not result.returncode and result.stdout.strip():
                return Path(result.stdout.rstrip("\n")).absolute()
            raise ValueError("Selection cancelled")
        raise ValueError("No folder picker found. Install zenity or kdialog, or use " + option)
    if interactive:
        # stdin contains this script, including for curl | bash.
        try:
            with open("/dev/tty", "r") as tty:
                print("Enter a number or directory (Enter cancels): ", end="", file=sys.stderr, flush=True)
                value = tty.readline().strip()
                if value.isdigit() and 1 <= int(value) <= len(paths):
                    return paths[int(value) - 1]
                if value:
                    return Path(value.strip('"')).expanduser().absolute()
        except OSError:
            pass
    raise ValueError(f"{reason}. Specify {option} PATH.")


def find_game(exe, explicit, apps, package, interactive, required):
    appid, name, option = GAMES[exe]
    if explicit:
        path = game_root(explicit, exe)
        if not path:
            raise ValueError(f"Invalid {option} {explicit!s}: expected bin64/{exe}")
        return path
    if package and exe == CLIENT:
        for parent in list(package.parents)[:3]:
            nearby = game_root(parent, exe)
            if nearby:
                return nearby

    # Prefer a manifest with a verified executable over leftovers from moves.
    # Keep the library path even if the game directory itself is a symlink.
    preferred = steamapps_hint(package)
    matches = {}
    for lib in apps:
        manifest = lib / f"appmanifest_{appid}.acf"
        folder = next(vdf_values(manifest, "installdir"), "")
        if Path(folder).name != folder or folder in (".", ".."):
            folder = ""
        for candidate in dict.fromkeys((folder, name)):
            if not candidate:
                continue
            root = game_root(lib / "common" / candidate, exe)
            if root:
                score = (candidate == folder, preferred == lib)
                key = root.resolve()
                if key not in matches or matches[key][0] < score:
                    matches[key] = (score, root)
    best = max((score for score, _ in matches.values()), default=None)
    path = choose(name, [p for score, p in matches.values() if score == best],
                  option, interactive, required)
    if not path:
        return None
    root = game_root(path, exe)
    if not root:
        raise ValueError(f"Expected bin64/{exe} in {path}")
    return root


def usable_prefix(path):
    reg = path / "pfx/user.reg"
    return reg.is_file() and reg.stat().st_size > 0


def find_prefix(game, explicit, apps, interactive):
    if explicit:
        path = Path(explicit).expanduser().absolute()
        if path.name == "pfx":
            path = path.parent
        if not usable_prefix(path):
            raise ValueError(f"Invalid --compat-dir: missing or empty {path}/pfx/user.reg")
        return path
    steam_prefix = os.environ.get("STEAM_COMPAT_DATA_PATH")
    if steam_prefix and (Path(steam_prefix).name == "322330" or os.environ.get("SteamAppId") == "322330"):
        if usable_prefix(Path(steam_prefix)):
            return Path(steam_prefix).absolute()
    local = steamapps_hint(game)
    if not local:
        # An arbitrary external game copy is not necessarily the user's
        # Steam installation. Do not pair it with an unrelated registry.
        return None
    if usable_prefix(local / "compatdata/322330"):
        return local / "compatdata/322330"
    candidates = list(directories(lib / "compatdata/322330" for lib in apps
                                  if usable_prefix(lib / "compatdata/322330")))
    path = choose("Proton prefix", candidates, "--compat-dir", interactive)
    if path and path.name == "pfx":
        path = path.parent
    if path and not usable_prefix(path):
        raise ValueError(f"Missing or empty {path}/pfx/user.reg")
    if path:
        warn(f"Using a separate Steam library for the Proton prefix: {path}")
    return path


def reporter_files(exe):
    return tuple("StarveJIT/" + name for name in (exe, "reporter.version", "dsn.txt"))


def is_proxy(data):
    return b"[StarveJIT pid=" in data and b"Lua 5.1 C API entrypoints redirected" in data


def validate(files, proton, require_reporter):
    if proton:
        if not is_proxy(files[PROXY]):
            raise ValueError("Invalid StarveJIT proxy")
        if re.search(rb"\x00lib(?:winpthread|gcc_s_seh|stdc\+\+|ssp|gomp)-\d+\.dll\x00",
                     files[PROXY], re.I):
            raise ValueError("This DLL needs a separate MinGW runtime. Update StarveJIT.")
    required = list((PROXY,) if proton else SERVER_FILES)
    if require_reporter:
        required.extend(reporter_files(REPORTER if proton else LINUX_REPORTER))
    for name in required:
        if not files.get(name):
            raise ValueError(f"Incomplete package: missing or empty {name}")
    if not proton and b"libstarvejit_dst.so" not in files["starvejit-dst-launch"]:
        raise ValueError("Invalid StarveJIT server launcher")


def download(proton, names):
    def fetch(url):
        with urllib.request.urlopen(urllib.request.Request(
                url, headers={"User-Agent": "StarveJIT-Installer"}), timeout=60) as response:
            return response.read()

    release = json.loads(fetch(f"https://api.github.com/repos/{REPO}/releases/latest"))
    urls = {a["name"]: a["browser_download_url"] for a in release["assets"]}
    suffix = "-win64-dst.zip" if proton else "-linux-x64-dst-server.tar.gz"
    name = next((key for key in urls if key.endswith(suffix)), None)
    if not name or "SHA256SUMS.txt" not in urls:
        raise ValueError(f"Missing {suffix} or checksums in the latest GitHub release")
    print(f"Downloading {name}")
    data = fetch(urls[name])
    digest = hashlib.sha256(data).hexdigest()
    sums = fetch(urls["SHA256SUMS.txt"]).decode().splitlines()
    if not any(line.split() in ([digest, name], [digest, "*" + name]) for line in sums):
        raise ValueError(f"Missing or incorrect SHA-256 for {name}")

    # Read only the named payload, never run a script from an archive.
    base = name.split(".zip" if proton else ".tar.gz")[0]
    if proton:
        with zipfile.ZipFile(io.BytesIO(data)) as archive:
            return {key: archive.read(f"{base}/{key}") for key in names}
    with tarfile.open(fileobj=io.BytesIO(data), mode="r:gz") as archive:
        members = {m.name: m for m in archive if m.isfile()}
        return {key: archive.extractfile(members[f"{base}/{key}"]).read() for key in names}


def payload(proton, game, apps, package, dry_run):
    primary = (PROXY,) if proton else SERVER_FILES
    names = primary + reporter_files(REPORTER if proton else LINUX_REPORTER)
    sub = "bin64" if proton else "linux64"
    build = None
    if package:
        paths = [package / sub, package]
        if package.name in ("dst", "bin"):
            build = (package.parent / "lib" / ("win64" if proton else "")).resolve()
            paths.append(build)
        elif package.name == "scripts" and package.parent.name == "dst":
            build = (package.parent.parent / "lib" / ("win64" if proton else "")).resolve()
            paths.append(build)
    else:
        ordered = [steamapps_hint(game), *apps]
        paths = [app / WORKSHOP / sub for app in ordered if app]
    for directory in directories(paths):
        if not (directory / primary[0]).is_file():
            continue
        try:
            files = {k: (directory / k).read_bytes() for k in names if (directory / k).is_file()}
            # Direct local builds can omit the optional helper. Workshop
            # auto-discovery must skip outdated or partial downloads.
            if directory == build and not proton:
                repo_root = (
                    package.parent.parent
                    if package.name == "scripts" and package.parent.name == "dst"
                    else package.parent
                )
                launcher = package / "starvejit-dst-launch"
                if not launcher.is_file():
                    launcher = repo_root / "dst/scripts/starvejit-dst-launch"
                if not launcher.is_file():
                    launcher = repo_root / "dst/starvejit-dst-launch"
                if launcher.is_file():
                    files["starvejit-dst-launch"] = launcher.read_bytes()
            validate(files, proton, directory != build or (directory / "StarveJIT").exists())
        except (ValueError, OSError) as exc:
            if package:
                raise
            warn(f"Skipping {directory}: {exc}")
            continue
        print(f"Source: {directory}")
        return files
    if package:
        raise ValueError(f"Missing {primary[0]} in {package}. Extract the complete package.")
    print("Source: latest GitHub release (SHA-256 checked on install)")
    if dry_run:
        return dict.fromkeys(names, DOWNLOAD)
    files = download(proton, names)
    validate(files, proton, True)
    return files


class Changes:
    """Prepare both targets before writing. Undo earlier writes on a later failure."""
    def __init__(self):
        self.pending = {}

    def put(self, path, data, mode=0o644):
        if path in self.pending:
            raise ValueError(f"Overlapping installation targets: {path}")
        if path.is_symlink():
            raise ValueError(f"Refusing to replace a symbolic link: {path}")
        old = path.read_bytes() if path.exists() else None
        old_mode = stat.S_IMODE(path.stat().st_mode) if old is not None else None
        if old != data or (data is not None and old_mode != mode):
            self.pending[path] = (old, old_mode, data, mode)

    @staticmethod
    def write(path, data, mode):
        if data is None:
            path.unlink()
            return
        with tempfile.NamedTemporaryFile(dir=path.parent, delete=False) as f:
            tmp = Path(f.name)
            try:
                f.write(data)
                f.flush()
                os.fchmod(f.fileno(), mode)
                os.replace(tmp, path)
            finally:
                tmp.unlink(missing_ok=True)

    def apply(self, dry_run):
        done = []
        created = []
        try:
            for path, (old, old_mode, data, mode) in self.pending.items():
                print("Remove" if data is None else "Write", path)
                if dry_run:
                    continue
                if path.is_symlink() or (path.read_bytes() if path.exists() else None) != old:
                    raise ValueError(f"File changed during setup: {path}. Close DST and retry.")
                missing = []
                for parent in path.parents:
                    if parent.exists():
                        break
                    missing.append(parent)
                for parent in reversed(missing):
                    parent.mkdir()
                    created.append(parent)
                self.write(path, data, mode)
                done.append((path, old, old_mode))
        except BaseException:
            for path, data, mode in reversed(done):
                try:
                    self.write(path, data, mode)
                except OSError as exc:
                    warn(f"Could not restore {path}: {exc}")
            for directory in reversed(created):
                try:
                    directory.rmdir()
                except OSError:
                    pass
            raise


def registry(changes, prefix, uninstall, upgrading, install_id, record):
    """Change only the two per-app values. Preserve user edits and legacy backups."""
    reg = prefix / "pfx/user.reg"
    backup = reg.with_name("user.reg.starvejit.bak")
    state = reg.with_name("user.reg.starvejit.json")
    raw = reg.read_bytes()
    current = raw.decode("utf-8", "surrogateescape")
    newline = "\r\n" if "\r\n" in current else "\n"
    override = '"dbghelp"="native,builtin"'
    pattern = re.compile(r'^\s*"dbghelp"\s*=', re.I)
    saved = json.loads(state.read_bytes()) if state.is_file() else {}
    if not isinstance(saved, dict):
        raise ValueError(f"Invalid override history: {state}")
    # Reinstalling the game can remove its side of the installation record.
    # Reuse the saved values only for that same game directory.
    recover = not record.exists() and saved.get("record") == str(record.resolve())
    if saved.get("install_id", install_id) != install_id and not recover:
        raise ValueError(f"Another StarveJIT installation manages {reg}. Check --compat-dir.")
    legacy = ""
    if not state.exists() and (upgrading or uninstall) and backup.is_file():
        legacy = backup.read_bytes().decode("utf-8", "surrogateescape")
    if uninstall and not (state.exists() or backup.is_file()):
        warn(f"No record of managed overrides. Leaving {reg} unchanged.")
        return

    for exe in (CLIENT, "dontstarve_dedicated_server_nullrenderer_x64.exe"):
        section = r"[Software\\Wine\\AppDefaults\\" + exe + r"\\DllOverrides]"
        block = re.compile(r"^" + re.escape(section) + r"[^\n]*(?:\n|$)(.*?)(?=^\[|\Z)", re.M | re.S | re.I)
        match = block.search(current)
        lines = match[1].splitlines(keepends=True) if match else []
        entries = [ln.rstrip("\r\n") for ln in lines if pattern.match(ln)]
        managed = entries == [override]
        if uninstall:
            if not managed:
                continue
            original = saved.get(exe)
            if original is None:
                old = block.search(legacy)
                original = [ln for ln in old[1].splitlines() if pattern.match(ln)] if old else []
            if not isinstance(original, list) or not all(
                    isinstance(s, str) and pattern.match(s) and len(s.splitlines()) == 1 for s in original):
                raise ValueError(f"Invalid override history: {state}")
            replacement = original
        else:
            if not managed:
                # A user can change the value between two installs. Restore
                # that newer choice on removal, even after an upgrade.
                saved[exe] = entries
            elif exe not in saved:
                old = block.search(legacy)
                if backup.exists() and upgrading:
                    saved[exe] = [ln for ln in old[1].splitlines() if pattern.match(ln)] if old else []
                else:
                    saved[exe] = entries
            if managed:
                continue
            replacement = [override]

        kept = [ln for ln in lines if not pattern.match(ln)]
        pos = next((i for i, ln in enumerate(lines) if pattern.match(ln)), len(kept))
        while pos > 0 and not kept[pos - 1].strip():
            pos -= 1
        if pos and replacement and not kept[pos - 1].endswith("\n"):
            kept[pos - 1] += newline
        kept[pos:pos] = [ln + newline for ln in replacement]
        if match:
            header = current[match.start():match.start(1)]
            if not header.endswith("\n"):
                header += newline
            has_content = any(ln.strip() and not re.match(r"^\s*#time=", ln, re.I) for ln in kept)
            body = header + "".join(kept) if has_content else ""
            current = current[:match.start()] + body + current[match.end():]
        else:
            if current and not current.endswith("\n"):
                current += newline
            current += f"{section} {int(time.time())}" + newline + override + newline

    if uninstall:
        changes.put(state, None)
    else:
        if not backup.exists():
            changes.put(backup, raw, 0o600)
        saved["install_id"] = install_id
        saved["record"] = str(record.resolve())
        changes.put(state, json.dumps(saved, sort_keys=True).encode(), 0o600)
    changes.put(reg, current.encode("utf-8", "surrogateescape"), stat.S_IMODE(reg.stat().st_mode))


def update_reporter(changes, dest, files, exe, uninstall):
    directory = dest / "StarveJIT"
    if directory.is_symlink():
        raise ValueError(f"Refusing to change linked directory: {directory}")
    owned = (directory / "reporter.version").is_file()
    for key in reporter_files(exe):
        target = dest / key
        if uninstall:
            if owned:
                changes.put(target, None)
        elif key in files:
            if not owned and target.exists():
                raise ValueError(f"Keeping unrelated file: {target}")
            changes.put(target, files[key], 0o755 if target.name == exe else 0o644)


def managed_prefix(game, apps, installed):
    """A Steam library may have moved since setup. Match our registry history."""
    previous = installed["prefix"]
    if not isinstance(previous, str) or not Path(previous).is_absolute():
        raise ValueError("Invalid Proton prefix in proton-install.json")
    candidates = [Path(previous)]
    candidates.extend(lib / "compatdata/322330" for lib in (steamapps_hint(game), *apps) if lib)
    for candidate in directories(candidates):
        state = candidate / "pfx/user.reg.starvejit.json"
        if state.is_file() and usable_prefix(candidate):
            history = json.loads(state.read_bytes())
            if isinstance(history, dict) and history.get("install_id") == installed["install_id"]:
                return candidate
    warn(f"Previous Proton prefix missing or reset: {previous}.")
    return None


def has_managed_registry(prefix, record):
    if not prefix:
        return False
    reg = prefix / "pfx/user.reg"
    state = reg.with_name("user.reg.starvejit.json")
    if state.is_file():
        try:
            saved = json.loads(state.read_bytes())
            return isinstance(saved, dict) and saved.get("record") == str(record.resolve())
        except (ValueError, OSError):
            return False
    if not reg.with_name("user.reg.starvejit.bak").is_file():
        return False
    current = reg.read_bytes().decode("utf-8", "surrogateescape")
    pattern = re.compile(r'^\s*"dbghelp"\s*=', re.I)
    for exe in (CLIENT, "dontstarve_dedicated_server_nullrenderer_x64.exe"):
        section = r"[Software\\Wine\\AppDefaults\\" + exe + r"\\DllOverrides]"
        block = re.compile(r"^" + re.escape(section) + r"[^\n]*(?:\n|$)(.*?)(?=^\[|\Z)", re.M | re.S | re.I)
        match = block.search(current)
        if match:
            entries = [ln.rstrip("\r\n") for ln in match[1].splitlines() if pattern.match(ln)]
            if entries == ['"dbghelp"="native,builtin"']:
                return True
    return False


def proton_setup(changes, args, game, apps):
    dest = game / "bin64"
    dll = dest / PROXY
    backup = dest / (PROXY + ".bak")
    record = dest / "StarveJIT/proton-install.json"
    if record.parent.is_symlink() or record.is_symlink() or backup.is_symlink() or dll.is_symlink():
        raise ValueError(f"Refusing to replace linked StarveJIT files in {dest}")
    installed = json.loads(record.read_bytes()) if record.is_file() else None
    if record.exists() and (not isinstance(installed, dict) or
                            installed.keys() != {"prefix", "backup", "install_id"} or
                            not isinstance(installed["install_id"], str)):
        raise ValueError(f"Invalid installation record: {record}")
    install_id = installed["install_id"] if installed else os.urandom(16).hex()
    current = dll.read_bytes() if dll.exists() else None
    ours = current is not None and is_proxy(current)
    has_reporter = (dest / "StarveJIT/reporter.version").is_file()
    print(f"Proton game: {game}")
    if args.uninstall and not (ours or installed or has_reporter):
        probe_prefix = None
        try:
            probe_prefix = find_prefix(game, args.compat_dir, apps, False)
        except ValueError:
            pass
        if not has_managed_registry(probe_prefix, record):
            print("No StarveJIT proxy here. Leaving existing files and settings untouched.")
            return
    # A custom prefix or a separate Steam library can be impossible to
    # rediscover later. Never undo settings in an unrelated new prefix.
    previous = managed_prefix(game, apps, installed) if installed and installed["prefix"] else None
    prefix = previous
    if args.compat_dir or (not prefix and not (installed and args.uninstall)):
        prefix = find_prefix(game, args.compat_dir, apps, args.interactive)
    if previous and prefix and not previous.samefile(prefix):
        if args.uninstall:
            raise ValueError(f"This installation uses {previous}. Omit --compat-dir to restore it.")
        print(f"Restoring previous Proton registry: {previous}/pfx/user.reg")
        registry(changes, previous, True, True, install_id, record)
    if prefix:
        print(f"Proton registry: {prefix}/pfx/user.reg")
    original = backup.read_bytes() if backup.is_file() else None
    digest = hashlib.sha256(original).hexdigest() if original is not None else None
    if installed and installed["backup"] != digest:
        raise ValueError(f"Backup changed since installation: {backup}. Existing files kept.")
    if args.uninstall:
        if current is not None and not ours:
            warn(f"Another program has replaced {dll}. Leaving it and any backup in place.")
        elif original is not None and (ours or installed):
            changes.put(dll, original, stat.S_IMODE(backup.stat().st_mode))
            changes.put(backup, None)
        else:
            if original is not None:
                warn(f"Leaving unverified backup in place: {backup}")
            if current is not None:
                changes.put(dll, None)
        files = {}
        changes.put(record, None)
    else:
        if not ours and backup.exists() and (current is not None or not installed):
            raise ValueError(f"Unrecognized backup at {backup}. Existing files kept.")
        if current is not None and not ours:
            changes.put(backup, current, stat.S_IMODE(dll.stat().st_mode))
            digest = hashlib.sha256(current).hexdigest()
        files = payload(True, game, apps, args.package, args.dry_run)
        changes.put(dll, files[PROXY])
        info = {"prefix": str(prefix) if prefix else None, "backup": digest, "install_id": install_id}
        changes.put(record, json.dumps(info, sort_keys=True).encode(), 0o600)
    update_reporter(changes, dest, files, REPORTER, args.uninstall)
    if prefix:
        registry(changes, prefix, args.uninstall, ours and not installed, install_id, record)
    elif args.uninstall:
        warn("No Proton registry found. Remove any manual WINEDLLOVERRIDES launch option.")
    else:
        warn('No Proton registry found. Launch DST once under Proton and rerun setup, '
             'or set Steam Launch Options to WINEDLLOVERRIDES="dbghelp=n,b" %command%')


def server_setup(changes, args, game, dest, apps):
    print(f"Linux server tools: {dest}")
    launcher = dest / "starvejit-dst-launch"
    if dest.is_symlink():
        raise ValueError(f"Refusing to change linked directory: {dest}")
    if "libstarvejit_dst.so" not in text(launcher):
        if any((dest / key).exists() for key in SERVER_FILES):
            raise ValueError(f"Keeping unrecognized files in {dest}. Check STARVEJIT_SERVER_DIR.")
        if args.uninstall:
            print("No Linux server installation to remove.")
            return
    files = {} if args.uninstall else payload(False, game, apps, args.package, args.dry_run)
    for key in SERVER_FILES:
        changes.put(dest / key, files.get(key), 0o755)
    update_reporter(changes, dest, files, LINUX_REPORTER, args.uninstall)
    if not args.uninstall:
        print("Launch with:", shlex.join([str(launcher), str(game / "bin64" / SERVER)]),
              "-cluster Cluster_1 -shard Master")


def main(script, argv):
    parser = argparse.ArgumentParser(prog=Path(script).name or "install.sh",
                                     description="StarveJIT setup. Close DST before applying changes.")
    modes = parser.add_mutually_exclusive_group()
    modes.add_argument("--proton", action="store_true", help="only the 64-bit Proton client")
    modes.add_argument("--server", action="store_true", help="only the native Linux dedicated server")
    parser.add_argument("--uninstall", action="store_true")
    parser.add_argument("--dry-run", action="store_true", help="inspect paths without writing or downloading")
    prompts = parser.add_mutually_exclusive_group()
    prompts.add_argument("--non-interactive", action="store_true", help="fail instead of prompting for a path")
    prompts.add_argument("--gui", action="store_true", help="use a folder picker for missing or ambiguous paths")
    parser.add_argument("--dst-dir", help="DST game directory (also DST_DIR)")
    parser.add_argument("--compat-dir", help="Proton compatdata/322330 directory (also COMPAT_DIR)")
    parser.add_argument("--server-dir", help="dedicated server game directory (also DST_SERVER_DIR)")
    parser.add_argument("--package", type=Path, help="use an extracted local package")
    parser.add_argument("game", nargs="?", help="Proton game directory")
    parser.add_argument("prefix", nargs="?", help="Proton compatdata directory")
    args = parser.parse_args(argv)
    if (args.game and args.dst_dir) or (args.prefix and args.compat_dir):
        parser.error("Supply each path only once")
    if (args.server and (args.game or args.dst_dir or args.compat_dir)) or (args.proton and args.server_dir):
        parser.error("The supplied paths do not match the requested mode")
    cli_client = bool(args.game or args.dst_dir or args.compat_dir)
    cli_server = bool(args.server_dir)
    if not args.server and not args.proton:
        if cli_client and not cli_server:
            args.proton = True
        elif cli_server and not cli_client:
            args.server = True
    args.interactive = "gui" if args.gui else (sys.stderr.isatty() and not (args.dry_run or args.non_interactive))
    args.dst_dir = args.game or args.dst_dir or (None if args.server else os.environ.get("DST_DIR"))
    args.compat_dir = args.prefix or args.compat_dir or (None if args.server else os.environ.get("COMPAT_DIR"))
    args.server_dir = args.server_dir or (None if args.proton else os.environ.get("DST_SERVER_DIR"))
    if not args.package and script and Path(script).name == "install_linux.sh":
        args.package = Path(script).resolve().parent
    if args.package:
        args.package = args.package.expanduser().resolve()
        if not args.package.is_dir():
            raise ValueError(f"Package directory not found: {args.package}")
    if not args.server and not args.proton:
        # A manual client path must not also change an unrelated server.
        args.proton = bool(args.dst_dir or args.compat_dir) and not args.server_dir
        args.server = bool(args.server_dir) and not (args.dst_dir or args.compat_dir)
        if not (args.dst_dir or args.compat_dir or args.server_dir) and args.package:
            # Workshop bundles both platforms. Release archives and local
            # builds may only contain one, even if both games are installed.
            win = (args.package / PROXY).is_file() or (args.package / "bin64" / PROXY).is_file()
            linux = any((p / SERVER_FILES[1]).is_file() for p in (args.package, args.package / "linux64"))
            if args.package.name in ("bin", "dst"):
                win |= (args.package.parent / "lib/win64" / PROXY).is_file()
                linux |= (args.package.parent / "lib" / SERVER_FILES[1]).is_file()
            elif args.package.name == "scripts" and args.package.parent.name == "dst":
                win |= (args.package.parent.parent / "lib/win64" / PROXY).is_file()
                linux |= (args.package.parent.parent / "lib" / SERVER_FILES[1]).is_file()
            args.proton = win and not linux
            args.server = linux and not win

    apps = list(directories(libraries(args.package)))
    dest = Path(os.environ.get("STARVEJIT_SERVER_DIR") or HOME / ".local/share/StarveJIT").expanduser()
    client = server = None
    if not args.server:
        client = find_game(CLIENT, args.dst_dir, apps, args.package, args.interactive, args.proton)
    if not args.proton and not args.uninstall:
        server = find_game(SERVER, args.server_dir, apps, args.package, args.interactive, args.server)
    handle_server = not args.proton and (server or (args.uninstall and (args.server or dest.is_dir())))
    if not client and not handle_server:
        if args.interactive:
            path = choose("DST game or dedicated server", [], "--dst-dir or --server-dir",
                          args.interactive, ask_missing=True)
            client = game_root(path, CLIENT)
            if not client and not args.uninstall:
                server = game_root(path, SERVER)
                handle_server = server is not None
        if not client and not handle_server:
            raise ValueError("No DST installation found. Use --proton --dst-dir PATH or --server --server-dir PATH.")

    print("Dry run (no changes or downloads)" if args.dry_run else "Close DST and its Wine processes before setup.")
    changes = Changes()
    if client:
        proton_setup(changes, args, client, apps)
    if handle_server:
        server_setup(changes, args, server, dest, apps)
    changes.apply(args.dry_run)
    if args.dry_run:
        return
    if args.uninstall:
        # Only remove empty directories that contained managed files.
        for folder in (client / "bin64/StarveJIT" if client else None, dest / "StarveJIT", dest):
            if folder and any(f.parent == folder for f in changes.pending):
                try:
                    folder.rmdir()
                except OSError:
                    pass
    else:
        print("Crash reports include logs, Lua locals, telemetry and dumps or stacks by default.")
        print("关闭自动故障上报 / Disable reports: STARVEJIT_REPORTS=0 (Steam: STARVEJIT_REPORTS=0 %command%)")
    print("[OK] StarveJIT setup finished.")


try:
    main(sys.argv[1], sys.argv[2:])
except (ValueError, KeyError, OSError, zipfile.BadZipFile, tarfile.TarError) as exc:
    sys.exit(f"[ERROR] {exc}")
PY
