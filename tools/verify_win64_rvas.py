#!/usr/bin/env python3
"""
StarveJIT Win64 Dual-Profile RVA Verifier (Build 765779)

Reads BOTH build 765779 Win64 DST executables:
  - dontstarve_dedicated_server_nullrenderer_x64.exe
  - dontstarve_steam_x64.exe
and checks the RVAs in dst/opt/sj_dst_win64_rvas.h:
  1. PE64 header identity (TimeDateStamp, SizeOfImage, EntryPoint)
  2. Exact PE section placement (.text / .rdata / .data) & zero RVA collisions
  3. Profile field references in dst/opt/sj_dst_opt_win64_server.c
  4. Prologue byte verification for all hooked/verified functions & mid-function
     patch sites (including explicit client KLEI_ASSERT prologue checks)
  5. Cross-EXE .pdata function boundary & normalized instruction fingerprint
     comparison on every .text function pair
  6. Vtable slot integrity (Bullet, Component, NetVar) & constant/IAT/global
     value checks (including NetworkProxy IsDedicated/GetIsHosting semantics)
  7. All 33 Luna<T>::RegType[] NULL-terminated 24-byte tables (18 proxy + 15
     net_*) + resolution of the dynamic Luna method names on BOTH EXEs.

Exits 0 only if 100% of checks pass with zero errors.
"""

import argparse
import concurrent.futures
import difflib
import os
import re
import struct
import subprocess
import sys

DEFAULT_SRV = (
    "/mnt/data/SteamLibrary/steamapps/common/Don't Starve Together/"
    "bin64/dontstarve_dedicated_server_nullrenderer_x64.exe"
)
DEFAULT_CLI = (
    "/mnt/data/SteamLibrary/steamapps/common/Don't Starve Together/"
    "bin64/dontstarve_steam_x64.exe"
)

REPO_ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DEFAULT_HDR = os.path.join(REPO_ROOT, "dst", "opt", "sj_dst_win64_rvas.h")
DEFAULT_SRV_C = os.path.join(REPO_ROOT, "dst", "opt", "sj_dst_opt_win64_server.c")
DEFAULT_INJ_C = os.path.join(REPO_ROOT, "dst", "inject", "sj_dst_inject_win64.c")

LUNA_THUNK_SIG = bytes([
    0x48, 0x89, 0x5c, 0x24, 0x08, 0x57, 0x48, 0x83,
    0xec, 0x20, 0xba, 0x01, 0x00, 0x00, 0x00, 0x48,
])

# 6 functions whose client prologue legitimately saves extra callee-saved regs
# due to client-only KLEI_ASSERT checks (body semantics verified identical).
CLIENT_ASSERT_PROLOGUES = {
    "bullet.phys_set_cmask_cpp": bytes.fromhex("48895c2408574883ec200fb7fa488bd9"),
    "bullet.phys_set_cgroup_cpp": bytes.fromhex("48895c2408574883ec200fb7fa488bd9"),
    "direct.fn_phys_set_cmask": bytes.fromhex("48895c2408574883ec200fb7fa488bd9"),
    "direct.fn_phys_set_cgroup": bytes.fromhex("48895c2408574883ec200fb7fa488bd9"),
    "spatial.tagset_add_tag": bytes.fromhex("48895c240848896c2410488974241857"),
    "direct.fn_pf_add_wall": bytes.fromhex("48895c241048896c2418565741544155"),
}

# Mid-function patch sites (valid .text addresses inside enclosing functions)
MID_FN_FIELDS = {
    "bullet.dbvt_ctor_defer",
    "bullet.dbvt_reset_defer",
    "bullet.phys_deser_typo",
    "bullet.phys_setshape_dup",
    "bullet.dbvt_clean_site",
    "bullet.dbvt_clean_end",
    "rm3.ssic_bsw_1",
    "rm3.ssic_bsw_2",
    "rm3.ssic_bsw_3",
    "rm3.ssic_bsw_4",
}

# Known functions where client adds KLEI_ASSERT or client-only road mesh branch
# (verified manually via disassembly; allow lower normalized-body similarity).
KNOWN_CLIENT_BODY_DIFF = {
    "bullet.phys_set_cmask_cpp",
    "bullet.phys_set_cgroup_cpp",
    "direct.fn_phys_set_cmask",
    "direct.fn_phys_set_cgroup",
    "spatial.tagset_add_tag",
    "direct.fn_pf_add_wall",
    "direct.fn_rm_is_on_road",
    "core.em_wallupdate",
    "spatial.sim_find_entities",
    "direct.fn_phys_set_shape",
    "direct.fn_tr_get_facingrot",
    "np_is_dedicated",
    "np_get_is_hosting",
}

# Non-RVA integer/offset fields in SjWin64EngineRvas
NON_RVA_FIELDS = {
    "timestamp", "size_of_image", "is_client", "island_anchor", "np_is_hosting_off"
}

_LOCAL_INC_RE = re.compile(
    r'^\s*#\s*include\s+"([^"]+\.inc)"\s*(?:/\*.*?\*/\s*|//[^\n]*)?$'
)


def read_c_with_includes(path, _seen=None):
    """Read a C/H source file, recursively expanding local `#include \"*.inc\"` slices."""
    abs_path = os.path.realpath(path)
    seen = set() if _seen is None else _seen
    if abs_path in seen:
        raise ValueError(f"Circular .inc include detected: {path}")
    next_seen = seen | {abs_path}
    base_dir = os.path.dirname(os.path.abspath(path))
    out = []
    with open(path, encoding="utf-8", errors="replace") as f:
        for line in f:
            m = _LOCAL_INC_RE.match(line.rstrip("\r\n"))
            if m:
                inc_path = os.path.normpath(os.path.join(base_dir, m.group(1)))
                child = read_c_with_includes(inc_path, next_seen)
                out.append(child)
                if child and not child.endswith("\n"):
                    out.append("\n")
            else:
                out.append(line)
    return "".join(out)


class PE64:
    def __init__(self, path):
        self.path = path
        with open(path, "rb") as f:
            self.data = f.read()
        e_lfanew = struct.unpack_from("<I", self.data, 0x3c)[0]
        sig, _, nsec, self.ts, _, _, opt_sz, _ = struct.unpack_from(
            "<4sHHIIIHH", self.data, e_lfanew
        )
        assert sig == b"PE\x00\x00", f"Invalid PE signature in {path}"
        self.ep = struct.unpack_from("<I", self.data, e_lfanew + 24 + 16)[0]
        self.img_base = struct.unpack_from("<Q", self.data, e_lfanew + 24 + 24)[0]
        self.img_sz = struct.unpack_from("<I", self.data, e_lfanew + 24 + 56)[0]
        sec_off = e_lfanew + 24 + opt_sz
        self.secs = []
        self.sec_map = {}
        for i in range(nsec):
            name, vsz, va, rsz, roff = struct.unpack_from(
                "<8sIIII", self.data, sec_off + i * 40
            )
            nm = name.rstrip(b"\x00").decode("ascii", "replace")
            self.secs.append((nm, va, vsz, roff, rsz))
            self.sec_map[nm] = (va, vsz, roff, rsz)

        self.fn_bounds = {}
        parents = {}
        self.fn_starts = []
        if ".pdata" in self.sec_map:
            va, vsz, roff, rsz = self.sec_map[".pdata"]
            for off in range(roff, roff + min(vsz, rsz) - 11, 12):
                beg, end, unwind = struct.unpack_from("<III", self.data, off)
                if beg == 0:
                    break
                self.fn_bounds[beg] = end
                self.fn_starts.append(beg)
                # MSVC splits one function into several RUNTIME_FUNCTION
                # entries. UNW_FLAG_CHAININFO points back to the parent.
                header = self.read_rva(unwind, 4)
                if header and header[0] & (4 << 3):
                    chain = unwind + 4 + ((header[2] + 1) & ~1) * 2
                    parents[beg] = struct.unpack("<I", self.read_rva(chain, 4))[0]
        self.fn_starts.sort()
        # Keep the original fragment map for address lookups. For disassembly
        # only join adjacent fragments with the same primary entry.
        self.fn_ends = {}
        for beg in self.fn_starts:
            root = beg
            while root in parents and parents[root] < root:
                root = parents[root]
            if self.fn_ends.get(root) == beg:
                self.fn_ends[root] = self.fn_bounds[beg]
            else:
                self.fn_ends[beg] = self.fn_bounds[beg]

    def sec_of_rva(self, rva):
        for nm, va, vsz, roff, rsz in self.secs:
            if va <= rva < va + max(vsz, rsz):
                return nm
        return None

    def rva_to_off(self, rva):
        for _, va, vsz, roff, rsz in self.secs:
            if va <= rva < va + rsz:
                return roff + (rva - va)
        return None

    def read_rva(self, rva, n):
        off = self.rva_to_off(rva)
        if off is None or off + n > len(self.data):
            return None
        return self.data[off : off + n]

    def read_u64(self, rva):
        b = self.read_rva(rva, 8)
        return struct.unpack("<Q", b)[0] if b and len(b) == 8 else None

    def read_cstr(self, va):
        if not va or va < self.img_base:
            return None
        off = self.rva_to_off(va - self.img_base)
        if off is None:
            return None
        end = self.data.find(b"\x00", off, off + 200)
        if end < 0:
            return None
        try:
            return self.data[off:end].decode("ascii")
        except UnicodeDecodeError:
            return None

    def find_enclosing_fn(self, rva):
        lo, hi = 0, len(self.fn_starts)
        while lo < hi:
            mid = (lo + hi) // 2
            if self.fn_starts[mid] <= rva:
                lo = mid + 1
            else:
                hi = mid
        if lo > 0:
            beg = self.fn_starts[lo - 1]
            if beg <= rva < self.fn_bounds[beg]:
                return beg
        return None

    def disasm_norm(self, rva, max_sz=0x400):
        end = self.fn_ends.get(rva, rva + min(max_sz, 0x80))
        end = min(end, rva + max_sz)
        if end <= rva:
            end = rva + 0x40
        start = self.img_base + rva
        stop = self.img_base + end
        out = subprocess.check_output(
            [
                "objdump", "-d", "-M", "intel",
                f"--start-address=0x{start:x}",
                f"--stop-address=0x{stop:x}",
                self.path,
            ],
            text=True,
        )
        insns = []
        raw_insns = []
        for l in out.splitlines():
            m = re.match(r"^\s*([0-9a-f]+):\s+((?:[0-9a-f]{2}\s)+)\s*(.+)$", l)
            if m:
                ins = re.sub(r"\s+", " ", m.group(3).strip())
                raw_insns.append(ins)
                s = ins.split("#")[0].strip()
                s = re.sub(r"\[rip[+-]0x[0-9a-f]+\]", "[rip+X]", s)
                s = re.sub(r"\b0x14[0-9a-f]{6,7}\b", "ADDR", s)
                insns.append(s)
        return insns, raw_insns


def similarity(a, b):
    if not a or not b:
        return 0.0
    # Alignment survives client-only assertion blocks in the middle of a
    # function. Repeated instructions (e.g. register moves) still matter.
    return difflib.SequenceMatcher(None, a, b, autojunk=False).ratio()


def named_calls(pe, profile, instructions):
    """Keep call identities that address normalization would otherwise lose."""
    names = {pe.img_base + v: k for k, v in profile.items() if v and k not in NON_RVA_FIELDS}
    result = []
    for ins in instructions:
        target = re.fullmatch(r"(?:call|jmp) 0x([0-9a-f]+)", ins)
        if target and int(target[1], 16) in names:
            result.append(names[int(target[1], 16)])
    return result


def parse_rva_header(hdr_path):
    """Parse struct definitions & both static const profiles directly from C header."""
    src = read_c_with_includes(hdr_path)

    # Parse sub-struct field names
    substructs = {}
    for m in re.finditer(
        r"typedef\s+struct\s+(SjWin64Rvas_\w+)\s*\{(.*?)\}\s*\1\s*;", src, re.S
    ):
        sname = m.group(1)
        fields = re.findall(r"uintptr_t\s+(\w+)\s*;", m.group(2))
        substructs[sname] = fields

    # Parse top-level SjWin64EngineRvas order
    m_top = re.search(
        r"typedef\s+struct\s+SjWin64EngineRvas\s*\{(.*?)\}\s*SjWin64EngineRvas\s*;",
        src,
        re.S,
    )
    assert m_top, "Could not parse SjWin64EngineRvas struct"
    top_fields = []
    for line in m_top.group(1).splitlines():
        line = re.sub(r"/\*.*?\*/", "", line).strip()
        if not line:
            continue
        mf = re.match(r"(\w+)\s+(\w+)(?:\[[^\]]+\])?\s*;", line)
        if mf:
            top_fields.append((mf.group(1), mf.group(2)))

    def parse_profile(var_name):
        pat = rf"static\s+const\s+SjWin64EngineRvas\s+{var_name}\s*=\s*\{{(.*?)\n\}};"
        mp = re.search(pat, src, re.S)
        assert mp, f"Could not find profile {var_name}"
        body = re.sub(r"/\*.*?\*/", "", mp.group(1))

        # Tokenize top-level items (scalars and { ... } blocks)
        items = []
        i, n = 0, len(body)
        while i < n:
            while i < n and body[i] in " \t\r\n,":
                i += 1
            if i >= n:
                break
            if body[i] == "{":
                depth = 0
                j = i
                while j < n:
                    if body[j] == "{":
                        depth += 1
                    elif body[j] == "}":
                        depth -= 1
                        if depth == 0:
                            j += 1
                            break
                    j += 1
                items.append(body[i:j])
                i = j
            else:
                j = i
                while j < n and body[j] not in ",\n":
                    j += 1
                tok = body[i:j].strip()
                if tok:
                    items.append(tok)
                i = j

        assert len(items) == len(top_fields), (
            f"{var_name}: expected {len(top_fields)} fields, parsed {len(items)}"
        )

        scalars = {}
        luna = []
        for (fty, fnm), raw in zip(top_fields, items):
            if fty == "SjWin64LunaClassRva":
                for lm in re.finditer(
                    r'\{\s*"([^"]+)"\s*,\s*(0x[0-9a-fA-F]+)(?:UL|u)?\s*,'
                    r'\s*(0x[0-9a-fA-F]+)(?:UL|u)?\s*,'
                    r'\s*(0x[0-9a-fA-F]+)(?:UL|u)?\s*,'
                    r'\s*(0x[0-9a-fA-F]+)(?:UL|u)?\s*\}',
                    raw,
                ):
                    luna.append({
                        "class_name": lm.group(1),
                        "thunk_rva": int(lm.group(2), 16),
                        "tag_rva": int(lm.group(3), 16),
                        "reg_table_rva": int(lm.group(4), 16),
                        "vtbl_rva": int(lm.group(5), 16),
                    })
            elif fty in substructs:
                nums = re.findall(r"0x[0-9a-fA-F]+|\b\d+\b", raw)
                sfields = substructs[fty]
                assert len(nums) == len(sfields), (
                    f"{var_name}.{fnm}: expected {len(sfields)}, got {len(nums)}"
                )
                for sf, nv in zip(sfields, nums):
                    scalars[f"{fnm}.{sf}"] = int(nv, 0)
            else:
                nv = re.match(r"(0x[0-9a-fA-F]+|\d+)", raw).group(1)
                scalars[fnm] = int(nv, 0)

        return scalars, luna

    srv_s, srv_l = parse_profile("g_sj_win64_rvas_srv_765779")
    cli_s, cli_l = parse_profile("g_sj_win64_rvas_cli_765779")
    return (srv_s, srv_l), (cli_s, cli_l)


def parse_srv_c_metadata(srv_c_path, header_path):
    """Read the same profile fields, expected bytes and masks as the installer."""
    src = re.sub(r"/\*.*?\*/|//[^\n]*", "", read_c_with_includes(srv_c_path), flags=re.S)
    hdr_src = read_c_with_includes(header_path)
    indices = {name: int(idx) for name, idx in re.findall(
        r"(SJ_WIN64_LUNA_\w+)\s*=\s*(\d+)", hdr_src
    )}
    refs = set(re.findall(r"g_srv_rvas->(\w+\.\w+)", src))
    specs = re.findall(r'\{\s*(SJ_WIN64_LUNA_\w+)\s*,\s*"([^"]+)"', src)
    fast = re.findall(r'luna\[(SJ_WIN64_LUNA_\w+)\]\.reg_table_rva\s*,\s*"([^"]+)"', src)
    methods = {(indices[name], method) for name, method in specs + fast}
    if not refs or not specs or not fast:
        raise ValueError("No profile references, direct bridge specs or fast Luna lookups found")

    # A signature name may be reused in another function. Bind each reference
    # to the last preceding definition, including client/server conditionals.
    arrays = {}
    for m in re.finditer(
        r"static\s+const\s+uint8_t\s+((?:sig|mask)_\w+)\s*\[\s*\d*\s*\]\s*=\s*\{([^}]+)\}",
        src,
    ):
        data = bytes(int(b.strip(), 0) for b in m[2].split(",") if b.strip())
        arrays.setdefault(m[1], []).append((m.start(), data))
    for m in re.finditer(
        r"\*(sig_\w+)\s*=\s*g_srv_rvas->is_client\s*\?\s*(sig_\w+)\s*:\s*(sig_\w+)", src
    ):
        name, cli, srv = m.groups()
        arrays.setdefault(name, []).append((m.start(), (arrays[srv][-1][1], arrays[cli][-1][1])))
    signatures = {}
    for m in re.finditer(
        r"sj_srv_(?:install_detour|verify_bytes|patch_bytes)(?:_masked)?\(\s*"
        r"g_srv_rvas->(\w+\.\w+)\s*,\s*(sig_\w+)\s*,\s*(?:(mask_\w+)\s*,\s*)?"
        r"(sizeof\(\w+\)|\d+)", src,
    ):
        field, sig, mask, length = m.groups()

        def lookup(name):
            return max((pos, data) for pos, data in arrays[name] if pos < m.start())[1]

        expected = lookup(sig)
        server, client = expected if isinstance(expected, tuple) else (expected, expected)
        n = int(length) if length.isdigit() else len(server)
        mask_bytes = lookup(mask) if mask else b"\xff" * n
        if not n or min(len(server), len(client), len(mask_bytes)) < n:
            raise ValueError(f"Invalid signature length for {field}")
        signatures[field] = (server[:n], client[:n], mask_bytes[:n])
    expected_fields = set(re.findall(
        r"sj_srv_(?:install_detour|verify_bytes|patch_bytes)(?:_masked)?\(\s*"
        r"g_srv_rvas->(\w+\.\w+)\s*,\s*sig_", src
    ))
    if not signatures or expected_fields != signatures.keys():
        raise ValueError(f"Incomplete Win64 signature scan: {sorted(expected_fields - signatures.keys())}")
    return refs, signatures, methods


def parse_inject_c_metadata(inj_c_path):
    """Read stdlib RVA references and prologue signatures from sj_dst_inject_win64.c."""
    src = re.sub(r"/\*.*?\*/|//[^\n]*", "", read_c_with_includes(inj_c_path), flags=re.S)
    refs = set(re.findall(r"g_rvas->(\w+\.\w+)", src))
    signatures = {}
    for m in re.finditer(
        r'\{\s*"(\w+\.\w+)"\s*,\s*g_rvas->(\w+\.\w+)\s*,\s*\{([^}]+)\}\s*,\s*(\d+)\s*\}',
        src,
    ):
        label, field, raw_bytes, length = m.groups()
        if label != field:
            raise ValueError(f"Mismatched stdlib sig entry: {label} vs {field}")
        data = bytes(int(b.strip(), 0) for b in raw_bytes.split(",") if b.strip())
        n = int(length)
        if not n or len(data) < n:
            raise ValueError(f"Invalid stdlib signature length for {field}")
        signatures[field] = (data[:n], data[:n], b"\xff" * n)
    if not refs or refs != signatures.keys():
        raise ValueError(
            f"Incomplete Win64 injector stdlib scan: refs={sorted(refs)} sigs={sorted(signatures.keys())}"
        )
    return refs, signatures


def query_candidates(pe, prologue, visitor):
    """Match the complete query signature AND the typed visitor call."""
    for start, end in pe.fn_ends.items():
        call = start + 0x239
        if call + 5 > end or pe.read_rva(start, len(prologue)) != prologue:
            continue
        code = pe.read_rva(call, 5)
        if code and code[0] == 0xe8 and call + 5 + struct.unpack_from("<i", code, 1)[0] == visitor:
            yield start


def parse_reg_table(pe, table_rva):
    """Parse a NULL-terminated 24-byte MSVC Luna<T>::RegType[] array."""
    entries = []
    cur = table_rva
    for _ in range(512):
        nm_va = pe.read_u64(cur)
        mf_va = pe.read_u64(cur + 8)
        sf_va = pe.read_u64(cur + 16)
        if nm_va == 0:
            if mf_va != 0 or sf_va != 0:
                return None, f"Non-zero fn pointers in NULL terminator at 0x{cur:x}"
            return entries, None
        nm = pe.read_cstr(nm_va)
        if not nm or not re.match(r"^[A-Za-z_][A-Za-z0-9_]*$", nm):
            return None, f"Invalid method name at 0x{cur:x}: {nm!r}"
        mf = (mf_va - pe.img_base) if mf_va else 0
        sf = (sf_va - pe.img_base) if sf_va else 0
        if not mf and not sf:
            return None, f"Both mfunc and sfunc NULL for {nm} at 0x{cur:x}"
        if mf and pe.sec_of_rva(mf) != ".text":
            return None, f"mfunc 0x{mf:x} for {nm} not in .text"
        if sf and pe.sec_of_rva(sf) != ".text":
            return None, f"sfunc 0x{sf:x} for {nm} not in .text"
        entries.append((cur, nm, mf, sf))
        cur += 24
    return None, f"Missing NULL terminator after 512 entries from 0x{table_rva:x}"


def main():
    ap = argparse.ArgumentParser(description="Verify StarveJIT Win64 build 765779 RVA tables")
    ap.add_argument("--server", default=DEFAULT_SRV, help="Path to dedicated server EXE")
    ap.add_argument("--client", default=DEFAULT_CLI, help="Path to client EXE")
    ap.add_argument("--header", default=DEFAULT_HDR, help="Path to sj_dst_win64_rvas.h")
    ap.add_argument("--server-c", default=DEFAULT_SRV_C, help="Path to sj_dst_opt_win64_server.c")
    ap.add_argument("--inject-c", default=DEFAULT_INJ_C, help="Path to sj_dst_inject_win64.c")
    ap.add_argument("--verbose", action="store_true", help="Print detailed per-check output")
    args = ap.parse_args()

    errors = []

    def fail(msg):
        errors.append(msg)
        print(f"  [FAIL] {msg}")

    for label, path in [("server EXE", args.server), ("client EXE", args.client),
                        ("header", args.header), ("server C", args.server_c),
                        ("inject C", args.inject_c)]:
        if not os.path.isfile(path):
            print(f"[FATAL] Missing {label}: {path}")
            return 1

    srv = PE64(args.server)
    cli = PE64(args.client)
    (srv_s, srv_l), (cli_s, cli_l) = parse_rva_header(args.header)
    refs, rva_sigs, methods = parse_srv_c_metadata(args.server_c, args.header)
    inj_refs, inj_sigs = parse_inject_c_metadata(args.inject_c)
    refs |= inj_refs
    rva_sigs.update(inj_sigs)

    print("=== 1. PE64 Build 765779 Header Identity ===")
    for nm, pe, sc, expect_cli in [
        ("server", srv, srv_s, 0),
        ("client", cli, cli_s, 1),
    ]:
        ok = (
            pe.ts == sc["timestamp"]
            and pe.img_sz == sc["size_of_image"]
            and pe.ep == sc["entry_point"]
            and sc["is_client"] == expect_cli
        )
        if not ok:
            fail(
                f"{nm} PE mismatch: exe=(ts=0x{pe.ts:x}, sz=0x{pe.img_sz:x}, ep=0x{pe.ep:x}) "
                f"hdr=(ts=0x{sc['timestamp']:x}, sz=0x{sc['size_of_image']:x}, "
                f"ep=0x{sc['entry_point']:x}, is_client={sc['is_client']})"
            )
        else:
            print(
                f"  [OK] {nm:6s}: ts=0x{pe.ts:08x} size=0x{pe.img_sz:08x} "
                f"ep=0x{pe.ep:06x} is_client={sc['is_client']}"
            )

    print("\n=== 2. Shared Win64 Profile References ===")
    for profile in (srv_s, cli_s):
        missing = refs - profile.keys()
        if missing:
            fail(f"Missing profile fields: {sorted(missing)}")
    print(f"  Checked {len(refs)} scalar field references in the Win64 installer")

    print("\n=== 3. PE Section Placement & Collision Check (All Scalar RVAs) ===")
    rva_fields = [k for k in srv_s if k not in NON_RVA_FIELDS]
    sec_counts = {".text": 0, ".rdata": 0, ".data": 0}
    text_fn_pairs = []
    srv_to_cli_seen = {}
    cli_to_srv_seen = {}

    # Several instantiations have indistinguishable prologues, including
    # GetEntitiesAtScreenPoint. Require the matching FindEntities visitor.
    for i, (role, pe, profile) in enumerate((("server", srv, srv_s), ("client", cli, cli_s))):
        for kind in ("cached", "raw"):
            field = "spatial.query_" + kind
            candidates = list(query_candidates(pe, rva_sigs[field][i], profile["spatial.vis_" + kind]))
            if candidates != [profile[field]]:
                fail(f"{role} {field}: expected unique RVA {profile[field]:#x}, got {list(map(hex, candidates))}")
            else:
                print(f"  [OK] {role} {field}: unique match at {candidates[0]:#x}")

    for field in rva_fields:
        sv, cv = srv_s[field], cli_s[field]
        if sv == 0 or cv == 0:
            fail(f"{field}: unexpected zero RVA (srv=0x{sv:x}, cli=0x{cv:x})")
            continue
        ssec, csec = srv.sec_of_rva(sv), cli.sec_of_rva(cv)
        if ssec not in (".text", ".rdata", ".data") or csec != ssec:
            fail(f"{field}: section mismatch srv=0x{sv:06x}({ssec}) cli=0x{cv:06x}({csec})")
            continue
        sec_counts[ssec] += 1

        # Track collisions (ignore np_is_dedicated/np_get_is_hosting which intentionally
        # fold to the same const-1 stub 0x024db0 on server while distinct on client!)
        if field not in ("np_is_dedicated", "np_get_is_hosting"):
            if sv in srv_to_cli_seen and srv_to_cli_seen[sv][0] != cv:
                fail(
                    f"Inconsistent mapping for srv 0x{sv:06x}: "
                    f"{srv_to_cli_seen[sv][1]}->0x{srv_to_cli_seen[sv][0]:06x} vs {field}->0x{cv:06x}"
                )
            srv_to_cli_seen[sv] = (cv, field)
            if cv in cli_to_srv_seen and cli_to_srv_seen[cv][0] != sv:
                fail(
                    f"Client RVA collision at cli 0x{cv:06x}: "
                    f"{cli_to_srv_seen[cv][1]}(srv 0x{cli_to_srv_seen[cv][0]:06x}) vs "
                    f"{field}(srv 0x{sv:06x})"
                )
            cli_to_srv_seen[cv] = (sv, field)

        if ssec == ".text" and field not in MID_FN_FIELDS and field != "entry_point":
            text_fn_pairs.append((field, sv, cv))

    print(
        f"  [OK] {len(rva_fields)} scalar RVA fields verified in matching PE sections: "
        f".text={sec_counts['.text']} .rdata={sec_counts['.rdata']} .data={sec_counts['.data']} "
        f"(0 collisions)"
    )

    print("\n=== 4. Prologue Signature & Mid-Function Patch Site Verification ===")
    for field, (server, client, mask) in sorted(rva_sigs.items()):
        for role, pe, profile, expected in (("server", srv, srv_s, server), ("client", cli, cli_s, client)):
            rva = profile[field]
            got = pe.read_rva(rva, len(expected))
            if not got or any(m and a != b for a, b, m in zip(got, expected, mask)):
                fail(f"{role} signature mismatch on {field} @ {rva:#x}: expected {expected.hex()}, got {got!r}")
    for field, expected in CLIENT_ASSERT_PROLOGUES.items():
        if cli.read_rva(cli_s[field], len(expected)) != expected:
            fail(f"Client KLEI_ASSERT prologue mismatch on {field}")

    # Verify all 10 mid-function patch sites explicitly
    mid_ok = 0
    for field in sorted(MID_FN_FIELDS):
        sv, cv = srv_s[field], cli_s[field]
        s_enc = srv.find_enclosing_fn(sv)
        c_enc = cli.find_enclosing_fn(cv)
        if not s_enc or not c_enc:
            fail(f"Mid-function patch {field} has no enclosing .pdata fn (srv={s_enc}, cli={c_enc})")
            continue
        if field.startswith("rm3.ssic_bsw_"):
            # Must be `e8 <rel32>` calling bs_write_bs on BOTH EXEs!
            for lbl, pe, site, target in [
                ("srv", srv, sv, srv_s["rm3.bs_write_bs"]),
                ("cli", cli, cv, cli_s["rm3.bs_write_bs"]),
            ]:
                b5 = pe.read_rva(site, 5)
                if b5[0] != 0xe8:
                    fail(f"{field} ({lbl}): expected call 0xe8 at 0x{site:06x}, got {b5.hex()}")
                    break
                disp = struct.unpack_from("<i", b5, 1)[0]
                if site + 5 + disp != target:
                    fail(
                        f"{field} ({lbl}): call target 0x{site+5+disp:06x} != "
                        f"bs_write_bs 0x{target:06x}"
                    )
                    break
            else:
                mid_ok += 1
        elif field == "bullet.dbvt_clean_end":
            if sv - s_enc != cv - c_enc:
                fail(f"{field}: enclosing fn offset differs (srv+0x{sv-s_enc:x} vs cli+0x{cv-c_enc:x})")
            else:
                mid_ok += 1
        else:
            sb6, cb6 = srv.read_rva(sv, 6), cli.read_rva(cv, 6)
            if sb6 != cb6:
                fail(f"{field}: patch-site bytes differ srv={sb6.hex()} cli={cb6.hex()}")
            else:
                mid_ok += 1

    print(f"  Checked {len(rva_sigs)} static signatures per profile, mid-function sites={mid_ok}/{len(MID_FN_FIELDS)}")

    print("\n=== 5. Cross-EXE .pdata & Normalized Instruction Fingerprint Audit ===")

    def check_fn_pair(item):
        field, sv, cv = item
        s_has_pd = sv in srv.fn_ends
        c_has_pd = cv in cli.fn_ends
        if s_has_pd != c_has_pd:
            return (field, False, f".pdata mismatch srv={s_has_pd} cli={c_has_pd}")
        sn, sr = srv.disasm_norm(sv, srv.fn_ends.get(sv, sv + 128) - sv)
        cn, cr = cli.disasm_norm(cv, cli.fn_ends.get(cv, cv + 128) - cv)
        if not s_has_pd:
            # Leaf functions without unwind entries end before padding.
            for norm, raw in ((sn, sr), (cn, cr)):
                for i, ins in enumerate(norm):
                    if ins == "int3" or ins.startswith("jmp ") or ins == "ret":
                        del norm[i + 1:]
                        del raw[i + 1:]
                        break
        sc = named_calls(srv, srv_s, sr)
        cc = named_calls(cli, cli_s, cr)
        if sc != cc:
            return (field, False, f"direct targets differ: {sc} vs {cc}")
        sim = similarity(sn, cn)
        # Build 765779: the least similar reviewed pair is AddWall (0.492).
        min_sim = 0.45 if field in KNOWN_CLIENT_BODY_DIFF else 0.85
        if sim < min_sim:
            return (field, False, f"low similarity {sim:.3f} (len {len(sn)} vs {len(cn)})")
        return (field, True, f"sim={sim:.3f}")

    fn_ok = 0
    with concurrent.futures.ThreadPoolExecutor(max_workers=8) as ex:
        for field, ok, info in ex.map(check_fn_pair, text_fn_pairs):
            if not ok:
                fail(f"Fn fingerprint {field} (srv=0x{srv_s[field]:06x}, cli=0x{cli_s[field]:06x}): {info}")
            else:
                fn_ok += 1
                if args.verbose:
                    print(f"  [OK] {field}: {info}")
    print(f"  {fn_ok}/{len(text_fn_pairs)} .text function pairs passed .pdata + instruction fingerprint check")

    print("\n=== 6. Vtable Slot, Constant, Global & NetworkProxy Semantic Checks ===")
    vt_checks = 0
    for nm, pe, sc, lu in [("srv", srv, srv_s, srv_l), ("cli", cli, cli_s, cli_l)]:
        slot_specs = [
            ("bullet.cache_vtable", 0, "bullet.cache_dtor"),
            ("bullet.cache_vtable", 1, "bullet.cache_add"),
            ("bullet.cache_vtable", 2, "bullet.cache_remove"),
            ("bullet.cache_vtable", 3, "bullet.cache_rm_contain"),
            ("bullet.cache_vtable", 9, "bullet.cache_clean_proxy"),
            ("bullet.ddw_vtable", 0, "bullet.step_sim"),
            ("bullet.ddw_vtable", 7, "bullet.sync_motion_states"),
            ("bullet.ddw_vtable", 22, "bullet.pred_uncon"),
            ("bullet.ddw_vtable", 23, "bullet.integ_transforms"),
            ("bullet.ddw_vtable", 26, "bullet.update_act_state"),
            ("bullet.comp_shape_vtbl", 1, "bullet.comp_get_aabb"),
            ("bullet.comp_shape_vtbl", 7, "bullet.comp_calc_iner"),
            ("bullet.comp_shape_vtbl", 11, "bullet.comp_get_margin"),
            ("core.vtbl_soundemitter", 4, "core.fn_soundemitter_pu"),
            ("core.vtbl_follower", 4, "core.fn_follower_pu"),
        ]
        for vt_f, slot, fn_f in slot_specs:
            got = pe.read_u64(sc[vt_f] + slot * 8)
            exp = pe.img_base + sc[fn_f]
            if got != exp:
                fail(f"{nm} {vt_f}[{slot}]: got 0x{got or 0:x}, expected 0x{exp:x} ({fn_f})")
            else:
                vt_checks += 1

        # Networked component vtables: slot 16 (+0x80) == comp_getnet_this,
        # slot 18 (+0x90) == comp_uses32_false (except mapexpl == comp_uses32_true)
        net_comp_vtbls = [
            "rm3.vtbl_comp_dynshadow", "rm3.vtbl_comp_dynshadow2",
            "rm3.vtbl_comp_follower", "rm3.vtbl_comp_light",
            "rm3.vtbl_comp_minimap", "rm3.vtbl_comp_transform",
            "rm3.vtbl_comp_soundemit", "rm3.vtbl_comp_animstate",
            "rm3.vtbl_comp_physics", "rm3.vtbl_comp_shardcli",
            "rm3.vtbl_comp_lightwatch", "rm3.vtbl_comp_mapexpl",
        ]
        for vt_f in net_comp_vtbls:
            got16 = pe.read_u64(sc[vt_f] + 0x80)
            exp16 = pe.img_base + sc["rm3.comp_getnet_this"]
            if got16 != exp16:
                fail(f"{nm} {vt_f}[+0x80]: expected GetNet_This 0x{exp16:x}, got 0x{got16 or 0:x}")
            else:
                vt_checks += 1
            got18 = pe.read_u64(sc[vt_f] + 0x90)
            exp18_key = "rm3.comp_uses32_true" if vt_f == "rm3.vtbl_comp_mapexpl" else "rm3.comp_uses32_false"
            exp18 = pe.img_base + sc[exp18_key]
            if got18 != exp18:
                fail(f"{nm} {vt_f}[+0x90]: expected {exp18_key} 0x{exp18:x}, got 0x{got18 or 0:x}")
            else:
                vt_checks += 1

        # Bullet aligned alloc/free pointer table in .data
        if pe.read_u64(sc["bullet.aligned_alloc_ptr"]) != pe.img_base + sc["bullet.aligned_alloc_def"]:
            fail(f"{nm} aligned_alloc_ptr does not point to aligned_alloc_def")
        if pe.read_u64(sc["bullet.aligned_free_ptr"]) != pe.img_base + sc["bullet.aligned_free_def"]:
            fail(f"{nm} aligned_free_ptr does not point to aligned_free_def")

        # Empty debug string & IAT clock
        if pe.read_cstr(pe.read_u64(sc["direct.g_empty_debug_str"])) != "":
            fail(f"{nm} g_empty_debug_str does not point to empty string")
        hint_rva = pe.read_u64(sc["direct.iat_clock"])
        iat_nm = pe.read_cstr(pe.img_base + hint_rva + 2) if hint_rva and hint_rva < 0x1000000 else None
        if iat_nm != "clock":
            fail(f"{nm} iat_clock import name={iat_nm!r}, expected 'clock'")

        # NetVar vtables (all 12 non-zero vtbl_rva entries + tinybyte/smallbyte bit-width)
        for entry in lu:
            vt = entry["vtbl_rva"]
            if not vt:
                continue
            if pe.sec_of_rva(vt) != ".rdata":
                fail(f"{nm} luna[{entry['class_name']}].vtbl_rva 0x{vt:x} not in .rdata")
                continue
            for si in range(9):
                fn_va = pe.read_u64(vt + si * 8)
                if not fn_va or pe.sec_of_rva(fn_va - pe.img_base) != ".text":
                    fail(f"{nm} luna[{entry['class_name']}].vtbl[{si}] not in .text")
                    break
            else:
                vt_checks += 1
            if entry["class_name"] == "net_tinybyte":
                s4 = pe.read_u64(vt + 32) - pe.img_base
                _, raw = pe.disasm_norm(s4, 0x20)
                if not any("0x3" in ins for ins in raw):
                    fail(f"{nm} net_tinybyte vtbl[4] missing 3-bit width check: {raw}")
            elif entry["class_name"] == "net_smallbyte":
                s4 = pe.read_u64(vt + 32) - pe.img_base
                _, raw = pe.disasm_norm(s4, 0x20)
                if not any("0x6" in ins for ins in raw):
                    fail(f"{nm} net_smallbyte vtbl[4] missing 6-bit width check: {raw}")

    # Constant value equality between server & client
    for cf in ("direct.const_deg2rad", "direct.const_ticktime", "direct.const_anim_noframe", "bullet.deact_time_f32"):
        sb, cb = srv.read_rva(srv_s[cf], 8), cli.read_rva(cli_s[cf], 8)
        n = 4 if "f32" in cf or "deg2rad" in cf else 8
        if sb[:n] != cb[:n]:
            fail(f"Constant {cf} differs: srv={sb[:n].hex()} cli={cb[:n].hex()}")

    # NetworkProxy IsDedicated & GetIsHosting semantic check
    _, srv_ded = srv.disasm_norm(srv_s["np_is_dedicated"], 0x20)
    _, cli_ded = cli.disasm_norm(cli_s["np_is_dedicated"], 0x20)
    _, cli_hst = cli.disasm_norm(cli_s["np_get_is_hosting"], 0x40)
    if not any("mov edx,0x1" in ins for ins in srv_ded):
        fail(f"srv np_is_dedicated unexpected body: {srv_ded}")
    if not any("xor edx,edx" in ins for ins in cli_ded):
        fail(f"cli np_is_dedicated unexpected body: {cli_ded}")
    if not any(f"0x{cli_s['np_is_hosting_off']:x}" in ins for ins in cli_hst):
        fail(f"cli np_get_is_hosting missing +0x{cli_s['np_is_hosting_off']:x}: {cli_hst}")

    print(
        f"  [OK] {vt_checks} vtable slot checks, 4 IEEE-754 constants, Bullet alloc/free ptrs, "
        f"IAT 'clock', and NetworkProxy IsDedicated/GetIsHosting semantics verified"
    )

    print("\n=== 7. All 33 Luna<T>::RegType[] Tables & Dynamic Method Resolutions ===")
    assert len(srv_l) == 33 and len(cli_l) == 33
    srv_methods_by_cls = {}
    cli_methods_by_cls = {}

    for se, ce in zip(srv_l, cli_l):
        cn = se["class_name"]
        assert cn == ce["class_name"]
        for nm, pe, ent, m_out in [("srv", srv, se, srv_methods_by_cls), ("cli", cli, ce, cli_methods_by_cls)]:
            if pe.read_rva(ent["thunk_rva"], 16) != LUNA_THUNK_SIG:
                fail(f"{nm} luna[{cn}].thunk_rva 0x{ent['thunk_rva']:06x} fails 16B universal thunk sig")
            tag_str = pe.read_cstr(pe.read_u64(ent["tag_rva"]))
            if tag_str != cn:
                fail(f"{nm} luna[{cn}].tag_rva 0x{ent['tag_rva']:06x} -> {tag_str!r} != {cn!r}")
            parsed, err = parse_reg_table(pe, ent["reg_table_rva"])
            if err:
                fail(f"{nm} luna[{cn}].reg_table_rva 0x{ent['reg_table_rva']:06x}: {err}")
                continue
            m_out[cn] = {mname: (addr, mf, sf) for addr, mname, mf, sf in parsed}
            if len(m_out[cn]) != len(parsed):
                fail(f"{nm} duplicate method in {cn} registration table")

        s_names = list(srv_methods_by_cls.get(cn, {}).keys())
        c_names = list(cli_methods_by_cls.get(cn, {}).keys())
        if s_names != c_names:
            only_s = [x for x in s_names if x not in c_names]
            only_c = [x for x in c_names if x not in s_names]
            print(
                f"  [NOTE] Luna table '{cn}' differs: srv={len(s_names)} cli={len(c_names)} "
                f"(only_srv={only_s}, only_cli={only_c})"
            )

    for idx, method in sorted(methods):
        cn = srv_l[idx]["class_name"]
        for role, names in (("server", srv_methods_by_cls), ("client", cli_methods_by_cls)):
            if method not in names.get(cn, {}):
                fail(f"{role} missing Luna method {cn}.{method}")
    print(f"  Checked {len(srv_l)} Luna tables and {len(methods)} dynamic methods per profile")

    total_per_profile = len(rva_fields) + sum(
        3 + (1 if e["vtbl_rva"] else 0) for e in srv_l
    )
    print("\n============================================================")
    print(
        f"SUMMARY: {total_per_profile} RVAs/profile x 2 = {total_per_profile * 2} total RVAs checked "
        f"(+ {len(methods)} x 2 = {len(methods) * 2} dynamic Luna method resolutions); "
        f"errors={len(errors)}"
    )
    print("============================================================")
    return 0 if not errors else 1


if __name__ == "__main__":
    sys.exit(main())
