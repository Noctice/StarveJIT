"""Check B: SJ_DCALL_NOFPRCLOBBER / CCI_NOFPRCLOBBER XMM/YMM/ZMM purity verifier."""

from __future__ import annotations

import collections
import dataclasses
import re
from typing import Dict, List, Optional, Set, Tuple

from .binary_disasm import BinaryImage, Insn, READ_ONLY_MNEMONICS, split_operands
from .rva_specs import EngineCallSite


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
