"""PE64/ELF64 binary disassembler, function boundary/CFG engine & vtable discovery."""

from __future__ import annotations

import bisect
import collections
import dataclasses
import pathlib
import re
import struct
import subprocess
from typing import Dict, List, Optional, Set, Tuple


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


# Read-only mnemonics (neither operand is written)
READ_ONLY_MNEMONICS = {
    "cmp", "test", "ucomiss", "ucomisd", "comiss", "comisd",
    "vucomiss", "vucomisd", "vcomiss", "vcomisd", "bt", "ptest", "vptest",
}
