#!/usr/bin/env python3
"""
StarveJIT Verifier #3: Automated Static Binary CFG Analyzer (Build 765779)

Performs three static binary verification checks across Build 765779
Win64 Client, Win64 Server, Linux Server, and compiled StarveJIT libraries
(dbghelp.dll & libstarvejit_dst.so):

  Check A — ABI Arg-Count & Live-In Register Analysis:
    Parses every Direct-Bridge C function-pointer cast & signature in
    dst/opt/sj_dst_opt_win64_server.c (+ dst/opt/sj_dst_win64_rvas.h) and
    dst/opt/sj_dst_opt_linux.c, reconstructs exact function CFGs (including
    MSVC UNW_FLAG_CHAININFO split chunks and ELF .eh_frame FDEs), computes
    interprocedural backward dataflow live-in ABI registers & stack arg slots,
    and flags under-supplied / mismatched / over-supplied signatures.

  Check B — SJ_DCALL_NOFPRCLOBBER XMM/YMM/ZMM Purity:
    Disassembles every SJ_DCALL_NOFPRCLOBBER Direct-Bridge wrapper in
    build/dst/win64/dbghelp.dll and build/dst/linux/libstarvejit_dst.so AND all transitive
    callees (including cross-binary game EXE/ELF callees), verifying zero
    unsaved XMM/YMM/ZMM writes and zero opaque external FPR-clobbering calls.

  Check C — Transitive Lua Re-Entry Reachability BFS & C-Guard Cross-Check:
    Builds whole-binary direct + tail-call + devirtualized component-vtable
    and sleep-predicate-vtable (`TrySleepEntity -> vcall [rax]`) call graphs
    for Win64 Client, Win64 Server, and Linux Server; runs BFS from every
    Direct-Bridge target RVA to Lua re-entry sinks (lua_pcall, lua_call,
    lua_cpcall, lua_error, luaL_error, etc.); extracts dominating branch-guard
    struct offsets (and `UpdateEntityPosition` distance-guard position offsets)
    for every distinct sink-reaching path; and cross-checks against our C
    wrapper & guard helpers.

Zero repository working-tree edits: supports --rev <git-rev> via `git show`
for empirical recall testing against historical releases (e.g. v1.1.5).
"""

from __future__ import annotations

import argparse
import bisect
import collections
import dataclasses
import json
import os
import pathlib
import posixpath
import re
import struct
import subprocess
import sys
import time
from typing import Dict, List, Optional, Sequence, Set, Tuple

# ---------------------------------------------------------------------------
# Default paths (repo-relative + SteamLibrary auto-discovery for Build 765779)
# ---------------------------------------------------------------------------
DEFAULT_REPO = pathlib.Path(__file__).resolve().parent.parent


def _discover_steam_binary(env_var: str, rel_subpath: str) -> pathlib.Path:
    env_val = os.environ.get(env_var)
    if env_val:
        return pathlib.Path(env_val)
    roots: List[pathlib.Path] = []
    if os.environ.get("DST_STEAMAPPS"):
        roots.append(pathlib.Path(os.environ["DST_STEAMAPPS"]) / "common")
    home = pathlib.Path.home()
    roots.extend(
        [
            pathlib.Path("/mnt/data/SteamLibrary/steamapps/common"),
            home / ".local/share/Steam/steamapps/common",
            home / ".steam/steam/steamapps/common",
            pathlib.Path("/opt/steam/steamapps/common"),
        ]
    )
    for root in roots:
        cand = root / rel_subpath
        if cand.is_file():
            return cand
    return roots[0] / rel_subpath


def _discover_repo_lib(repo: pathlib.Path, primary: str, fallback: str) -> pathlib.Path:
    p1 = repo / primary
    if p1.is_file():
        return p1
    p2 = repo / fallback
    if p2.is_file():
        return p2
    return p1


DEFAULT_BIN_WIN64_CLI = _discover_steam_binary(
    "DST_WIN64_CLI", "Don't Starve Together/bin64/dontstarve_steam_x64.exe"
)
DEFAULT_BIN_WIN64_SRV = _discover_steam_binary(
    "DST_WIN64_SRV", "Don't Starve Together/bin64/dontstarve_dedicated_server_nullrenderer_x64.exe"
)
DEFAULT_BIN_LINUX_SRV = _discover_steam_binary(
    "DST_LINUX_SRV",
    "Don't Starve Together Dedicated Server/bin64/dontstarve_dedicated_server_nullrenderer_x64",
)
DEFAULT_DBGHELP_DLL = _discover_repo_lib(
    DEFAULT_REPO, "build/dst/win64/dbghelp.dll", "lib/win64/dbghelp.dll"
)
DEFAULT_LIBSTARVEJIT_SO = _discover_repo_lib(
    DEFAULT_REPO, "build/dst/linux/libstarvejit_dst.so", "lib/libstarvejit_dst.so"
)

# Explicit documented Check C allowlist for proven-unreachable devirtualized vtable paths:
#
#   ("linux_srv", "sj_dir_ent_add_comp_r28_common", "DST_OFF_ENT_ATTACH_COMP"):
#     cEntity::AttachComponent (0x1b40f0) invokes virtual OnAddedToEntity() ([vcall+0x90])
#     on the newly attached component. Whole-binary component-vtable devirtualization
#     conservatively unions all 50 cEntityComponent subclasses, including cUITransform
#     (0x14bb80, TypeID 0xd74dae38), which calls PushEntityEvent -> lua_pcall.
#     However, sj_dir_ent_add_comp_r28_common ONLY allocates the 13 verified non-UI
#     component types listed in g_addcomp_slots[] (never cUITransform), none of whose
#     OnAddedToEntity() implementations can reach Lua.
#     The allowlist only applies if EVERY Tier-1 path on this callsite is strictly a
#     devirtualized vcall targeting 0x14bb80 (so any real direct/other-component Lua
#     path would still fail strict mode immediately).
CHECK_C_ALLOWLIST: Dict[Tuple[str, str, str], Tuple[Set[int], str]] = {
    (
        "linux_srv",
        "sj_dir_ent_add_comp_r28_common",
        "DST_OFF_ENT_ATTACH_COMP",
    ): (
        {0x14BB80},
        "Benign component-vtable over-approximation: [vcall+0x90]->0x14bb80 is "
        "cUITransform::OnAddedToEntity (TypeID 0xd74dae38), unreachable because "
        "g_addcomp_slots[] only allocates 13 verified non-UI component types.",
    ),
}

# ---------------------------------------------------------------------------
# Git / Source Reading Helper (strictly read-only, expands local .inc slices)
# ---------------------------------------------------------------------------
_LOCAL_INC_RE = re.compile(
    r'^\s*#\s*include\s+"([^"]+\.inc)"\s*(?:/\*.*?\*/\s*|//[^\n]*)?$'
)


def _read_repo_file_raw(repo: pathlib.Path, rel_path: str, git_rev: Optional[str]) -> str:
    if not git_rev or git_rev == "WORKTREE":
        return (repo / rel_path).read_text(encoding="utf-8", errors="replace")
    p = subprocess.run(
        ["git", "-C", str(repo), "show", f"{git_rev}:{rel_path}"],
        capture_output=True,
        text=True,
        check=True,
    )
    return p.stdout


def read_repo_file(
    repo: pathlib.Path,
    rel_path: str,
    git_rev: Optional[str],
    _seen: Optional[Set[str]] = None,
) -> str:
    norm_rel = posixpath.normpath(rel_path.replace("\\", "/"))
    seen = set() if _seen is None else _seen
    if norm_rel in seen:
        raise ValueError(f"Circular .inc include detected: {norm_rel}")
    next_seen = seen | {norm_rel}
    text = _read_repo_file_raw(repo, norm_rel, git_rev)
    base_dir = posixpath.dirname(norm_rel)
    out: List[str] = []
    for line in text.splitlines(keepends=True):
        m = _LOCAL_INC_RE.match(line.rstrip("\r\n"))
        if m:
            inc_rel = posixpath.normpath(posixpath.join(base_dir, m.group(1)))
            child = read_repo_file(repo, inc_rel, git_rev, next_seen)
            out.append(child)
            if child and not child.endswith("\n"):
                out.append("\n")
        else:
            out.append(line)
    return "".join(out)


def read_repo_file_any(
    repo: pathlib.Path,
    candidates: Sequence[str],
    git_rev: Optional[str],
) -> str:
    """Read the first existing candidate path (supports pre/post-refactor git revisions)."""
    last_err: Optional[Exception] = None
    for rel_path in candidates:
        try:
            return read_repo_file(repo, rel_path, git_rev)
        except (FileNotFoundError, subprocess.CalledProcessError) as exc:
            last_err = exc
    assert last_err is not None
    raise last_err


# ---------------------------------------------------------------------------
# C Lexer / Function Parser (comment/string-safe + #if/#else brace-stack safe)
# ---------------------------------------------------------------------------
def strip_c_comments_and_strings(text: str) -> str:
    """Replace comments with spaces/newlines and string/char literals with \"\"/''."""
    out: List[str] = []
    i = 0
    n = len(text)
    while i < n:
        c = text[i]
        if c == "/" and i + 1 < n and text[i + 1] == "*":
            j = text.find("*/", i + 2)
            j = n if j == -1 else j + 2
            out.append("\n" * text[i:j].count("\n"))
            i = j
        elif c == "/" and i + 1 < n and text[i + 1] == "/":
            j = text.find("\n", i + 2)
            j = n if j == -1 else j
            out.append(" ")
            i = j
        elif c in ('"', "'"):
            q = c
            i += 1
            while i < n and text[i] != q:
                if text[i] == "\\":
                    i += 2
                else:
                    i += 1
            i += 1
            out.append('""' if q == '"' else "''")
        else:
            out.append(c)
            i += 1
    return "".join(out)


def strip_c_comments_keep_strings(text: str) -> str:
    """Replace comments with spaces/newlines, preserving string literals."""
    out: List[str] = []
    i = 0
    n = len(text)
    while i < n:
        c = text[i]
        if c == "/" and i + 1 < n and text[i + 1] == "*":
            j = text.find("*/", i + 2)
            j = n if j == -1 else j + 2
            out.append("\n" * text[i:j].count("\n"))
            i = j
        elif c == "/" and i + 1 < n and text[i + 1] == "/":
            j = text.find("\n", i + 2)
            j = n if j == -1 else j
            out.append(" ")
            i = j
        elif c in ('"', "'"):
            q = c
            start = i
            i += 1
            while i < n and text[i] != q:
                if text[i] == "\\":
                    i += 2
                else:
                    i += 1
            i += 1
            out.append(text[start:i])
        else:
            out.append(c)
            i += 1
    return "".join(out)


@dataclasses.dataclass
class CFuncDef:
    name: str
    start_line: int
    end_line: int
    header: str
    body: str
    raw_body: str
    has_no_sse: bool


def parse_c_functions(src: str) -> Dict[str, CFuncDef]:
    """Parse all top-level C function definitions with #if/#else brace-stack tracking."""
    clean = strip_c_comments_and_strings(src)
    raw_lines = src.splitlines()
    lines = clean.splitlines()
    funcs: Dict[str, CFuncDef] = {}

    i = 0
    n = len(lines)
    start_re = re.compile(
        r"^(?:__attribute__\s*\(\(.*?\)\)\s*)*"
        r"(?:static|SJ_SRV_API|SJ_OPT_API|inline|const|unsigned|signed|struct|void|int|double|float|char|uint\d+_t|int\d+_t|uintptr_t|size_t)\b"
    )
    while i < n:
        line = lines[i]
        if not line or line[0].isspace() or line.startswith("#") or not start_re.match(line):
            i += 1
            continue
        # Check for preceding __attribute__ lines
        attr_start = i
        if attr_start > 0 and "__attribute__" in raw_lines[attr_start - 1]:
            attr_start -= 1
        # Accumulate signature lines until '{' or ';'
        j = i
        hdr_parts = [line]
        while j < n and "{" not in hdr_parts[-1] and ";" not in hdr_parts[-1] and (j - i) < 16:
            j += 1
            if j < n:
                hdr_parts.append(lines[j])
        hdr = " ".join(hdr_parts)
        if "{" not in hdr or "(" not in hdr:
            i += 1
            continue
        pre_brace = hdr.split("{", 1)[0].strip()
        if "=" in pre_brace or ";" in pre_brace:
            i += 1
            continue
        # Extract function name before final parameter list (...)
        # Strip trailing balanced (...)
        if not pre_brace.endswith(")"):
            i += 1
            continue
        pdepth = 0
        pos = len(pre_brace) - 1
        while pos >= 0:
            if pre_brace[pos] == ")":
                pdepth += 1
            elif pre_brace[pos] == "(":
                pdepth -= 1
                if pdepth == 0:
                    break
            pos -= 1
        if pdepth != 0:
            i += 1
            continue
        before_params = pre_brace[:pos].strip()
        m_name = re.search(r"([a-zA-Z_]\w*)\s*$", before_params)
        if not m_name:
            i += 1
            continue
        fname = m_name.group(1)
        if fname in ("if", "while", "for", "switch", "sizeof", "typeof", "return", "else"):
            i += 1
            continue

        # Collect body tracking braces + #if/#else/#endif depth stack
        depth = 0
        started = False
        if_stack: List[Tuple[int, int]] = []  # (depth_at_if, max_branch_depth)
        k = i
        while k < n:
            l = lines[k]
            s = l.strip()
            if s.startswith("#"):
                if re.match(r"#\s*if\b|#\s*ifdef\b|#\s*ifndef\b", s):
                    if_stack.append((depth, depth))
                elif re.match(r"#\s*else\b|#\s*elif\b", s):
                    if if_stack:
                        d0, dm = if_stack[-1]
                        if_stack[-1] = (d0, max(dm, depth))
                        depth = d0
                elif re.match(r"#\s*endif\b", s):
                    if if_stack:
                        d0, dm = if_stack.pop()
                        # If one branch was balanced (same as d0), keep depth
                        if depth != d0 and dm == d0:
                            depth = d0
                k += 1
                continue
            for ch in l:
                if ch == "{":
                    depth += 1
                    started = True
                elif ch == "}":
                    depth -= 1
            if started and depth <= 0:
                break
            k += 1
        raw_hdr = "\n".join(raw_lines[attr_start : j + 1])
        has_no_sse = "no-sse" in raw_hdr
        funcs[fname] = CFuncDef(
            name=fname,
            start_line=i + 1,
            end_line=min(k + 1, n),
            header=pre_brace,
            body="\n".join(lines[i : k + 1]),
            raw_body="\n".join(raw_lines[attr_start : k + 1]),
            has_no_sse=has_no_sse,
        )
        i = k + 1
    return funcs


# ---------------------------------------------------------------------------
# C Type -> ABI Register / Stack Slot Mapper (Win64 x64 & Linux SysV AMD64)
# ---------------------------------------------------------------------------
def split_c_params(param_str: str) -> List[str]:
    s = param_str.strip()
    if not s or s == "void":
        return []
    parts: List[str] = []
    cur: List[str] = []
    depth = 0
    for ch in s:
        if ch in "([":
            depth += 1
            cur.append(ch)
        elif ch in ")]":
            depth -= 1
            cur.append(ch)
        elif ch == "," and depth == 0:
            parts.append("".join(cur).strip())
            cur = []
        else:
            cur.append(ch)
    if cur:
        parts.append("".join(cur).strip())
    return [p for p in parts if p]


def classify_c_param(param: str, abi: str) -> str:
    """
    Classify a single C parameter declaration into ABI class:
      'gpr'      - single 64-bit GPR (int/ptr/array/bool/enum/etc.)
      'xmm'      - single scalar float/double in XMM
      'struct_2gpr' - 16B integer/pointer struct by value on SysV (e.g. SjHashedStr)
      'struct_2xmm' - 12B/16B float struct by value on SysV (e.g. Vector3/Color4)
      'varargs'  - '...'
    """
    p = param.strip()
    if p == "...":
        return "varargs"
    # Pointer or array decay -> always GPR!
    if "*" in p or "[" in p:
        return "gpr"
    # Remove parameter name if present (keep type tokens)
    toks = re.findall(r"[a-zA-Z_]\w*", p)
    # Remove qualifiers
    quals = {"const", "volatile", "restrict", "register", "struct", "enum", "union", "signed", "unsigned"}
    core = [t for t in toks if t not in quals]
    if not core:
        return "gpr"
    # Check float/double
    if core[0] in ("float", "double") or (len(core) >= 2 and core[0] == "long" and core[1] == "double"):
        return "xmm"
    # Known by-value structs in StarveJIT DST C code
    t0 = core[0]
    if abi == "sysv":
        if t0 in ("SjHashedStr", "SjHashedString", "HashedString"):
            return "struct_2gpr"
        if t0 in ("SjVec3", "Vector3", "SjColor4", "Color4", "SjVec2"):
            return "struct_2xmm"
    return "gpr"


def c_sig_to_abi_slots(param_str: str, abi: str) -> Tuple[Set[str], int, bool]:
    """
    Map a C parameter list string to the exact set of ABI input slots
    provided by a caller under `abi` ('win64' or 'sysv').

    Returns: (slot_set, param_count, is_varargs)
    Slot names:
      Win64: 'rcx', 'rdx', 'r8', 'r9', 'xmm0'..'xmm3', 'stack+0x28', 'stack+0x30', ...
      SysV:  'rdi', 'rsi', 'rdx', 'rcx', 'r8', 'r9', 'xmm0'..'xmm7', 'stack+0x08', ...
    """
    params = split_c_params(param_str)
    slots: Set[str] = set()
    is_varargs = False
    nparams = 0

    if abi == "win64":
        gpr_names = ["rcx", "rdx", "r8", "r9"]
        xmm_names = ["xmm0", "xmm1", "xmm2", "xmm3"]
        idx = 0
        for p in params:
            cls = classify_c_param(p, "win64")
            if cls == "varargs":
                is_varargs = True
                continue
            nparams += 1
            if idx < 4:
                slots.add(xmm_names[idx] if cls == "xmm" else gpr_names[idx])
            else:
                off = 0x28 + (idx - 4) * 8
                slots.add(f"stack+0x{off:x}")
            idx += 1
    else:
        gpr_names = ["rdi", "rsi", "rdx", "rcx", "r8", "r9"]
        xmm_names = [f"xmm{i}" for i in range(8)]
        gi = 0
        xi = 0
        stack_off = 0x08
        for p in params:
            cls = classify_c_param(p, "sysv")
            if cls == "varargs":
                is_varargs = True
                continue
            nparams += 1
            if cls == "gpr":
                if gi < 6:
                    slots.add(gpr_names[gi])
                    gi += 1
                else:
                    slots.add(f"stack+0x{stack_off:x}")
                    stack_off += 8
            elif cls == "xmm":
                if xi < 8:
                    slots.add(xmm_names[xi])
                    xi += 1
                else:
                    slots.add(f"stack+0x{stack_off:x}")
                    stack_off += 8
            elif cls == "struct_2gpr":
                if gi + 2 <= 6:
                    slots.add(gpr_names[gi])
                    slots.add(gpr_names[gi + 1])
                    gi += 2
                else:
                    slots.add(f"stack+0x{stack_off:x}")
                    slots.add(f"stack+0x{stack_off + 8:x}")
                    stack_off += 16
            elif cls == "struct_2xmm":
                if xi + 2 <= 8:
                    slots.add(xmm_names[xi])
                    slots.add(xmm_names[xi + 1])
                    xi += 2
                else:
                    slots.add(f"stack+0x{stack_off:x}")
                    slots.add(f"stack+0x{stack_off + 8:x}")
                    stack_off += 16
    return slots, nparams, is_varargs


# ---------------------------------------------------------------------------
# Parse StarveJIT RVA Tables, Direct-Bridge Specs & Engine Function Calls
# ---------------------------------------------------------------------------
def parse_win64_rvas(rvas_h: str) -> Dict[str, Tuple[int, int]]:
    """
    Parse dst/sj_dst_win64_rvas.h -> dict mapping "section.field" -> (srv_rva, cli_rva)
    plus top-level fields like "g_netmgr" -> (srv_rva, cli_rva).
    """
    clean = strip_c_comments_keep_strings(rvas_h)
    # 1. Parse sub-struct field lists
    sub_structs: Dict[str, List[str]] = {}
    for m in re.finditer(r"typedef struct (SjWin64Rvas_\w+)\s*\{(.*?)\}\s*\1\s*;", clean, re.S):
        sname, body = m.group(1), m.group(2)
        fields = re.findall(r"uintptr_t\s+(\w+)\s*;", body)
        sub_structs[sname] = fields

    # 2. Parse SjWin64EngineRvas top-level field order
    m_eng = re.search(r"typedef struct SjWin64EngineRvas\s*\{(.*?)\}\s*SjWin64EngineRvas\s*;", clean, re.S)
    assert m_eng, "Could not find SjWin64EngineRvas"
    eng_fields: List[Tuple[str, str]] = []
    for line in m_eng.group(1).splitlines():
        line = line.strip()
        if not line or "luna[" in line:
            continue
        mf = re.match(r"(\w+)\s+(\w+)\s*;", line)
        if mf:
            eng_fields.append((mf.group(1), mf.group(2)))

    def parse_init_table(var_name: str) -> Dict[str, int]:
        m_var = re.search(rf"static const SjWin64EngineRvas\s+{var_name}\s*=\s*\{{", clean)
        assert m_var, f"Could not find {var_name}"
        idx = m_var.end()
        # Extract top-level elements (either scalar or { ... })
        elems: List[str] = []
        cur: List[str] = []
        depth = 0
        while idx < len(clean):
            ch = clean[idx]
            if ch == "{":
                depth += 1
                cur.append(ch)
            elif ch == "}":
                if depth == 0:
                    if "".join(cur).strip():
                        elems.append("".join(cur).strip())
                    break
                depth -= 1
                cur.append(ch)
            elif ch == "," and depth == 0:
                elems.append("".join(cur).strip())
                cur = []
            else:
                cur.append(ch)
            idx += 1

        out: Dict[str, int] = {}
        for (ftype, fname), raw_val in zip(eng_fields, elems):
            if ftype in sub_structs:
                nums = re.findall(r"0x[0-9a-fA-F]+|\b\d+\b", raw_val)
                fnames = sub_structs[ftype]
                assert len(nums) == len(fnames), (
                    f"{var_name}.{fname}: expected {len(fnames)} fields, got {len(nums)}"
                )
                for fn, nv in zip(fnames, nums):
                    out[f"{fname}.{fn}"] = int(nv, 0)
            else:
                m_num = re.search(r"0x[0-9a-fA-F]+|\b\d+\b", raw_val)
                if m_num:
                    out[fname] = int(m_num.group(0), 0)
        return out

    srv_map = parse_init_table("g_sj_win64_rvas_srv_765779")
    cli_map = parse_init_table("g_sj_win64_rvas_cli_765779")
    combined: Dict[str, Tuple[int, int]] = {}
    for k in srv_map:
        combined[k] = (srv_map[k], cli_map[k])
    return combined


def parse_linux_defines(lin_c: str) -> Dict[str, int]:
    """Parse all #define DST_OFF_* constants from dst/sj_dst_opt_linux.c."""
    clean = strip_c_comments_keep_strings(lin_c)
    raw_defs: Dict[str, str] = {}
    for m in re.finditer(r"^\s*#define\s+(DST_OFF_\w+)\s+([^\n\\]+)", clean, re.M):
        raw_defs[m.group(1)] = m.group(2).strip()

    resolved: Dict[str, int] = {}

    def eval_expr(expr: str, seen: Set[str]) -> Optional[int]:
        # Strip U/UL/ULL suffixes on hex/decimal numbers
        e = re.sub(r"\b(0x[0-9a-fA-F]+|\d+)[uUlL]+\b", r"\1", expr)
        # Replace known identifiers
        def repl(m: re.Match) -> str:
            tok = m.group(0)
            if tok in resolved:
                return str(resolved[tok])
            if tok in raw_defs and tok not in seen:
                v = eval_expr(raw_defs[tok], seen | {tok})
                if v is not None:
                    resolved[tok] = v
                    return str(v)
            return tok

        e2 = re.sub(r"\bDST_OFF_\w+\b", repl, e)
        if re.fullmatch(r"[0-9a-fA-FxX\s+\-()/*|&<>]+", e2):
            try:
                return int(eval(e2, {"__builtins__": {}}, {}))
            except Exception:
                return None
        return None

    for k, expr in raw_defs.items():
        if k not in resolved:
            v = eval_expr(expr, {k})
            if v is not None:
                resolved[k] = v
    return resolved


@dataclasses.dataclass
class DirectBridgeSpec:
    platform: str  # 'win64' or 'linux'
    class_name: str
    method_name: str
    wrapper_fn: str
    flags_str: str
    nofpr: bool
    disabled: bool = False


@dataclasses.dataclass
class EngineCallSite:
    platform: str
    wrapper_fn: str       # Top-level Direct-Bridge wrapper (or caller function)
    caller_fn: str        # Immediate C function making the call
    spec_methods: List[str]  # e.g. ["Follower:StopFollowing"]
    rva_name: str         # e.g. "direct.fn_fol_stop" or "DST_OFF_DB_ENTITY_RETIRE_FN"
    rva_srv: int
    rva_cli: Optional[int]  # Win64 client RVA (None on Linux)
    c_typedef_name: str
    c_ret_type: str
    c_params_str: str
    c_provided_slots: Set[str]
    c_param_count: int
    c_is_varargs: bool
    source_line: int
    is_direct_bridge: bool
    is_disabled: bool
    has_reentry_guard: bool
    guard_offsets: Set[int]
    guard_helpers: List[str]
    has_float_dist_guard: bool = False


def extract_typedefs_in_text(text: str) -> Dict[str, Tuple[str, str]]:
    """
    Extract function-pointer typedefs:
      typedef <ret> (*<name>)(<params>);
    Returns: dict[name] -> (ret_type, params_str)
    """
    res: Dict[str, Tuple[str, str]] = {}
    for m in re.finditer(
        r"typedef\s+([^;{}()]+?)\s*\(\s*\*\s*(\w+)\s*\)\s*\(([^;{}]*?)\)\s*;",
        text,
        re.S,
    ):
        ret = " ".join(m.group(1).split())
        name = m.group(2)
        params = " ".join(m.group(3).split())
        res[name] = (ret, params)
    return res


def extract_struct_offsets_from_c(body: str) -> Set[int]:
    """
    Extract all constant byte offsets accessed via pointer arithmetic or indexing
    in C guard/wrapper code: e.g. `ent + 0xd0`, `ent[0x1b1]`, `em + 0x220`.
    """
    offs: Set[int] = set()
    # Match `ident + 0xNN` or `ident + NN` (hex preferred, ignore tiny 0/1/2/3/4/8 loop steps unless hex)
    for m in re.finditer(r"\+\s*(0x[0-9a-fA-F]+)[uUlL]*\b", body):
        v = int(m.group(1), 16)
        if 0x04 <= v <= 0x2000:
            offs.add(v)
    # Match `ident[0xNN]`
    for m in re.finditer(r"\[\s*(0x[0-9a-fA-F]+)[uUlL]*\s*\]", body):
        v = int(m.group(1), 16)
        if 0x04 <= v <= 0x2000:
            offs.add(v)
    return offs


def analyze_c_guard_for_wrapper(
    wrapper_name: str,
    target_rva_token: str,
    all_funcs: Dict[str, CFuncDef],
) -> Tuple[bool, Set[int], List[str], bool]:
    """
    Determine whether `wrapper_name` has a non-trivial pre-call Lua-reentry bailout
    guard before invoking `target_rva_token`, collect all struct field offsets
    inspected by the wrapper and its transitive C guard helpers, and detect whether
    the guard uses a float squared-distance bypass (e.g. `dx*dx + dy*dy + dz*dz`).

    A trivial null-proxy/null-comp/NaN check (`if (!comp) return -1;`,
    `if (!ent) return 0;`, `if (!(fabsf(fx) <= FLT_MAX)) return -1;`) is NOT
    counted as a Lua re-entry guard.
    """
    fdef = all_funcs.get(wrapper_name)
    if not fdef:
        return False, set(), [], False

    body = fdef.body
    # Locate the part of the wrapper BEFORE the LAST occurrence of target_rva_token
    # (wrappers like Physics:SetActive / SetDontRemoveOnSleep have an early `!has_body`
    # fast-path callsite where UpdateActiveState is a no-op, followed by the full guard
    # before the main callsite!)
    pos = body.rfind(target_rva_token)
    pre_body = body[:pos] if pos != -1 else body

    # Collect transitive C helper functions called in pre_body (or whole wrapper)
    helpers: List[str] = []
    visited: Set[str] = {wrapper_name}
    queue = collections.deque([wrapper_name])
    all_guard_offsets: Set[int] = set()

    # Track whether a genuine re-entry guard exists
    has_guard = False
    has_float_dist = False
    dist_guard_pat = re.compile(r"\bdx\s*\*\s*dx\b|\bdist_?sq\b")

    # Collect offsets from wrapper's pre_body first
    all_guard_offsets |= extract_struct_offsets_from_c(pre_body)

    # Check direct statements in pre_body for non-trivial `return -1` or `return 0`
    # Look for guard helper calls OR direct field checks gating return -1 / return dec
    guard_name_pat = re.compile(
        r"(?:^|_)(safe|nonreentrant|decide|leaf|waker|guard|check|should_be_active|plat_children)(?:_|$)",
        re.I,
    )

    while queue:
        cur = queue.popleft()
        cf = all_funcs.get(cur)
        if not cf:
            continue
        scan_txt = pre_body if cur == wrapper_name else cf.body
        all_guard_offsets |= extract_struct_offsets_from_c(scan_txt)
        if dist_guard_pat.search(scan_txt):
            has_float_dist = True

        # Find called static/internal C functions
        for m in re.finditer(r"\b([a-zA-Z_]\w*)\s*\(", scan_txt):
            callee = m.group(1)
            if callee in visited or callee not in all_funcs:
                continue
            # Skip proxy resolver helpers (just resolving proxy->comp/ent)
            if re.search(r"resolve|comp_resolve|ent_resolve|proxy", callee):
                continue
            visited.add(callee)
            helpers.append(callee)
            queue.append(callee)
            if guard_name_pat.search(callee):
                has_guard = True

    # Also detect inline re-entry guards (e.g., reading a field >= 0x18 on comp/ent/body/em
    # and returning -1 before calling the engine function!)
    if not has_guard:
        # Remove trivial `if (!comp) return -1;`, `if (!ent) return -1;`, `if (!phys) return -1;`,
        # `if (!s) return -1;`, `fabsf` NaN guards, and `vfn != ...` vtable checks.
        for m in re.finditer(r"if\s*\(([^;{}]{1,220})\)\s*\{?\s*return\s+(-1|dec)\s*;", pre_body):
            cond = m.group(1)
            if re.fullmatch(r"\s*!\s*\w+\s*", cond):
                continue  # trivial null check
            if "fabsf" in cond or "FLT_MAX" in cond or "isnan" in cond or "isfinite" in cond:
                continue  # NaN check
            if "vfn" in cond or "VTBL" in cond or "vtbl" in cond:
                continue  # vtable identity check
            if "strlen" in cond or "len" in cond:
                continue  # string length check
            # Anything else checking struct fields or calling a predicate before return -1 is a real guard
            if ("+" in cond and "0x" in cond) or "[" in cond or "(" in cond:
                has_guard = True
                break
        # Also detect `if (!sj_...) return -1;` or `if (dec <= 0) return dec;`
        if re.search(r"if\s*\(\s*dec\s*<=\s*0\s*\)\s*return\s+dec\s*;", pre_body):
            has_guard = True
        # Also detect `sj_srv_phys_vel_safe` / `sj_phys_vel_is_leaf_safe` / `sj_srv_setpos_safe` /
        # `sj_srv_setrot_safe` / `sj_dir_setpos_check_leaf_safe` / `sj_dir_setrot_check_leaf_safe` /
        # `sj_dir_ent_retire_check_linux` / `sj_srv_ent_has_phys_waker`
        if re.search(r"luaSJ_in_jit|phys_direct_action_decide|phys_vel_.*safe|setpos_.*safe|setrot_.*safe|setfaced_decide|retire_.*nonreentrant|retire_check|setparent_.*decide|setparent_check", pre_body):
            has_guard = True

    return has_guard, all_guard_offsets, helpers, has_float_dist


def parse_win64_specs_and_calls(
    win_c: str,
    rvas_map: Dict[str, Tuple[int, int]],
    all_funcs: Dict[str, CFuncDef],
) -> Tuple[List[DirectBridgeSpec], List[EngineCallSite], Dict[str, List[str]]]:
    """
    Parse Win64 specs[] table and ALL Direct-Bridge + direct.fn_* engine calls.
    Returns (specs, engine_calls, nofpr_wrapper_to_methods).
    """
    clean_keep = strip_c_comments_keep_strings(win_c)
    specs: List[DirectBridgeSpec] = []
    wrapper_to_methods: Dict[str, List[str]] = collections.defaultdict(list)
    nofpr_wrappers: Dict[str, List[str]] = collections.defaultdict(list)

    # Check if SetParent is skipped in registration loop
    setparent_disabled = bool(
        re.search(
            r'SJ_WIN64_LUNA_ENTITY\s*&&\s*strcmp\s*\(\s*sp->method_name\s*,\s*"SetParent"\s*\)\s*==\s*0\s*\)\s*continue\s*;',
            clean_keep,
        )
    )

    m_arr = re.search(r"static const SjSrvDbSpec\s+specs\[\]\s*=\s*\{(.*?)\n  \};", clean_keep, re.S)
    assert m_arr, "Could not find Win64 specs[]"
    arr_body = m_arr.group(1)

    # Match each { ... } spec entry (no nested braces inside SjSrvDbSpec)
    for m in re.finditer(r"\{([^{}]+)\}", arr_body):
        entry = m.group(1)
        # Format: SJ_WIN64_LUNA_X, "Method", (void *)fn, nlua, nnat, a0, a1, a2, a3, ret, flags, use_strhash
        me = re.match(
            r'\s*(SJ_WIN64_LUNA_\w+)\s*,\s*"([^"]+)"\s*,\s*\(void\s*\*\)\s*(\w+)\s*,(.+)',
            entry,
            re.S,
        )
        if not me:
            continue
        cls = me.group(1).replace("SJ_WIN64_LUNA_", "")
        meth = me.group(2)
        fn = me.group(3)
        rest = me.group(4)
        # Extract flags field (second-to-last comma-separated item)
        rest_parts = [p.strip() for p in rest.split(",")]
        flags_str = rest_parts[-2] if len(rest_parts) >= 2 else "0"
        nofpr = "SJ_DCALL_NOFPRCLOBBER" in flags_str
        disabled = setparent_disabled and cls == "ENTITY" and meth == "SetParent"
        spec = DirectBridgeSpec("win64", cls, meth, fn, flags_str, nofpr, disabled)
        specs.append(spec)
        label = f"{cls}:{meth}"
        wrapper_to_methods[fn].append(label)
        if nofpr:
            nofpr_wrappers[fn].append(label)

    # Client-specific overrides in registration loop inherit NOFPRCLOBBER from IsDedicated/GetIsHosting
    if "sj_srv_dir_np_const_false" in all_funcs:
        wrapper_to_methods["sj_srv_dir_np_const_false"].append("NETPROXY:IsDedicated(client)")
        nofpr_wrappers["sj_srv_dir_np_const_false"].append("NETPROXY:IsDedicated(client)")
    if "sj_srv_dir_np_client_is_hosting" in all_funcs:
        wrapper_to_methods["sj_srv_dir_np_client_is_hosting"].append("NETPROXY:GetIsHosting(client)")
        nofpr_wrappers["sj_srv_dir_np_client_is_hosting"].append("NETPROXY:GetIsHosting(client)")

    # Build map of helper functions reachable from Direct-Bridge wrappers
    db_wrappers = set(wrapper_to_methods.keys())
    # Also include any sj_srv_dir_* functions defined in file
    for fn in all_funcs:
        if fn.startswith("sj_srv_dir_"):
            db_wrappers.add(fn)

    # Find file-scope typedefs
    file_typedefs = extract_typedefs_in_text(strip_c_comments_and_strings(win_c))

    # Map every wrapper -> its transitive helper functions (so if wrapper calls a helper that invokes engine RVA, we catch it!)
    wrapper_closure: Dict[str, Set[str]] = {}
    for w in db_wrappers:
        seen = {w}
        q = collections.deque([w])
        while q:
            cur = q.popleft()
            cf = all_funcs.get(cur)
            if not cf:
                continue
            for mc in re.finditer(r"\b([a-zA-Z_]\w*)\s*\(", cf.body):
                cal = mc.group(1)
                if cal in all_funcs and cal not in seen and not cal.startswith("sj_srv_dir_"):
                    seen.add(cal)
                    q.append(cal)
        wrapper_closure[w] = seen

    # Invert helper -> wrappers
    helper_to_wrappers: Dict[str, List[str]] = collections.defaultdict(list)
    for w, members in wrapper_closure.items():
        for mem in members:
            helper_to_wrappers[mem].append(w)

    # Scan ALL functions in win_c for calls to (g_srv_base + g_srv_rvas->...)
    # We include: (a) ALL calls inside Direct-Bridge wrappers & their helpers, AND
    # (b) ALL calls to `direct.fn_*` anywhere in the file (to guarantee 100% direct.fn_* coverage!)
    engine_calls: List[EngineCallSite] = []
    seen_sites: Set[Tuple[str, str, str, int]] = set()

    call_re = re.compile(
        r"\(\(\s*(\w+)\s*\)\s*\(\s*g_srv_base\s*\+\s*g_srv_rvas->(\w+\.\w+)\s*\)\)\s*\("
    )
    inline_call_re = re.compile(
        r"\(\(\s*([^()]+?\(\s*\*\s*\)\s*\([^()]*\))\s*\)\s*\(\s*g_srv_base\s*\+\s*g_srv_rvas->(\w+\.\w+)\s*\)\)\s*\("
    )

    for fname, fdef in all_funcs.items():
        is_db_caller = fname in helper_to_wrappers
        local_typedefs = dict(file_typedefs)
        local_typedefs.update(extract_typedefs_in_text(fdef.body))

        matches = []
        for m in call_re.finditer(fdef.body):
            matches.append((m.start(), m.group(1), m.group(2), None))
        for m in inline_call_re.finditer(fdef.body):
            matches.append((m.start(), "<inline>", m.group(2), m.group(1)))

        for offset_in_body, td_name, rva_field, inline_sig in matches:
            if not is_db_caller and not rva_field.startswith("direct.fn_"):
                continue
            if rva_field not in rvas_map:
                continue
            rva_srv, rva_cli = rvas_map[rva_field]
            if inline_sig:
                mi = re.match(r"(.+?)\(\s*\*\s*\)\s*\((.*)\)", inline_sig, re.S)
                ret_t, params_s = (mi.group(1).strip(), mi.group(2).strip()) if mi else ("void", "")
            elif td_name in local_typedefs:
                ret_t, params_s = local_typedefs[td_name]
            else:
                continue

            line_no = fdef.start_line + fdef.body[:offset_in_body].count("\n")
            slots, nparams, is_va = c_sig_to_abi_slots(params_s, "win64")

            owners = helper_to_wrappers[fname] if is_db_caller else [fname]
            for owner in owners:
                key = (owner, fname, rva_field, line_no)
                if key in seen_sites:
                    continue
                seen_sites.add(key)
                meths = wrapper_to_methods.get(owner, [])
                is_dis = bool(meths) and all(
                    s.disabled for s in specs if f"{s.class_name}:{s.method_name}" in meths
                )
                has_g, g_offs, g_hlp, has_fdist = analyze_c_guard_for_wrapper(owner, rva_field, all_funcs)
                engine_calls.append(
                    EngineCallSite(
                        platform="win64",
                        wrapper_fn=owner,
                        caller_fn=fname,
                        spec_methods=meths if meths else [owner],
                        rva_name=rva_field,
                        rva_srv=rva_srv,
                        rva_cli=rva_cli,
                        c_typedef_name=td_name,
                        c_ret_type=ret_t,
                        c_params_str=params_s,
                        c_provided_slots=slots,
                        c_param_count=nparams,
                        c_is_varargs=is_va,
                        source_line=line_no,
                        is_direct_bridge=is_db_caller,
                        is_disabled=is_dis,
                        has_reentry_guard=has_g,
                        guard_offsets=g_offs,
                        guard_helpers=g_hlp,
                        has_float_dist_guard=has_fdist,
                    )
                )

    return specs, engine_calls, dict(nofpr_wrappers)


def parse_linux_specs_and_calls(
    lin_c: str,
    defines: Dict[str, int],
    all_funcs: Dict[str, CFuncDef],
) -> Tuple[List[DirectBridgeSpec], List[EngineCallSite], Dict[str, List[str]]]:
    """
    Parse ALL Linux SjDirectSpec arrays + manual registrations + engine calls in Direct-Bridge wrappers.
    """
    clean_keep = strip_c_comments_keep_strings(lin_c)
    specs: List[DirectBridgeSpec] = []
    wrapper_to_methods: Dict[str, List[str]] = collections.defaultdict(list)
    nofpr_wrappers: Dict[str, List[str]] = collections.defaultdict(list)

    # 1. Parse all SjDirectSpec arrays (handle nested { arg_kinds } braces!)
    for m_arr in re.finditer(
        r"static const SjDirectSpec\s+(g_dst_direct_specs\w*)\[\]\s*=\s*\{(.*?)\n\};",
        clean_keep,
        re.S,
    ):
        arr_body = m_arr.group(2)
        # Split top-level { ... } entries
        i = 0
        n = len(arr_body)
        while i < n:
            if arr_body[i] == "{":
                start = i
                depth = 0
                while i < n:
                    if arr_body[i] == "{":
                        depth += 1
                    elif arr_body[i] == "}":
                        depth -= 1
                        if depth == 0:
                            break
                    i += 1
                entry = arr_body[start + 1 : i]
                # Extract class_name, method_name, (void *)native_fn, flags
                m_cm = re.match(r'\s*"([^"]+)"\s*,\s*"([^"]+)"', entry)
                m_fn = re.search(r"\(void\s*\*\)\s*(\w+)", entry)
                if m_cm and m_fn:
                    cls, meth, fn = m_cm.group(1), m_cm.group(2), m_fn.group(1)
                    nofpr = "SJ_DCALL_NOFPRCLOBBER" in entry
                    flags_m = re.search(r"(SJ_DCALL_[^,]+)", entry)
                    flags_str = flags_m.group(1).strip() if flags_m else "0"
                    specs.append(DirectBridgeSpec("linux", cls, meth, fn, flags_str, nofpr))
                    label = f"{cls}:{meth}"
                    wrapper_to_methods[fn].append(label)
                    if nofpr:
                        nofpr_wrappers[fn].append(label)
            i += 1

    # 2. Manual registrations in sj_dst_opt_linux_register_direct / r12 / r28
    manual_extras = [
        ("AnimState", "Show", "sj_dir_anim_show_fast", True),
        ("AnimState", "PlayAnimation", "sj_dir_anim_play_anim_r26", False),
        ("SoundEmitter", "PlaySound", "sj_dir_sound_play_r27", False),
        ("AnimState", "SetRayTestOnBB", "sj_dir_anim_set_ray_test_on_bb", True),
        ("AnimState", "SetAddColour", "sj_dir_anim_set_add_colour5", False),
        ("AnimState", "SetMultColour", "sj_dir_anim_set_mult_colour5", False),
        ("net_ushortarray", "set", "sj_dir_nv_ushortarray_set", False),
        ("net_ushortarray", "set_local", "sj_dir_nv_ushortarray_set_local", False),
        ("Sim", "CreateEntity", "sj_dir_sim_create_entity_r28", False),
    ]
    for cls, meth, fn, nofpr in manual_extras:
        if fn in all_funcs:
            label = f"{cls}:{meth}"
            specs.append(
                DirectBridgeSpec(
                    "linux", cls, meth, fn, "SJ_DCALL_NOFPRCLOBBER" if nofpr else "0", nofpr
                )
            )
            wrapper_to_methods[fn].append(label)
            if nofpr:
                nofpr_wrappers[fn].append(label)

    # Also catch any sj_dir_* wrappers (including k_nv_dir_ctors / k_dir_addcomp_r28_fns)
    for m_arr in re.finditer(r"(k_nv_dir_ctors|k_dir_addcomp_r28_fns)\[[^\]]*\]\s*=\s*\{(.*?)\};", clean_keep, re.S):
        for fn in re.findall(r"\b(sj_\w+)\b", m_arr.group(2)):
            if fn in all_funcs:
                wrapper_to_methods[fn].append(f"Manual:{fn}")

    db_wrappers = set(wrapper_to_methods.keys())
    for fn in all_funcs:
        if fn.startswith("sj_dir_"):
            db_wrappers.add(fn)

    file_typedefs = extract_typedefs_in_text(strip_c_comments_and_strings(lin_c))

    # Build transitive helper map for Direct-Bridge wrappers
    wrapper_closure: Dict[str, Set[str]] = {}
    for w in db_wrappers:
        seen = {w}
        q = collections.deque([w])
        while q:
            cur = q.popleft()
            cf = all_funcs.get(cur)
            if not cf:
                continue
            for mc in re.finditer(r"\b([a-zA-Z_]\w*)\s*\(", cf.body):
                cal = mc.group(1)
                if cal in all_funcs and cal not in seen and not cal.startswith("sj_dir_"):
                    seen.add(cal)
                    q.append(cal)
        wrapper_closure[w] = seen

    helper_to_wrappers: Dict[str, List[str]] = collections.defaultdict(list)
    for w, members in wrapper_closure.items():
        for mem in members:
            helper_to_wrappers[mem].append(w)

    engine_calls: List[EngineCallSite] = []
    seen_sites: Set[Tuple[str, str, str, int]] = set()

    call_re = re.compile(
        r"\(\(\s*(\w+)\s*\)\s*\(\s*g_opt_pie\s*\+\s*(DST_OFF_\w+)\s*\)\)\s*\("
    )
    inline_call_re = re.compile(
        r"\(\(\s*([^()]+?\(\s*\*\s*\)\s*\([^()]*\))\s*\)\s*\(\s*g_opt_pie\s*\+\s*(DST_OFF_\w+)\s*\)\)\s*\("
    )
    # Also catch function-pointer-passed engine targets (e.g. sj_dir_ent_retire_r27
    # passing `(ent_retire_fn)(g_opt_pie + DST_OFF_DB_ENTITY_RETIRE_FN)` to a shared impl helper).
    fnptr_arg_re = re.compile(
        r"(?<!\()\(\s*(\w+)\s*\)\s*\(\s*g_opt_pie\s*\+\s*(DST_OFF_\w+)\s*\)"
    )

    for fname, fdef in all_funcs.items():
        is_db_caller = fname in helper_to_wrappers
        if not is_db_caller:
            continue
        local_typedefs = dict(file_typedefs)
        local_typedefs.update(extract_typedefs_in_text(fdef.body))

        matches = []
        matched_macro_pos: Set[Tuple[int, str]] = set()
        for m in call_re.finditer(fdef.body):
            matches.append((m.start(), m.group(1), m.group(2), None))
            matched_macro_pos.add((m.start(2), m.group(2)))
        for m in inline_call_re.finditer(fdef.body):
            matches.append((m.start(), "<inline>", m.group(2), m.group(1)))
            matched_macro_pos.add((m.start(2), m.group(2)))
        for m in fnptr_arg_re.finditer(fdef.body):
            if (m.start(2), m.group(2)) not in matched_macro_pos and m.group(1) in local_typedefs:
                matches.append((m.start(), m.group(1), m.group(2), None))
                matched_macro_pos.add((m.start(2), m.group(2)))

        for offset_in_body, td_name, rva_macro, inline_sig in matches:
            if rva_macro not in defines:
                continue
            rva_val = defines[rva_macro]
            if inline_sig:
                mi = re.match(r"(.+?)\(\s*\*\s*\)\s*\((.*)\)", inline_sig, re.S)
                ret_t, params_s = (mi.group(1).strip(), mi.group(2).strip()) if mi else ("void", "")
            elif td_name in local_typedefs:
                ret_t, params_s = local_typedefs[td_name]
            else:
                continue

            line_no = fdef.start_line + fdef.body[:offset_in_body].count("\n")
            slots, nparams, is_va = c_sig_to_abi_slots(params_s, "sysv")

            for owner in helper_to_wrappers[fname]:
                key = (owner, fname, rva_macro, line_no)
                if key in seen_sites:
                    continue
                seen_sites.add(key)
                meths = wrapper_to_methods.get(owner, [])
                has_g, g_offs, g_hlp, has_fdist = analyze_c_guard_for_wrapper(owner, rva_macro, all_funcs)
                engine_calls.append(
                    EngineCallSite(
                        platform="linux",
                        wrapper_fn=owner,
                        caller_fn=fname,
                        spec_methods=meths if meths else [owner],
                        rva_name=rva_macro,
                        rva_srv=rva_val,
                        rva_cli=None,
                        c_typedef_name=td_name,
                        c_ret_type=ret_t,
                        c_params_str=params_s,
                        c_provided_slots=slots,
                        c_param_count=nparams,
                        c_is_varargs=is_va,
                        source_line=line_no,
                        is_direct_bridge=True,
                        is_disabled=False,
                        has_reentry_guard=has_g,
                        guard_offsets=g_offs,
                        guard_helpers=g_hlp,
                        has_float_dist_guard=has_fdist,
                    )
                )

    return specs, engine_calls, dict(nofpr_wrappers)


def parse_lua_sinks(
    inject_win64_src: str, inject_linux_src: str
) -> Tuple[Dict[int, str], Dict[int, str], Dict[int, str]]:
    """
    Parse exact Lua C-API RVAs from dst/sj_dst_inject_win64.c & dst/sj_dst_inject.c.
    Returns (win64_cli_sinks, win64_srv_sinks, linux_srv_sinks): dict[rva] -> name
    """
    cli_sinks: Dict[int, str] = {}
    srv_sinks: Dict[int, str] = {}
    lin_sinks: Dict[int, str] = {}

    for m in re.finditer(
        r'\{\s*(0x[0-9a-fA-F]+)\s*,\s*(0x[0-9a-fA-F]+)\s*,\s*\{[^}]+\}\s*,\s*\(void\s*\*\)\s*\w+\s*,\s*"(lua[^"]*)"\s*\}',
        inject_win64_src,
    ):
        cli_sinks[int(m.group(1), 16)] = m.group(3)
        srv_sinks[int(m.group(2), 16)] = m.group(3)

    for m in re.finditer(
        r'\{\s*(0x[0-9a-fA-F]+)\s*,\s*\(void\s*\*\)\s*\w+\s*,\s*"(lua[^"]*)"\s*\}',
        inject_linux_src,
    ):
        lin_sinks[int(m.group(1), 16)] = m.group(2)

    return cli_sinks, srv_sinks, lin_sinks


TIER1_LUA_SINKS = {
    "lua_pcall",
    "lua_call",
    "lua_cpcall",
    "lua_error",
    "luaL_error",
    "luaL_argerror",
    "luaL_typerror",
    "luaL_callmeta",
    "lua_yield",
    "lua_resume",
    "lua_gc",
    "luaD_pcall",
    "luaD_throw",
}


# ---------------------------------------------------------------------------
# Fast Binary Disassembler & Function Boundary Engine (PE64 + ELF64)
# ---------------------------------------------------------------------------
@dataclasses.dataclass
class Insn:
    rva: int
    mn: str
    op: str


class BinaryImage:
    """
    Loaded x86-64 PE64 or ELF64 binary with:
      - Exact function boundaries (PE .pdata + UNW_FLAG_CHAININFO; ELF .eh_frame FDEs)
      - Full objdump disassembly indexed per function & per RVA
      - Whole-binary direct/tail call graph + virtual call sites
      - Component vtable discovery
      - Memoized CFG live-in register/stack-arg solver (Check A)
    """

    def __init__(self, name: str, path: pathlib.Path, is_pe: bool, abi: str):
        self.name = name
        self.path = path
        self.is_pe = is_pe
        self.abi = abi  # 'win64' or 'sysv'
        self.data = path.read_bytes()
        self.img_base: int = 0
        self.sections: Dict[str, Tuple[int, int, int, int]] = {}  # name -> (va, vsize, roff, rsize)
        self.text_va: int = 0
        self.text_end: int = 0

        # Function chunks: sorted list of (chunk_start, chunk_end, root_fn_rva)
        self.chunks: List[Tuple[int, int, int]] = []
        self.chunk_starts: List[int] = []
        self.fn_chunks: Dict[int, List[Tuple[int, int]]] = collections.defaultdict(list)
        self.fn_insns: Dict[int, List[Insn]] = collections.defaultdict(list)
        self.insn_by_rva: Dict[int, Insn] = {}
        self.all_insns_sorted_rva: List[int] = []

        # Call graph
        self.cg_direct: Dict[int, List[Tuple[int, int, str]]] = collections.defaultdict(list)
        self.vcalls: Dict[int, List[Tuple[int, int, str]]] = collections.defaultdict(list)
        self.indirect_calls: Dict[int, List[Tuple[int, str]]] = collections.defaultdict(list)

        # Component vtables (populated by discover_component_vtables)
        self.comp_vtables: List[int] = []
        self.comp_vslot_targets: Dict[int, Set[int]] = collections.defaultdict(set)

        # Sleep-predicate vtables & dispatchers (populated by discover_sleep_predicate_vtables)
        # Devirtualizes TrySleepEntity -> vcall [rax] (slot +0x00) across Win64 Client
        # (global 0x1405faaf0), Win64 Server (0x140564400), and Linux Server (0x57dda8).
        self.sleep_singleton_rvas: List[int] = []
        self.sleep_vtables: List[int] = []
        self.sleep_vslot0_targets: Set[int] = set()
        self.sleep_vcall_fns: Set[int] = set()
        self.sleep_init_fns: Set[int] = set()

        # Symbols (for DLL/SO Check B)
        self.sym_to_rva: Dict[str, int] = {}
        self.rva_to_sym: Dict[int, str] = {}
        self.plt_rva_to_name: Dict[int, str] = {}

        # Live-in cache for Check A
        self._live_in_cache: Dict[int, Set[str]] = {}
        self._live_in_active: Set[int] = set()
        self._external_plt_cache: Dict[int, bool] = {}

        self._parse_headers_and_bounds()
        self._disassemble_all()

    def rva_to_file_off(self, rva: int) -> Optional[int]:
        for _, (va, vs, ro, rs) in self.sections.items():
            if va <= rva < va + min(vs, rs):
                return ro + (rva - va)
        return None

    def read_u64_rva(self, rva: int) -> Optional[int]:
        off = self.rva_to_file_off(rva)
        if off is None or off + 8 > len(self.data):
            return None
        return struct.unpack_from("<Q", self.data, off)[0]

    def _parse_headers_and_bounds(self) -> None:
        d = self.data
        if self.is_pe:
            pe_off = struct.unpack_from("<I", d, 0x3C)[0]
            assert d[pe_off : pe_off + 4] == b"PE\0\0"
            nsec = struct.unpack_from("<H", d, pe_off + 6)[0]
            opt_sz = struct.unpack_from("<H", d, pe_off + 20)[0]
            opt_off = pe_off + 24
            self.img_base = struct.unpack_from("<Q", d, opt_off + 24)[0]
            sec_off = opt_off + opt_sz
            for i in range(nsec):
                o = sec_off + i * 40
                sname = d[o : o + 8].rstrip(b"\0").decode("latin1")
                vsize, va, rsize, roff = struct.unpack_from("<IIII", d, o + 8)
                self.sections[sname] = (va, vsize, roff, rsize)
            tva, tvs, _, trs = self.sections[".text"]
            self.text_va = tva
            self.text_end = tva + max(tvs, trs)

            # Parse .pdata + resolve MSVC UNW_FLAG_CHAININFO recursively!
            if ".pdata" in self.sections:
                pva, pvs, pro, prs = self.sections[".pdata"]
                raw_entries: List[Tuple[int, int, int]] = []
                parent_of: Dict[int, int] = {}
                n_ent = min(pvs, prs) // 12
                for k in range(n_ent):
                    b, e, u = struct.unpack_from("<III", d, pro + k * 12)
                    if b == 0 and e == 0:
                        break
                    raw_entries.append((b, e, u))
                    uoff = self.rva_to_file_off(u)
                    if uoff is not None and uoff + 4 <= len(d):
                        flags = d[uoff] >> 3
                        if flags & 4:  # UNW_FLAG_CHAININFO
                            ncodes = d[uoff + 2]
                            c_off = uoff + 4 + ((ncodes + 1) & ~1) * 2
                            if c_off + 12 <= len(d):
                                pb, _, _ = struct.unpack_from("<III", d, c_off)
                                if pb != b:
                                    parent_of[b] = pb

                def find_root(b: int) -> int:
                    seen: Set[int] = set()
                    cur = b
                    while cur in parent_of and cur not in seen:
                        seen.add(cur)
                        cur = parent_of[cur]
                    return cur

                for b, e, _ in raw_entries:
                    root = find_root(b)
                    self.chunks.append((b, e, root))
                    self.fn_chunks[root].append((b, e))
        else:
            assert d[:4] == b"\x7fELF"
            self.img_base = 0
            e_shoff = struct.unpack_from("<Q", d, 40)[0]
            e_shentsize, e_shnum, e_shstrndx = struct.unpack_from("<HHH", d, 58)
            shstr_off = struct.unpack_from("<Q", d, e_shoff + e_shstrndx * e_shentsize + 24)[0]
            for i in range(e_shnum):
                o = e_shoff + i * e_shentsize
                sh_name, _, _, sh_addr, sh_off, sh_size = struct.unpack_from("<IIQQQQ", d, o)
                end = d.index(b"\0", shstr_off + sh_name)
                sname = d[shstr_off + sh_name : end].decode("latin1")
                self.sections[sname] = (sh_addr, sh_size, sh_off, sh_size)
            tva, tsz, _, _ = self.sections[".text"]
            self.text_va = tva
            self.text_end = tva + tsz

            if ".eh_frame" in self.sections:
                eh_va, eh_sz, eh_off, _ = self.sections[".eh_frame"]

                def uleb(buf: bytes, pos: int) -> Tuple[int, int]:
                    res = shift = 0
                    while True:
                        b = buf[pos]
                        pos += 1
                        res |= (b & 0x7F) << shift
                        if not (b & 0x80):
                            return res, pos
                        shift += 7

                def sleb(buf: bytes, pos: int) -> Tuple[int, int]:
                    res = shift = 0
                    while True:
                        b = buf[pos]
                        pos += 1
                        res |= (b & 0x7F) << shift
                        shift += 7
                        if not (b & 0x80):
                            if b & 0x40:
                                res |= -(1 << shift)
                            return res, pos

                def renc(buf: bytes, pos: int, enc: int, pcrel_va: int) -> Tuple[int, int]:
                    fmt = enc & 0x0F
                    if fmt == 0x0B:
                        v = struct.unpack_from("<i", buf, pos)[0]
                        pos += 4
                    elif fmt == 0x03:
                        v = struct.unpack_from("<I", buf, pos)[0]
                        pos += 4
                    elif fmt == 0x0C:
                        v = struct.unpack_from("<q", buf, pos)[0]
                        pos += 8
                    elif fmt in (0x04, 0x00):
                        v = struct.unpack_from("<Q", buf, pos)[0]
                        pos += 8
                    else:
                        raise ValueError(f"Unsupported .eh_frame encoding {hex(enc)}")
                    if (enc & 0x70) == 0x10:
                        v += pcrel_va
                    return v, pos

                cies: Dict[int, int] = {}
                pos = eh_off
                endp = eh_off + eh_sz
                while pos < endp:
                    ln = struct.unpack_from("<I", d, pos)[0]
                    if ln == 0:
                        break
                    rs = pos
                    pos += 4
                    if ln == 0xFFFFFFFF:
                        ln = struct.unpack_from("<Q", d, pos)[0]
                        pos += 8
                    re_ = pos + ln
                    cid = struct.unpack_from("<I", d, pos)[0]
                    ip = pos
                    pos += 4
                    if cid == 0:
                        ver = d[pos]
                        pos += 1
                        ae = d.index(b"\0", pos)
                        aug = d[pos:ae].decode("latin1")
                        pos = ae + 1
                        _, pos = uleb(d, pos)
                        _, pos = sleb(d, pos)
                        if ver == 1:
                            pos += 1
                        else:
                            _, pos = uleb(d, pos)
                        fe = 0x00
                        if aug.startswith("z"):
                            _, pos = uleb(d, pos)
                            for ch in aug[1:]:
                                if ch == "R":
                                    fe = d[pos]
                                    pos += 1
                                elif ch == "L":
                                    pos += 1
                                elif ch == "P":
                                    pe_ = d[pos]
                                    pos += 1
                                    _, pos = renc(d, pos, pe_, eh_va + (pos - eh_off))
                        cies[rs - eh_off] = fe
                    else:
                        fe = cies.get((ip - eh_off) - cid, 0x1B)
                        pb, pos = renc(d, pos, fe, eh_va + (pos - eh_off))
                        pr, pos = renc(d, pos, fe & 0x0F, 0)
                        if pr > 0:
                            self.chunks.append((pb, pb + pr, pb))
                            self.fn_chunks[pb].append((pb, pb + pr))
                    pos = re_

        self.chunks.sort(key=lambda x: x[0])
        self.chunk_starts = [c[0] for c in self.chunks]

    def load_symbols(self) -> None:
        """Load symbol table for DLL/SO (used by Check B)."""
        nm_cmd = ["x86_64-w64-mingw32-nm", "-n"] if self.is_pe else ["nm", "-n"]
        p = subprocess.run(nm_cmd + [str(self.path)], capture_output=True, text=True, check=True)
        for line in p.stdout.splitlines():
            parts = line.split()
            if len(parts) >= 3 and parts[1] in ("t", "T", "w", "W"):
                try:
                    va = int(parts[0], 16)
                except ValueError:
                    continue
                rva = va - self.img_base
                sym = parts[2]
                self.sym_to_rva[sym] = rva
                if rva not in self.rva_to_sym:
                    self.rva_to_sym[rva] = sym

    def is_external_thunk(self, fn_rva: int, depth: int = 0) -> bool:
        """
        Return True if `fn_rva` is a PLT/IAT/GOT external stub or a thin tail-jump
        wrapper whose target is an external PLT/IAT/GOT symbol outside this binary.
        """
        if fn_rva in self._external_plt_cache:
            return self._external_plt_cache[fn_rva]
        if depth > 4:
            return False
        if fn_rva in self.plt_rva_to_name or not (self.text_va <= fn_rva < self.text_end):
            self._external_plt_cache[fn_rva] = True
            return True
        insns = self.get_function_insns(fn_rva)
        if not insns:
            self._external_plt_cache[fn_rva] = True
            return True
        real_insns = [i for i in insns if i.mn not in ("nop", "endbr64")]
        if real_insns and len(real_insns) <= 4 and real_insns[-1].mn == "jmp":
            op_main = real_insns[-1].op.split("#", 1)[0].strip()
            if "rip" in op_main or "[" in op_main:
                self._external_plt_cache[fn_rva] = True
                return True
            mt = re.match(r"^(?:0x)?([0-9a-f]+)(?:\s|$)", op_main)
            if mt:
                tgt = int(mt.group(1), 16) - self.img_base
                if tgt != fn_rva and self.is_external_thunk(tgt, depth + 1):
                    self._external_plt_cache[fn_rva] = True
                    return True
        self._external_plt_cache[fn_rva] = False
        return False

    def is_component_vcall_fn(self, fn_rva: int) -> bool:
        """
        Return True if `fn_rva` genuinely dispatches virtual calls on `cEntityComponent*`
        (rather than Bullet physics `btDynamicsWorld*` or single-class getters).
        """
        insns = self.get_function_insns(fn_rva)
        if not insns:
            return False
        vcall_slots = {sl for _, sl, _ in self.vcalls.get(fn_rva, ())}
        if not vcall_slots:
            return False
        if not self.is_pe:
            # Linux cEntityComponent: GetTypeId is +0x38, OnParentChanged +0x78,
            # OnEntitySleep +0x70, OnAddedToEntity +0x90.
            # Exclude Bullet btDynamicsWorld (calls +0xb8 or loads [reg+0x40]->[+0x30])
            # and exclude single-class cTransformComponent getter forwarders ([rdi+0x1d8]).
            if 0x38 in vcall_slots:
                return True
            if 0xB8 in vcall_slots or any("[rax+0x30]" in i.op or "[rdi+0x40]" in i.op for i in insns[:30]):
                return False
            if len(insns) <= 12 and any("+0x1d8]" in i.op for i in insns):
                return False
            return bool(vcall_slots & {0x50, 0x70, 0x78, 0x90})
        else:
            # Win64 cEntityComponent: GetTypeId is +0x30, OnParentChanged +0x70, OnEntitySleep +0x48.
            # Exclude Bullet btDynamicsWorld / btCollisionShape callers (which call +0xb0 / +0xa0).
            if vcall_slots & {0xA0, 0xB0}:
                return False
            if 0x70 in vcall_slots and 0x48 in vcall_slots:
                return True
            if 0x30 in vcall_slots and (vcall_slots & {0x48, 0x70, 0x88}):
                return True
            return False

    def rva_to_root_fn(self, rva: int) -> Optional[int]:
        idx = bisect.bisect_right(self.chunk_starts, rva) - 1
        if idx >= 0:
            b, e, root = self.chunks[idx]
            if b <= rva < e:
                return root
        return None

    def _disassemble_all(self) -> None:
        p = subprocess.run(
            ["objdump", "-d", "-M", "intel", "--no-show-raw-insn", str(self.path)],
            capture_output=True,
            text=True,
            check=True,
        )
        img_base = self.img_base
        cur_b = cur_e = cur_root = -1
        re_insn = re.compile(r"^\s*([0-9a-f]+):\s+([a-z0-9._]+)\s*(.*)$")
        re_hdr = re.compile(r"^([0-9a-f]+)\s+<([^>]+)>:")
        re_target = re.compile(r"^(?:0x)?([0-9a-f]+)(?:\s+<([^>]+)>)?$")
        re_vcall = re.compile(r"QWORD PTR \[([a-z0-9]+)(?:\+(0x[0-9a-f]+))?\]")
        # Handle prefixes like `repz ret`, `rex push rbx`, `data16 nop`, `bnd jmp ...`, `notrack jmp ...`
        prefixes = {"repz", "rep", "repne", "rex", "rex.W", "rex.B", "rex.X", "rex.R", "lock", "bnd", "notrack", "data16", "cs", "ds", "es", "fs", "gs", "ss"}

        chunks = self.chunks
        chunk_starts = self.chunk_starts
        fn_insns = self.fn_insns
        insn_by_rva = self.insn_by_rva
        cg_direct = self.cg_direct
        vcalls = self.vcalls
        indirect_calls = self.indirect_calls

        for line in p.stdout.splitlines():
            if not line:
                continue
            if line[0] != " ":
                mh = re_hdr.match(line)
                if mh:
                    hrva = int(mh.group(1), 16) - img_base
                    hname = mh.group(2)
                    if "@plt" in hname:
                        self.plt_rva_to_name[hrva] = hname
                continue
            m = re_insn.match(line)
            if not m:
                continue
            rva = int(m.group(1), 16) - img_base
            mn = m.group(2)
            op = m.group(3)
            # Strip prefix token if present
            if mn in prefixes and op:
                sp = op.split(None, 1)
                mn = sp[0]
                op = sp[1] if len(sp) > 1 else ""
            # Strip trailing objdump `# 0x...` comment into kept op (keep `# 0x...` for rip-rel analysis)
            ins = Insn(rva, mn, op)
            insn_by_rva[rva] = ins

            if not (cur_b <= rva < cur_e):
                idx = bisect.bisect_right(chunk_starts, rva) - 1
                if idx >= 0 and chunks[idx][0] <= rva < chunks[idx][1]:
                    cur_b, cur_e, cur_root = chunks[idx]
                else:
                    cur_b = cur_e = cur_root = -1

            if cur_root != -1:
                fn_insns[cur_root].append(ins)
                if mn in ("call", "jmp") or (mn.startswith("j") and mn != "jmp"):
                    op_main = op.split("#", 1)[0].strip()
                    mt = re_target.match(op_main)
                    if mt:
                        tgt = int(mt.group(1), 16) - img_base
                        if mn == "call":
                            cg_direct[cur_root].append((rva, tgt, "call"))
                        else:
                            # Tail call if target is outside ALL chunks of cur_root!
                            if self.rva_to_root_fn(tgt) != cur_root:
                                if mn == "jmp":
                                    cg_direct[cur_root].append((rva, tgt, "tail_jmp"))
                                elif tgt in self.fn_chunks:
                                    # Conditional tail jump to another function entry
                                    cg_direct[cur_root].append((rva, tgt, "cond_tail"))
                    elif mn in ("call", "jmp"):
                        mv = re_vcall.search(op_main)
                        if mv:
                            base_reg = mv.group(1)
                            slot_off = int(mv.group(2), 16) if mv.group(2) else 0
                            if base_reg != "rip":
                                vcalls[cur_root].append((rva, slot_off, base_reg))
                            else:
                                # RIP-relative indirect call/jmp (IAT/GOT call)
                                indirect_calls[cur_root].append((rva, op))
                        else:
                            indirect_calls[cur_root].append((rva, op))

        self.all_insns_sorted_rva = sorted(insn_by_rva.keys())

    def get_function_insns(self, fn_rva: int) -> List[Insn]:
        """
        Return instructions belonging to `fn_rva`. If `fn_rva` is a leaf function
        not in .pdata/.eh_frame, dynamically recover its CFG instructions!
        """
        if fn_rva in self.fn_insns and self.fn_insns[fn_rva]:
            return self.fn_insns[fn_rva]

        # On-demand leaf function recovery from insn_by_rva
        if fn_rva not in self.insn_by_rva:
            return []
        all_rvas = self.all_insns_sorted_rva
        pos_map = {}  # lazy
        visited_blocks: Set[int] = set()
        insns: Dict[int, Insn] = {}
        queue = collections.deque([fn_rva])
        re_t = re.compile(r"^(?:0x)?([0-9a-f]+)(?:\s|$)")

        while queue and len(insns) < 512:
            cur = queue.popleft()
            if cur in visited_blocks:
                continue
            visited_blocks.add(cur)
            idx = bisect.bisect_left(all_rvas, cur)
            while idx < len(all_rvas):
                r = all_rvas[idx]
                if r != fn_rva and r in self.fn_chunks:
                    break  # hit start of another known function
                ins = self.insn_by_rva[r]
                if ins.mn in ("int3", "ud2"):
                    break
                insns[r] = ins
                if ins.mn in ("ret", "retq"):
                    break
                if ins.mn == "jmp":
                    op_main = ins.op.split("#", 1)[0].strip()
                    mt = re_t.match(op_main)
                    if mt:
                        tgt = int(mt.group(1), 16) - self.img_base
                        # Follow short local jump (within +/- 0x400 and not a known fn entry)
                        if tgt not in self.fn_chunks and abs(tgt - fn_rva) < 0x400:
                            queue.append(tgt)
                    break
                if ins.mn.startswith("j"):
                    op_main = ins.op.split("#", 1)[0].strip()
                    mt = re_t.match(op_main)
                    if mt:
                        tgt = int(mt.group(1), 16) - self.img_base
                        if tgt not in self.fn_chunks and abs(tgt - fn_rva) < 0x800:
                            queue.append(tgt)
                idx += 1
                if len(insns) >= 512:
                    break

        res = [insns[r] for r in sorted(insns.keys())]
        # Also populate cg_direct for this recovered leaf function!
        if res and fn_rva not in self.cg_direct:
            ins_rvas = set(insns.keys())
            for ins in res:
                if ins.mn in ("call", "jmp"):
                    op_main = ins.op.split("#", 1)[0].strip()
                    mt = re_t.match(op_main)
                    if mt:
                        tgt = int(mt.group(1), 16) - self.img_base
                        if ins.mn == "call":
                            self.cg_direct[fn_rva].append((ins.rva, tgt, "call"))
                        elif tgt not in ins_rvas:
                            self.cg_direct[fn_rva].append((ins.rva, tgt, "tail_jmp"))
        self.fn_insns[fn_rva] = res
        return res

    def discover_component_vtables(
        self,
        win64_anchors: Optional[Tuple[int, int, int]] = None,
    ) -> None:
        """
        Discover all concrete cEntityComponent vtables automatically:
          - Win64: scan .rdata for vtables whose slot +0x80 == comp_getnet_null or comp_getnet_this
                   (anchors = (vtbl_comp_transform, comp_getnet_null, comp_getnet_this))
          - Linux: scan .rela.dyn R_X86_64_RELATIVE entries matching cEntityComponent base noops
        """
        if self.is_pe and win64_anchors:
            vtbl_tr, getnet_null, getnet_this = win64_anchors
            rva, rvs, rro, rrs = self.sections[".rdata"]
            # Find slot offset of GetNetworkComponent on vtbl_tr
            gn_off = None
            for s in range(0, 0x100, 8):
                q = self.read_u64_rva(vtbl_tr + s)
                if q is not None and (q - self.img_base) in (getnet_null, getnet_this):
                    gn_off = s
                    break
            if gn_off is None:
                return
            lim = min(rvs, rrs) - 0xA0
            vtbls: List[int] = []
            for off in range(0, lim, 8):
                q = struct.unpack_from("<Q", self.data, rro + off)[0] - self.img_base
                if q in (getnet_null, getnet_this):
                    vbase = rva + off - gn_off
                    if vbase < rva:
                        continue
                    ok = True
                    for s in range(0, gn_off + 8, 8):
                        pv = self.read_u64_rva(vbase + s)
                        if pv is None or not (self.text_va <= pv - self.img_base < self.text_end):
                            ok = False
                            break
                    if ok:
                        vtbls.append(vbase)
            self.comp_vtables = vtbls
            for vb in vtbls:
                for s in range(0, 0xB0, 8):
                    pv = self.read_u64_rva(vb + s)
                    if pv is not None:
                        tgt = pv - self.img_base
                        if self.text_va <= tgt < self.text_end:
                            self.comp_vslot_targets[s].add(tgt)
        elif not self.is_pe and ".rela.dyn" in self.sections:
            _, rsz, roff, _ = self.sections[".rela.dyn"]
            rel_map: Dict[int, int] = {}
            for pos in range(roff, roff + rsz, 24):
                r_offset, r_info, r_addend = struct.unpack_from("<QQq", self.data, pos)
                if (r_info & 0xFFFFFFFF) == 8:  # R_X86_64_RELATIVE
                    rel_map[r_offset] = r_addend
            cands: Set[int] = set()
            for addr, val in rel_map.items():
                if val == 0x6EA10:
                    cands.add(addr - 0x78)
                elif val == 0x6EA00:
                    cands.add(addr - 0x70)
                elif val == 0x6EA20:
                    cands.add(addr - 0x80)
                elif val == 0x6EA40:
                    cands.add(addr - 0x88)
            vtbls = [
                vb
                for vb in sorted(cands)
                if all(
                    self.text_va <= rel_map.get(vb + s, 0) < self.text_end
                    for s in range(0, 0x90, 8)
                )
            ]
            self.comp_vtables = vtbls
            for vb in vtbls:
                for s in range(0, 0xB0, 8):
                    tgt = rel_map.get(vb + s, 0)
                    if self.text_va <= tgt < self.text_end:
                        self.comp_vslot_targets[s].add(tgt)

    def discover_sleep_predicate_vtables(self) -> None:
        """
        Automatically discover the global sleep-predicate singleton (e.g. Win64 Client
        0x1405faaf0, Win64 Server 0x140564400, Linux Server 0x57dda8), its three embedded
        sleep-predicate vtables (Host/Server +0x08, Client +0x28, Offline +0x48), their
        slot +0x00 targets (`operator()` -> `SetEntitySleeping` -> `cEntity::SetSleeping` ->
        `Sim::CallLua("OnEntityWake"/"OnEntitySleep")`), and all sleep-predicate vcall
        dispatchers (including recursive `TrySleepEntity` entity-tree visitors).
        """
        rel_map: Dict[int, int] = {}
        if not self.is_pe and ".rela.dyn" in self.sections:
            _, rsz, roff, _ = self.sections[".rela.dyn"]
            for pos in range(roff, roff + rsz, 24):
                r_offset, r_info, r_addend = struct.unpack_from("<QQq", self.data, pos)
                if (r_info & 0xFFFFFFFF) == 8:  # R_X86_64_RELATIVE
                    rel_map[r_offset] = r_addend

        def read_vslot0(vtbl_rva: int) -> Optional[int]:
            if self.is_pe:
                pv = self.read_u64_rva(vtbl_rva)
                if pv is None:
                    return None
                tgt = pv - self.img_base
                return tgt if self.text_va <= tgt < self.text_end else None
            tgt = rel_map.get(vtbl_rva, 0)
            return tgt if self.text_va <= tgt < self.text_end else None

        # Step 1: Identify small self-recursive slot-0 vcall visitors (`TrySleepEntity`),
        # which call `QWORD PTR [rax]` (slot +0x00) and recurse over `entity->mChildren`.
        cand_visitors: List[int] = []
        for fn, vcs in self.vcalls.items():
            if {sl for _, sl, _ in vcs} != {0}:
                continue
            callees = {t for _, t, _ in self.cg_direct.get(fn, ())}
            if callees != {fn}:
                continue
            insns = self.get_function_insns(fn)
            if len(insns) <= 45:
                cand_visitors.append(fn)

        if not cand_visitors:
            return

        re_rip_comment = re.compile(r"#\s*(?:0x)?([0-9a-fA-F]+)\b")
        re_call_tgt = re.compile(r"^(?:0x)?([0-9a-f]+)(?:\s|$)")
        re_store_off = re.compile(r"QWORD PTR \[([a-z0-9]+)([+-]0x[0-9a-fA-F]+)\],\s*([a-z0-9]+)")

        # Step 2: Inspect callers of candidate visitors for the 3-way embedded sleep-predicate
        # selector ([singleton+0x8], [singleton+0x28], [singleton+0x48]) + InitSleepPredicate call.
        confirmed_visitors: Set[int] = set()
        singleton_rvas: Set[int] = set()
        init_fns: Set[int] = set()

        for vis in cand_visitors:
            for caller, edges in self.cg_direct.items():
                if caller == vis:
                    continue
                call_sites = [r for r, t, _ in edges if t == vis]
                if not call_sites:
                    continue
                c_ins = self.get_function_insns(caller)
                for cr in call_sites:
                    idx = next((i for i, x in enumerate(c_ins) if x.rva == cr), -1)
                    if idx < 0:
                        continue
                    win = c_ins[max(0, idx - 35) : idx]
                    sel_indices = [
                        i
                        for i, w in enumerate(win)
                        if w.mn == "lea" and any(o in w.op for o in ("+0x8]", "+0x28]", "+0x48]"))
                    ]
                    sel_offs = {
                        o
                        for i in sel_indices
                        for o in ("+0x8]", "+0x28]", "+0x48]")
                        if o in win[i].op
                    }
                    if len(sel_offs) != 3:
                        continue
                    confirmed_visitors.add(vis)
                    first_sel = min(sel_indices)
                    last_sel = max(sel_indices)
                    # Singleton load immediately precedes the +0x8/+0x28/+0x48 selection
                    for w in win[max(0, first_sel - 8) : last_sel + 1]:
                        if w.mn == "mov" and "[rip+" in w.op:
                            mc = re_rip_comment.search(w.op)
                            if mc:
                                singleton_rvas.add(int(mc.group(1), 16) - self.img_base)
                    # InitSleepPredicate is a small leaf called strictly after the 3-way selector
                    for w in win[last_sel + 1 :]:
                        if w.mn == "call":
                            om = w.op.split("#", 1)[0].strip()
                            mt = re_call_tgt.match(om)
                            if mt:
                                tgt = int(mt.group(1), 16) - self.img_base
                                if self.text_va <= tgt < self.text_end and len(self.get_function_insns(tgt)) <= 12:
                                    init_fns.add(tgt)

        if not singleton_rvas:
            return

        # Step 3: Find the singleton constructor writing to `singleton_rva` and storing 3
        # RIP-relative vtables at consecutive +0x20-spaced offsets (o, o+0x20, o+0x40).
        vtbls_set: Set[int] = set()
        targets_set: Set[int] = set()
        for fn, insns in self.fn_insns.items():
            writes_singleton = False
            for ins in insns:
                if ins.mn == "mov" and ins.op.startswith("QWORD PTR [rip"):
                    mc = re_rip_comment.search(ins.op)
                    if mc and (int(mc.group(1), 16) - self.img_base) in singleton_rvas:
                        writes_singleton = True
                        break
            if not writes_singleton:
                continue

            reg_val: Dict[str, int] = {}
            by_base: Dict[str, Dict[int, int]] = collections.defaultdict(dict)
            for ins in insns[:120]:
                if ins.mn == "lea" and "[rip+" in ins.op:
                    dst = ins.op.split(",", 1)[0].strip()
                    mc = re_rip_comment.search(ins.op)
                    if mc:
                        reg_val[dst] = int(mc.group(1), 16) - self.img_base
                    else:
                        reg_val.pop(dst, None)
                    continue
                if ins.mn == "mov":
                    ms = re_store_off.match(ins.op)
                    if ms and ms.group(3) in reg_val:
                        base_r = ms.group(1)
                        off = int(ms.group(2), 16)
                        vrva = reg_val[ms.group(3)]
                        if read_vslot0(vrva) is not None:
                            by_base[base_r][off] = vrva
                        continue
                # Invalidate reg_val if destination register is overwritten by another instruction
                if ins.op:
                    dst = ins.op.split(",", 1)[0].strip()
                    if dst in reg_val and "[" not in dst:
                        reg_val.pop(dst, None)
                if ins.mn == "call":
                    reg_val.clear()

            for omap in by_base.values():
                for o in sorted(omap):
                    if (o + 0x20) in omap and (o + 0x40) in omap:
                        for oo in (o, o + 0x20, o + 0x40):
                            vrva = omap[oo]
                            tgt = read_vslot0(vrva)
                            if tgt is not None:
                                vtbls_set.add(vrva)
                                targets_set.add(tgt)

        if not targets_set:
            return

        # Step 4: Collect all sleep-predicate slot-0 vcall dispatchers:
        #   (a) Confirmed recursive `TrySleepEntity` visitors,
        #   (b) Direct callers of `InitSleepPredicate` that execute a slot-0 vcall directly
        #       (or load slot-0 via `mov reg, QWORD PTR [reg]` and tail-jump `jmp reg`), and
        #   (c) Direct callees invoked immediately after `InitSleepPredicate` whose vcalls
        #       exclusively target slot +0x00 (e.g. spatial-grid sleep visitors).
        dispatchers: Set[int] = set(confirmed_visitors)
        for fn, edges in self.cg_direct.items():
            init_call_rvas = [r for r, t, _ in edges if t in init_fns]
            if not init_call_rvas:
                continue
            if any(sl == 0 for _, sl, _ in self.vcalls.get(fn, ())):
                dispatchers.add(fn)
            elif fn in self.indirect_calls:
                f_ins = self.get_function_insns(fn)
                for irva, iop in self.indirect_calls[fn]:
                    if any(0 < irva - cr < 0x40 for cr in init_call_rvas):
                        # e.g. Linux 0xc3c20: `mov rax, QWORD PTR [rax]; ... jmp rax`
                        if any(
                            cr < w.rva < irva and w.mn == "mov" and f"{iop},QWORD PTR [{iop}]" in w.op
                            for cr in init_call_rvas
                            for w in f_ins
                        ):
                            dispatchers.add(fn)
            for cr in init_call_rvas:
                for r2, t2, _ in edges:
                    if 0 < r2 - cr < 0x80 and t2 not in init_fns:
                        v2 = self.vcalls.get(t2, ())
                        if v2 and {sl for _, sl, _ in v2} == {0}:
                            dispatchers.add(t2)

        self.sleep_singleton_rvas = sorted(singleton_rvas)
        self.sleep_vtables = sorted(vtbls_set)
        self.sleep_vslot0_targets = targets_set
        self.sleep_vcall_fns = dispatchers
        self.sleep_init_fns = init_fns


# ---------------------------------------------------------------------------
# x86-64 Register Canonicalization & Instruction Use/Def Analyzer (Check A)
# ---------------------------------------------------------------------------
REG_CANON: Dict[str, str] = {}
for _r64, _alts in [
    ("rax", ("rax", "eax", "ax", "al", "ah")),
    ("rbx", ("rbx", "ebx", "bx", "bl", "bh")),
    ("rcx", ("rcx", "ecx", "cx", "cl", "ch")),
    ("rdx", ("rdx", "edx", "dx", "dl", "dh")),
    ("rsi", ("rsi", "esi", "si", "sil")),
    ("rdi", ("rdi", "edi", "di", "dil")),
    ("rbp", ("rbp", "ebp", "bp", "bpl")),
    ("rsp", ("rsp", "esp", "sp", "spl")),
    ("r8", ("r8", "r8d", "r8w", "r8b")),
    ("r9", ("r9", "r9d", "r9w", "r9b")),
    ("r10", ("r10", "r10d", "r10w", "r10b")),
    ("r11", ("r11", "r11d", "r11w", "r11b")),
    ("r12", ("r12", "r12d", "r12w", "r12b")),
    ("r13", ("r13", "r13d", "r13w", "r13b")),
    ("r14", ("r14", "r14d", "r14w", "r14b")),
    ("r15", ("r15", "r15d", "r15w", "r15b")),
]:
    for _a in _alts:
        REG_CANON[_a] = _r64
for _i in range(16):
    REG_CANON[f"xmm{_i}"] = f"xmm{_i}"
    REG_CANON[f"ymm{_i}"] = f"xmm{_i}"
    REG_CANON[f"zmm{_i}"] = f"xmm{_i}"

WIN64_ARG_REGS = {"rcx", "rdx", "r8", "r9", "xmm0", "xmm1", "xmm2", "xmm3"}
WIN64_CALLER_SAVED = {
    "rax", "rcx", "rdx", "r8", "r9", "r10", "r11",
    "xmm0", "xmm1", "xmm2", "xmm3", "xmm4", "xmm5",
}
SYSV_ARG_REGS = {
    "rdi", "rsi", "rdx", "rcx", "r8", "r9",
    "xmm0", "xmm1", "xmm2", "xmm3", "xmm4", "xmm5", "xmm6", "xmm7",
}
SYSV_CALLER_SAVED = {
    "rax", "rdi", "rsi", "rdx", "rcx", "r8", "r9", "r10", "r11",
    "xmm0", "xmm1", "xmm2", "xmm3", "xmm4", "xmm5", "xmm6", "xmm7",
    "xmm8", "xmm9", "xmm10", "xmm11", "xmm12", "xmm13", "xmm14", "xmm15",
}

RE_REG_TOKEN = re.compile(r"\b([a-z][a-z0-9]{1,4})\b")
RE_MEM_EXPR = re.compile(r"\[([^\]]+)\]")


def extract_mem_regs(op: str) -> Set[str]:
    regs: Set[str] = set()
    for m in RE_MEM_EXPR.finditer(op):
        for rt in RE_REG_TOKEN.findall(m.group(1)):
            c = REG_CANON.get(rt)
            if c:
                regs.add(c)
    return regs


def resolve_stack_slot(op: str, rsp_delta: Optional[int], rbp_delta: Optional[int], abi: str) -> Optional[str]:
    """
    If operand `op` accesses `[rsp+disp]` or `[rbp+disp]` (without an index register),
    map to canonical entry-relative stack argument slot `stack+0xNN` if it falls in
    the incoming stack-argument area:
      - Win64: entry_off >= 0x28 and entry_off < 0x100
      - SysV:  entry_off >= 0x08 and entry_off < 0x100
    (Win64 home space 0x08..0x20 is callee-owned scratch, NOT incoming stack args!)
    """
    m = RE_MEM_EXPR.search(op)
    if not m:
        return None
    expr = m.group(1).replace(" ", "")
    # Reject indexed addressing like [rsp+rax*8+0x28]
    if "*" in expr:
        return None
    base = None
    disp = 0
    m2 = re.fullmatch(r"(rsp|rbp)([+-]0x[0-9a-fA-F]+|[+-]\d+)?", expr)
    if not m2:
        return None
    base = m2.group(1)
    if m2.group(2):
        disp = int(m2.group(2), 0)
    delta = rsp_delta if base == "rsp" else rbp_delta
    if delta is None:
        return None
    entry_off = delta + disp
    min_arg_off = 0x28 if abi == "win64" else 0x08
    if min_arg_off <= entry_off < 0x100:
        # Align to 8-byte stack slot boundary (e.g. +0x28, +0x30, +0x38)
        slot_base = entry_off & ~7
        return f"stack+0x{slot_base:x}"
    return None


def split_operands(op_str: str) -> List[str]:
    op_clean = op_str.split("#", 1)[0].strip()
    if not op_clean:
        return []
    parts: List[str] = []
    cur: List[str] = []
    depth = 0
    for ch in op_clean:
        if ch == "[":
            depth += 1
            cur.append(ch)
        elif ch == "]":
            depth -= 1
            cur.append(ch)
        elif ch == "," and depth == 0:
            parts.append("".join(cur).strip())
            cur = []
        else:
            cur.append(ch)
    if cur:
        parts.append("".join(cur).strip())
    return parts


# Pure-overwrite destination mnemonics (op0 is ONLY defined, not read)
PURE_DEF_MNEMONICS = {
    "mov", "movzx", "movsx", "movsxd", "movabs", "lea", "pop",
    "movaps", "movups", "movdqa", "movdqu", "movapd", "movupd",
    "movq", "movd", "movss", "movsd", "movlps", "movhps", "movlpd", "movhpd",
    "movddup", "movsldup", "movshdup", "lddqu",
    "vmovaps", "vmovups", "vmovdqa", "vmovdqu", "vmovapd", "vmovupd",
    "vmovq", "vmovd", "vmovss", "vmovsd",
    # Scalar/vector conversions: semantically define destination scalar in ABI liveness
    "cvtsi2ss", "cvtsi2sd", "cvtss2sd", "cvtsd2ss",
    "cvtss2si", "cvtsd2si", "cvttss2si", "cvttsd2si",
    "cvtdq2ps", "cvtdq2pd", "cvtps2dq", "cvtpd2dq", "cvttps2dq", "cvttpd2dq",
    "cvtps2pd", "cvtpd2ps",
    "vcvtsi2ss", "vcvtsi2sd", "vcvtss2sd", "vcvtsd2ss",
    "vcvtss2si", "vcvtsd2si", "vcvttss2si", "vcvttsd2si",
    # Setcc / bit-scan / popcnt / lzcnt / tzcnt / movmsk
    "bsf", "bsr", "tzcnt", "lzcnt", "popcnt",
    "movmskps", "movmskpd", "pmovmskb", "vmovmskps", "vmovmskpd",
    "sqrtss", "sqrtsd", "rsqrtss", "rcpss", "roundss", "roundsd",
    "pshufd", "pshuflw", "pshufhw", "pshufb", "shufps", "shufpd",
}

# Read-only mnemonics (neither operand is written)
READ_ONLY_MNEMONICS = {
    "cmp", "test", "ucomiss", "ucomisd", "comiss", "comisd",
    "vucomiss", "vucomisd", "vcomiss", "vcomisd", "bt", "ptest", "vptest",
}

# Zeroing idioms when op0 == op1
ZERO_IDIOM_MNEMONICS = {
    "xor", "sub", "pxor", "xorps", "xorpd", "psubb", "psubw", "psubd", "psubq",
}


def compute_live_in(bin_img: BinaryImage, fn_rva: int, depth: int = 0) -> Set[str]:
    """
    True CFG-based backward dataflow live-in analysis for ABI input registers
    and incoming stack argument slots of `fn_rva`.
    """
    res, _ = _compute_live_in_impl(bin_img, fn_rva, depth)
    return res


def _compute_live_in_impl(
    bin_img: BinaryImage, fn_rva: int, depth: int = 0
) -> Tuple[Set[str], bool]:
    """Returns (live_in_set, was_truncated_by_cycle_or_depth)."""
    if fn_rva in bin_img._live_in_cache:
        return bin_img._live_in_cache[fn_rva], False
    if fn_rva in bin_img._live_in_active or depth > 6:
        return set(), True

    insns = bin_img.get_function_insns(fn_rva)
    if not insns:
        return set(), False

    bin_img._live_in_active.add(fn_rva)
    truncated = False
    try:
        abi = bin_img.abi
        arg_regs = WIN64_ARG_REGS if abi == "win64" else SYSV_ARG_REGS
        caller_saved = WIN64_CALLER_SAVED if abi == "win64" else SYSV_CALLER_SAVED
        rva_to_idx = {ins.rva: idx for idx, ins in enumerate(insns)}
        n = len(insns)
        re_t = re.compile(r"^(?:0x)?([0-9a-f]+)(?:\s|$)")

        # 1. Partition into basic blocks
        leaders: Set[int] = {0}
        for idx, ins in enumerate(insns):
            if ins.mn in ("ret", "retq", "int3", "ud2"):
                if idx + 1 < n:
                    leaders.add(idx + 1)
            elif ins.mn == "jmp" or ins.mn.startswith("j"):
                op_main = ins.op.split("#", 1)[0].strip()
                mt = re_t.match(op_main)
                if mt:
                    tgt = int(mt.group(1), 16) - bin_img.img_base
                    if tgt in rva_to_idx:
                        leaders.add(rva_to_idx[tgt])
                if idx + 1 < n:
                    leaders.add(idx + 1)
        sorted_leaders = sorted(leaders)
        leader_to_bid = {l: b for b, l in enumerate(sorted_leaders)}
        blocks: List[Tuple[int, int]] = []
        for b, l in enumerate(sorted_leaders):
            end = sorted_leaders[b + 1] if b + 1 < len(sorted_leaders) else n
            blocks.append((l, end))

        num_b = len(blocks)
        succs: List[List[int]] = [[] for _ in range(num_b)]
        tail_targets: Dict[int, int] = {}  # bid -> external tail target rva

        for b, (s, e) in enumerate(blocks):
            last = insns[e - 1]
            if last.mn in ("ret", "retq", "int3", "ud2"):
                continue
            elif last.mn == "jmp":
                op_main = last.op.split("#", 1)[0].strip()
                mt = re_t.match(op_main)
                if mt:
                    tgt = int(mt.group(1), 16) - bin_img.img_base
                    if tgt in rva_to_idx:
                        succs[b].append(leader_to_bid[rva_to_idx[tgt]])
                    elif bin_img.text_va <= tgt < bin_img.text_end:
                        tail_targets[b] = tgt
            elif last.mn.startswith("j"):
                op_main = last.op.split("#", 1)[0].strip()
                mt = re_t.match(op_main)
                if mt:
                    tgt = int(mt.group(1), 16) - bin_img.img_base
                    if tgt in rva_to_idx:
                        succs[b].append(leader_to_bid[rva_to_idx[tgt]])
                    elif tgt in bin_img.fn_chunks:
                        tail_targets[b] = tgt
                if b + 1 < num_b:
                    succs[b].append(b + 1)
            else:
                if b + 1 < num_b:
                    succs[b].append(b + 1)

        # 2. Forward propagation of (rsp_delta, rbp_delta) per basic block entry
        #    Note: at function entry (bid 0), rsp_delta = 0, rbp_delta = None
        blk_rsp: List[Optional[int]] = [None] * num_b
        blk_rbp: List[Optional[int]] = [None] * num_b
        blk_rsp[0] = 0
        work = collections.deque([0])
        visited_sp: Set[int] = set()

        while work:
            b = work.popleft()
            if b in visited_sp:
                continue
            visited_sp.add(b)
            rsp_d = blk_rsp[b]
            rbp_d = blk_rbp[b]
            s, e = blocks[b]
            for idx in range(s, e):
                ins = insns[idx]
                ops = split_operands(ins.op)
                if ins.mn == "push":
                    if rsp_d is not None:
                        rsp_d -= 8
                elif ins.mn == "pop":
                    if ops and ops[0] == "rbp":
                        rbp_d = None
                    if rsp_d is not None:
                        rsp_d += 8
                elif ins.mn == "sub" and len(ops) == 2 and ops[0] == "rsp":
                    try:
                        rsp_d = rsp_d - int(ops[1], 0) if rsp_d is not None else None
                    except ValueError:
                        rsp_d = None
                elif ins.mn == "add" and len(ops) == 2 and ops[0] == "rsp":
                    try:
                        rsp_d = rsp_d + int(ops[1], 0) if rsp_d is not None else None
                    except ValueError:
                        rsp_d = None
                elif ins.mn == "mov" and len(ops) == 2 and ops[0] == "rbp" and ops[1] == "rsp":
                    rbp_d = rsp_d
                elif ins.mn == "lea" and len(ops) == 2 and ops[0] == "rbp":
                    m_lea = re.search(r"\[rsp([+-]0x[0-9a-fA-F]+|[+-]\d+)?\]", ops[1].replace(" ", ""))
                    if m_lea and rsp_d is not None:
                        d_off = int(m_lea.group(1), 0) if m_lea.group(1) else 0
                        rbp_d = rsp_d + d_off
                elif ins.mn == "lea" and len(ops) == 2 and ops[0] == "rsp":
                    m_lea = re.search(r"\[(rsp|rbp)([+-]0x[0-9a-fA-F]+|[+-]\d+)?\]", ops[1].replace(" ", ""))
                    if m_lea:
                        base_d = rsp_d if m_lea.group(1) == "rsp" else rbp_d
                        if base_d is not None:
                            d_off = int(m_lea.group(2), 0) if m_lea.group(2) else 0
                            rsp_d = base_d + d_off
                elif ins.mn == "and" and len(ops) == 2 and ops[0] == "rsp":
                    # Stack alignment: rsp_d is no longer exact, but rbp_d remains exact!
                    rsp_d = None
                elif ins.mn == "leave":
                    if rbp_d is not None:
                        rsp_d = rbp_d + 8
                    rbp_d = None
            for nb in succs[b]:
                if blk_rsp[nb] is None and rsp_d is not None:
                    blk_rsp[nb] = rsp_d
                if blk_rbp[nb] is None and rbp_d is not None:
                    blk_rbp[nb] = rbp_d
                if nb not in visited_sp:
                    work.append(nb)

        # Detect SysV GCC varargs XMM spill block (`test al, al; je ...` followed by `movaps [rbp-...], xmm0..7`)
        varargs_xmm_skip: Set[int] = set()
        if abi == "sysv":
            for b, (s, e) in enumerate(blocks):
                xmms_stored = set()
                for idx in range(s, e):
                    ins = insns[idx]
                    if ins.mn in ("movaps", "movups") and "[" in ins.op:
                        ops = split_operands(ins.op)
                        if len(ops) == 2 and ops[1].startswith("xmm"):
                            xmms_stored.add(ops[1])
                if len(xmms_stored) >= 6:
                    varargs_xmm_skip.add(b)

        # 3. Compute per-block (use_b, def_b) over ABI arg regs & stack arg slots
        use_b: List[Set[str]] = [set() for _ in range(num_b)]
        def_b: List[Set[str]] = [set() for _ in range(num_b)]

        # Track whether Win64 home-space slots [rsp_entry+0x08..0x20] were read
        # (to avoid counting dead MSVC shadow spills; though in /O2 MSVC almost never dead-spills)
        for b, (s, e) in enumerate(blocks):
            ub = use_b[b]
            db = def_b[b]
            rsp_d = blk_rsp[b]
            rbp_d = blk_rbp[b]

            def add_use(sym: str) -> None:
                if sym not in db:
                    ub.add(sym)

            def add_def(sym: str) -> None:
                db.add(sym)

            for idx in range(s, e):
                ins = insns[idx]
                mn = ins.mn
                ops = split_operands(ins.op)

                # Update local rsp_d / rbp_d in sync
                cur_rsp_d = rsp_d
                cur_rbp_d = rbp_d
                if mn == "push":
                    if ops:
                        c = REG_CANON.get(ops[0])
                        if c in arg_regs:
                            add_use(c)
                        elif "[" in ops[0]:
                            for mr in extract_mem_regs(ops[0]):
                                if mr in arg_regs:
                                    add_use(mr)
                            sl = resolve_stack_slot(ops[0], cur_rsp_d, cur_rbp_d, abi)
                            if sl:
                                add_use(sl)
                    if rsp_d is not None:
                        rsp_d -= 8
                    continue
                elif mn == "pop":
                    if ops:
                        c = REG_CANON.get(ops[0])
                        if c in arg_regs:
                            add_def(c)
                        if ops[0] == "rbp":
                            rbp_d = None
                    if rsp_d is not None:
                        rsp_d += 8
                    continue

                if mn == "sub" and len(ops) == 2 and ops[0] == "rsp":
                    try:
                        rsp_d = rsp_d - int(ops[1], 0) if rsp_d is not None else None
                    except ValueError:
                        rsp_d = None
                    continue
                elif mn == "add" and len(ops) == 2 and ops[0] == "rsp":
                    try:
                        rsp_d = rsp_d + int(ops[1], 0) if rsp_d is not None else None
                    except ValueError:
                        rsp_d = None
                    continue
                elif mn == "mov" and len(ops) == 2 and ops[0] == "rbp" and ops[1] == "rsp":
                    rbp_d = rsp_d
                    continue
                elif mn == "lea" and len(ops) == 2 and ops[0] == "rbp":
                    m_lea = re.search(r"\[rsp([+-]0x[0-9a-fA-F]+|[+-]\d+)?\]", ops[1].replace(" ", ""))
                    if m_lea and rsp_d is not None:
                        d_off = int(m_lea.group(1), 0) if m_lea.group(1) else 0
                        rbp_d = rsp_d + d_off
                    continue
                elif mn == "and" and len(ops) == 2 and ops[0] == "rsp":
                    rsp_d = None
                    continue
                elif mn == "leave":
                    if rbp_d is not None:
                        rsp_d = rbp_d + 8
                    rbp_d = None
                    continue

                if mn in ("nop", "endbr64", "ret", "retq", "int3", "ud2", "cltd", "cdq", "cqo", "cdqe", "cwde", "cltq"):
                    continue

                # Handle call instructions
                if mn == "call":
                    op_main = ins.op.split("#", 1)[0].strip()
                    mt = re_t.match(op_main)
                    if mt:
                        tgt = int(mt.group(1), 16) - bin_img.img_base
                        if tgt in bin_img.plt_rva_to_name or (not bin_img.is_pe and tgt < bin_img.text_va):
                            # External PLT call inside function: check symbol name in op or plt map
                            pname = bin_img.plt_rva_to_name.get(tgt, ins.op)
                            if "pthread_mutex_" in pname or "free@" in pname or "strlen@" in pname:
                                add_use("rdi")
                        elif bin_img.text_va <= tgt < bin_img.text_end:
                            callee_in, _ = _compute_live_in_impl(bin_img, tgt, depth + 1)
                            for r in callee_in:
                                if r in arg_regs:
                                    add_use(r)
                    else:
                        # Indirect call: reads address register(s)
                        for mr in extract_mem_regs(op_main):
                            if mr in arg_regs:
                                add_use(mr)
                        c = REG_CANON.get(op_main)
                        if c in arg_regs:
                            add_use(c)
                    # Kill all caller-saved registers
                    for r in caller_saved:
                        if r in arg_regs:
                            add_def(r)
                    continue

                # Skip jumps (except indirect jump register read)
                if mn == "jmp" or mn.startswith("j"):
                    op_main = ins.op.split("#", 1)[0].strip()
                    if not re_t.match(op_main):
                        for mr in extract_mem_regs(op_main):
                            if mr in arg_regs:
                                add_use(mr)
                        c = REG_CANON.get(op_main)
                        if c in arg_regs:
                            add_use(c)
                    continue

                if not ops:
                    continue

                # Skip SysV varargs XMM prologue spill block
                if b in varargs_xmm_skip and mn in ("movaps", "movups"):
                    continue

                # Zeroing idioms: xor r, r / pxor xmm, xmm / vxorps xmm, xmm, xmm
                if mn in ZERO_IDIOM_MNEMONICS and len(ops) == 2 and ops[0] == ops[1]:
                    c = REG_CANON.get(ops[0])
                    if c in arg_regs:
                        add_def(c)
                    continue
                if mn in ("vxorps", "vxorpd", "vpxor") and len(ops) == 3 and ops[1] == ops[2]:
                    c = REG_CANON.get(ops[0])
                    if c in arg_regs:
                        add_def(c)
                    continue

                # setcc r8
                if mn.startswith("set") and len(ops) == 1:
                    c = REG_CANON.get(ops[0])
                    if c in arg_regs:
                        add_def(c)
                    elif "[" in ops[0]:
                        for mr in extract_mem_regs(ops[0]):
                            if mr in arg_regs:
                                add_use(mr)
                    continue

                # String instructions (rep movs/stos/scas)
                if mn.startswith(("movs", "stos", "scas", "cmps")) and not ops:
                    if abi == "sysv":
                        add_use("rdi")
                        if mn.startswith(("movs", "cmps")):
                            add_use("rsi")
                        if "rep" in ins.op:
                            add_use("rcx")
                    continue

                # Special implicit-register instructions: shl/shr/sar/rol/ror with cl
                if mn in ("shl", "shr", "sar", "sal", "rol", "ror", "shld", "shrd"):
                    for opi in ops[1:]:
                        c = REG_CANON.get(opi)
                        if c in arg_regs:
                            add_use(c)
                    c0 = REG_CANON.get(ops[0])
                    if c0 in arg_regs:
                        add_use(c0)
                        add_def(c0)
                    elif "[" in ops[0]:
                        for mr in extract_mem_regs(ops[0]):
                            if mr in arg_regs:
                                add_use(mr)
                        sl = resolve_stack_slot(ops[0], cur_rsp_d, cur_rbp_d, abi)
                        if sl:
                            add_use(sl)
                    continue

                # Read-only comparison/test instructions
                if mn in READ_ONLY_MNEMONICS:
                    for opi in ops:
                        c = REG_CANON.get(opi)
                        if c in arg_regs:
                            add_use(c)
                        elif "[" in opi:
                            for mr in extract_mem_regs(opi):
                                if mr in arg_regs:
                                    add_use(mr)
                            sl = resolve_stack_slot(opi, cur_rsp_d, cur_rbp_d, abi)
                            if sl:
                                add_use(sl)
                    continue

                # 3-operand VEX/AVX or imul reg, src, imm
                if len(ops) == 3:
                    for opi in ops[1:]:
                        c = REG_CANON.get(opi)
                        if c in arg_regs:
                            add_use(c)
                        elif "[" in opi:
                            for mr in extract_mem_regs(opi):
                                if mr in arg_regs:
                                    add_use(mr)
                            sl = resolve_stack_slot(opi, cur_rsp_d, cur_rbp_d, abi)
                            if sl:
                                add_use(sl)
                    c0 = REG_CANON.get(ops[0])
                    if c0 in arg_regs:
                        add_def(c0)
                    continue

                # 2-operand instructions
                if len(ops) == 2:
                    dst, src = ops[0], ops[1]
                    # First: process source uses (for `lea`, only base/index regs, NOT stack slot deref!)
                    cs = REG_CANON.get(src)
                    if cs in arg_regs:
                        add_use(cs)
                    elif "[" in src:
                        for mr in extract_mem_regs(src):
                            if mr in arg_regs:
                                add_use(mr)
                        if mn != "lea":
                            sl = resolve_stack_slot(src, cur_rsp_d, cur_rbp_d, abi)
                            if sl:
                                add_use(sl)
                    # Second: process destination
                    cd = REG_CANON.get(dst)
                    if cd is not None:
                        if mn in PURE_DEF_MNEMONICS or mn.startswith("cmov"):
                            # Note: cmov reads old dst if condition false, so don't pure-kill
                            if mn.startswith("cmov"):
                                if cd in arg_regs:
                                    add_use(cd)
                            else:
                                if cd in arg_regs:
                                    add_def(cd)
                        else:
                            # Read-modify-write (add, sub, or, and, xor, addss, mulss, etc.)
                            if cd in arg_regs:
                                add_use(cd)
                                add_def(cd)
                    elif "[" in dst:
                        # Memory store: reads address regs in dst (and reads memory for RMW)
                        for mr in extract_mem_regs(dst):
                            if mr in arg_regs:
                                add_use(mr)
                        if mn not in PURE_DEF_MNEMONICS:
                            sl = resolve_stack_slot(dst, cur_rsp_d, cur_rbp_d, abi)
                            if sl:
                                add_use(sl)
                    continue

                # 1-operand instructions (inc, dec, neg, not, mul, imul, div, idiv)
                if len(ops) == 1:
                    op0 = ops[0]
                    c0 = REG_CANON.get(op0)
                    if c0 in arg_regs:
                        add_use(c0)
                        if mn in ("inc", "dec", "neg", "not", "bswap"):
                            add_def(c0)
                    elif "[" in op0:
                        for mr in extract_mem_regs(op0):
                            if mr in arg_regs:
                                add_use(mr)
                        sl = resolve_stack_slot(op0, cur_rsp_d, cur_rbp_d, abi)
                        if sl:
                            add_use(sl)
                    if mn in ("div", "idiv"):
                        if "rdx" in arg_regs:
                            add_use("rdx")
                            add_def("rdx")
                    elif mn in ("mul", "imul"):
                        if "rdx" in arg_regs:
                            add_def("rdx")

            # Tail-call propagation at end of block!
            if b in tail_targets:
                ttgt = tail_targets[b]
                tail_in, t_trunc = _compute_live_in_impl(bin_img, ttgt, depth + 1)
                if t_trunc:
                    truncated = True
                for r in tail_in:
                    if r in arg_regs or r.startswith("stack+"):
                        add_use(r)

        # 4. Backward dataflow fixed-point
        live_in: List[Set[str]] = [set(ub) for ub in use_b]
        changed = True
        iters = 0
        while changed and iters < 64:
            changed = False
            iters += 1
            for b in range(num_b - 1, -1, -1):
                out_s: Set[str] = set()
                for nb in succs[b]:
                    out_s |= live_in[nb]
                new_in = use_b[b] | (out_s - def_b[b])
                if new_in != live_in[b]:
                    live_in[b] = new_in
                    changed = True

        result = set(live_in[0])
        if not truncated:
            bin_img._live_in_cache[fn_rva] = result
        return result, truncated
    finally:
        bin_img._live_in_active.discard(fn_rva)


# ---------------------------------------------------------------------------
# Check A Runner: ABI Arg-Count & Live-In Register Verification
# ---------------------------------------------------------------------------
@dataclasses.dataclass
class CheckAFinding:
    binary: str
    severity: str  # 'CRITICAL', 'WARN', 'OK'
    kind: str      # 'UNDER_SUPPLIED', 'ABI_TYPE_MISMATCH', 'OVER_SUPPLIED', 'OK'
    rva_name: str
    rva: int
    wrapper_fn: str
    caller_fn: str
    methods: List[str]
    source_line: int
    c_params: str
    provided: List[str]
    required: List[str]
    missing: List[str]
    extra: List[str]
    is_disabled: bool


def slot_sort_key(s: str) -> Tuple[int, int, str]:
    order = {
        "rcx": (0, 0), "rdx": (0, 1), "r8": (0, 2), "r9": (0, 3),
        "rdi": (0, 0), "rsi": (0, 1),
        "xmm0": (1, 0), "xmm1": (1, 1), "xmm2": (1, 2), "xmm3": (1, 3),
        "xmm4": (1, 4), "xmm5": (1, 5), "xmm6": (1, 6), "xmm7": (1, 7),
    }
    if s in order:
        return (order[s][0], order[s][1], s)
    if s.startswith("stack+0x"):
        return (2, int(s[8:], 16), s)
    return (3, 0, s)


def run_check_a(
    bin_img: BinaryImage,
    calls: List[EngineCallSite],
    use_cli_rva: bool = False,
) -> List[CheckAFinding]:
    findings: List[CheckAFinding] = []
    # Deduplicate by (rva, c_provided_slots, wrapper_fn)
    seen: Set[Tuple[int, Tuple[str, ...], str]] = set()

    for cs in calls:
        rva = cs.rva_cli if (use_cli_rva and cs.rva_cli is not None) else cs.rva_srv
        if rva == 0:
            continue
        prov = cs.c_provided_slots
        dkey = (rva, tuple(sorted(prov)), cs.wrapper_fn)
        if dkey in seen:
            continue
        seen.add(dkey)

        if bin_img.is_external_thunk(rva):
            findings.append(
                CheckAFinding(
                    binary=bin_img.name,
                    severity="INFO",
                    kind="OPAQUE_EXTERNAL_PLT",
                    rva_name=cs.rva_name,
                    rva=rva,
                    wrapper_fn=cs.wrapper_fn,
                    caller_fn=cs.caller_fn,
                    methods=cs.spec_methods,
                    source_line=cs.source_line,
                    c_params=cs.c_params_str,
                    provided=sorted(prov, key=slot_sort_key),
                    required=[],
                    missing=[],
                    extra=[],
                    is_disabled=cs.is_disabled,
                )
            )
            continue

        req = compute_live_in(bin_img, rva)
        missing = req - prov
        extra = prov - req

        # Filter varargs (caller may pass extra or fewer)
        if cs.c_is_varargs:
            extra = set()

        if missing:
            # Distinguish pure ABI type swap (same count, diff GPR vs XMM) vs missing arg count
            if extra and len(missing) == len(extra):
                kind = "ABI_TYPE_MISMATCH"
            else:
                kind = "UNDER_SUPPLIED"
            sev = "CRITICAL"
        elif extra:
            kind = "OVER_SUPPLIED"
            sev = "WARN"
        else:
            kind = "OK"
            sev = "OK"

        findings.append(
            CheckAFinding(
                binary=bin_img.name,
                severity=sev,
                kind=kind,
                rva_name=cs.rva_name,
                rva=rva,
                wrapper_fn=cs.wrapper_fn,
                caller_fn=cs.caller_fn,
                methods=cs.spec_methods,
                source_line=cs.source_line,
                c_params=cs.c_params_str,
                provided=sorted(prov, key=slot_sort_key),
                required=sorted(req, key=slot_sort_key),
                missing=sorted(missing, key=slot_sort_key),
                extra=sorted(extra, key=slot_sort_key),
                is_disabled=cs.is_disabled,
            )
        )
    return findings


# ---------------------------------------------------------------------------
# Check B Runner: SJ_DCALL_NOFPRCLOBBER XMM/YMM/ZMM Purity Verification
# ---------------------------------------------------------------------------
RE_XMM_REG = re.compile(r"\b([xyz]mm(?:1[0-5]|[0-9]|[12][0-9]|3[01]))\b")
XMM_STATE_CLOBBER_MN = {"vzeroupper", "vzeroall", "fxrstor", "fxrstor64", "xrstor", "xrstor64"}


@dataclasses.dataclass
class CheckBFinding:
    library: str
    wrapper_fn: str
    methods: List[str]
    status: str  # 'CLEAN', 'XMM_VIOLATION', 'EXTERNAL_CALL_RISK', 'MISSING_SYM'
    functions_scanned: int
    insns_scanned: int
    cross_binary_callees: List[str]
    violations: List[str]


def check_insn_xmm_write(ins: Insn) -> Optional[str]:
    """Return written XMM/YMM/ZMM register name if `ins` writes an XMM/YMM/ZMM register."""
    mn = ins.mn
    if mn in XMM_STATE_CLOBBER_MN:
        return f"{mn}(all)"
    if mn in READ_ONLY_MNEMONICS:
        return None
    ops = split_operands(ins.op)
    if not ops:
        return None
    # Destination operand is ops[0] in Intel syntax!
    dst = ops[0]
    if "[" in dst:
        return None  # Memory store (e.g. movaps [rsp+...], xmm6) does NOT write XMM!
    m = RE_XMM_REG.fullmatch(dst)
    if m:
        return m.group(1)
    return None


def scan_binary_fn_xmm_purity(
    bin_img: BinaryImage,
    start_rva: int,
    start_label: str,
    win64_preserve_6_15: bool = False,
) -> Tuple[int, int, List[str], List[str]]:
    """
    Transitively scan `start_rva` and all direct/tail callees inside `bin_img`
    for XMM/YMM/ZMM writes.
    Returns (funcs_scanned, insns_scanned, violations, opaque_calls).
    """
    visited: Set[int] = set()
    queue = collections.deque([(start_rva, [start_label])])
    violations: List[str] = []
    opaque_calls: List[str] = []
    insns_total = 0

    while queue:
        rva, chain = queue.popleft()
        if rva in visited:
            continue
        visited.add(rva)
        insns = bin_img.get_function_insns(rva)
        insns_total += len(insns)

        # Check saved callee-save XMMs in this function (Win64 xmm6..15 only)
        saved_xmms: Set[str] = set()
        if win64_preserve_6_15:
            for ins in insns:
                if ins.mn in ("movaps", "movups", "movdqa", "movdqu") and "[" in ins.op:
                    ops = split_operands(ins.op)
                    if len(ops) == 2 and "[" in ops[0] and re.fullmatch(r"xmm(?:[6-9]|1[0-5])", ops[1]):
                        saved_xmms.add(ops[1])

        for ins in insns:
            wreg = check_insn_xmm_write(ins)
            if wreg is not None:
                # Even if saved/restored, report strictly! Tag whether volatile or saved.
                is_saved = wreg in saved_xmms
                tag = "[saved-xmm6..15]" if is_saved else "[CLOBBER!]"
                violations.append(
                    f"{tag} {' -> '.join(chain)} @ 0x{ins.rva:x}: {ins.mn} {ins.op} (writes {wreg})"
                )

        # Follow direct & tail callees
        for call_rva, tgt, kind in bin_img.cg_direct.get(rva, ()):
            if tgt in bin_img.plt_rva_to_name:
                pname = bin_img.plt_rva_to_name[tgt]
                opaque_calls.append(f"{' -> '.join(chain)} @ 0x{call_rva:x}: {kind} {pname}")
            elif bin_img.text_va <= tgt < bin_img.text_end:
                if tgt not in visited:
                    sym = bin_img.rva_to_sym.get(tgt, f"0x{tgt:x}")
                    queue.append((tgt, chain + [sym]))
            else:
                opaque_calls.append(f"{' -> '.join(chain)} @ 0x{call_rva:x}: {kind} 0x{tgt:x}")

        # Check indirect calls inside this function (note: game-binary calls via g_srv_base/g_opt_pie
        # are cross-checked explicitly by the caller!)
        for call_rva, op in bin_img.indirect_calls.get(rva, ()):
            opaque_calls.append(f"{' -> '.join(chain)} @ 0x{call_rva:x}: indirect {op}")

    return len(visited), insns_total, violations, opaque_calls


def run_check_b(
    lib_img: BinaryImage,
    nofpr_wrappers: Dict[str, List[str]],
    engine_calls: List[EngineCallSite],
    game_bins: List[Tuple[str, BinaryImage, bool]],  # (label, img, use_cli_rva)
) -> List[CheckBFinding]:
    """
    Check every SJ_DCALL_NOFPRCLOBBER wrapper in `lib_img` AND any cross-binary
    game EXE/ELF target called by that wrapper.
    """
    # Index engine calls by wrapper_fn
    wrap_engine_calls: Dict[str, List[EngineCallSite]] = collections.defaultdict(list)
    for cs in engine_calls:
        wrap_engine_calls[cs.wrapper_fn].append(cs)

    findings: List[CheckBFinding] = []
    for fn in sorted(nofpr_wrappers.keys()):
        meths = nofpr_wrappers[fn]
        rva = lib_img.sym_to_rva.get(fn)
        if rva is None:
            # Might have been cloned by GCC (e.g. `.isra.0` or `.constprop.0`)
            alt = [s for s in lib_img.sym_to_rva if s.startswith(fn + ".")]
            if alt:
                rva = lib_img.sym_to_rva[alt[0]]
        if rva is None:
            findings.append(
                CheckBFinding(lib_img.name, fn, meths, "MISSING_SYM", 0, 0, [], [f"Symbol {fn} not found in {lib_img.name}"])
            )
            continue

        nf, ni, viols, opaques = scan_binary_fn_xmm_purity(
            lib_img, rva, fn, win64_preserve_6_15=lib_img.is_pe
        )
        cross_labels: List[str] = []
        known_game_calls = wrap_engine_calls.get(fn, [])
        if known_game_calls:
            # Verify EVERY game binary callee of this NOFPRCLOBBER wrapper!
            for cs in known_game_calls:
                for glabel, gimg, use_cli in game_bins:
                    grva = cs.rva_cli if (use_cli and cs.rva_cli is not None) else cs.rva_srv
                    if grva == 0:
                        continue
                    clab = f"{glabel}:{cs.rva_name}(0x{grva:x})"
                    cross_labels.append(clab)
                    gnf, gni, gviols, gopaques = scan_binary_fn_xmm_purity(
                        gimg, grva, f"{fn}->{clab}", win64_preserve_6_15=gimg.is_pe
                    )
                    nf += gnf
                    ni += gni
                    viols.extend(gviols)
                    # Indirect calls inside game callee remain risky!
                    for go in gopaques:
                        viols.append(f"[OPAQUE_GAME_CALL] {go}")
            # Indirect call in wrapper itself is accounted for by known_game_calls
            unexplained_opaques = [o for o in opaques if "indirect" not in o]
        else:
            unexplained_opaques = opaques

        if viols:
            status = "XMM_VIOLATION"
        elif unexplained_opaques:
            status = "EXTERNAL_CALL_RISK"
            viols.extend(f"[OPAQUE_CALL] {o}" for o in unexplained_opaques)
        else:
            status = "CLEAN"

        findings.append(
            CheckBFinding(
                library=lib_img.name,
                wrapper_fn=fn,
                methods=meths,
                status=status,
                functions_scanned=nf,
                insns_scanned=ni,
                cross_binary_callees=cross_labels,
                violations=viols,
            )
        )
    return findings


# ---------------------------------------------------------------------------
# Check C Runner: Transitive Lua Re-Entry BFS + Devirtualization + C-Guard Cross-Check
# ---------------------------------------------------------------------------
@dataclasses.dataclass
class SinkPathInfo:
    sink_name: str
    sink_tier: int  # 1 = critical re-entry (pcall/call/error/etc.), 2 = other Lua C-API
    via_vcall: bool
    path_str: str
    branch_root_fn: int
    branch_callee_fn: int
    guard_offsets: Set[int]  # Binary struct offsets controlling reachability to this sink branch
    qword_vec_pairs: List[Tuple[int, int]]  # Exact QWORD PTR std::vector (begin, end) pairs guarding this path
    via_sleep_vcall: bool = False
    distance_pos_offset: Optional[int] = None  # Struct offset of position Vector3 passed to UpdateEntityPosition's comiss distance guard (e.g. 0x50 mWorldPos)


@dataclasses.dataclass
class CheckCFinding:
    binary: str
    status: str  # 'UNGUARDED_REENTRY', 'PARTIAL_GUARD', 'GUARDED', 'ALLOWLISTED', 'DISABLED_IN_SPEC', 'TIER2_ONLY', 'SAFE_LEAF'
    rva_name: str
    rva: int
    wrapper_fn: str
    methods: List[str]
    source_line: int
    is_disabled: bool
    has_c_guard: bool
    c_guard_offsets: List[str]
    direct_tier1_paths: List[SinkPathInfo]
    vcall_tier1_paths: List[SinkPathInfo]
    tier2_sinks: List[str]
    uncovered_paths: List[str]
    guard_audit_if_enabled: str
    reached_funcs_direct: int
    allowlist_reason: str = ""


def extract_branch_guard_info(
    bin_img: BinaryImage,
    fn_rva: int,
    target_callee_rva: int,
    is_vcall_slot: Optional[int] = None,
    include_uncond_pre: bool = True,
) -> Tuple[Set[Tuple[int, int]], Set[int]]:
    """
    Given function `fn_rva` that calls `target_callee_rva` (or a virtual slot `is_vcall_slot`),
    identify:
      1. `qword_vec_pairs`: genuine 64-bit QWORD PTR std::vector<T*> empty-check pairs
         (off, off+8) on the same non-stack base register controlling the branch to this call
         (e.g. mComponents +0xd0/+0xd8 or +0x100/+0x108; mPlatformChildren +0x90/+0x98 or +0xb0/+0xb8;
         mChildren +0x70/+0x78 or +0x88/+0x90; mFollowers +0xb0/+0xb8 or +0xd8/+0xe0).
         Strictly requires `QWORD PTR` so 4-byte `DWORD PTR` Vector3 floats NEVER trigger!
      2. `cond_offsets`: struct field offsets tested by the conditional branch(es) immediately
         guarding this callsite (including `call GetComponent<T>; test rax, rax; je skip`).
    """
    insns = bin_img.get_function_insns(fn_rva)
    if not insns:
        return set(), set()

    call_indices: List[int] = []
    re_t = re.compile(r"^(?:0x)?([0-9a-f]+)(?:\s|$)")
    re_vcall_slot0 = re.compile(r"QWORD PTR \[([a-z0-9]+)(?:\+0x0)?\]")
    for idx, ins in enumerate(insns):
        if is_vcall_slot is not None:
            if ins.mn in ("call", "jmp"):
                if is_vcall_slot == 0:
                    mv0 = re_vcall_slot0.search(ins.op)
                    if mv0 and mv0.group(1) != "rip":
                        call_indices.append(idx)
                elif f"+0x{is_vcall_slot:x}]" in ins.op:
                    call_indices.append(idx)
        else:
            if ins.mn in ("call", "jmp"):
                op_main = ins.op.split("#", 1)[0].strip()
                mt = re_t.match(op_main)
                if mt and int(mt.group(1), 16) - bin_img.img_base == target_callee_rva:
                    call_indices.append(idx)

    if not call_indices:
        return set(), set()

    qword_pairs: Set[Tuple[int, int]] = set()
    cond_offsets: Set[int] = set()
    re_qword_off = re.compile(r"QWORD PTR \[(r[a-z0-9]+)\+(0x[0-9a-fA-F]+)\]")
    re_any_off = re.compile(r"(?:QWORD|DWORD|WORD|BYTE) PTR \[(r[a-z0-9]+|e[a-z0-9]+)\+(0x[0-9a-fA-F]+)\]")

    def scan_window(win: List[Insn], rbp_is_fp: bool) -> Tuple[Set[Tuple[int, int]], Set[int]]:
        """
        Detect genuine 64-bit QWORD PTR std::vector<T*> empty-check / begin-end pairs:
          1. Two QWORD PTR accesses [base+off] and [base+off+8] on the SAME non-stack base reg,
             AND either:
               (a) their loaded/memory operands participate in a `cmp` or `sub` in `win`
                   (e.g. `mov rbx,[r+0xb0]; mov rdi,[r+0xb8]; sub rax,rbx / cmp rbx,rdi`), OR
               (b) they are loaded directly into SysV arg regs (rdi, rsi) or Win64 arg regs (rcx, rdx)
                   feeding a `std::lower_bound` / search call in `win` (e.g. Linux Retire mComponents
                   `mov rsi,[rbx+0xd8]; mov rdi,[rbx+0xd0]; call lower_bound`).
        Unrelated adjacent pointer fields (e.g. mNetComp +0x1d0 and mTransform +0x1d8) are NEVER
        compared/subtracted against each other and are cleanly excluded!
        """
        skip_bases = ("rsp", "rbp", "rip") if rbp_is_fp else ("rsp", "rip")
        q_loads: Dict[Tuple[str, int], Set[str]] = collections.defaultdict(set)
        q_cmps: Set[Tuple[str, int]] = set()
        reg_cmp_sub_pairs: Set[Tuple[str, str]] = set()
        reg_aliases: Dict[str, str] = {}
        offs: Set[int] = set()

        for w in win:
            ops = split_operands(w.op)
            if w.mn == "mov" and len(ops) == 2 and "[" not in ops[0] and "[" not in ops[1]:
                c0, c1 = REG_CANON.get(ops[0]), REG_CANON.get(ops[1])
                if c0 and c1:
                    reg_aliases[c0] = reg_aliases.get(c1, c1)
            for mq in re_qword_off.finditer(w.op):
                base, off = mq.group(1), int(mq.group(2), 16)
                if base not in skip_bases and 0x10 <= off <= 0x400:
                    if w.mn == "mov" and len(ops) == 2 and "[" not in ops[0]:
                        cd = REG_CANON.get(ops[0])
                        if cd:
                            q_loads[(base, off)].add(cd)
                    elif w.mn in ("cmp", "sub") and len(ops) == 2:
                        # Exclude NULL-pointer checks like `cmp QWORD PTR [rcx+0x1d0], 0x0`
                        # where the other operand is an immediate, not a register!
                        other = ops[1] if "[" in ops[0] else ops[0]
                        if REG_CANON.get(other) is not None:
                            q_cmps.add((base, off))
            if w.mn in ("cmp", "sub") and len(ops) == 2:
                c0 = REG_CANON.get(ops[0])
                c1 = REG_CANON.get(ops[1])
                if c0 and c1:
                    a0 = reg_aliases.get(c0, c0)
                    a1 = reg_aliases.get(c1, c1)
                    reg_cmp_sub_pairs.add((c0, c1))
                    reg_cmp_sub_pairs.add((c1, c0))
                    reg_cmp_sub_pairs.add((a0, a1))
                    reg_cmp_sub_pairs.add((a1, a0))
            for ma in re_any_off.finditer(w.op):
                base, off = ma.group(1), int(ma.group(2), 16)
                if base not in skip_bases and 0x10 <= off <= 0x400:
                    offs.add(off)

        by_base: Dict[str, Set[int]] = collections.defaultdict(set)
        for base, off in list(q_loads.keys()) + list(q_cmps):
            by_base[base].add(off)

        has_call_in_win = any(w.mn == "call" for w in win)
        pairs: Set[Tuple[int, int]] = set()
        for base, qoffs in by_base.items():
            for o in qoffs:
                if (o + 8) not in qoffs:
                    continue
                r1 = q_loads.get((base, o), set())
                r2 = q_loads.get((base, o + 8), set())
                is_vec = False
                if (base, o) in q_cmps or (base, o + 8) in q_cmps:
                    is_vec = True
                else:
                    for a in r1:
                        for b in r2:
                            if (a, b) in reg_cmp_sub_pairs:
                                is_vec = True
                                break
                if not is_vec and has_call_in_win:
                    if ("rdi" in r1 and "rsi" in r2) or ("rsi" in r1 and "rdi" in r2):
                        is_vec = True
                    elif ("rcx" in r1 and "rdx" in r2) or ("rdx" in r1 and "rcx" in r2):
                        is_vec = True
                if is_vec:
                    pairs.add((o, o + 8))
        return pairs, offs

    def fn_uses_rbp_fp(fn_ins: List[Insn]) -> bool:
        for ins in fn_ins[:16]:
            if ins.mn == "mov" and ins.op.startswith("rbp,rsp"):
                return True
            if ins.mn == "lea" and ins.op.startswith("rbp,[rsp"):
                return True
        return False

    cur_rbp_fp = fn_uses_rbp_fp(insns)
    rva_to_idx = {ins.rva: i for i, ins in enumerate(insns)}

    def is_cold_bounce_back(tgt_rva: int, call_rva: int) -> bool:
        """Return True if a forward cold stub (`tgt_rva > call_rva`) immediately jumps back before `call_rva`."""
        ti = rva_to_idx.get(tgt_rva)
        if ti is None:
            return False
        for k in range(ti, min(len(insns), ti + 4)):
            ki = insns[k]
            if ki.mn == "jmp":
                om = ki.op.split("#", 1)[0].strip()
                mk = re_t.match(om)
                if mk and int(mk.group(1), 16) - bin_img.img_base <= call_rva:
                    return True
                return False
            if ki.mn in ("ret", "retq", "call"):
                return False
        return False

    def is_epilogue_block(tgt_rva: int, call_rva: int) -> bool:
        """Return True if a backward target (`tgt_rva < call_rva`) is a shared early-exit epilogue hitting `ret`."""
        ti = rva_to_idx.get(tgt_rva)
        if ti is None:
            return False
        for k in range(ti, min(len(insns), ti + 12)):
            ki = insns[k]
            if ki.rva >= call_rva:
                return False
            if ki.mn in ("ret", "retq"):
                return True
            if ki.mn == "jmp":
                return False
        return False

    def fallthrough_hits_ret(branch_idx: int, tgt_rva: int) -> bool:
        """Return True if falling through after a conditional branch immediately hits `ret` before `tgt_rva`."""
        for k in range(branch_idx + 1, min(len(insns), branch_idx + 7)):
            ki = insns[k]
            if ki.rva >= tgt_rva:
                return False
            if ki.mn in ("ret", "retq"):
                return True
            if ki.mn in ("call", "jmp") or ki.mn.startswith("j"):
                return False
        return False

    for cidx in call_indices:
        call_rva = insns[cidx].rva
        guard_branches: List[int] = []
        # Scan all preceding conditional jumps that skip PAST call_rva, jump backward to
        # a GCC shared early-exit epilogue block, or fall through to an inline early `ret`.
        for j in range(0, cidx):
            jins = insns[j]
            if jins.mn.startswith("j") and jins.mn != "jmp":
                op_main = jins.op.split("#", 1)[0].strip()
                mt = re_t.match(op_main)
                if mt:
                    jtgt = int(mt.group(1), 16) - bin_img.img_base
                    if jtgt > call_rva and not is_cold_bounce_back(jtgt, call_rva):
                        guard_branches.append(j)
                    elif jtgt < call_rva and is_epilogue_block(jtgt, call_rva):
                        guard_branches.append(j)
                    elif jins.rva < jtgt <= call_rva and fallthrough_hits_ret(j, jtgt):
                        guard_branches.append(j)
                    elif j + 1 < cidx and insns[j + 1].mn == "jmp":
                        om2 = insns[j + 1].op.split("#", 1)[0].strip()
                        mt2 = re_t.match(om2)
                        if mt2:
                            jtgt2 = int(mt2.group(1), 16) - bin_img.img_base
                            if (jtgt2 > call_rva and not is_cold_bounce_back(jtgt2, call_rva)) or (
                                jtgt2 < call_rva and is_epilogue_block(jtgt2, call_rva)
                            ):
                                guard_branches.append(j)
        for jb in guard_branches:
            win = insns[max(0, jb - 9) : jb + 1]
            p_w, o_w = scan_window(win, cur_rbp_fp)
            qword_pairs |= p_w
            cond_offsets |= o_w
            for w in win:
                if w.mn == "call":
                    om = w.op.split("#", 1)[0].strip()
                    mt2 = re_t.match(om)
                    if mt2:
                        hlp = int(mt2.group(1), 16) - bin_img.img_base
                        if hlp != target_callee_rva and bin_img.text_va <= hlp < bin_img.text_end:
                            hlp_ins = bin_img.get_function_insns(hlp)
                            if len(hlp_ins) <= 80:
                                p_h, o_h = scan_window(hlp_ins[:25], fn_uses_rbp_fp(hlp_ins))
                                qword_pairs |= p_h
                                cond_offsets |= o_h
        if not guard_branches and include_uncond_pre:
            win_pre = insns[max(0, cidx - 8) : cidx]
            p_pre, o_pre = scan_window(win_pre, cur_rbp_fp)
            qword_pairs |= p_pre
            cond_offsets |= o_pre

    return qword_pairs, cond_offsets


def extract_distance_pos_offset(
    bin_img: BinaryImage, caller_fn: int, update_fn: int, sleep_fn: int
) -> Optional[int]:
    """
    If `update_fn` (e.g. UpdateEntityPosition) gates its call to `sleep_fn` (TrySleepEntity)
    behind a float squared-distance comparison (`mulss` + `comiss` + skip branch), extract the
    struct byte offset passed by `caller_fn` (e.g. `lea r9/rcx, [tr+0x50]` for `mWorldPos`)
    as the 4th argument to `update_fn`. Returns None if no such distance guard exists.
    """
    u_ins = bin_img.get_function_insns(update_fn)
    c_ins = bin_img.get_function_insns(caller_fn)
    if not u_ins or not c_ins:
        return None
    re_t = re.compile(r"^(?:0x)?([0-9a-f]+)(?:\s|$)")

    # 1. Confirm `update_fn` executes `mulss` + `comiss` shortly before calling `sleep_fn`.
    has_dist_cmp = False
    for idx, ins in enumerate(u_ins):
        if ins.mn in ("call", "jmp"):
            om = ins.op.split("#", 1)[0].strip()
            mt = re_t.match(om)
            if mt and int(mt.group(1), 16) - bin_img.img_base == sleep_fn:
                win = u_ins[max(0, idx - 32) : idx]
                if any(w.mn == "mulss" for w in win) and any(w.mn in ("comiss", "ucomiss") for w in win):
                    has_dist_cmp = True
                    break
    if not has_dist_cmp:
        return None

    # 2. Find `lea <arg4>, [<reg>+0xNN]` shortly before `caller_fn` calls `update_fn`.
    #    Win64 4th integer/pointer arg = r9; SysV 4th integer/pointer arg = rcx.
    arg4_reg = "r9" if bin_img.abi == "win64" else "rcx"
    re_lea_arg4 = re.compile(rf"^{arg4_reg},\[([a-z0-9]+)\+(0x[0-9a-fA-F]+)\]$")
    for idx, ins in enumerate(c_ins):
        if ins.mn in ("call", "jmp"):
            om = ins.op.split("#", 1)[0].strip()
            mt = re_t.match(om)
            if mt and int(mt.group(1), 16) - bin_img.img_base == update_fn:
                win = c_ins[max(0, idx - 10) : idx]
                for w in reversed(win):
                    if w.mn == "lea":
                        ml = re_lea_arg4.match(w.op.split("#", 1)[0].strip())
                        if ml and ml.group(1) not in ("rsp", "rbp", "rip"):
                            return int(ml.group(2), 16)
    return None


def discover_internal_lua_sinks(bin_img: BinaryImage, base_sinks: Dict[int, str]) -> Dict[int, str]:
    """
    Extend base_sinks (from sj_dst_inject*.c) with internal `luaD_pcall` / `luaD_throw`
    called directly inside `lua_pcall` and `lua_error`.
    """
    sinks = dict(base_sinks)
    for rva, name in list(base_sinks.items()):
        if name == "lua_pcall":
            for _, tgt, kind in bin_img.cg_direct.get(rva, ()):
                # luaD_pcall lives in ldo.o (strictly AFTER lapi.o's lua_pcall, > 0x1000 bytes away),
                # whereas index2adr sits BEFORE lua_pcall inside lapi.o!
                if (
                    kind == "call"
                    and tgt not in sinks
                    and bin_img.text_va <= tgt < bin_img.text_end
                    and (tgt - rva) > 0x1000
                ):
                    sinks[tgt] = "luaD_pcall"
        elif name == "lua_error":
            for _, tgt, kind in bin_img.cg_direct.get(rva, ()):
                if (
                    tgt not in sinks
                    and bin_img.text_va <= tgt < bin_img.text_end
                    and (tgt - rva) > 0x800
                ):
                    sinks[tgt] = "luaD_throw"
    return sinks


def run_check_c(
    bin_img: BinaryImage,
    calls: List[EngineCallSite],
    base_lua_sinks: Dict[int, str],
    use_cli_rva: bool = False,
) -> List[CheckCFinding]:
    """
    Transitive Lua re-entry BFS (direct + component-vtable devirtualization) from
    every Direct-Bridge target RVA, plus per-path branch-guard offset cross-check
    against our C wrapper & guard helpers.
    """
    all_sinks = discover_internal_lua_sinks(bin_img, base_lua_sinks)
    tier1_rvas = {rva for rva, nm in all_sinks.items() if nm in TIER1_LUA_SINKS}
    tier2_rvas = {rva for rva, nm in all_sinks.items() if nm not in TIER1_LUA_SINKS}

    # Precompute reverse reachability to Tier-1 sinks on the DIRECT+TAIL call graph
    # so we can cleanly enumerate ALL distinct entry branches that can reach a Tier-1 sink!
    rev_direct: Dict[int, Set[int]] = collections.defaultdict(set)
    for u, edges in bin_img.cg_direct.items():
        for _, v, _ in edges:
            rev_direct[v].add(u)

    can_reach_t1_direct: Dict[int, Tuple[int, int, str]] = {}  # fn -> (dist, next_hop, sink_name)
    q_rev = collections.deque()
    for sr in tier1_rvas:
        can_reach_t1_direct[sr] = (0, sr, all_sinks[sr])
        q_rev.append(sr)
    while q_rev:
        v = q_rev.popleft()
        dv, _, sname = can_reach_t1_direct[v]
        if dv >= 18:
            continue
        for u in rev_direct.get(v, ()):
            if u not in can_reach_t1_direct:
                can_reach_t1_direct[u] = (dv + 1, v, sname)
                q_rev.append(u)

    # Also build component-vtable + sleep-predicate-vtable augmented reverse reachability.
    # Component vtables devirtualize slots 0x08..0xa0 on genuine cEntityComponent dispatchers;
    # sleep-predicate vtables devirtualize slot +0x00 (`vcall [rax]`) on discovered sleep-predicate
    # dispatchers (e.g. `TrySleepEntity` 0x11a2f0/0x11a1f0 CLI, 0x10d4b0/0x10d3b0 SRV,
    # 0x1b3280/0x1b2fa0 Linux -> SetEntitySleeping -> cEntity::SetSleeping -> OnEntityWake/Sleep).
    devirt_slots = {
        sl: tgts
        for sl, tgts in bin_img.comp_vslot_targets.items()
        if 0x08 <= sl <= 0xA0 and len(tgts) > 0
    }
    sleep_targets = sorted(bin_img.sleep_vslot0_targets)
    rev_devirt: Dict[int, List[Tuple[int, Optional[int]]]] = collections.defaultdict(list)
    for u, edges in bin_img.cg_direct.items():
        for _, v, _ in edges:
            rev_devirt[v].append((u, None))
    for u, vcs in bin_img.vcalls.items():
        if not bin_img.is_component_vcall_fn(u):
            continue
        for _, slot_off, _ in vcs:
            if slot_off in devirt_slots:
                for tgt in devirt_slots[slot_off]:
                    rev_devirt[tgt].append((u, slot_off))
    if sleep_targets:
        for u in bin_img.sleep_vcall_fns:
            for tgt in sleep_targets:
                rev_devirt[tgt].append((u, 0))

    can_reach_t1_devirt: Dict[int, Tuple[int, int, Optional[int], str]] = {}
    q_rev2 = collections.deque()
    for sr in tier1_rvas:
        can_reach_t1_devirt[sr] = (0, sr, None, all_sinks[sr])
        q_rev2.append(sr)
    while q_rev2:
        v = q_rev2.popleft()
        dv, _, _, sname = can_reach_t1_devirt[v]
        if dv >= 14:
            continue
        for u, vslot in rev_devirt.get(v, ()):
            if u not in can_reach_t1_devirt:
                can_reach_t1_devirt[u] = (dv + 1, v, vslot, sname)
                q_rev2.append(u)

    # Reverse reachability specifically for functions that can reach a Tier-1 sink through
    # at least one devirtualized vcall (component vcall OR sleep-predicate vcall).
    # Keeping this separate from `can_reach_t1_direct` ensures hub functions like
    # `UpdateEntityPosition` expose BOTH their direct mPlatformChildren path AND their
    # distinct `TrySleepEntity -> [vcall+0x0] -> OnEntityWake/OnEntitySleep` path!
    can_reach_t1_via_vcall: Set[int] = set()
    q_rev_vc: collections.deque = collections.deque()
    for u, vcs in bin_img.vcalls.items():
        if not bin_img.is_component_vcall_fn(u):
            continue
        for _, slot_off, _ in vcs:
            if slot_off in devirt_slots and any(
                tgt in can_reach_t1_direct for tgt in devirt_slots[slot_off]
            ):
                if u not in can_reach_t1_via_vcall:
                    can_reach_t1_via_vcall.add(u)
                    q_rev_vc.append((u, 0))
                break
    if sleep_targets and any(tgt in can_reach_t1_direct for tgt in sleep_targets):
        for u in bin_img.sleep_vcall_fns:
            if u not in can_reach_t1_via_vcall:
                can_reach_t1_via_vcall.add(u)
                q_rev_vc.append((u, 0))
    while q_rev_vc:
        v, dv = q_rev_vc.popleft()
        if dv >= 10:
            continue
        for u in rev_direct.get(v, ()):
            if u not in can_reach_t1_via_vcall:
                can_reach_t1_via_vcall.add(u)
                q_rev_vc.append((u, dv + 1))

    def reconstruct_direct_path(start: int) -> List[int]:
        path = [start]
        cur = start
        seen = {start}
        while cur in can_reach_t1_direct and can_reach_t1_direct[cur][0] > 0:
            nxt = can_reach_t1_direct[cur][1]
            if nxt in seen:
                break
            seen.add(nxt)
            path.append(nxt)
            cur = nxt
        return path

    def reconstruct_devirt_path(start: int) -> List[Tuple[int, Optional[int]]]:
        path: List[Tuple[int, Optional[int]]] = [(start, None)]
        cur = start
        seen = {start}
        while cur in can_reach_t1_devirt and can_reach_t1_devirt[cur][0] > 0:
            _, nxt, vslot, _ = can_reach_t1_devirt[cur]
            if nxt in seen:
                break
            seen.add(nxt)
            path.append((nxt, vslot))
            cur = nxt
        return path

    def fmt_direct_path(path: List[int]) -> str:
        parts = []
        for x in path:
            if x in all_sinks:
                parts.append(f"0x{x:x}({all_sinks[x]})")
            else:
                parts.append(f"0x{x:x}")
        return " -> ".join(parts)

    def fmt_devirt_path(path: List[Tuple[int, Optional[int]]]) -> str:
        parts = []
        for x, vslot in path:
            pfx = f"[vcall+0x{vslot:x}]->" if vslot is not None else ""
            if x in all_sinks:
                parts.append(f"{pfx}0x{x:x}({all_sinks[x]})")
            else:
                parts.append(f"{pfx}0x{x:x}")
        return " -> ".join(parts)

    findings: List[CheckCFinding] = []
    seen_targets: Set[Tuple[int, str]] = set()

    for cs in calls:
        if not cs.is_direct_bridge:
            continue
        rva = cs.rva_cli if (use_cli_rva and cs.rva_cli is not None) else cs.rva_srv
        if rva == 0:
            continue
        tkey = (rva, cs.wrapper_fn)
        if tkey in seen_targets:
            continue
        seen_targets.add(tkey)

        # Make sure leaf target's edges are materialized
        bin_img.get_function_insns(rva)

        # 1. Forward direct BFS (bounded depth 18) to count reached funcs & find Tier-2 sinks
        visited_dir: Set[int] = {rva}
        q_fwd = collections.deque([(rva, 0)])
        t2_found: Set[str] = set()
        while q_fwd:
            u, d = q_fwd.popleft()
            if u in tier2_rvas:
                t2_found.add(all_sinks[u])
                continue
            if u in tier1_rvas or d >= 18:
                continue
            bin_img.get_function_insns(u)
            for _, v, _ in bin_img.cg_direct.get(u, ()):
                if v not in visited_dir:
                    visited_dir.add(v)
                    q_fwd.append((v, d + 1))

        # 2. Enumerate DISTINCT Tier-1 direct re-entry branches from `rva` (depth 0..3 from entry)
        #    Walk thin unconditional wrappers (like Transform:SetPosition -> inner -> UpdateEntityPosition)
        #    to collect EVERY distinct sink-reaching call branch & its controlling guard offsets!
        direct_t1_paths: List[SinkPathInfo] = []
        vcall_t1_paths: List[SinkPathInfo] = []
        seen_branch_keys: Set[Tuple[int, int, Optional[int]]] = set()

        def collect_path_guards(
            nodes: List[Tuple[int, Optional[int]]],
            is_sleep_path: bool = False,
        ) -> Tuple[List[Tuple[int, int]], Set[int], Optional[int]]:
            """
            Walk up to 7 hops along a sink-reaching path, collecting ALL genuine
            QWORD PTR std::vector guard pairs (e.g. mComponents, mPlatformChildren,
            mChildren, mFollowers), controlling branch condition offsets, and (for
            sleep-predicate paths through UpdateEntityPosition) any float-distance
            position Vector3 struct offset (`mWorldPos +0x50`).
            """
            all_vp: Set[Tuple[int, int]] = set()
            all_go: Set[int] = set()
            dist_pos_off: Optional[int] = None
            # Walk up to 8 edges before hitting the Lua sink (covers e.g. SetPosition ->
            # inner -> UpdateEntityPosition -> TrySleepEntity -> [vcall+0x0]->SleepPred ->
            # SetEntitySleeping -> cEntity::SetSleeping -> Sim::CallLua -> lua_pcall).
            limit = min(len(nodes) - 1, 8)
            past_sleep_vcall = False
            for idx in range(limit):
                u_n, _ = nodes[idx]
                v_n, v_slot = nodes[idx + 1]
                if v_n in tier1_rvas:
                    break
                vp, go = extract_branch_guard_info(
                    bin_img,
                    u_n,
                    v_n,
                    is_vcall_slot=v_slot,
                    include_uncond_pre=not is_sleep_path,
                )
                # After the sleep-predicate vcall (`[vcall+0x0] -> SleepPredicate ->
                # cEntityManager::SetEntitySleeping -> cEntity::SetSleeping`), vector
                # loops belong to cEntityManager's internal awake-entity list (+0x10/+0x18),
                # NOT caller-checkable child-entity vectors, and small offsets (< 0x80) inside
                # SleepPredicate/SetEntitySleeping belong to internal predicate/manager structs
                # (e.g. predicate->mForceUpdate +0x18), NOT cTransformComponent->mEntity (+0x18).
                if is_sleep_path and past_sleep_vcall:
                    vp = set()
                    go = {o for o in go if o >= 0x80}
                all_vp |= vp
                all_go |= go
                if is_sleep_path and v_slot == 0 and u_n in bin_img.sleep_vcall_fns:
                    past_sleep_vcall = True
                if is_sleep_path and dist_pos_off is None and v_n in bin_img.sleep_vcall_fns and idx >= 1:
                    caller_fn = nodes[idx - 1][0]
                    dist_pos_off = extract_distance_pos_offset(bin_img, caller_fn, u_n, v_n)
            return sorted(all_vp), all_go, dist_pos_off

        def explore_branches(u: int, prefix: List[int], depth: int) -> None:
            if depth > 3:
                return
            bin_img.get_function_insns(u)
            unique_callees = []
            seen_c: Set[int] = set()
            for _, v, _ in bin_img.cg_direct.get(u, ()):
                if v not in seen_c and v not in prefix:
                    seen_c.add(v)
                    unique_callees.append(v)

            for v in unique_callees:
                if v in can_reach_t1_direct:
                    bkey = (u, v, None)
                    if bkey not in seen_branch_keys:
                        seen_branch_keys.add(bkey)
                        vp_u, go_u = extract_branch_guard_info(bin_img, u, v)
                        # If this hop is unconditional in u and depth < 3, descend into v
                        # to expose distinct sub-branches (e.g. SetPosition -> inner -> UpdateEntityPosition)
                        if not vp_u and not go_u and depth < 3 and v not in tier1_rvas:
                            explore_branches(v, prefix + [v], depth + 1)
                        else:
                            tail = reconstruct_direct_path(v)
                            full = prefix + tail
                            full_nodes: List[Tuple[int, Optional[int]]] = [(x, None) for x in full]
                            vp_all, go_all, _ = collect_path_guards(full_nodes)
                            sname = all_sinks.get(full[-1], can_reach_t1_direct[v][2])
                            direct_t1_paths.append(
                                SinkPathInfo(
                                    sink_name=sname,
                                    sink_tier=1,
                                    via_vcall=False,
                                    path_str=fmt_direct_path(full),
                                    branch_root_fn=u,
                                    branch_callee_fn=v,
                                    guard_offsets=go_all,
                                    qword_vec_pairs=vp_all,
                                )
                            )

        def explore_vcall_branches(u: int, prefix: List[int], depth: int, visited_vc: Set[int]) -> None:
            """
            Explore devirtualized component-vcall AND sleep-predicate vcall paths (up to depth 5)
            independently of `can_reach_t1_direct`, so hubs like `UpdateEntityPosition` expose
            `TrySleepEntity -> [vcall+0x0] -> SleepPredicate -> SetEntitySleeping -> SetSleeping -> lua_pcall`.
            """
            if depth > 5:
                return
            bin_img.get_function_insns(u)

            # 1. Component vcall edges at u (ONLY for genuine cEntityComponent dispatchers!)
            if bin_img.is_component_vcall_fn(u):
                seen_slots: Set[int] = set()
                for _, slot_off, _ in bin_img.vcalls.get(u, ()):
                    if slot_off in seen_slots or slot_off not in devirt_slots:
                        continue
                    seen_slots.add(slot_off)
                    for tgt in sorted(devirt_slots[slot_off]):
                        if tgt in can_reach_t1_direct:
                            bkey = (u, tgt, slot_off)
                            if bkey not in seen_branch_keys:
                                seen_branch_keys.add(bkey)
                                tail = reconstruct_direct_path(tgt)
                                full_dev: List[Tuple[int, Optional[int]]] = [(x, None) for x in prefix]
                                full_dev.append((tgt, slot_off))
                                for x in tail[1:]:
                                    full_dev.append((x, None))
                                vp_all, go_all, _ = collect_path_guards(full_dev, is_sleep_path=False)
                                sname = all_sinks.get(tail[-1], can_reach_t1_direct[tgt][2])
                                vcall_t1_paths.append(
                                    SinkPathInfo(
                                        sink_name=sname,
                                        sink_tier=1,
                                        via_vcall=True,
                                        path_str=fmt_devirt_path(full_dev),
                                        branch_root_fn=u,
                                        branch_callee_fn=tgt,
                                        guard_offsets=go_all,
                                        qword_vec_pairs=vp_all,
                                        via_sleep_vcall=False,
                                    )
                                )

            # 2. Sleep-predicate slot +0x00 vcall edges at u (e.g. TrySleepEntity -> vcall [rax])
            if u in bin_img.sleep_vcall_fns and sleep_targets:
                for tgt in sleep_targets:
                    if tgt in can_reach_t1_direct:
                        bkey = (u, tgt, 0)
                        if bkey not in seen_branch_keys:
                            seen_branch_keys.add(bkey)
                            tail = reconstruct_direct_path(tgt)
                            full_dev = [(x, None) for x in prefix]
                            full_dev.append((tgt, 0))
                            for x in tail[1:]:
                                full_dev.append((x, None))
                            vp_all, go_all, dist_off = collect_path_guards(full_dev, is_sleep_path=True)
                            sname = all_sinks.get(tail[-1], can_reach_t1_direct[tgt][2])
                            vcall_t1_paths.append(
                                SinkPathInfo(
                                    sink_name=sname,
                                    sink_tier=1,
                                    via_vcall=True,
                                    path_str=fmt_devirt_path(full_dev),
                                    branch_root_fn=u,
                                    branch_callee_fn=tgt,
                                    guard_offsets=go_all,
                                    qword_vec_pairs=vp_all,
                                    via_sleep_vcall=True,
                                    distance_pos_offset=dist_off,
                                )
                            )

            if depth >= 5:
                return
            for _, v, _ in bin_img.cg_direct.get(u, ()):
                if v in can_reach_t1_via_vcall and v not in prefix and v not in visited_vc:
                    # Only mark `v` visited along the current call chain (and skip re-exploring
                    # already-saturated vcall hubs once all their vcalls have been emitted).
                    explore_vcall_branches(v, prefix + [v], depth + 1, visited_vc)

        explore_branches(rva, [rva], 0)
        if rva in can_reach_t1_via_vcall:
            explore_vcall_branches(rva, [rva], 0, set())
        if rva in can_reach_t1_direct and not direct_t1_paths:
            full = reconstruct_direct_path(rva)
            full_nodes = [(x, None) for x in full]
            vp_all, go_all, _ = collect_path_guards(full_nodes)
            direct_t1_paths.append(
                SinkPathInfo(
                    sink_name=all_sinks.get(full[-1], can_reach_t1_direct[rva][2]),
                    sink_tier=1,
                    via_vcall=False,
                    path_str=fmt_direct_path(full),
                    branch_root_fn=rva,
                    branch_callee_fn=full[1] if len(full) > 1 else rva,
                    guard_offsets=go_all,
                    qword_vec_pairs=vp_all,
                )
            )

        # 3. Cross-check against C guards!
        has_any_t1 = bool(direct_t1_paths or vcall_t1_paths)
        uncovered_paths: List[str] = []

        def audit_paths_against_c_guard() -> List[str]:
            if not cs.has_reentry_guard:
                return [p.path_str for p in (direct_t1_paths + vcall_t1_paths)[:5]]
            c_offs = cs.guard_offsets
            bad: List[str] = []
            # Component vector offsets (used by GetComponent<T>(self) lookups, as opposed to
            # child-entity vectors like mPlatformChildren / mChildren / mFollowers).
            comp_vec_pair = (0x100, 0x108) if bin_img.abi == "win64" else (0xD0, 0xD8)
            # Conjunctive cPhysicsWaker leaf guard (phys->mWaker +0x20 and waker->mEnabled).
            waker_guard_offs = {0x20, 0x50} if bin_img.abi == "win64" else {0x20, 0x68}
            # Conjunctive sleep-manager leaf guard (ent->mInWorld + em->mSleepEnabled).
            sleep_guard_offs = {0x1C9, 0x268} if bin_img.abi == "win64" else {0x1B1, 0x220}

            # First-order path-condition coverage:
            #   Along ONE path P (v0 -> v1 -> ... -> sink), all guards are CONJUNCTIVE (AND):
            #   proving ANY controlling guard along P blocks P!
            #   Across MULTIPLE distinct paths P1, P2, ..., paths are DISJUNCTIVE (OR):
            #   EVERY distinct sink-reaching path Pi must have a controlling guard covered
            #   in our C guard!
            for p in direct_t1_paths + vcall_t1_paths:
                if p.qword_vec_pairs:
                    if any((o1 in c_offs or o2 in c_offs) for (o1, o2) in p.qword_vec_pairs):
                        continue
                    # For non-vcall paths whose ONLY vector pair is self->mComponents
                    # (a single-component GetComponent<cPhysicsComponent>(self) lookup),
                    # a downstream cPhysicsWaker guard on self's physics ({0x20, 0x50/0x68})
                    # conjunctively blocks the path (verified on Transform:SetRotation).
                    if (
                        not p.via_vcall
                        and set(p.qword_vec_pairs) == {comp_vec_pair}
                        and waker_guard_offs.issubset(p.guard_offsets)
                        and waker_guard_offs.issubset(c_offs)
                    ):
                        continue
                    # For sleep-predicate vcall paths whose ONLY vector pair is mComponents
                    # (e.g. cEntity::SetParent's GetComponent<cInventoryComponent> check),
                    # a downstream sleep-manager guard ({mInWorld, mSleepEnabled}) conjunctively
                    # blocks TrySleepEntity -> OnEntityWake/OnEntitySleep.
                    if (
                        p.via_sleep_vcall
                        and set(p.qword_vec_pairs) == {comp_vec_pair}
                        and sleep_guard_offs.issubset(p.guard_offsets)
                        and sleep_guard_offs.issubset(c_offs)
                    ):
                        continue
                    bad.append(
                        f"MISSING_VEC_GUARD({','.join(f'+0x{a:x}/+0x{b:x}' for a, b in p.qword_vec_pairs)}): {p.path_str}"
                    )
                else:
                    if p.guard_offsets and not (p.guard_offsets & c_offs):
                        bad.append(
                            f"MISSING_FIELD_GUARD({','.join(f'+0x{o:x}' for o in sorted(p.guard_offsets)[:6])}): {p.path_str}"
                        )
                        continue
                    # STARVEJIT-63 guard audit: when UpdateEntityPosition gates TrySleepEntity
                    # behind a float squared-distance check on `tr + distance_pos_offset`
                    # (mWorldPos +0x50) and the C guard uses a float distance bypass (allowing
                    # mInWorld && mSleepEnabled to proceed when dsq <= 1.0f), the C guard MUST
                    # read `distance_pos_offset` (not mLocalPos +0x38)!
                    if (
                        p.via_sleep_vcall
                        and p.distance_pos_offset is not None
                        and cs.has_float_dist_guard
                        and p.distance_pos_offset not in c_offs
                    ):
                        bad.append(
                            f"MISSING_WORLDPOS_GUARD(+0x{p.distance_pos_offset:x}): {p.path_str}"
                        )
            return bad

        guard_audit_if_enabled = "SAFE_LEAF"
        allow_reason = ""
        if not has_any_t1:
            status = "TIER2_ONLY" if t2_found else "SAFE_LEAF"
            guard_audit_if_enabled = status
        else:
            uncovered_paths = audit_paths_against_c_guard()
            if not cs.has_reentry_guard:
                guard_audit_if_enabled = "UNGUARDED_REENTRY"
            elif uncovered_paths:
                guard_audit_if_enabled = "PARTIAL_GUARD"
            else:
                guard_audit_if_enabled = "GUARDED"

            # Check explicit allowlist ONLY if every Tier-1 path matches the exact
            # allowlisted devirtualized vcall target set (zero direct paths allowed).
            akey = (bin_img.name, cs.wrapper_fn, cs.rva_name)
            if (
                guard_audit_if_enabled in ("UNGUARDED_REENTRY", "PARTIAL_GUARD")
                and akey in CHECK_C_ALLOWLIST
                and not direct_t1_paths
                and vcall_t1_paths
            ):
                allowed_tgts, reason = CHECK_C_ALLOWLIST[akey]
                if all(p.branch_callee_fn in allowed_tgts for p in vcall_t1_paths):
                    guard_audit_if_enabled = "ALLOWLISTED"
                    allow_reason = reason
                    uncovered_paths = []

            status = "DISABLED_IN_SPEC" if cs.is_disabled else guard_audit_if_enabled

        findings.append(
            CheckCFinding(
                binary=bin_img.name,
                status=status,
                rva_name=cs.rva_name,
                rva=rva,
                wrapper_fn=cs.wrapper_fn,
                methods=cs.spec_methods,
                source_line=cs.source_line,
                is_disabled=cs.is_disabled,
                has_c_guard=cs.has_reentry_guard,
                c_guard_offsets=[f"0x{o:x}" for o in sorted(cs.guard_offsets)],
                direct_tier1_paths=direct_t1_paths,
                vcall_tier1_paths=vcall_t1_paths,
                tier2_sinks=sorted(t2_found),
                uncovered_paths=uncovered_paths,
                guard_audit_if_enabled=guard_audit_if_enabled,
                reached_funcs_direct=len(visited_dir),
                allowlist_reason=allow_reason,
            )
        )
    return findings


# ---------------------------------------------------------------------------
# Full Verification Suite Runner & Reporting
# ---------------------------------------------------------------------------
def run_verification_for_rev(
    repo: pathlib.Path,
    git_rev: str,
    bin_cli: BinaryImage,
    bin_srv: BinaryImage,
    bin_lin: BinaryImage,
    dll_img: Optional[BinaryImage],
    so_img: Optional[BinaryImage],
    checks: Set[str],
) -> Dict:
    t0 = time.perf_counter()
    rvas_h = read_repo_file_any(
        repo, ("dst/opt/sj_dst_win64_rvas.h", "dst/sj_dst_win64_rvas.h"), git_rev
    )
    win_c = read_repo_file_any(
        repo, ("dst/opt/sj_dst_opt_win64_server.c", "dst/sj_dst_opt_win64_server.c"), git_rev
    )
    lin_c = read_repo_file_any(
        repo, ("dst/opt/sj_dst_opt_linux.c", "dst/sj_dst_opt_linux.c"), git_rev
    )
    inj_win = read_repo_file_any(
        repo, ("dst/inject/sj_dst_inject_win64.c", "dst/sj_dst_inject_win64.c"), git_rev
    )
    inj_lin = read_repo_file_any(
        repo, ("dst/inject/sj_dst_inject.c", "dst/sj_dst_inject.c"), git_rev
    )

    rvas_map = parse_win64_rvas(rvas_h)
    lin_defs = parse_linux_defines(lin_c)
    win_funcs = parse_c_functions(win_c)
    lin_funcs = parse_c_functions(lin_c)

    win_specs, win_calls, win_nofpr = parse_win64_specs_and_calls(win_c, rvas_map, win_funcs)
    lin_specs, lin_calls, lin_nofpr = parse_linux_specs_and_calls(lin_c, lin_defs, lin_funcs)
    cli_sinks, srv_sinks, lin_sinks = parse_lua_sinks(inj_win, inj_lin)

    # Ensure component vtables discovered on game binaries
    if not bin_srv.comp_vtables:
        bin_srv.discover_component_vtables(
            (
                rvas_map["rm3.vtbl_comp_transform"][0],
                rvas_map["rm3.comp_getnet_null"][0],
                rvas_map["rm3.comp_getnet_this"][0],
            )
        )
    if not bin_cli.comp_vtables:
        bin_cli.discover_component_vtables(
            (
                rvas_map["rm3.vtbl_comp_transform"][1],
                rvas_map["rm3.comp_getnet_null"][1],
                rvas_map["rm3.comp_getnet_this"][1],
            )
        )
    if not bin_lin.comp_vtables:
        bin_lin.discover_component_vtables()
    # Ensure sleep-predicate vtables & TrySleepEntity dispatchers discovered on all 3 binaries
    if not bin_srv.sleep_vtables:
        bin_srv.discover_sleep_predicate_vtables()
    if not bin_cli.sleep_vtables:
        bin_cli.discover_sleep_predicate_vtables()
    if not bin_lin.sleep_vtables:
        bin_lin.discover_sleep_predicate_vtables()

    t_parse = time.perf_counter() - t0
    res: Dict = {
        "git_rev": git_rev,
        "parse_seconds": round(t_parse, 3),
        "counts": {
            "win64_specs": len(win_specs),
            "win64_engine_calls": len(win_calls),
            "win64_nofpr_wrappers": len(win_nofpr),
            "linux_specs": len(lin_specs),
            "linux_engine_calls": len(lin_calls),
            "linux_nofpr_wrappers": len(lin_nofpr),
            "win64_srv_comp_vtables": len(bin_srv.comp_vtables),
            "win64_cli_comp_vtables": len(bin_cli.comp_vtables),
            "linux_srv_comp_vtables": len(bin_lin.comp_vtables),
            "win64_srv_sleep_vtables": len(bin_srv.sleep_vtables),
            "win64_cli_sleep_vtables": len(bin_cli.sleep_vtables),
            "linux_srv_sleep_vtables": len(bin_lin.sleep_vtables),
            "win64_srv_sleep_dispatchers": len(bin_srv.sleep_vcall_fns),
            "win64_cli_sleep_dispatchers": len(bin_cli.sleep_vcall_fns),
            "linux_srv_sleep_dispatchers": len(bin_lin.sleep_vcall_fns),
        },
    }

    if "A" in checks:
        ta0 = time.perf_counter()
        a_srv = run_check_a(bin_srv, win_calls, use_cli_rva=False)
        a_cli = run_check_a(bin_cli, win_calls, use_cli_rva=True)
        a_lin = run_check_a(bin_lin, lin_calls, use_cli_rva=False)
        res["check_a_seconds"] = round(time.perf_counter() - ta0, 3)
        res["check_a"] = {
            "win64_srv": [dataclasses.asdict(x) for x in a_srv],
            "win64_cli": [dataclasses.asdict(x) for x in a_cli],
            "linux_srv": [dataclasses.asdict(x) for x in a_lin],
        }

    if "B" in checks and dll_img is not None and so_img is not None:
        tb0 = time.perf_counter()
        b_win = run_check_b(
            dll_img,
            win_nofpr,
            win_calls,
            [("win64_srv", bin_srv, False), ("win64_cli", bin_cli, True)],
        )
        b_lin = run_check_b(
            so_img,
            lin_nofpr,
            lin_calls,
            [("linux_srv", bin_lin, False)],
        )
        # Bonus: check all VM CCI_NOFPRCLOBBER symbols declared in vm/src/lj_ircall.h
        ircall_h = read_repo_file(repo, "vm/src/lj_ircall.h", git_rev)
        vm_nofpr_syms = re.findall(
            r"^\s*_\([^,]+,\s*([A-Za-z0-9_]+),[^\n]*\bCCI_NOFPRCLOBBER\b",
            ircall_h,
            re.M,
        )
        b_vm_dll = run_check_b(
            dll_img,
            {s: [f"VM:{s}"] for s in vm_nofpr_syms if s in dll_img.sym_to_rva},
            [],
            [],
        )
        b_vm_so = run_check_b(
            so_img,
            {s: [f"VM:{s}"] for s in vm_nofpr_syms if s in so_img.sym_to_rva},
            [],
            [],
        )
        # Negative self-test: prove Check B flags known FP-using wrappers when mislabeled NOFPRCLOBBER
        b_selftest_dll = run_check_b(
            dll_img, {"sj_srv_dir_tr_set_pos": ["SELFTEST:Transform:SetPosition"]}, win_calls, []
        )
        b_selftest_so = run_check_b(
            so_img, {"sj_dir_transform_set_pos": ["SELFTEST:Transform:SetPosition"]}, lin_calls, []
        )
        res["check_b_seconds"] = round(time.perf_counter() - tb0, 3)
        res["check_b"] = {
            "dbghelp_dll": [dataclasses.asdict(x) for x in b_win],
            "libstarvejit_dst_so": [dataclasses.asdict(x) for x in b_lin],
            "vm_cci_nofpr_dll": [dataclasses.asdict(x) for x in b_vm_dll],
            "vm_cci_nofpr_so": [dataclasses.asdict(x) for x in b_vm_so],
            "selftest_fp_wrapper_caught": {
                "dbghelp_dll": b_selftest_dll[0].status if b_selftest_dll else "N/A",
                "dbghelp_dll_sample": b_selftest_dll[0].violations[:2] if b_selftest_dll else [],
                "libstarvejit_dst_so": b_selftest_so[0].status if b_selftest_so else "N/A",
                "libstarvejit_dst_so_sample": b_selftest_so[0].violations[:2] if b_selftest_so else [],
            },
        }

    if "C" in checks:
        tc0 = time.perf_counter()
        c_srv = run_check_c(bin_srv, win_calls, srv_sinks, use_cli_rva=False)
        c_cli = run_check_c(bin_cli, win_calls, cli_sinks, use_cli_rva=True)
        c_lin = run_check_c(bin_lin, lin_calls, lin_sinks, use_cli_rva=False)
        res["check_c_seconds"] = round(time.perf_counter() - tc0, 3)

        def ser_c(lst: List[CheckCFinding]) -> List[Dict]:
            out = []
            for x in lst:
                d = dataclasses.asdict(x)
                for p in d["direct_tier1_paths"]:
                    p["guard_offsets"] = [f"0x{o:x}" for o in sorted(p["guard_offsets"])]
                    p["qword_vec_pairs"] = [[f"0x{a:x}", f"0x{b:x}"] for a, b in p["qword_vec_pairs"]]
                for p in d["vcall_tier1_paths"]:
                    p["guard_offsets"] = [f"0x{o:x}" for o in sorted(p["guard_offsets"])]
                    p["qword_vec_pairs"] = [[f"0x{a:x}", f"0x{b:x}"] for a, b in p["qword_vec_pairs"]]
                out.append(d)
            return out

        res["check_c"] = {
            "win64_srv": ser_c(c_srv),
            "win64_cli": ser_c(c_cli),
            "linux_srv": ser_c(c_lin),
        }

    res["total_analysis_seconds"] = round(time.perf_counter() - t0, 3)
    return res


def print_summary(res: Dict) -> None:
    rev = res["git_rev"]
    print(f"\n{'='*78}")
    print(f"StarveJIT Verifier #3 (tools/verify_bin_cfg.py) — Revision: {rev}")
    print(f"{'='*78}")
    c = res["counts"]
    print(
        f"Parsed: Win64 specs={c['win64_specs']} calls={c['win64_engine_calls']} nofpr={c['win64_nofpr_wrappers']} | "
        f"Linux specs={c['linux_specs']} calls={c['linux_engine_calls']} nofpr={c['linux_nofpr_wrappers']}"
    )
    print(
        f"Component vtables discovered: win64_srv={c['win64_srv_comp_vtables']}, "
        f"win64_cli={c['win64_cli_comp_vtables']}, linux_srv={c['linux_srv_comp_vtables']}"
    )
    print(
        f"Sleep-predicate vtables discovered: win64_srv={c['win64_srv_sleep_vtables']} "
        f"(dispatchers={c['win64_srv_sleep_dispatchers']}), "
        f"win64_cli={c['win64_cli_sleep_vtables']} (dispatchers={c['win64_cli_sleep_dispatchers']}), "
        f"linux_srv={c['linux_srv_sleep_vtables']} (dispatchers={c['linux_srv_sleep_dispatchers']})"
    )

    if "check_a" in res:
        print(f"\n--- CHECK A: ABI Arg-Count & Live-In Registers ({res['check_a_seconds']:.2f}s) ---")
        for bname, items in res["check_a"].items():
            crits = [x for x in items if x["severity"] == "CRITICAL"]
            warns = [x for x in items if x["severity"] == "WARN"]
            infos = [x for x in items if x["severity"] == "INFO"]
            oks = [x for x in items if x["severity"] == "OK"]
            print(
                f"  [{bname}] total={len(items)} OK={len(oks)} CRITICAL={len(crits)} "
                f"WARN(over-supplied)={len(warns)} INFO(external_plt)={len(infos)}"
            )
            for x in crits:
                print(
                    f"    [CRITICAL:{x['kind']}] {x['rva_name']} (0x{x['rva']:x}) in {x['wrapper_fn']}:{x['source_line']} "
                    f"{x['methods']} | C_prov={x['provided']} vs BIN_req={x['required']} | MISSING={x['missing']}"
                )
            for x in warns:
                print(
                    f"    [WARN:{x['kind']}] {x['rva_name']} (0x{x['rva']:x}) in {x['wrapper_fn']}:{x['source_line']} "
                    f"| C_prov={x['provided']} vs BIN_req={x['required']} | EXTRA={x['extra']}"
                )

    if "check_b" in res:
        print(f"\n--- CHECK B: SJ_DCALL_NOFPRCLOBBER XMM Purity ({res['check_b_seconds']:.2f}s) ---")
        for lname, items in res["check_b"].items():
            if lname == "selftest_fp_wrapper_caught":
                print(
                    f"  [selftest] dbghelp.dll={items['dbghelp_dll']} | "
                    f"libstarvejit_dst.so={items['libstarvejit_dst_so']}"
                )
                continue
            clean = [x for x in items if x["status"] == "CLEAN"]
            bad = [x for x in items if x["status"] != "CLEAN"]
            tot_insns = sum(x["insns_scanned"] for x in items)
            tot_fns = sum(x["functions_scanned"] for x in items)
            print(
                f"  [{lname}] wrappers={len(items)} CLEAN={len(clean)} VIOLATIONS={len(bad)} "
                f"(scanned {tot_fns} funcs / {tot_insns} insns)"
            )
            for x in bad:
                print(f"    [{x['status']}] {x['wrapper_fn']} {x['methods']}:")
                for v in x["violations"][:8]:
                    print(f"      {v}")

    if "check_c" in res:
        print(f"\n--- CHECK C: Transitive Lua Re-Entry BFS & C-Guard Cross-Check ({res['check_c_seconds']:.2f}s) ---")
        for bname, items in res["check_c"].items():
            by_st = collections.Counter(x["status"] for x in items)
            print(f"  [{bname}] total={len(items)} " + " ".join(f"{k}={v}" for k, v in sorted(by_st.items())))
            for x in items:
                if x["status"] in ("UNGUARDED_REENTRY", "PARTIAL_GUARD", "GUARDED", "ALLOWLISTED", "DISABLED_IN_SPEC", "TIER2_ONLY"):
                    tag = x["status"]
                    nd = len(x["direct_tier1_paths"])
                    nv = len(x["vcall_tier1_paths"])
                    print(
                        f"    [{tag}] {x['rva_name']} (0x{x['rva']:x}) in {x['wrapper_fn']}:{x['source_line']} "
                        f"{x['methods']} | direct_t1={nd} vcall_t1={nv} tier2={len(x['tier2_sinks'])} c_guard={x['has_c_guard']}"
                        + (f" (if_enabled={x['guard_audit_if_enabled']})" if tag == "DISABLED_IN_SPEC" else "")
                    )
                    if tag == "ALLOWLISTED" and x.get("allowlist_reason"):
                        print(f"      allowlist: {x['allowlist_reason']}")
                    for up in x["uncovered_paths"][:5]:
                        print(f"      UNCOVERED: {up}")
                    if tag in ("GUARDED", "DISABLED_IN_SPEC"):
                        for p in x["direct_tier1_paths"][:3]:
                            print(f"      path: {p['path_str']} (vec_pairs={p['qword_vec_pairs']})")
                        for p in x["vcall_tier1_paths"][:3]:
                            extra = f" dist_pos=0x{p['distance_pos_offset']:x}" if p.get("distance_pos_offset") is not None else ""
                            print(f"      vcall: {p['path_str']} (vec_pairs={p['qword_vec_pairs']}{extra})")


def evaluate_strict_failures(res: Dict) -> List[str]:
    """Return list of strict-mode failure descriptions (empty == PASS)."""
    failures: List[str] = []
    if "check_a" in res:
        for bname, items in res["check_a"].items():
            crits = [x for x in items if x["severity"] == "CRITICAL"]
            if crits:
                failures.append(f"Check A [{bname}]: {len(crits)} CRITICAL ABI mismatch(es)")
    if "check_b" in res:
        for lname, items in res["check_b"].items():
            if lname == "selftest_fp_wrapper_caught":
                for k in ("dbghelp_dll", "libstarvejit_dst_so"):
                    if items.get(k) != "XMM_VIOLATION":
                        failures.append(f"Check B selftest [{k}]: expected XMM_VIOLATION, got {items.get(k)}")
                continue
            bad = [x for x in items if x["status"] != "CLEAN"]
            if bad:
                failures.append(f"Check B [{lname}]: {len(bad)} NOFPRCLOBBER violation(s)")
    if "check_c" in res:
        for bname, items in res["check_c"].items():
            ung = [x for x in items if x["status"] == "UNGUARDED_REENTRY"]
            part = [x for x in items if x["status"] == "PARTIAL_GUARD"]
            if ung:
                failures.append(f"Check C [{bname}]: {len(ung)} UNGUARDED_REENTRY")
            if part:
                failures.append(f"Check C [{bname}]: {len(part)} PARTIAL_GUARD")
    return failures


def main() -> int:
    ap = argparse.ArgumentParser(description="StarveJIT Verifier #3: Static Binary CFG Analyzer")
    ap.add_argument("--repo", type=pathlib.Path, default=DEFAULT_REPO)
    ap.add_argument(
        "--rev",
        default="WORKTREE",
        help="Git revision to analyze, or WORKTREE for current files (default: WORKTREE)",
    )
    ap.add_argument("--recall-v115", action="store_true", help="Run BOTH v1.1.5 recall and target rev scan")
    ap.add_argument("--checks", default="A,B,C", help="Comma-separated checks to run (A,B,C)")
    ap.add_argument("--bin-cli", type=pathlib.Path, default=DEFAULT_BIN_WIN64_CLI)
    ap.add_argument("--bin-srv", type=pathlib.Path, default=DEFAULT_BIN_WIN64_SRV)
    ap.add_argument("--bin-lin", type=pathlib.Path, default=DEFAULT_BIN_LINUX_SRV)
    ap.add_argument("--dll", type=pathlib.Path, default=DEFAULT_DBGHELP_DLL)
    ap.add_argument("--so", type=pathlib.Path, default=DEFAULT_LIBSTARVEJIT_SO)
    ap.add_argument("--json", type=pathlib.Path, default=None, help="Optional JSON output path")
    ap.add_argument(
        "--require-dst",
        action="store_true",
        help="Fail with exit code 2 if DST Build 765779 game binaries are not present",
    )
    ap.add_argument(
        "--strict",
        action="store_true",
        help="Exit non-zero if any Check A CRITICAL, Check B violation, or Check C UNGUARDED_REENTRY/PARTIAL_GUARD exists",
    )
    args = ap.parse_args()

    checks = {c.strip().upper() for c in args.checks.split(",") if c.strip()}
    t_total = time.perf_counter()

    # Auto-skip cleanly on machines without Steam DST Build 765779 installed unless --require-dst
    missing_dst = [
        (label, p)
        for label, p in (
            ("win64_cli", args.bin_cli),
            ("win64_srv", args.bin_srv),
            ("linux_srv", args.bin_lin),
        )
        if not p.is_file()
    ]
    if missing_dst:
        desc = ", ".join(f"{lbl}={p}" for lbl, p in missing_dst)
        if args.require_dst:
            print(f"[ERROR] Missing required DST Build 765779 binary(ies): {desc}", file=sys.stderr)
            return 2
        print(
            f"[SKIP] DST Build 765779 binary(ies) not found ({desc}); "
            f"skipping static binary CFG verification (pass --require-dst to fail)."
        )
        return 0

    if "B" in checks:
        missing_libs = [
            (lbl, p)
            for lbl, p in (("dbghelp.dll", args.dll), ("libstarvejit_dst.so", args.so))
            if not p.is_file()
        ]
        if missing_libs:
            desc = ", ".join(f"{lbl}={p}" for lbl, p in missing_libs)
            print(
                f"[ERROR] Missing StarveJIT compiled library(ies) for Check B: {desc}\n"
                f"        Build with: make dst dst-win64",
                file=sys.stderr,
            )
            return 2

    print("Loading & disassembling Build 765779 binaries...")
    t_load = time.perf_counter()
    bin_srv = BinaryImage("win64_srv", args.bin_srv, is_pe=True, abi="win64")
    bin_cli = BinaryImage("win64_cli", args.bin_cli, is_pe=True, abi="win64")
    bin_lin = BinaryImage("linux_srv", args.bin_lin, is_pe=False, abi="sysv")
    dll_img = None
    so_img = None
    if "B" in checks:
        dll_img = BinaryImage("dbghelp.dll", args.dll, is_pe=True, abi="win64")
        dll_img.load_symbols()
        so_img = BinaryImage("libstarvejit_dst.so", args.so, is_pe=False, abi="sysv")
        so_img.load_symbols()
    load_sec = time.perf_counter() - t_load
    print(f"Loaded & disassembled all binaries in {load_sec:.2f}s.")

    all_out: Dict = {"load_seconds": round(load_sec, 3), "runs": {}}
    if args.recall_v115:
        res_115 = run_verification_for_rev(
            args.repo, "v1.1.5", bin_cli, bin_srv, bin_lin, None, None, checks - {"B"}
        )
        print_summary(res_115)
        all_out["runs"]["v1.1.5"] = res_115

        res_target = run_verification_for_rev(
            args.repo, args.rev, bin_cli, bin_srv, bin_lin, dll_img, so_img, checks
        )
        print_summary(res_target)
        all_out["runs"][args.rev] = res_target
    else:
        res_target = run_verification_for_rev(
            args.repo, args.rev, bin_cli, bin_srv, bin_lin, dll_img, so_img, checks
        )
        print_summary(res_target)
        all_out["runs"][args.rev] = res_target

    tot_sec = time.perf_counter() - t_total
    all_out["total_wall_seconds"] = round(tot_sec, 3)
    print(f"\nTotal wall-clock runtime: {tot_sec:.2f}s")

    if args.json:
        args.json.parent.mkdir(parents=True, exist_ok=True)
        args.json.write_text(json.dumps(all_out, indent=2), encoding="utf-8")
        print(f"Saved JSON report to {args.json}")

    if args.strict:
        strict_failures = evaluate_strict_failures(res_target)
        if strict_failures:
            print("\n[FAIL] --strict verification failed:", file=sys.stderr)
            for msg in strict_failures:
                print(f"  - {msg}", file=sys.stderr)
            return 1
        print("\n[PASS] --strict verification passed (0 CRITICAL, 0 NOFPR violations, 0 UNGUARDED_REENTRY, 0 PARTIAL_GUARD).")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
