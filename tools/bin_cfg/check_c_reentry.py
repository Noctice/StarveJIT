"""Check C: Transitive Lua re-entry BFS, vtable devirtualization & STARVEJIT-63 guard audit."""

from __future__ import annotations

import collections
import dataclasses
import re
from typing import Dict, List, Optional, Set, Tuple

from .binary_disasm import BinaryImage, Insn, REG_CANON, split_operands
from .rva_specs import EngineCallSite, TIER1_LUA_SINKS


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
