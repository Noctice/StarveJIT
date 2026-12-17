"""Check A: Interprocedural x86-64 CFG live-in ABI register & stack-argument verifier."""

from __future__ import annotations

import collections
import dataclasses
import re
from typing import Dict, List, Optional, Set, Tuple

from .binary_disasm import BinaryImage, READ_ONLY_MNEMONICS, REG_CANON, split_operands
from .rva_specs import EngineCallSite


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
