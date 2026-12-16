#!/usr/bin/env python3
"""Automated tests for Real-DST Transparent C-Level Oracle Tracer (Piece 1).

Tests:
  1. Offline unit tests for tools/oracle_diff.py (pointer sanitization, overlay
     separation, alignment hints, Lua 5.1 .luac structural bytecode & constant
     pool parser/differ, text chunk unified diff).
  2. Binary artifact & zero-production-overhead verification:
     - build/libdst_oracle.so, build/libstarvejit_dst_trace.so
     - build/win64/dbghelp_oracle.dll, build/win64/dbghelp_trace.dll
       (exports MiniDumpWriteDump, zero MinGW runtime DLL imports)
     - Production lib/libstarvejit_dst.so has zero oracle symbols/strings
     - tools/oracle_run.py --platform win64 plan generation
     - tools/check_repo_invariants.py
  3. Live tests on real Linux DST Dedicated Server Build 765779 (STARVEJIT_REPORTS=0):
     - Invisibility contract under BOTH libdst_oracle.so and libstarvejit_dst_trace.so:
       debug.getinfo(pcall/loadstring/error).what == "C", debug.gethook() == nil,
       pcall(string.dump, pcall) == false, non-string error values unmutated.
     - 3-way matching test (Vanilla vs JIT=OFF vs JIT=ON) with dynamic loadstring
       & load(reader) chunk dumping (STARVEJIT_ORACLE_DUMP_CHUNKS), callstack bt,
       STARVEJIT_ORACLE_SNAP_ON_ERR=1 locals/upvals, pointer sanitization, and
       StarveJIT SJ_JIT_TRACE overlay verification.
     - 3-way intentional divergence test verifying VM_LUA51_SEMANTIC_BUG
       classification, exact first diverging event, and dumped chunk diff.
     - Flight-recorder ring buffer (STARVEJIT_ORACLE_RING), tick checkpoints,
       compat events, and opt-in STARVEJIT_ORACLE_HOOK=1 scoped hook tracing.
"""
from __future__ import annotations

import json
import os
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]
TOOLS = REPO / "tools"
ORACLE_DIFF = TOOLS / "oracle_diff.py"
ORACLE_RUN = TOOLS / "oracle_run.py"
DST_LINUX_BIN = Path(
    "/mnt/data/SteamLibrary/steamapps/common/"
    "Don't Starve Together Dedicated Server/bin64/"
    "dontstarve_dedicated_server_nullrenderer_x64"
)

if str(TOOLS) not in sys.path:
    sys.path.insert(0, str(TOOLS))
import oracle_diff  # noqa: E402


def fnv1a64(data: bytes) -> str:
    h = 14695981039346656037
    for b in data:
        h ^= b
        h = (h * 1099511628211) & 0xFFFFFFFFFFFFFFFF
    return f"{h:016x}"


class OracleDiffUnitTests(unittest.TestCase):
    def test_overlay_separation_and_exact_divergence(self) -> None:
        with tempfile.TemporaryDirectory(prefix="sj_odiff_unit_") as td:
            tdp = Path(td)
            ta = tdp / "vanilla.jsonl"
            tb = tdp / "sj.jsonl"
            ca = tdp / "chunks_a"
            cb = tdp / "chunks_b"
            ca.mkdir()
            cb.mkdir()

            src_a = b"local x = 1\nreturn x + 1\n"
            src_b = b"local x = 1\nreturn x + 2\n"
            ha, hb = fnv1a64(src_a), fnv1a64(src_b)
            (ca / f"000002_{ha}.lua").write_bytes(src_a)
            (cb / f"000004_{hb}.lua").write_bytes(src_b)

            ta.write_text(
                "\n".join([
                    json.dumps({"seq": 1, "ev": "PCALL_IN", "depth": 1, "nargs": 0, "nresults": -1, "errfunc": 0}),
                    json.dumps({"seq": 2, "ev": "LOADBUF", "name": "dec_mod", "len": len(src_a), "hash": ha, "is_bytecode": False, "rc": 0}),
                    json.dumps({"seq": 3, "ev": "PCALL_OUT", "depth": 1, "nargs": 0, "nresults": -1, "errfunc": 0, "rc": 0}),
                ]) + "\n",
                encoding="utf-8",
            )
            tb.write_text(
                "\n".join([
                    json.dumps({"seq": 1, "ev": "SJ_JIT_TRACE", "overlay": True, "kind": "stop", "trace": 7, "src": "mod.lua", "line": 12}),
                    json.dumps({"seq": 2, "ev": "PCALL_IN", "depth": 1, "nargs": 0, "nresults": -1, "errfunc": 0}),
                    json.dumps({"seq": 3, "ev": "SJ_JIT_EXIT", "overlay": True, "trace": 7, "exit": 2}),
                    json.dumps({"seq": 4, "ev": "LOADBUF", "name": "dec_mod", "len": len(src_b), "hash": hb, "is_bytecode": False, "rc": 0}),
                    json.dumps({"seq": 5, "ev": "PCALL_OUT", "depth": 1, "nargs": 0, "nresults": -1, "errfunc": 0, "rc": 0}),
                ]) + "\n",
                encoding="utf-8",
            )

            res = oracle_diff.compare_traces(ta, tb, chunks_a=ca, chunks_b=cb)
            self.assertFalse(res["match"])
            self.assertEqual(res["events_a"], 3)
            self.assertEqual(res["events_b"], 3)
            self.assertEqual(res["overlays_b"], 2)
            self.assertEqual(len(res["diffs"]), 1)
            d0 = res["diffs"][0]
            self.assertEqual(d0["index"], 1)
            self.assertIn("hash", d0["field_diffs"])
            self.assertTrue(any("return x + 1" in l for l in d0["chunk_diff"]))
            self.assertTrue(any("return x + 2" in l for l in d0["chunk_diff"]))
            report = oracle_diff.render_report(res)
            self.assertIn("SJ_JIT_TRACE stop #7", report)
            self.assertIn("SJ_JIT_EXIT trace=#7 exit=2", report)

    def test_luac51_structural_parser_and_differ(self) -> None:
        luac = shutil.which("luac5.1")
        if not luac:
            self.skipTest("luac5.1 not installed")
        with tempfile.TemporaryDirectory(prefix="sj_luac_diff_") as td:
            tdp = Path(td)
            fa, fb = tdp / "a.lua", tdp / "b.lua"
            ca, cb = tdp / "a.luac", tdp / "b.luac"
            fa.write_text('local msg = "alpha"\nreturn msg, 123.5\n', encoding="utf-8")
            fb.write_text('local msg = "beta"\nreturn msg, 999.25\n', encoding="utf-8")
            subprocess.run([luac, "-o", str(ca), str(fa)], check=True)
            subprocess.run([luac, "-o", str(cb), str(fb)], check=True)

            # Identical check via CLI
            r_eq = subprocess.run(
                [sys.executable, str(ORACLE_DIFF), "--diff-luac", str(ca), str(ca)],
                capture_output=True, text=True,
            )
            self.assertEqual(r_eq.returncode, 0, r_eq.stdout + r_eq.stderr)
            self.assertIn("[MATCH]", r_eq.stdout)

            # Structural diff check via CLI
            r_ne = subprocess.run(
                [sys.executable, str(ORACLE_DIFF), "--diff-luac", str(ca), str(cb)],
                capture_output=True, text=True,
            )
            self.assertEqual(r_ne.returncode, 1, r_ne.stdout + r_ne.stderr)
            self.assertIn("constant pool differs", r_ne.stdout)
            self.assertIn("'alpha'", r_ne.stdout)
            self.assertIn("'beta'", r_ne.stdout)
            self.assertIn("123.5", r_ne.stdout)
            self.assertIn("999.25", r_ne.stdout)


class OracleArtifactsAndInvariantsTests(unittest.TestCase):
    def test_repo_invariants_and_build_artifacts(self) -> None:
        r = subprocess.run(
            [sys.executable, str(REPO / "tools/check_repo_invariants.py")],
            capture_output=True, text=True,
        )
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)

        for rel in (
            "build/libdst_oracle.so",
            "build/libstarvejit_dst_trace.so",
            "build/win64/dbghelp_oracle.dll",
            "build/win64/dbghelp_trace.dll",
        ):
            self.assertTrue((REPO / rel).is_file(), f"Missing build artifact: {rel}")

        # Verify Win64 DLLs have zero MinGW runtime DLL imports and export MiniDumpWriteDump
        objdump = shutil.which("x86_64-w64-mingw32-objdump")
        if objdump:
            for rel in ("build/win64/dbghelp_oracle.dll", "build/win64/dbghelp_trace.dll"):
                out = subprocess.check_output([objdump, "-p", str(REPO / rel)], text=True)
                dlls = [
                    line.split("DLL Name:", 1)[1].strip().lower()
                    for line in out.splitlines()
                    if "DLL Name:" in line
                ]
                self.assertTrue(dlls, f"{rel} has no DLL imports")
                for bad_prefix in ("libwinpthread", "libgcc_s", "libstdc++", "libssp", "libgomp"):
                    for d in dlls:
                        self.assertFalse(
                            d.startswith(bad_prefix),
                            f"{rel} must not import MinGW runtime DLL {d}",
                        )
                self.assertIn("MiniDumpWriteDump", out, f"{rel} missing MiniDumpWriteDump export")

        # Verify zero oracle code leaked into production libstarvejit_dst.so (if built)
        prod_so = REPO / "lib/libstarvejit_dst.so"
        if prod_so.is_file():
            raw = prod_so.read_bytes()
            self.assertNotIn(b"STARVEJIT_ORACLE_LOG", raw,
                             "Production libstarvejit_dst.so must contain ZERO oracle code!")

        # Verify Win64 differential plan generation (does NOT touch winvm)
        with tempfile.TemporaryDirectory(prefix="sj_win64_plan_") as td:
            r_plan = subprocess.run(
                [sys.executable, str(ORACLE_RUN), "--platform", "win64",
                 "--win64-target", "client", "--out-dir", td, "--json"],
                capture_output=True, text=True,
            )
            self.assertEqual(r_plan.returncode, 0, r_plan.stdout + r_plan.stderr)
            plan = json.loads(r_plan.stdout)
            self.assertEqual(plan["platform"], "win64")
            self.assertTrue(plan["dlls_built"]["oracle"])
            self.assertTrue(plan["dlls_built"]["trace"])
            self.assertEqual(len(plan["steps"]), 3)


@unittest.skipUnless(DST_LINUX_BIN.is_file(), "Real Linux DST Dedicated Server Build 765779 not installed")
class LiveLinuxDSTOracleTests(unittest.TestCase):
    def test_live_invisibility_match_chunks_forensics_and_overlay(self) -> None:
        lua_script = r"""
-- 1. Strict invisibility contract checks (must pass on BOTH Vanilla Oracle and StarveJIT Trace)
local pi = debug.getinfo(pcall)
assert(pi and pi.what == "C", "pcall must be C, got " .. tostring(pi and pi.what))
local li = debug.getinfo(loadstring)
assert(li and li.what == "C", "loadstring must be C, got " .. tostring(li and li.what))
local ei = debug.getinfo(error)
assert(ei and ei.what == "C", "error must be C, got " .. tostring(ei and ei.what))
local h1 = debug.gethook()
assert(h1 == nil, "debug.gethook() must be nil by default, got " .. tostring(h1))
local dump_ok = pcall(string.dump, pcall)
assert(dump_ok == false, "pcall(string.dump, pcall) must fail")

-- 2. Verify tracer NEVER mutates non-string error objects via lua_tolstring
--    (use level=0 for number since Lua 5.1 error(num, 1) intentionally formats file:line:num)
local ok_num, err_num = pcall(function() error(12345, 0) end)
assert(ok_num == false and type(err_num) == "number" and err_num == 12345,
       "non-string number error mutated: type=" .. type(err_num))
local ok_tab, err_tab = pcall(function() error({ k = 7 }) end)
assert(ok_tab == false and type(err_tab) == "table" and err_tab.k == 7,
       "table error object mutated: type=" .. type(err_tab))

-- 3. Dynamic loadstring + reader load (dumped by STARVEJIT_ORACLE_DUMP_CHUNKS)
local f1 = assert(loadstring("local a = 20; return a + 22", "SJOT_MATCH_TEXT"))
assert(f1() == 42)

local parts = {"local sum = 0; ", "for i = 1, 10 do sum = sum + i end; ", "return sum"}
local idx = 0
local f2 = assert(load(function() idx = idx + 1; return parts[idx] end, "SJOT_MATCH_READER"))
assert(f2() == 55)

-- 4. Nested pcall + error with locals, upvalues, and volatile table pointer
local up_tag = "uv_token"
local function deep_err(n)
    local loc_val = n * 2
    local t = {}
    error("SJOT_MATCH_ERR:" .. up_tag .. ":" .. tostring(loc_val) .. ":" .. tostring(t), 0)
end
local ok_outer, ok_inner, emsg = pcall(function() return pcall(deep_err, 21) end)
assert(ok_outer == true and ok_inner == false and type(emsg) == "string")

-- 5. Compat events: setmetatable/getmetatable, setfenv/getfenv, coroutine.resume
local mt = { __index = function() return 7 end }
local obj = setmetatable({}, mt)
assert(getmetatable(obj) == mt and obj.missing == 7)
local env_fn = function() return secret_k end
setfenv(env_fn, { secret_k = 99 })
assert(getfenv(env_fn).secret_k == 99 and env_fn() == 99)
local co = coroutine.create(function(v) coroutine.yield(v + 1); return v + 2 end)
local c1, r1 = coroutine.resume(co, 10)
local c2, r2 = coroutine.resume(co)
assert(c1 and r1 == 11 and c2 and r2 == 12)
"""
        with tempfile.TemporaryDirectory(prefix="sj_live_match_") as td:
            out_dir = Path(td)
            r = subprocess.run(
                [
                    sys.executable, str(ORACLE_RUN),
                    "--mode", "3way",
                    "--events", "load,pcall,err,compat",
                    "--filter", "SJOT_MATCH",
                    "--dump-chunks",
                    "--snap-on-err",
                    "--lua", lua_script,
                    "--out-dir", str(out_dir),
                    "--json",
                ],
                capture_output=True, text=True, timeout=150,
            )
            self.assertEqual(r.returncode, 0, f"oracle_run failed:\nSTDOUT:\n{r.stdout}\nSTDERR:\n{r.stderr}")
            summary = json.loads(r.stdout)
            self.assertEqual(summary["verdict"], "VANILLA_OR_MOD_ERROR")
            self.assertTrue(summary["diff_vanilla_vs_joff"]["match"])
            self.assertTrue(summary["diff_vanilla_vs_jon"]["match"])
            for slog in ("vanilla.stdout.log", "sj_joff.stdout.log", "sj_jon.stdout.log"):
                self.assertNotIn("ORACLE_RUN_LUA_ERR", (out_dir / slog).read_text(), f"Probe failed in {slog}")

            # Verify dumped dynamic chunks exist and match expected content/FNV-1a hashes
            expected_text = b"local a = 20; return a + 22"
            expected_reader = b"local sum = 0; for i = 1, 10 do sum = sum + i end; return sum"
            for sub in ("chunks_vanilla", "chunks_sj_joff", "chunks_sj_jon"):
                files = sorted((out_dir / sub).iterdir())
                self.assertEqual(len(files), 2, f"{sub} expected 2 dumped chunks, got {[f.name for f in files]}")
                names = [f.name for f in files]
                self.assertTrue(any(fnv1a64(expected_text) in n and n.endswith(".lua") for n in names), names)
                self.assertTrue(any(fnv1a64(expected_reader) in n and n.endswith(".lua") for n in names), names)

            # Verify ERROR forensics: bt, locals, upvals, and 0xPTR sanitization on BOTH Vanilla & StarveJIT
            for tr_name in ("vanilla.jsonl", "sj_joff.jsonl", "sj_jon.jsonl"):
                recs = [json.loads(l) for l in (out_dir / tr_name).read_text().splitlines() if l.strip()]
                errs = [x for x in recs if x.get("ev") == "ERROR"]
                self.assertEqual(len(errs), 1, f"{tr_name} errs={errs}")
                e0 = errs[0]
                self.assertIn("table: 0xPTR", e0["msg"])
                self.assertTrue(e0.get("bt"), f"{tr_name} missing callstack bt")
                self.assertEqual(e0.get("locals", {}).get("loc_val"), "42")
                self.assertEqual(e0.get("upvals", {}).get("up_tag"), "uv_token")

            # Verify StarveJIT JIT=ON emitted SJ_JIT_TRACE overlay events without breaking alignment
            jon_recs = [json.loads(l) for l in (out_dir / "sj_jon.jsonl").read_text().splitlines() if l.strip()]
            jit_traces = [x for x in jon_recs if x.get("ev") == "SJ_JIT_TRACE" and x.get("overlay")]
            self.assertGreater(len(jit_traces), 0, "Expected SJ_JIT_TRACE overlay events in JIT=ON trace")

    def test_live_intentional_divergence_and_3way_bisect(self) -> None:
        lua_script = r"""
local is_sj = (rawget(_G, "starvejit") ~= nil)
local payload = is_sj and "return 100 + 2" or "return 100 + 1"
local fn = assert(loadstring(payload, "SJOT_DIV_CHUNK"))
local v = fn()
if is_sj then
    pcall(error, "SJOT_DIV_ONLY_SJ:" .. tostring(v), 0)
end
"""
        with tempfile.TemporaryDirectory(prefix="sj_live_div_") as td:
            out_dir = Path(td)
            r = subprocess.run(
                [
                    sys.executable, str(ORACLE_RUN),
                    "--mode", "3way",
                    "--events", "load,pcall,err",
                    "--filter", "SJOT_DIV",
                    "--dump-chunks",
                    "--lua", lua_script,
                    "--out-dir", str(out_dir),
                    "--json",
                ],
                capture_output=True, text=True, timeout=150,
            )
            self.assertEqual(r.returncode, 1, f"Expected divergence exit code 1:\n{r.stdout}\n{r.stderr}")
            summary = json.loads(r.stdout)
            self.assertEqual(summary["verdict"], "VM_LUA51_SEMANTIC_BUG")
            self.assertFalse(summary["diff_vanilla_vs_joff"]["match"])
            self.assertFalse(summary["diff_vanilla_vs_jon"]["match"])
            self.assertTrue(summary["diff_joff_vs_jon"]["match"])
            d0 = summary["diff_vanilla_vs_jon"]["diffs"][0]
            self.assertEqual(d0["index"], 0)
            self.assertEqual(d0["a"]["name"], "SJOT_DIV_CHUNK")
            self.assertIn("hash", d0["field_diffs"])
            self.assertTrue(any("return 100 + 1" in l for l in d0["chunk_diff"]))
            self.assertTrue(any("return 100 + 2" in l for l in d0["chunk_diff"]))

    def test_live_ring_buffer_tick_and_optin_hook(self) -> None:
        lua_script = r"""
-- Verify opt-in hook IS active only when STARVEJIT_ORACLE_HOOK=1 is explicitly set
local hf = debug.gethook()
assert(hf ~= nil, "debug.gethook() must be non-nil when STARVEJIT_ORACLE_HOOK=1")
local fn = assert(loadstring("local function f(n) return n + 1 end; return f(41)", "SJOT_HOOK_TARGET"))
assert(fn() == 42)
pcall(error, "SJOT_RING_TRIGGER", 0)
"""
        with tempfile.TemporaryDirectory(prefix="sj_live_ring_") as td:
            out_dir = Path(td)
            r = subprocess.run(
                [
                    sys.executable, str(ORACLE_RUN),
                    "--mode", "2way",
                    "--events", "load,pcall,err,tick",
                    "--ring", "256",
                    "--tick-every", "32",
                    "--hook",
                    "--hook-mask", "cr",
                    "--hook-filter", "SJOT_HOOK_TARGET",
                    "--lua", lua_script,
                    "--out-dir", str(out_dir),
                    "--json",
                ],
                capture_output=True, text=True, timeout=150,
            )
            # Check both traces flushed ring buffers, captured TICK & scoped HOOK & RING_FLUSH!
            for tr_name in ("vanilla.jsonl", "sj_jon.jsonl"):
                recs = [json.loads(l) for l in (out_dir / tr_name).read_text().splitlines() if l.strip()]
                evs = {x.get("ev") for x in recs}
                self.assertIn("RING_FLUSH", evs, f"{tr_name} missing RING_FLUSH")
                self.assertIn("HOOK", evs, f"{tr_name} missing opt-in scoped HOOK events")
                self.assertTrue(
                    any(x.get("ev") == "ERROR" and "SJOT_RING_TRIGGER" in x.get("msg", "") for x in recs),
                    f"{tr_name} missing SJOT_RING_TRIGGER error in ring flush",
                )
                self.assertTrue(
                    any(x.get("ev") == "HOOK" and "SJOT_HOOK_TARGET" in x.get("src", "") for x in recs),
                    f"{tr_name} HOOK filter did not scope to SJOT_HOOK_TARGET",
                )

    def test_live_klei_chunkid_and_bytecode_rejection_parity(self) -> None:
        lua_script = r"""
-- 1. Verify string.dump still works identically to Vanilla DST, while \x1b loading
--    is unconditionally rejected with Klei's exact LoadHeader error string.
local dumped = string.dump(function() return 1 end)
assert(type(dumped) == "string" and dumped:sub(1, 5) == "\27LuaQ",
       "string.dump header mismatch")
local dump_c_ok = pcall(string.dump, pcall)
assert(dump_c_ok == false, "pcall(string.dump, pcall) must fail")

local f_dump, e_dump = loadstring(dumped)
assert(f_dump == nil and e_dump == "binary string: Disallowed functionality in precompiled chunk",
       "loadstring(dump) mismatch: " .. tostring(e_dump))

local f_at, e_at = loadstring("\27Lua", "@foo.lua")
assert(f_at == nil and e_at == "foo.lua: Disallowed functionality in precompiled chunk",
       "loadstring @foo.lua mismatch: " .. tostring(e_at))

local f_eq, e_eq = loadstring("\27Lua", "=bar")
assert(f_eq == nil and e_eq == "bar: Disallowed functionality in precompiled chunk",
       "loadstring =bar mismatch: " .. tostring(e_eq))

local f_my, e_my = loadstring("\27Lua", "mychunk")
assert(f_my == nil and e_my == "mychunk: Disallowed functionality in precompiled chunk",
       "loadstring mychunk mismatch: " .. tostring(e_my))

-- Also exercise filtered LOADBUF events so oracle_diff compares rc=3 + exact err across all 3 VMs.
local f_t1, e_t1 = loadstring("\27Lua", "@SJOT_KLEI_BC_AT.lua")
assert(f_t1 == nil and e_t1 == "SJOT_KLEI_BC_AT.lua: Disallowed functionality in precompiled chunk")
local f_t2, e_t2 = loadstring("\27Lua", "=SJOT_KLEI_BC_EQ")
assert(f_t2 == nil and e_t2 == "SJOT_KLEI_BC_EQ: Disallowed functionality in precompiled chunk")
local f_t3, e_t3 = loadstring("\27Lua", "SJOT_KLEI_BC_RAW")
assert(f_t3 == nil and e_t3 == "SJOT_KLEI_BC_RAW: Disallowed functionality in precompiled chunk")
local f_t4, e_t4 = loadstring("\27Lua", "\27SJOT_KLEI_BC_BIN")
assert(f_t4 == nil and e_t4 == "binary string: Disallowed functionality in precompiled chunk")

local sent = false
local f_rd, e_rd = load(function()
    if sent then return nil end
    sent = true
    return "\27Lua"
end, "SJOT_KLEI_BC_READER")
assert(f_rd == nil and e_rd == "SJOT_KLEI_BC_READER: Disallowed functionality in precompiled chunk",
       "load(reader) mismatch: " .. tostring(e_rd))

local sent2 = false
local f_rd2, e_rd2 = load(function()
    if sent2 then return nil end
    sent2 = true
    return "\27Lua"
end)
assert(f_rd2 == nil and e_rd2 == "(load): Disallowed functionality in precompiled chunk",
       "load(reader default) mismatch: " .. tostring(e_rd2))

-- 2. Verify exact Klei PUC-Rio Lua 5.1.4 luaO_chunkid (short_src) boundary parity.
local function pad_name(prefix, total_len)
    return prefix .. string.rep("x", total_len - #prefix)
end

for _, n in ipairs({42, 43, 44, 45, 47, 52, 53, 56, 60}) do
    -- Plain [string "..."] boundary (max = 43)
    local p_name = pad_name("SJOT_KLEI_S" .. tostring(n) .. "_", n)
    local p_fn = assert(loadstring("error('SJOT_KLEI_E')", p_name))
    local p_exp = (n <= 43) and ('[string "' .. p_name .. '"]')
                            or  ('[string "' .. p_name:sub(1, 43) .. '..."]')
    local p_got = debug.getinfo(p_fn, "S").short_src
    assert(p_got == p_exp, "plain n=" .. n .. " got=" .. tostring(p_got) .. " exp=" .. p_exp)
    local pok, perr = pcall(p_fn)
    assert(not pok and perr == p_exp .. ":1: SJOT_KLEI_E", "plain err n=" .. n .. " got=" .. tostring(perr))

    -- @file boundary (max = 52)
    local a_body = pad_name("SJOT_KLEI_A" .. tostring(n) .. "_", n)
    local a_fn = assert(loadstring("error('SJOT_KLEI_E')", "@" .. a_body))
    local a_exp = (n <= 52) and a_body or ("..." .. a_body:sub(n - 52 + 1))
    local a_got = debug.getinfo(a_fn, "S").short_src
    assert(a_got == a_exp, "@file n=" .. n .. " got=" .. tostring(a_got) .. " exp=" .. a_exp)
    local aok, aerr = pcall(a_fn)
    assert(not aok and aerr == a_exp .. ":1: SJOT_KLEI_E", "@file err n=" .. n .. " got=" .. tostring(aerr))

    -- =custom boundary (max = 59)
    local q_body = pad_name("SJOT_KLEI_Q" .. tostring(n) .. "_", n)
    local q_fn = assert(loadstring("return 1", "=" .. q_body))
    local q_exp = q_body:sub(1, 59)
    local q_got = debug.getinfo(q_fn, "S").short_src
    assert(q_got == q_exp, "=custom n=" .. n .. " got=" .. tostring(q_got) .. " exp=" .. q_exp)
end

-- Tab (\t) preserved vs newline (\n) / carriage-return (\r) truncated with "..."
local t_fn = assert(loadstring("error('SJOT_KLEI_E')", "SJOT_KLEI\tTAB"))
assert(debug.getinfo(t_fn, "S").short_src == '[string "SJOT_KLEI\tTAB"]')
local tok, terr = pcall(t_fn)
assert(not tok and terr == '[string "SJOT_KLEI\tTAB"]:1: SJOT_KLEI_E', "tab err: " .. tostring(terr))

local n_fn = assert(loadstring("error('SJOT_KLEI_E')", "SJOT_KLEI\nNL"))
assert(debug.getinfo(n_fn, "S").short_src == '[string "SJOT_KLEI..."]')
local nok, nerr = pcall(n_fn)
assert(not nok and nerr == '[string "SJOT_KLEI..."]:1: SJOT_KLEI_E', "nl err: " .. tostring(nerr))

local r_fn = assert(loadstring("error('SJOT_KLEI_E')", "SJOT_KLEI\rCR"))
assert(debug.getinfo(r_fn, "S").short_src == '[string "SJOT_KLEI..."]')
local rok, rerr = pcall(r_fn)
assert(not rok and rerr == '[string "SJOT_KLEI..."]:1: SJOT_KLEI_E', "cr err: " .. tostring(rerr))
"""
        with tempfile.TemporaryDirectory(prefix="sj_live_klei_parity_") as td:
            out_dir = Path(td)
            r = subprocess.run(
                [
                    sys.executable, str(ORACLE_RUN),
                    "--mode", "3way",
                    "--events", "load,pcall,err",
                    "--filter", "SJOT_KLEI",
                    "--lua", lua_script,
                    "--out-dir", str(out_dir),
                    "--json",
                ],
                capture_output=True, text=True, timeout=150,
            )
            self.assertEqual(r.returncode, 0, f"oracle_run failed:\nSTDOUT:\n{r.stdout}\nSTDERR:\n{r.stderr}")
            summary = json.loads(r.stdout)
            self.assertTrue(summary["diff_vanilla_vs_joff"]["match"], summary["diff_vanilla_vs_joff"])
            self.assertTrue(summary["diff_vanilla_vs_jon"]["match"], summary["diff_vanilla_vs_jon"])
            for slog in ("vanilla.stdout.log", "sj_joff.stdout.log", "sj_jon.stdout.log"):
                self.assertNotIn("ORACLE_RUN_LUA_ERR", (out_dir / slog).read_text(), f"Probe failed in {slog}")

            # Confirm all 3 traces recorded the exact rejected bytecode LOADBUF events & short_src ERROR events
            exp_s43 = '[string "SJOT_KLEI_S43_' + ("x" * (43 - len("SJOT_KLEI_S43_"))) + '"]:1: SJOT_KLEI_E'
            exp_s44 = '[string "SJOT_KLEI_S44_' + ("x" * (43 - len("SJOT_KLEI_S44_"))) + '...\"]:1: SJOT_KLEI_E'
            exp_a52 = "SJOT_KLEI_A52_" + ("x" * (52 - len("SJOT_KLEI_A52_"))) + ":1: SJOT_KLEI_E"
            exp_a53 = "...JOT_KLEI_A53_" + ("x" * (53 - len("SJOT_KLEI_A53_"))) + ":1: SJOT_KLEI_E"
            for tr_name in ("vanilla.jsonl", "sj_joff.jsonl", "sj_jon.jsonl"):
                recs = [json.loads(l) for l in (out_dir / tr_name).read_text().splitlines() if l.strip()]
                bc_loads = [
                    x for x in recs
                    if x.get("ev") == "LOADBUF" and x.get("rc") == 3
                    and "Disallowed functionality in precompiled chunk" in x.get("err", "")
                ]
                self.assertGreaterEqual(len(bc_loads), 5, f"{tr_name} bc_loads={bc_loads}")
                err_msgs = [x.get("msg", "") for x in recs if x.get("ev") == "ERROR"]
                self.assertIn('[string "SJOT_KLEI\tTAB"]:1: SJOT_KLEI_E', err_msgs, f"{tr_name} missing tab err")
                self.assertIn('[string "SJOT_KLEI..."]:1: SJOT_KLEI_E', err_msgs, f"{tr_name} missing nl/cr err")
                self.assertIn(exp_s43, err_msgs, f"{tr_name} missing exact len=43 err")
                self.assertIn(exp_s44, err_msgs, f"{tr_name} missing exact len=44 truncated err")
                self.assertIn(exp_a52, err_msgs, f"{tr_name} missing exact @ len=52 err")
                self.assertIn(exp_a53, err_msgs, f"{tr_name} missing exact @ len=53 truncated err")


if __name__ == "__main__":
    unittest.main(verbosity=2)
