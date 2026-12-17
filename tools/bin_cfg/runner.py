"""CLI runner, historical revision driver, summary reporter & strict gate evaluator."""

from __future__ import annotations

import argparse
import collections
import dataclasses
import json
import os
import pathlib
import re
import sys
import time
from typing import Dict, List, Optional, Set

from .binary_disasm import BinaryImage
from .c_parser import parse_c_functions, read_repo_file, read_repo_file_any
from .check_a_abi import run_check_a
from .check_b_nofpr import run_check_b
from .check_c_reentry import CheckCFinding, run_check_c
from .rva_specs import (
    parse_linux_defines,
    parse_linux_specs_and_calls,
    parse_lua_sinks,
    parse_win64_rvas,
    parse_win64_specs_and_calls,
)


# ---------------------------------------------------------------------------
# Default paths (repo-relative + SteamLibrary auto-discovery for Build 765779)
# ---------------------------------------------------------------------------
DEFAULT_REPO = pathlib.Path(__file__).resolve().parents[2]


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
