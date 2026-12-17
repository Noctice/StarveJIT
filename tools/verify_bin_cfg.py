#!/usr/bin/env python3
"""StarveJIT Verifier #3: Automated Static Binary CFG Analyzer (Build 765779).

Thin CLI shim and backward-compatible symbol re-export layer backed by
`tools/bin_cfg/`:
  - Check A (`check_a_abi.py`): ABI arg-count & live-in register analysis
  - Check B (`check_b_nofpr.py`): SJ_DCALL_NOFPRCLOBBER / CCI_NOFPRCLOBBER XMM purity
  - Check C (`check_c_reentry.py`): Transitive Lua re-entry BFS & STARVEJIT-63 guards
"""

from __future__ import annotations

from pathlib import Path
import sys

_TOOLS_DIR = str(Path(__file__).resolve().parent)
if _TOOLS_DIR not in sys.path:
    sys.path.insert(0, _TOOLS_DIR)

import bin_cfg as _bin_cfg  # noqa: E402
from bin_cfg import (  # noqa: E402, F401
    BinaryImage, CHECK_C_ALLOWLIST, CFuncDef, CheckAFinding, CheckBFinding,
    CheckCFinding, DEFAULT_BIN_LINUX_SRV, DEFAULT_BIN_WIN64_CLI,
    DEFAULT_BIN_WIN64_SRV, DEFAULT_DBGHELP_DLL, DEFAULT_LIBSTARVEJIT_SO,
    DEFAULT_REPO, DirectBridgeSpec, EngineCallSite, Insn, PURE_DEF_MNEMONICS,
    READ_ONLY_MNEMONICS, REG_CANON, RE_MEM_EXPR, RE_REG_TOKEN, RE_XMM_REG,
    SYSV_ARG_REGS, SYSV_CALLER_SAVED, SinkPathInfo, TIER1_LUA_SINKS,
    WIN64_ARG_REGS, WIN64_CALLER_SAVED, XMM_STATE_CLOBBER_MN,
    ZERO_IDIOM_MNEMONICS, analyze_c_guard_for_wrapper, c_sig_to_abi_slots,
    check_insn_xmm_write, classify_c_param, compute_live_in,
    discover_internal_lua_sinks, evaluate_strict_failures,
    extract_branch_guard_info, extract_distance_pos_offset, extract_mem_regs,
    extract_struct_offsets_from_c, extract_typedefs_in_text, main,
    parse_c_functions, parse_linux_defines, parse_linux_specs_and_calls,
    parse_lua_sinks, parse_win64_rvas, parse_win64_specs_and_calls,
    print_summary, read_repo_file, read_repo_file_any, resolve_stack_slot,
    run_check_a, run_check_b, run_check_c, run_verification_for_rev,
    scan_binary_fn_xmm_purity, slot_sort_key, split_c_params, split_operands,
    strip_c_comments_and_strings, strip_c_comments_keep_strings,
)

__all__ = _bin_cfg.__all__

if __name__ == "__main__":
    raise SystemExit(main())
