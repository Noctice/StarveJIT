#!/usr/bin/env python3
"""Static repository invariant checks for StarveJIT.

Enforces:
  1. Strict CRLF line endings, no UTF-8 BOM, and ASCII-only CMD launcher on all
     three Windows .bat scripts (install, uninstall, diagnose).
  2. UTF-8 BOM on PowerShell scripts containing non-ASCII text (required by
     Windows PowerShell 5.1).
  3. Consistent release version across Workshop metadata, VM sources, Crash
     Reporter headers, diagnose.bat, CHANGELOG.md, and REQUIREMENTS.md.
  4. Dynamic version resolution (no hardcoded VERSION="vX.Y.Z") in
     tools/release/package_release.sh.
  5. Steam Workshop BBCode description rules on workshop/description_*.txt:
     no [code]/[/code] tags (Steam renders them as full-width block boxes)
     and UTF-8 size <= 8,000 bytes (Steam's k_EResultInvalidParam cap).
  6. Modularity budgets: every StarveJIT-owned source/script/test file is
     <= 3,000 lines (zero allowlist), and every non-allowlisted StarveJIT
     directory contains <= 18 direct tracked files.
"""

from collections import Counter
import os
from pathlib import Path
import re
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
UTF8_BOM = b"\xef\xbb\xbf"
WORKSHOP_DESC_MAX_BYTES = 8000
MODULARITY_MAX_FILE_LINES = 3000
MODULARITY_MAX_DIR_FILES = 18
MODULARITY_CODE_EXTS = {
    ".c",
    ".h",
    ".cpp",
    ".hpp",
    ".inc",
    ".py",
    ".lua",
    ".sh",
    ".ps1",
    ".bat",
}
MODULARITY_SKIP_DIRS = {
    ".git",
    "build",
    "bin",
    "lib",
    "obj",
    "dist",
    "pgo_out",
    "__pycache__",
}
MODULARITY_DIR_ALLOWLIST = {
    "dst/opt/linux",
    "tests/c_api/dst_linux",
    "tests/c_api/vm",
    "tests/conformance/rounds",
}
MODULARITY_UPSTREAM_DIRS = {
    "vm/src",
    "vm/src/jit",
    "vm/src/host",
    "vm/doc",
    "vm/dynasm",
}


def check_bat_files(errors):
    bat_specs = [
        ("dst/scripts/starvejit-dst-win64-install.bat", None),
        ("dst/scripts/starvejit-dst-win64-uninstall.bat", None),
        ("dst/scripts/starvejit-dst-win64-diagnose.bat", b"#__STARVEJIT_PS__"),
    ]
    for rel, launcher_delim in bat_specs:
        path = ROOT / rel
        if not path.is_file():
            errors.append(f"Missing batch file: {rel}")
            continue
        raw = path.read_bytes()
        if raw.startswith(UTF8_BOM):
            errors.append(f"{rel}: must not have a UTF-8 BOM (breaks cmd.exe)")
        stripped = raw.replace(b"\r\n", b"")
        bare_lf = stripped.count(b"\n")
        bare_cr = stripped.count(b"\r")
        if bare_lf or bare_cr:
            errors.append(
                f"{rel}: must use strict CRLF line endings (bare_lf={bare_lf}, bare_cr={bare_cr})"
            )
        if launcher_delim is None:
            non_ascii = [(i + 1, ln) for i, ln in enumerate(raw.split(b"\r\n")) if any(b >= 128 for b in ln)]
            if non_ascii:
                first_ln = non_ascii[0][0]
                errors.append(f"{rel}: must be strictly ASCII-only (non-ASCII on line {first_ln})")
        else:
            idx = raw.find(launcher_delim)
            if idx < 0:
                errors.append(f"{rel}: missing PowerShell delimiter {launcher_delim.decode()}")
                continue
            launcher = raw[: idx + len(launcher_delim)]
            non_ascii = [
                i + 1 for i, ln in enumerate(launcher.split(b"\r\n")) if any(b >= 128 for b in ln)
            ]
            if non_ascii:
                errors.append(
                    f"{rel}: CMD launcher before {launcher_delim.decode()} must be ASCII-only "
                    f"(non-ASCII on line {non_ascii[0]})"
                )
            try:
                raw.decode("utf-8")
            except UnicodeDecodeError as exc:
                errors.append(f"{rel}: invalid UTF-8 payload: {exc}")


def check_ps1_bom(errors):
    for rel in ("tools/install.ps1", "tests/dst/test_win64_setup.ps1"):
        path = ROOT / rel
        if not path.is_file():
            errors.append(f"Missing PowerShell file: {rel}")
            continue
        raw = path.read_bytes()
        if not raw.startswith(UTF8_BOM):
            errors.append(f"{rel}: must start with UTF-8 BOM for Windows PowerShell 5.1")
        try:
            raw.decode("utf-8-sig")
        except UnicodeDecodeError as exc:
            errors.append(f"{rel}: invalid UTF-8 encoding: {exc}")


def check_versions(errors):
    modinfo_path = ROOT / "workshop/modinfo.lua"
    modinfo_text = modinfo_path.read_text(encoding="utf-8")
    m = re.search(r'(?m)^version\s*=\s*"([^"]+)"', modinfo_text)
    if not m:
        errors.append("workshop/modinfo.lua: could not parse version = \"X.Y.Z\"")
        return None
    ver = m.group(1)
    if not re.fullmatch(r"\d+\.\d+\.\d+", ver):
        errors.append(f"workshop/modinfo.lua: unexpected version format {ver!r}")

    # All 4 localized banners in workshop/modinfo.lua must match `ver`.
    banners = re.findall(r"StarveJIT v(\d+\.\d+\.\d+)", modinfo_text)
    if len(banners) < 4 or any(b != ver for b in banners):
        errors.append(f"workshop/modinfo.lua: localized banners {banners} do not all match {ver}")

    checks = [
        ("vm/src/lib_jit.c", r'lua_pushliteral\(L,\s*"StarveJIT ([^"]+)"\)', True),
        ("vm/src/luajit.c", r'fputs\("StarveJIT (\d+\.\d+\.\d+) ', True),
        ("vm/src/host/buildvm.c", r'version == \\"StarveJIT ([^"\\]+)\\"', True),
        # vm/src/jit/vmdef.lua is gitignored (generated by buildvm): check if present.
        ("vm/src/jit/vmdef.lua", r'version == "StarveJIT ([^"]+)"', False),
        ("dst/telemetry/sj_reporter_linux.h", r'(?m)^#define\s+SJ_ENGINE_VERSION\s+"([^"]+)"', True),
        ("dst/telemetry/sj_reporter_win64.h", r'(?m)^#define\s+SJ_ENGINE_VERSION\s+"([^"]+)"', True),
        ("dst/plugins/01_fs_discovery.inc", r'(?m)^#define\s+SJ_ENGINE_VERSION\s+"([^"]+)"', True),
        ("dst/scripts/starvejit-dst-win64-diagnose.bat", r"sentry_client=starvejit-diagnose/(\d+\.\d+\.\d+)", True),
        ("dst/scripts/starvejit-dst-win64-diagnose.bat", r'"release":"starvejit@(\d+\.\d+\.\d+)"', True),
        ("dst/scripts/starvejit-dst-win64-diagnose.bat", r"(?m)^\$SJ_RELEASE\s*=\s*'(\d+\.\d+\.\d+)'", True),
        ("CHANGELOG.md", r"(?m)^## \[(\d+\.\d+\.\d+)\]", True),
        ("REQUIREMENTS.md", r"\*\*StarveJIT (\d+\.\d+\.\d+) for DST build", True),
        ("workshop/README.txt", r"(?m)^StarveJIT v(\d+\.\d+\.\d+)", True),
        ("workshop/description_en.txt", r"\[b\]v(\d+\.\d+\.\d+)\b", True),
        ("workshop/description_zh.txt", r"\[b\]v(\d+\.\d+\.\d+)\b", True),
    ]
    for rel, pattern, required in checks:
        path = ROOT / rel
        if not path.is_file():
            if required:
                errors.append(f"Missing versioned file: {rel}")
            continue
        txt = path.read_text(encoding="utf-8")
        hit = re.search(pattern, txt)
        if not hit:
            errors.append(f"{rel}: version pattern not found ({pattern})")
        elif hit.group(1) != ver:
            errors.append(f"{rel}: version {hit.group(1)!r} != workshop/modinfo.lua {ver!r}")

    # tools/release/package_release.sh must resolve VERSION dynamically from workshop/modinfo.lua
    pkg_rel = "tools/release/package_release.sh"
    pkg_txt = (ROOT / pkg_rel).read_text(encoding="utf-8")
    if re.search(r'(?m)^VERSION="v\d+\.\d+\.\d+"', pkg_txt):
        errors.append(f"{pkg_rel}: must not hardcode VERSION=\"vX.Y.Z\"")
    if "workshop/modinfo.lua" not in pkg_txt:
        errors.append(f"{pkg_rel}: must read default VERSION from workshop/modinfo.lua")

    return ver


def check_workshop_descriptions(errors):
    workshop_dir = ROOT / "workshop"
    desc_files = sorted(workshop_dir.glob("description_*.txt"))
    required = {workshop_dir / "description_zh.txt", workshop_dir / "description_en.txt"}
    for req in sorted(required):
        if not req.is_file():
            errors.append(f"Missing Workshop description file: {req.relative_to(ROOT)}")
    for path in desc_files:
        rel = path.relative_to(ROOT)
        raw = path.read_bytes()
        try:
            text = raw.decode("utf-8")
        except UnicodeDecodeError as exc:
            errors.append(f"{rel}: invalid UTF-8 encoding: {exc}")
            continue
        if len(raw) > WORKSHOP_DESC_MAX_BYTES:
            errors.append(
                f"{rel}: UTF-8 byte length {len(raw)} exceeds Steam Workshop "
                f"{WORKSHOP_DESC_MAX_BYTES}-byte limit"
            )
        hit = re.search(r"\[/?code\]", text, re.IGNORECASE)
        if hit:
            line_no = text[: hit.start()].count("\n") + 1
            errors.append(
                f"{rel}:{line_no}: forbidden {hit.group(0)} tag "
                "(Steam Workshop renders [code] as full-width block boxes; use plain text or [b]...[/b])"
            )


def _list_repo_files():
    try:
        res = subprocess.run(
            ["git", "ls-files", "-z"],
            cwd=ROOT,
            capture_output=True,
            check=True,
        )
        rels = [
            raw.decode("utf-8")
            for raw in res.stdout.split(b"\0")
            if raw
        ]
        return sorted(rel for rel in rels if (ROOT / rel).is_file())
    except (OSError, subprocess.CalledProcessError):
        rels = []
        for dirpath, dirnames, filenames in os.walk(ROOT):
            dirnames[:] = sorted(d for d in dirnames if d not in MODULARITY_SKIP_DIRS)
            base = Path(dirpath)
            for fn in sorted(filenames):
                p = base / fn
                if p.is_file():
                    rels.append(p.relative_to(ROOT).as_posix())
        return sorted(rels)


def _is_upstream_code_file(rel):
    if rel.startswith(("tests/upstream/", "vm/dynasm/", "vm/doc/")):
        return True
    if rel.startswith("vm/src/"):
        sub = rel[len("vm/src/") :]
        if sub.startswith(("mjit/", "profiler/", "luac51/")):
            return False
        name = Path(sub).name
        if name.startswith(("sj_", "lj_mjit")):
            return False
        return True
    return False


def _is_upstream_dir(dir_rel):
    if dir_rel == "tests/upstream" or dir_rel.startswith("tests/upstream/"):
        return True
    return dir_rel in MODULARITY_UPSTREAM_DIRS


def check_modularity_budgets(errors):
    rels = _list_repo_files()
    checked_files = 0
    max_lines = 0
    max_file = ""
    dir_counts = Counter()

    for rel in rels:
        p = ROOT / rel
        parent = Path(rel).parent.as_posix()
        dir_counts[parent] += 1

        if p.suffix.lower() not in MODULARITY_CODE_EXTS:
            continue
        if _is_upstream_code_file(rel):
            continue

        with p.open("rb") as fh:
            nlines = sum(1 for _ in fh)
        checked_files += 1
        if nlines > max_lines:
            max_lines = nlines
            max_file = rel
        if nlines > MODULARITY_MAX_FILE_LINES:
            errors.append(
                f"{rel}: {nlines} lines exceeds {MODULARITY_MAX_FILE_LINES}-line "
                f"modularity budget (split into focused slices/modules)"
            )

    for dir_rel, count in sorted(dir_counts.items()):
        if count <= MODULARITY_MAX_DIR_FILES:
            continue
        if _is_upstream_dir(dir_rel) or dir_rel in MODULARITY_DIR_ALLOWLIST:
            continue
        errors.append(
            f"{dir_rel}/: {count} direct tracked files exceeds "
            f"{MODULARITY_MAX_DIR_FILES}-file directory budget (group into subdirectories)"
        )

    return checked_files, max_lines, max_file


def main():
    errors = []
    check_bat_files(errors)
    check_ps1_bom(errors)
    ver = check_versions(errors)
    check_workshop_descriptions(errors)
    checked_files, max_lines, _ = check_modularity_budgets(errors)
    if errors:
        for err in errors:
            print(f"[FAIL] {err}", file=sys.stderr)
        sys.exit(1)
    print(
        f"[OK] All repo invariants passed "
        f"(version={ver}, 3 .bat strict CRLF/ASCII-launcher, 2 .ps1 UTF-8 BOM, "
        f"dynamic package_release.sh, Workshop descriptions <= {WORKSHOP_DESC_MAX_BYTES}B & zero [code] tags, "
        f"modularity: max {max_lines}/{MODULARITY_MAX_FILE_LINES}L across {checked_files} files & "
        f"dir <= {MODULARITY_MAX_DIR_FILES} files)"
    )


if __name__ == "__main__":
    main()
