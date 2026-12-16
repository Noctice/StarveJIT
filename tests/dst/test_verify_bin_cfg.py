"""Unit & Build 765779 integration tests for tools/verify_bin_cfg.py (Check C sleep-predicate devirtualization)."""

from __future__ import annotations

import collections
from pathlib import Path
import sys
import unittest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import verify_bin_cfg as vbc  # noqa: E402


class _StubBinaryImage:
    """Minimal BinaryImage stand-in for pure-Python Check C unit tests (no DST binaries needed)."""

    def __init__(self, abi: str, img_base: int, fn_insns: dict[int, list[vbc.Insn]]):
        self.name = f"stub_{abi}"
        self.abi = abi
        self.is_pe = abi == "win64"
        self.img_base = img_base
        self.text_va = 0x1000
        self.text_end = 0x100000
        self._fn_insns = fn_insns

    def get_function_insns(self, fn_rva: int) -> list[vbc.Insn]:
        return self._fn_insns.get(fn_rva, [])


class VerifyBinCfgUnitTests(unittest.TestCase):
    def test_extract_branch_guard_info_slot0_and_gcc_epilogue(self) -> None:
        # Synthetic TrySleepEntity-like function with slot-0 vcall (`call QWORD PTR [rax]`)
        # guarded by a forward skip on [rdx+0x1c9] and an unrelated RIP-relative indirect call.
        base = 0x140000000
        insns_vcall = [
            vbc.Insn(0x1000, "cmp", "BYTE PTR [rdx+0x1c9],0x0"),
            vbc.Insn(0x1007, "je", f"{base + 0x1030:#x}"),
            vbc.Insn(0x100D, "mov", "rax,QWORD PTR [rcx]"),
            vbc.Insn(0x1010, "call", "QWORD PTR [rax]"),
            vbc.Insn(0x1012, "call", "QWORD PTR [rip+0x2000]"),
            vbc.Insn(0x1030, "ret", ""),
        ]
        # Synthetic Linux GCC function with a shared early-exit epilogue BEFORE the call.
        insns_linux_epilogue = [
            vbc.Insn(0x2000, "cmp", "BYTE PTR [rsi+0x1b1],0x0"),
            vbc.Insn(0x2007, "jne", "0x2020"),
            # Shared epilogue at 0x2010 (< call_rva 0x2050)
            vbc.Insn(0x2010, "pop", "rbx"),
            vbc.Insn(0x2011, "ret", ""),
            # True backward epilogue guard on [rbx+0x220]
            vbc.Insn(0x2020, "cmp", "BYTE PTR [rbx+0x220],0x0"),
            vbc.Insn(0x2027, "je", "0x2010"),
            vbc.Insn(0x2050, "call", "0x3000"),
            vbc.Insn(0x2055, "jmp", "0x2010"),
        ]
        # Synthetic Linux GCC unconditional call preceded ONLY by a cold bounce-back stub
        # (like SetPosition_inner 0x150bb0 dirty-flag stubs).
        insns_linux_bounce = [
            vbc.Insn(0x2100, "movss", "xmm0,DWORD PTR [rdi+0x38]"),
            vbc.Insn(0x2105, "ucomiss", "xmm0,DWORD PTR [rsi]"),
            vbc.Insn(0x2109, "jne", "0x2140"),
            vbc.Insn(0x2110, "call", "0x3000"),
            vbc.Insn(0x2115, "ret", ""),
            vbc.Insn(0x2140, "or", "ecx,0x2"),
            vbc.Insn(0x2143, "jmp", "0x2110"),
        ]
        stub_win = _StubBinaryImage("win64", base, {0x1000: insns_vcall})
        vp, go = vbc.extract_branch_guard_info(stub_win, 0x1000, 0x9999, is_vcall_slot=0, include_uncond_pre=False)
        self.assertEqual(vp, set())
        self.assertEqual(go, {0x1C9})

        stub_lin = _StubBinaryImage("sysv", 0, {0x2000: insns_linux_epilogue, 0x2100: insns_linux_bounce})
        vp2, go2 = vbc.extract_branch_guard_info(stub_lin, 0x2000, 0x3000, include_uncond_pre=False)
        self.assertEqual(vp2, set())
        self.assertIn(0x1B1, go2)
        self.assertIn(0x220, go2)

        # Cold bounce-back stub (+0x38) MUST NOT be mistaken for a dominating guard!
        vp3, go3 = vbc.extract_branch_guard_info(stub_lin, 0x2100, 0x3000, include_uncond_pre=False)
        self.assertEqual(vp3, set())
        self.assertEqual(go3, set())

    def test_linux_fnptr_arg_and_float_dist_guard_parsing(self) -> None:
        lin_c = vbc.read_repo_file(ROOT, "dst/opt/sj_dst_opt_linux.c", "WORKTREE")
        lin_defs = vbc.parse_linux_defines(lin_c)
        lin_funcs = vbc.parse_c_functions(lin_c)
        _, lin_calls, _ = vbc.parse_linux_specs_and_calls(lin_c, lin_defs, lin_funcs)

        retire_calls = [c for c in lin_calls if c.rva_name == "DST_OFF_DB_ENTITY_RETIRE_FN"]
        self.assertTrue(retire_calls, "DST_OFF_DB_ENTITY_RETIRE_FN must be parsed via fnptr-arg call")
        self.assertTrue(retire_calls[0].has_reentry_guard)

        setpos_calls = [c for c in lin_calls if c.rva_name == "DST_OFF_DB_TRANSFORM_SETPOS_FN"]
        self.assertTrue(setpos_calls)
        self.assertTrue(setpos_calls[0].has_float_dist_guard)
        self.assertIn(0x50, setpos_calls[0].guard_offsets)


class VerifyBinCfgBuild765779Tests(unittest.TestCase):
    """Integration & empirical recall tests against Build 765779 binaries (auto-skipped if absent)."""

    bin_cli: vbc.BinaryImage
    bin_srv: vbc.BinaryImage
    bin_lin: vbc.BinaryImage
    cli_sinks: dict[int, str]
    srv_sinks: dict[int, str]
    lin_sinks: dict[int, str]

    @classmethod
    def setUpClass(cls) -> None:
        missing = [
            p
            for p in (vbc.DEFAULT_BIN_WIN64_CLI, vbc.DEFAULT_BIN_WIN64_SRV, vbc.DEFAULT_BIN_LINUX_SRV)
            if not p.is_file()
        ]
        if missing:
            raise unittest.SkipTest(f"DST Build 765779 binaries not installed: {missing}")

        rvas_h = vbc.read_repo_file(ROOT, "dst/opt/sj_dst_win64_rvas.h", "WORKTREE")
        inj_win = vbc.read_repo_file(ROOT, "dst/inject/sj_dst_inject_win64.c", "WORKTREE")
        inj_lin = vbc.read_repo_file(ROOT, "dst/inject/sj_dst_inject.c", "WORKTREE")
        rvas_map = vbc.parse_win64_rvas(rvas_h)
        cls.cli_sinks, cls.srv_sinks, cls.lin_sinks = vbc.parse_lua_sinks(inj_win, inj_lin)

        cls.bin_cli = vbc.BinaryImage("win64_cli", vbc.DEFAULT_BIN_WIN64_CLI, is_pe=True, abi="win64")
        cls.bin_srv = vbc.BinaryImage("win64_srv", vbc.DEFAULT_BIN_WIN64_SRV, is_pe=True, abi="win64")
        cls.bin_lin = vbc.BinaryImage("linux_srv", vbc.DEFAULT_BIN_LINUX_SRV, is_pe=False, abi="sysv")

        cls.bin_srv.discover_component_vtables(
            (
                rvas_map["rm3.vtbl_comp_transform"][0],
                rvas_map["rm3.comp_getnet_null"][0],
                rvas_map["rm3.comp_getnet_this"][0],
            )
        )
        cls.bin_cli.discover_component_vtables(
            (
                rvas_map["rm3.vtbl_comp_transform"][1],
                rvas_map["rm3.comp_getnet_null"][1],
                rvas_map["rm3.comp_getnet_this"][1],
            )
        )
        cls.bin_lin.discover_component_vtables()
        cls.bin_srv.discover_sleep_predicate_vtables()
        cls.bin_cli.discover_sleep_predicate_vtables()
        cls.bin_lin.discover_sleep_predicate_vtables()

    def test_discover_sleep_predicate_vtables_all_binaries(self) -> None:
        # Win64 Client: global 0x1405faaf0, TrySleepEntity 0x11a2f0 / 0x11a1f0
        self.assertEqual(self.bin_cli.sleep_singleton_rvas, [0x5FAAF0])
        self.assertEqual(self.bin_cli.sleep_vtables, [0x4F38D0, 0x4F38D8, 0x4F38E0])
        self.assertEqual(self.bin_cli.sleep_vslot0_targets, {0x241290, 0x241320, 0x241420})
        self.assertTrue({0x11A1F0, 0x11A2F0}.issubset(self.bin_cli.sleep_vcall_fns))

        # Win64 Server: global 0x140564400, TrySleepEntity 0x10d4b0 / 0x10d3b0
        self.assertEqual(self.bin_srv.sleep_singleton_rvas, [0x564400])
        self.assertEqual(self.bin_srv.sleep_vtables, [0x46B648, 0x46B650, 0x46B658])
        self.assertEqual(self.bin_srv.sleep_vslot0_targets, {0x1F2890, 0x1F2920, 0x1F2A20})
        self.assertTrue({0x10D3B0, 0x10D4B0}.issubset(self.bin_srv.sleep_vcall_fns))

        # Linux Server: global 0x57dda8, TrySleepEntity 0x1b3280 / 0x1b2fa0
        self.assertEqual(self.bin_lin.sleep_singleton_rvas, [0x57DDA8])
        self.assertEqual(self.bin_lin.sleep_vtables, [0x51A4D0, 0x51A4E8, 0x51A500])
        self.assertEqual(self.bin_lin.sleep_vslot0_targets, {0x2747C0, 0x274960, 0x2749E0})
        self.assertTrue({0x1B2FA0, 0x1B3280}.issubset(self.bin_lin.sleep_vcall_fns))

    def test_check_c_worktree_zero_fp_and_trysleepentity_traced(self) -> None:
        res = vbc.run_verification_for_rev(
            ROOT, "WORKTREE", self.bin_cli, self.bin_srv, self.bin_lin, None, None, {"C"}
        )
        self.assertEqual(vbc.evaluate_strict_failures(res), [])

        expected_sleep_targets = {
            "win64_cli": ("direct.fn_tr_set_pos", "sj_srv_dir_tr_set_pos", "0x11a2f0 -> [vcall+0x0]->0x241420"),
            "win64_srv": ("direct.fn_tr_set_pos", "sj_srv_dir_tr_set_pos", "0x10d4b0 -> [vcall+0x0]->0x1f2a20"),
            "linux_srv": ("DST_OFF_DB_TRANSFORM_SETPOS_FN", "sj_dir_transform_set_pos", "0x1b3280 -> [vcall+0x0]->0x2747c0"),
        }
        for bname, (rva_nm, wrap_nm, needle) in expected_sleep_targets.items():
            hits = [
                f
                for f in res["check_c"][bname]
                if f["rva_name"] == rva_nm and f["wrapper_fn"] == wrap_nm
            ]
            self.assertEqual(len(hits), 1, f"Missing {rva_nm} in {bname}")
            finding = hits[0]
            self.assertEqual(finding["status"], "GUARDED")
            sleep_paths = [p for p in finding["vcall_tier1_paths"] if p["via_sleep_vcall"]]
            self.assertEqual(len(sleep_paths), 3, f"Expected all 3 sleep predicates in {bname}")
            self.assertTrue(any(needle in p["path_str"] for p in sleep_paths))
            self.assertTrue(all(p["distance_pos_offset"] == 0x50 for p in sleep_paths))

    def test_check_c_catches_synthetic_unguarded_and_starvejit63_regressions(self) -> None:
        cases = [
            (self.bin_cli, self.cli_sinks, True, 0x94B70, 0x94B70, {0x18, 0xB0, 0xB8}, {0x18, 0x38, 0x3C, 0x40, 0xB0, 0xB8, 0x1C9, 0x268}),
            (self.bin_srv, self.srv_sinks, False, 0x89780, None, {0x18, 0xB0, 0xB8}, {0x18, 0x38, 0x3C, 0x40, 0xB0, 0xB8, 0x1C9, 0x268}),
            (self.bin_lin, self.lin_sinks, False, 0x150CB0, None, {0x18, 0x90, 0x98}, {0x18, 0x38, 0x3C, 0x40, 0x90, 0x98, 0x1B1, 0x220}),
        ]
        for bimg, sinks, use_cli, rva_srv, rva_cli, plat_only_offs, localpos_offs in cases:
            # 1. Completely unguarded SetPosition wrapper -> UNGUARDED_REENTRY
            cs_ung = vbc.EngineCallSite(
                platform="win64" if bimg.is_pe else "linux",
                wrapper_fn="test_unguarded_setpos",
                caller_fn="test_unguarded_setpos",
                spec_methods=["Transform:SetPosition"],
                rva_name="test.fn_tr_set_pos",
                rva_srv=rva_srv,
                rva_cli=rva_cli,
                c_typedef_name="fn_t",
                c_ret_type="void",
                c_params_str="void *, void *",
                c_provided_slots=set(),
                c_param_count=2,
                c_is_varargs=False,
                source_line=1,
                is_direct_bridge=True,
                is_disabled=False,
                has_reentry_guard=False,
                guard_offsets=set(),
                guard_helpers=[],
            )
            f_ung = vbc.run_check_c(bimg, [cs_ung], sinks, use_cli_rva=use_cli)[0]
            self.assertEqual(f_ung.status, "UNGUARDED_REENTRY")
            self.assertEqual(len([p for p in f_ung.vcall_tier1_paths if p.via_sleep_vcall]), 3)

            # 2. Guard checking ONLY mPlatformChildren + tr->mEntity (+0x18) (NO sleep fields!)
            #    -> PARTIAL_GUARD (MISSING_FIELD_GUARD on TrySleepEntity path)
            cs_nosleep = vbc.EngineCallSite(
                **{
                    **cs_ung.__dict__,
                    "wrapper_fn": "test_plat_only_setpos",
                    "caller_fn": "test_plat_only_setpos",
                    "has_reentry_guard": True,
                    "guard_offsets": set(plat_only_offs),
                }
            )
            f_nosleep = vbc.run_check_c(bimg, [cs_nosleep], sinks, use_cli_rva=use_cli)[0]
            self.assertEqual(f_nosleep.status, "PARTIAL_GUARD")
            self.assertTrue(
                any("MISSING_FIELD_GUARD" in u and "[vcall+0x0]->" in u for u in f_nosleep.uncovered_paths),
                f"Expected MISSING_FIELD_GUARD on sleep path for {bimg.name}, got {f_nosleep.uncovered_paths}",
            )

            # 3. Exact STARVEJIT-63 regression: float-distance guard reading mLocalPos (+0x38)
            #    instead of mWorldPos (+0x50) -> PARTIAL_GUARD (MISSING_WORLDPOS_GUARD(+0x50))
            cs_sj63 = vbc.EngineCallSite(
                **{
                    **cs_ung.__dict__,
                    "wrapper_fn": "test_starvejit63_localpos_setpos",
                    "caller_fn": "test_starvejit63_localpos_setpos",
                    "has_reentry_guard": True,
                    "guard_offsets": set(localpos_offs),
                    "has_float_dist_guard": True,
                }
            )
            f_sj63 = vbc.run_check_c(bimg, [cs_sj63], sinks, use_cli_rva=use_cli)[0]
            self.assertEqual(f_sj63.status, "PARTIAL_GUARD")
            self.assertTrue(
                any("MISSING_WORLDPOS_GUARD(+0x50)" in u for u in f_sj63.uncovered_paths),
                f"Expected MISSING_WORLDPOS_GUARD(+0x50) for {bimg.name}, got {f_sj63.uncovered_paths}",
            )


if __name__ == "__main__":
    unittest.main()
