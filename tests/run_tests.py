#!/usr/bin/env python3
"""StarveJIT Standalone Conformance & Regression Test Runner (VER-1)."""

import os
import struct
import subprocess
import sys
import tempfile

os.environ.setdefault("STARVEJIT_REPORTS", "0")

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SJ = os.path.join(ROOT, "bin", "starvejit")
LUAC51 = "luac5.1"
LUA51 = "lua5.1"


def run(cmd, env=None, timeout=30):
    res = subprocess.run(cmd, capture_output=True, text=True, env=env, timeout=timeout)
    if res.returncode != 0:
        raise RuntimeError(
            f"Command failed ({res.returncode}): {' '.join(cmd)}\n"
            f"STDOUT:\n{res.stdout}\nSTDERR:\n{res.stderr}"
        )
    return res.stdout


def test_lua_file(path, expected_marker, also_luac=True):
    name = os.path.basename(path)
    # 1. Source with JIT ON
    out = run([SJ, path])
    assert expected_marker in out, f"{name} (JIT): missing {expected_marker}"
    # 2. Source with JIT OFF (-joff)
    out = run([SJ, "-joff", path])
    assert expected_marker in out, f"{name} (-joff): missing {expected_marker}"
    if also_luac:
        with tempfile.TemporaryDirectory() as td:
            bc = os.path.join(td, name + ".luac")
            run([LUAC51, "-o", bc, path])
            # 3. Precompiled .luac with JIT ON
            out = run([SJ, bc])
            assert expected_marker in out, f"{name} (.luac JIT): missing {expected_marker}"
            # 4. Precompiled .luac with JIT OFF
            out = run([SJ, "-joff", bc])
            assert expected_marker in out, f"{name} (.luac -joff): missing {expected_marker}"
    print(f"  [PASS] {name} (source JIT/interp + .luac JIT/interp)")


def test_c_api_embed():
    src = os.path.join(ROOT, "tests", "c_api", "test_embed.c")
    inc = os.path.join(ROOT, "vm", "src")
    lib_a = os.path.join(ROOT, "lib", "libstarvejit.a")
    lib_dir = os.path.join(ROOT, "lib")
    with tempfile.TemporaryDirectory() as td:
        luac_f = os.path.join(td, "sum10.luac")
        lua_f = os.path.join(td, "sum10.lua")
        open(lua_f, "w").write("local s=0; for i=1,10 do s=s+i end; return s\n")
        run([LUAC51, "-o", luac_f, lua_f])

        # Static link test against libstarvejit.a
        bin_static = os.path.join(td, "test_embed_static")
        run(["gcc", "-O2", f"-I{inc}", src, lib_a, "-lm", "-ldl", "-o", bin_static])
        out = run([bin_static, luac_f])
        assert "C_API_EMBED_OK" in out

        # Dynamic link test against libstarvejit.so
        bin_dyn = os.path.join(td, "test_embed_dyn")
        run(["gcc", "-O2", f"-I{inc}", src, f"-L{lib_dir}", "-lstarvejit",
             f"-Wl,-rpath,{lib_dir}", "-lm", "-ldl", "-o", bin_dyn])
        out = run([bin_dyn, luac_f])
        assert "C_API_EMBED_OK" in out
    print("  [PASS] C-API embeddable library (libstarvejit.a + libstarvejit.so)")


def test_recff_c():
    src = os.path.join(ROOT, "tests", "c_api", "test_recff_c.c")
    inc = os.path.join(ROOT, "vm", "src")
    lib_a = os.path.join(ROOT, "lib", "libstarvejit.a")
    with tempfile.TemporaryDirectory() as td:
        bin_f = os.path.join(td, "test_recff_c")
        run(["gcc", "-O2", f"-I{inc}", src, lib_a, "-lm", "-ldl", "-o", bin_f])
        out = run([bin_f], timeout=30)
        assert "RECFF_C_STRESS_OK" in out, f"Unexpected output: {out!r}"
    print("  [PASS] Stage B recff_c direct leaf C-call stress suite (25 adversarial cases)")


def test_opt_trace_ir_c():
    src = os.path.join(ROOT, "tests", "c_api", "test_opt_trace_ir_c.c")
    inc = os.path.join(ROOT, "vm", "src")
    lib_a = os.path.join(ROOT, "lib", "libstarvejit.a")
    lib_dir = os.path.join(ROOT, "lib")
    with tempfile.TemporaryDirectory() as td:
        bin_st = os.path.join(td, "test_opt_trace_ir_static")
        run(["gcc", "-O2", "-Wall", "-Wextra", f"-I{inc}", src, lib_a, "-lm", "-ldl", "-o", bin_st])
        for mjit in ("1", "0"):
            env = dict(os.environ, STARVEJIT_MJIT=mjit)
            out = run([bin_st], env=env, timeout=60)
            assert "OPT_TRACE_IR_C_OK" in out, f"Unexpected static output (MJIT={mjit}): {out!r}"
        so_path = os.path.join(lib_dir, "libstarvejit.so")
        if os.path.exists(so_path):
            bin_dyn = os.path.join(td, "test_opt_trace_ir_dyn")
            run(["gcc", "-O2", "-Wall", "-Wextra", f"-I{inc}", src, f"-L{lib_dir}", "-lstarvejit",
                 f"-Wl,-rpath,{lib_dir}", "-lm", "-ldl", "-o", bin_dyn])
            for mjit in ("1", "0"):
                env = dict(os.environ, STARVEJIT_MJIT=mjit)
                out_dyn = run([bin_dyn], env=env, timeout=60)
                assert "OPT_TRACE_IR_C_OK" in out_dyn, f"Unexpected dyn output (MJIT={mjit}): {out_dyn!r}"
    print("  [PASS] VM Opt #3 Direct-Bridge NOFPRCLOBBER, fused TEST & IR_CALLXS aliasing (static + dyn, MJIT=1/0)")


def test_r3_direct_bridge_c():
    src = os.path.join(ROOT, "tests", "c_api", "test_r3_direct_bridge_c.c")
    inc = os.path.join(ROOT, "vm", "src")
    lib_a = os.path.join(ROOT, "lib", "libstarvejit.a")
    lib_dir = os.path.join(ROOT, "lib")
    with tempfile.TemporaryDirectory() as td:
        bin_st = os.path.join(td, "test_r3_direct_bridge_static")
        run(["gcc", "-O2", "-Wall", "-Wextra", f"-I{inc}", src, lib_a, "-lm", "-ldl", "-o", bin_st])
        out = run([bin_st], timeout=60)
        assert "R3_DIRECT_BRIDGE_C_OK" in out, f"Unexpected output: {out!r}"
        so_path = os.path.join(lib_dir, "libstarvejit.so")
        if os.path.exists(so_path):
            bin_dyn = os.path.join(td, "test_r3_direct_bridge_dyn")
            run(["gcc", "-O2", "-Wall", "-Wextra", f"-I{inc}", src, f"-L{lib_dir}", "-lstarvejit",
                 f"-Wl,-rpath,{lib_dir}", "-lm", "-ldl", "-o", bin_dyn])
            out_dyn = run([bin_dyn], timeout=60)
            assert "R3_DIRECT_BRIDGE_C_OK" in out_dyn, f"Unexpected dyn output: {out_dyn!r}"
    print("  [PASS] Round 3B Direct-to-Native C++ Intrinsic Bridge C-API suite (static + dynamic)")


def test_r12_vm_c():
    src = os.path.join(ROOT, "tests", "c_api", "test_r12_vm_c.c")
    inc = os.path.join(ROOT, "vm", "src")
    lib_a = os.path.join(ROOT, "lib", "libstarvejit.a")
    lib_dir = os.path.join(ROOT, "lib")
    with tempfile.TemporaryDirectory() as td:
        bin_st = os.path.join(td, "test_r12_vm_c_static")
        run(["gcc", "-O2", "-Wall", "-Wextra", f"-I{inc}", src, lib_a, "-lm", "-ldl", "-o", bin_st])
        out = run([bin_st], timeout=60)
        assert "R12_VM_C_OK" in out, f"Unexpected output: {out!r}"
        so_path = os.path.join(lib_dir, "libstarvejit.so")
        if os.path.exists(so_path):
            bin_dyn = os.path.join(td, "test_r12_vm_c_dyn")
            run(["gcc", "-O2", "-Wall", "-Wextra", f"-I{inc}", src, f"-L{lib_dir}", "-lstarvejit",
                 f"-Wl,-rpath,{lib_dir}", "-lm", "-ldl", "-o", bin_dyn])
            out_dyn = run([bin_dyn], timeout=60)
            assert "R12_VM_C_OK" in out_dyn, f"Unexpected dyn output: {out_dyn!r}"
    print("  [PASS] Round 12A VM/JIT Direct-Bridge & Engine C-API suite (static + dynamic)")


def test_direct_tab_capi_c():
    src = os.path.join(ROOT, "tests", "c_api", "test_direct_tab_capi.c")
    inc = os.path.join(ROOT, "vm", "src")
    lib_a = os.path.join(ROOT, "lib", "libstarvejit.a")
    lib_dir = os.path.join(ROOT, "lib")
    with tempfile.TemporaryDirectory() as td:
        bin_st = os.path.join(td, "test_direct_tab_capi_static")
        run(["gcc", "-O2", "-Wall", "-Wextra", f"-I{inc}", src, lib_a, "-lm", "-ldl", "-o", bin_st])
        for mjit in ("1", "0"):
            env = dict(os.environ, STARVEJIT_MJIT=mjit)
            out = run([bin_st], env=env, timeout=60)
            assert "DIRECT_TAB_CAPI_OK" in out, f"Unexpected static output (MJIT={mjit}): {out!r}"
        so_path = os.path.join(lib_dir, "libstarvejit.so")
        if os.path.exists(so_path):
            bin_dyn = os.path.join(td, "test_direct_tab_capi_dyn")
            run(["gcc", "-O2", "-Wall", "-Wextra", f"-I{inc}", src, f"-L{lib_dir}", "-lstarvejit",
                 f"-Wl,-rpath,{lib_dir}", "-lm", "-ldl", "-o", bin_dyn])
            for mjit in ("1", "0"):
                env = dict(os.environ, STARVEJIT_MJIT=mjit)
                out_dyn = run([bin_dyn], env=env, timeout=60)
                assert "DIRECT_TAB_CAPI_OK" in out_dyn, f"Unexpected dyn output (MJIT={mjit}): {out_dyn!r}"
    print("  [PASS] Items #9a/#9b C-API fast array & SJ_DRET_TAB Direct-Bridge suite (static + dynamic, MJIT=1/0)")


def test_r28_bridge_c():
    src = os.path.join(ROOT, "tests", "c_api", "test_r28_bridge_c.c")
    inc = os.path.join(ROOT, "vm", "src")
    lib_a = os.path.join(ROOT, "lib", "libstarvejit.a")
    lib_dir = os.path.join(ROOT, "lib")
    with tempfile.TemporaryDirectory() as td:
        bin_st = os.path.join(td, "test_r28_bridge_c_static")
        run(["gcc", "-O2", "-Wall", "-Wextra", f"-I{inc}", src, lib_a, "-lm", "-ldl", "-o", bin_st])
        for mjit in ("1", "0"):
            env = dict(os.environ, STARVEJIT_MJIT=mjit)
            out = run([bin_st], env=env, timeout=60)
            assert "test_r28_bridge_c: PASS" in out, f"Unexpected static output (MJIT={mjit}): {out!r}"
        so_path = os.path.join(lib_dir, "libstarvejit.so")
        if os.path.exists(so_path):
            bin_dyn = os.path.join(td, "test_r28_bridge_c_dyn")
            run(["gcc", "-O2", "-Wall", "-Wextra", f"-I{inc}", src, f"-L{lib_dir}", "-lstarvejit",
                 f"-Wl,-rpath,{lib_dir}", "-lm", "-ldl", "-o", bin_dyn])
            for mjit in ("1", "0"):
                env = dict(os.environ, STARVEJIT_MJIT=mjit)
                out_dyn = run([bin_dyn], env=env, timeout=60)
                assert "test_r28_bridge_c: PASS" in out_dyn, f"Unexpected dyn output (MJIT={mjit}): {out_dyn!r}"
    print("  [PASS] Round 28A Bridge & Zero-Throw Table Helpers C-API suite (static + dynamic, MJIT=1/0)")


def test_vm_direct_reentry_c():
    src = os.path.join(ROOT, "tests", "c_api", "test_vm_direct_reentry.c")
    inc = os.path.join(ROOT, "vm", "src")
    lib_a = os.path.join(ROOT, "lib", "libstarvejit.a")
    lib_dir = os.path.join(ROOT, "lib")
    with tempfile.TemporaryDirectory() as td:
        bin_st = os.path.join(td, "test_vm_direct_reentry_static")
        run(["gcc", "-O2", "-Wall", "-Wextra", f"-I{inc}", src, lib_a, "-lm", "-ldl", "-o", bin_st])
        for mjit in ("1", "0"):
            env = dict(os.environ, STARVEJIT_MJIT=mjit)
            out = run([bin_st], env=env, timeout=60)
            assert "VM_DIRECT_REENTRY_OK" in out, f"Unexpected static output (MJIT={mjit}): {out!r}"
        so_path = os.path.join(lib_dir, "libstarvejit.so")
        if os.path.exists(so_path):
            bin_dyn = os.path.join(td, "test_vm_direct_reentry_dyn")
            run(["gcc", "-O2", "-Wall", "-Wextra", f"-I{inc}", src, f"-L{lib_dir}", "-lstarvejit",
                 f"-Wl,-rpath,{lib_dir}", "-lm", "-ldl", "-o", bin_dyn])
            for mjit in ("1", "0"):
                env = dict(os.environ, STARVEJIT_MJIT=mjit)
                out_dyn = run([bin_dyn], env=env, timeout=60)
                assert "VM_DIRECT_REENTRY_OK" in out_dyn, f"Unexpected dyn output (MJIT={mjit}): {out_dyn!r}"
    print("  [PASS] STARVEJIT-31 VM Direct-Reentry, luaSJ_in_jit & vmevent deferred flush (static + dynamic, MJIT=1/0)")


def test_vm_table_paths():
    lib = os.path.join(ROOT, "lib", "libstarvejit.a")
    with tempfile.TemporaryDirectory() as td:
        for name, marker in (("test_guid_lookup", "GUID_LOOKUP_OK"),
                             ("test_reserved_growth", "RESERVED_GROWTH_OK"),
                             ("test_debug_framepc", "DEBUG_FRAMEPC_OK")):
            src = os.path.join(ROOT, "tests", "c_api", name + ".c")
            exe = os.path.join(td, name)
            run(["gcc", "-O2", "-DSTARVEJIT=1",
                 "-I" + os.path.join(ROOT, "vm", "src"), "-I" + os.path.join(ROOT, "dst", "inject"),
                 src, lib, "-lm", "-ldl", "-o", exe])
            assert marker in run([exe], env=dict(os.environ, STARVEJIT_NO_SHAPE="1"))
    print("  [PASS] shared GUID lookup, in-place JIT table growth and debug PCs")


def test_mjit_budget():
    src = os.path.join(ROOT, "tests", "c_api", "test_mjit_budget.c")
    inc = os.path.join(ROOT, "vm", "src")
    lib = os.path.join(ROOT, "lib", "libstarvejit.a")
    with tempfile.TemporaryDirectory() as td:
        exe = os.path.join(td, "test_mjit_budget")
        run(["gcc", "-O2", "-DSTARVEJIT=1",
             f"-I{inc}", src, lib, "-lm", "-ldl", "-o", exe])
        env = dict(os.environ, STARVEJIT_MJIT="1", STARVEJIT_MJIT_HOTFUNC="4",
                   STARVEJIT_JIT_FRAME_BUDGET_US="100", STARVEJIT_MJIT_MAX_MB="2")
        assert "MJIT_BUDGET_OK" in run([exe], env=env)
    print("  [PASS] shared trace and method budget, deferral and rearm")


def test_r32_vm_c():
    src = os.path.join(ROOT, "tests", "c_api", "test_r32_vm_c.c")
    inc = os.path.join(ROOT, "vm", "src")
    lib_a = os.path.join(ROOT, "lib", "libstarvejit.a")
    lib_dir = os.path.join(ROOT, "lib")
    with tempfile.TemporaryDirectory() as td:
        bin_st = os.path.join(td, "test_r32_vm_c_static")
        run(["gcc", "-O2", "-Wall", "-Wextra", f"-I{inc}", src, lib_a, "-lm", "-ldl", "-o", bin_st])
        for mjit in ("1", "0"):
            env = dict(os.environ, STARVEJIT_MJIT=mjit)
            out = run([bin_st], env=env, timeout=60)
            assert "R32_VM_C_OK" in out, f"Unexpected static output (MJIT={mjit}): {out!r}"
        so_path = os.path.join(lib_dir, "libstarvejit.so")
        if os.path.exists(so_path):
            bin_dyn = os.path.join(td, "test_r32_vm_c_dyn")
            run(["gcc", "-O2", "-Wall", "-Wextra", f"-I{inc}", src, f"-L{lib_dir}", "-lstarvejit",
                 f"-Wl,-rpath,{lib_dir}", "-lm", "-ldl", "-o", bin_dyn])
            for mjit in ("1", "0"):
                env = dict(os.environ, STARVEJIT_MJIT=mjit)
                out_dyn = run([bin_dyn], env=env, timeout=60)
                assert "R32_VM_C_OK" in out_dyn, f"Unexpected dyn output (MJIT={mjit}): {out_dyn!r}"
    print("  [PASS] Round 32A VM C-API suite (reserve + SJ_DRET_NUM2 + tab_setstr_udata_nothrow, static + dyn, MJIT=1/0)")


def test_r13_core_fast_c():
    src = os.path.join(ROOT, "tests", "c_api", "test_r13_core_fast_c.c")
    inc = os.path.join(ROOT, "vm", "src")
    lib_a = os.path.join(ROOT, "lib", "libstarvejit.a")
    lib_dir = os.path.join(ROOT, "lib")
    with tempfile.TemporaryDirectory() as td:
        bin_st = os.path.join(td, "test_r13_core_fast_c_static")
        run(["gcc", "-O2", "-Wall", "-Wextra", f"-I{inc}", src, lib_a, "-lm", "-ldl", "-o", bin_st])
        out = run([bin_st], timeout=60)
        assert "R13_CORE_FAST_C_OK" in out, f"Unexpected output: {out!r}"
        so_path = os.path.join(lib_dir, "libstarvejit.so")
        if os.path.exists(so_path):
            bin_dyn = os.path.join(td, "test_r13_core_fast_c_dyn")
            run(["gcc", "-O2", "-Wall", "-Wextra", f"-I{inc}", src, f"-L{lib_dir}", "-lstarvejit",
                 f"-Wl,-rpath,{lib_dir}", "-lm", "-ldl", "-o", bin_dyn])
            out_dyn = run([bin_dyn], timeout=60)
            assert "R13_CORE_FAST_C_OK" in out_dyn, f"Unexpected dyn output: {out_dyn!r}"
    print("  [PASS] DST Lua function identity and callback parity (static + dynamic)")


def test_r1_vm_opt():
    """Verify R1 VM optimizations: slab allocator, TNEW presize (ON/OFF), udmt cache, lj_vm_next."""
    lua_test = os.path.join(ROOT, "tests", "conformance", "test_r1_vm_opt.lua")
    test_lua_file(lua_test, "CONFORMANCE_R1_VM_OPT_OK")
    env_on = os.environ.copy()
    env_on["STARVEJIT_TNEW_PRESIZE"] = "1"
    out_jit = run([SJ, lua_test], env=env_on, timeout=60)
    assert "CONFORMANCE_R1_VM_OPT_OK" in out_jit
    out_int = run([SJ, "-joff", lua_test], env=env_on, timeout=60)
    assert "CONFORMANCE_R1_VM_OPT_OK" in out_int
    print("  [PASS] test_r1_vm_opt.lua (STARVEJIT_TNEW_PRESIZE=1 JIT/interp)")

    src = os.path.join(ROOT, "tests", "c_api", "test_r1_vm_c.c")
    inc = os.path.join(ROOT, "vm", "src")
    lib_a = os.path.join(ROOT, "lib", "libstarvejit.a")
    lib_dir = os.path.join(ROOT, "lib")
    with tempfile.TemporaryDirectory() as td:
        bin_st = os.path.join(td, "test_r1_vm_c_static")
        run(["gcc", "-O2", "-Wall", "-Wextra", f"-I{inc}", src, lib_a, "-lm", "-ldl", "-o", bin_st])
        out = run([bin_st], timeout=60)
        assert "R1_VM_C_STRESS_OK" in out, f"Unexpected output: {out!r}"
        so_path = os.path.join(lib_dir, "libstarvejit.so")
        if os.path.exists(so_path):
            bin_dyn = os.path.join(td, "test_r1_vm_c_dyn")
            run(["gcc", "-O2", "-Wall", "-Wextra", f"-I{inc}", src, f"-L{lib_dir}", "-lstarvejit",
                 f"-Wl,-rpath,{lib_dir}", "-lm", "-ldl", "-o", bin_dyn])
            out_dyn = run([bin_dyn], timeout=60)
            assert "R1_VM_C_STRESS_OK" in out_dyn, f"Unexpected dyn output: {out_dyn!r}"
    print("  [PASS] R1 VM C-API stress suite (slab OOM/func_newL/trim, TNEW presize API, udmt cache, C-API fast paths)")


def test_translated_constants_and_dumps():
    """High constant indexes and child dumps surviving collection of the root."""
    with tempfile.TemporaryDirectory() as td:
        src = os.path.join(td, "translation.lua")
        bc = src + "c"
        child = os.path.join(td, "child.luac")
        with open(src, "w") as f:
            f.write("local x\n" + "".join(f"x=G{i}\n" for i in range(257)))
            f.write("x=G256; G256=x\n" * 33000 + "return x\n")
        run([LUAC51, "-o", bc, src])
        for flags in ([], ["-joff"]):
            run([SJ, *flags, "-e", f'G256=42; assert(dofile("{bc}")==42)'])
        for size in (8, 65536):
            with open(src, "w") as f:
                f.write('local big="' + 'y'*65536 + '"\n')
                f.write('return function() return "' + 'x'*size + '" end\n')
            run([LUAC51, "-o", bc, src])
            script = f"""
                local f = dofile("{bc}")
                collectgarbage(); collectgarbage()
                assert(debug.getinfo(f).source == "@{src}")
                local out = assert(io.open("{child}", "wb"))
                out:write(string.dump(f)); out:close()
            """
            run([LUA51, "-e", script])
            with open(child, "rb") as f:
                expected = f.read()
            run([SJ, "-e", script])
            with open(child, "rb") as f:
                assert f.read() == expected
            run([LUA51, "-e", f'assert(#dofile("{child}")=={size})'])
    print("  [PASS] Large repeated global index and surviving translated child dumps")


def test_r3_tnew():
    """Verify Round 3A: inline IR_TNEW slab bump, SJProtoTpl cloning, kill switch & PR-6 pairs() parity."""
    lua_test = os.path.join(ROOT, "tests", "conformance", "test_r3_tnew.lua")
    # 1. Default standalone mode (sj_tnew_presize == 0): source + .luac, JIT + interp
    test_lua_file(lua_test, "CONFORMANCE_R3_TNEW_OK")

    # 2. Train physical capacity at repeatedly executed constructors.
    env_on = os.environ.copy()
    env_on["STARVEJIT_TNEW_PRESIZE"] = "1"
    out_jit = run([SJ, lua_test], env=env_on, timeout=60)
    assert "CONFORMANCE_R3_TNEW_OK" in out_jit
    out_int = run([SJ, "-joff", lua_test], env=env_on, timeout=60)
    assert "CONFORMANCE_R3_TNEW_OK" in out_int

    # 3. STARVEJIT_TNEW_PRESIZE=1 + STARVEJIT_TNEW_TEMPLATE=0 kill switch
    env_notpl = env_on.copy()
    env_notpl["STARVEJIT_TNEW_TEMPLATE"] = "0"
    out_notpl_jit = run([SJ, lua_test], env=env_notpl, timeout=60)
    assert "CONFORMANCE_R3_TNEW_OK" in out_notpl_jit
    out_notpl_int = run([SJ, "-joff", lua_test], env=env_notpl, timeout=60)
    assert "CONFORMANCE_R3_TNEW_OK" in out_notpl_int

    # 4. PR-6 pairs() order parity against lua5.1 when sj_tnew_presize == 0
    parity_code = (
        "local function make(i) local t = {}; t.a = i; t.b = i+1; t.c = i+2; t.d = i+3; t.e = i+4; return t end; "
        "local last; for i = 1, 100 do last = make(i) end; "
        "local ks = {}; for k in pairs(last) do ks[#ks+1] = k end; print(table.concat(ks, ','))"
    )
    out_l51 = run([LUA51, "-e", parity_code]).strip()
    out_sj_jit = run([SJ, "-e", parity_code]).strip()
    out_sj_int = run([SJ, "-joff", "-e", parity_code]).strip()
    assert out_sj_jit == out_l51 and out_sj_int == out_l51, (
        f"PR-6 pairs() parity broken when sj_tnew_presize=0: lua5.1={out_l51!r} "
        f"sj_jit={out_sj_jit!r} sj_int={out_sj_int!r}"
    )
    # Trained sites used to swap foo and bar after otherwise identical writes.
    with tempfile.TemporaryDirectory() as td:
        source = os.path.join(td, "order.lua")
        with open(source, "w") as f:
            f.write("""
local function make(i)
    local t = {}
    t.foo=i; t.bar=i; t.baz=i; t.qux=i; t.x=i
    return t
end
local function show(t)
    local keys = {}
    for k in pairs(t) do keys[#keys+1] = k end
    print(table.concat(keys, ","))
end
for i=1,200 do
    local t = make(i)
    show(t)
    t.baz=nil; t.extra=i; t.baz=i; t[5]=i; t[2]=i
    show(t)
end
""")
        run([LUAC51, "-o", source + "c", source])
        expected = run([LUA51, source])
        for path in (source, source + "c"):
            for flags in ([], ["-joff"]):
                for env in (env_on, env_notpl):
                    assert run([SJ, *flags, path], env=env) == expected, (path, flags)
    print("  [PASS] test_r3_tnew.lua (PRESIZE=1 + TEMPLATE=0 kill switch JIT/interp + PR-6 pairs() parity)")


def test_gc_track_a_c():
    src = os.path.join(ROOT, "tests", "c_api", "test_gc_track_a_c.c")
    inc = os.path.join(ROOT, "vm", "src")
    lib_a = os.path.join(ROOT, "lib", "libstarvejit.a")
    with tempfile.TemporaryDirectory() as td:
        bin_f = os.path.join(td, "test_gc_track_a_c")
        run(["gcc", "-O2", "-Wall", "-Wextra", f"-I{inc}", src, lib_a, "-lm", "-ldl", "-o", bin_f])
        out = run([bin_f], timeout=60)
        assert "GC_TRACK_A_C_STRESS_OK" in out, f"Unexpected output: {out!r}"
    print("  [PASS] Track A C-API GC stress suite (barriers, immfree C finalizers, 6 resurrection vectors, weak-key, peers, pacing)")


def test_gc_track_a_remset_reduction():
    """Verify precision runtime-checked write barriers eliminate false-dirtying of old tables (JIT + interp)."""
    with tempfile.TemporaryDirectory() as td:
        for mode_label, extra_args in [("JIT", []), ("interp", ["-joff"])]:
            prof_path = os.path.join(td, f"remset_{mode_label}.sjprof")
            script = f"""
local prof = require("starvejit.profiler")
local old_tabs = {{}}
local old_obj = {{ tag = "old_obj" }}
for i = 1, 3000 do
  old_tabs[i] = {{ timer = 0.0, count = i, ref = old_obj, arr1 = 1 }}
  old_tabs[i][1] = i
  old_tabs[i][2] = old_obj
end
collectgarbage("collect")
collectgarbage("collect")

prof.start({{ vm = true, sample_hz = 0, async_hz = 0, alloc_kb = 0 }})
-- Mutate all 3,000 old tables with ONLY numbers & old objects (0 white writes!)
for round = 1, 4 do
  for i = 1, 3000 do
    local t = old_tabs[i]
    t.timer = t.timer + 0.016
    t.count = i + round
    t.ref = old_obj
    t[1] = i + round
    t[2] = old_obj
  end
  -- Allocate transient garbage to trigger minor GC(s)
  for j = 1, 3000 do
    local tmp = {{ a = j, b = "tr_" .. round .. "_" .. j }}
    tmp.c = j
  end
end
-- Force one minor GC step cycle
while not collectgarbage("step", 0) do end
prof.stop({prof_path!r})
"""
            run([SJ] + extra_args + ["-e", script], timeout=30)
            sys.path.insert(0, os.path.join(ROOT, "tools"))
            import sjprof
            p = sjprof.parse_sjprof(prof_path)
            minor_cnt = p.summary.get("gc_minor_count", 0)
            assert minor_cnt >= 1, f"{mode_label}: expected >=1 GC:minor event"
            total_remset = p.summary.get("gc_minor_remset_scanned", 0)
            # Without precision barriers, 3000 old tables x multiple minor GCs = 3000..12000+ remset scans!
            # With precision barriers, virtually ZERO of the 3000 old tables should be dirtied!
            assert total_remset < 50, (
                f"{mode_label}: expected precision barriers to keep gc_minor_remset_scanned < 50 "
                f"(3000 old tables mutated with nums/old objs), got {total_remset} across {minor_cnt} minor GCs"
            )
            # Positive control: storing young tables into 1,000 old tables MUST dirty remset >= 1000!
            prof_pos = os.path.join(td, f"remset_pos_{mode_label}.sjprof")
            pos_script = f"""
local prof = require("starvejit.profiler")
local old_tabs = {{}}
for i = 1, 1000 do old_tabs[i] = {{ ref = 0 }} end
collectgarbage("collect")
collectgarbage("collect")
prof.start({{ vm = true, sample_hz = 0, async_hz = 0, alloc_kb = 0 }})
for i = 1, 1000 do old_tabs[i].ref = {{ y = i }} end
while not collectgarbage("step", 0) do end
prof.stop({prof_pos!r})
"""
            run([SJ] + extra_args + ["-e", pos_script], timeout=30)
            p_pos = sjprof.parse_sjprof(prof_pos)
            pos_remset = p_pos.summary.get("gc_minor_remset_scanned", 0)
            assert pos_remset >= 1000, (
                f"{mode_label}: positive control expected gc_minor_remset_scanned >= 1000, got {pos_remset}"
            )
    print("  [PASS] Track A SJProf remset verification (3,000 old tables nums/old -> <50 scans vs 1,000 young -> >=1000 in JIT & interp)")


def test_profiler_mt():
    src = os.path.join(ROOT, "tests", "c_api", "test_profiler_mt.c")
    inc = os.path.join(ROOT, "vm", "src")
    lib_a = os.path.join(ROOT, "lib", "libstarvejit.a")
    with tempfile.TemporaryDirectory() as td:
        bin_f = os.path.join(td, "test_profiler_mt")
        out_p = os.path.join(td, "mt_test.sjprof")
        run(["gcc", "-O2", "-pthread", f"-I{inc}", src, lib_a, "-lm", "-ldl", "-o", bin_f])
        out = run([bin_f, out_p], timeout=30)
        assert "PROFILER_MT_STRESS_OK" in out, f"Unexpected output: {out!r}"
        # Verify multi-threaded binary capture AND live dump parse cleanly!
        sys.path.insert(0, os.path.join(ROOT, "tools"))
        import sjprof
        prof = sjprof.parse_sjprof(out_p)
        assert len(prof.threads) >= 2, f"Expected >=2 threads in MT capture, got {len(prof.threads)}"
        live_prof = sjprof.parse_sjprof(out_p + ".live")
        assert live_prof.duration_wall_ns > 0, f"Live dump duration_wall_ns must be > 0, got {live_prof.duration_wall_ns}"
        assert len(live_prof.threads) >= 2, f"Expected >=2 threads in live dump, got {len(live_prof.threads)}"
        recff_prof = sjprof.parse_sjprof(out_p + ".recff")
        assert recff_prof.summary["async_vm_ticks"][2] >= 1, "Expected async C (from Lua) ticks >= 1 for Stage-B recff_c"
        c_samples = [sp for sp in recff_prof.samples if sp.vmstate == "C"]
        assert len(c_samples) >= 1, (
            f"Expected synchronous samples with vmstate=='C' during Stage-B recff_c, got vmstates="
            f"{[sp.vmstate for sp in recff_prof.samples[:20]]}"
        )
        assert all(sp.traceno == 0 for sp in c_samples), "Stage-B recff_c 'C' samples must have traceno==0"
    print("  [PASS] Advanced Profiler multi-threaded C-API stress & close-while-active safety")


def test_profiler_cli():
    cli_test = os.path.join(ROOT, "tests", "test_sjprof_cli.py")
    out = run([sys.executable, cli_test], timeout=30)
    assert "PASS" in out, f"Unexpected CLI test output: {out!r}"
    print(out.strip())


def test_260k_constants():
    with tempfile.TemporaryDirectory() as td:
        p = os.path.join(td, "bigk.lua")
        bc = os.path.join(td, "bigk.luac")
        lines = ["local function bigk()", "  local t = {"]
        for i in range(260000):
            lines.append(f'    "k{i}",')
        lines += ["  }", "  return #t, t[1], t[131072], t[260000]", "end", "print(bigk())"]
        open(p, "w").write("\n".join(lines))
        run([LUAC51, "-o", bc, p])

        out_l51 = run([LUA51, p]).strip()
        out_sj_src = run([SJ, p]).strip()
        out_sj_bc = run([SJ, bc]).strip()
        assert out_sj_src == out_l51, f"260k src mismatch: {out_sj_src} vs {out_l51}"
        assert out_sj_bc == out_l51, f"260k .luac mismatch: {out_sj_bc} vs {out_l51}"
    print("  [PASS] PR-2 260,000 constants in single function (source + .luac vs lua5.1)")


def test_real_dst_scripts():
    dst_scripts = os.environ.get(
        "STARVEJIT_DST_SCRIPTS",
        os.path.join(os.path.dirname(ROOT), "dst_source", "scripts"),
    )
    strict_p = os.path.join(dst_scripts, "strict.lua")
    dumper_p = os.path.join(dst_scripts, "dumper.lua")
    metaclass_p = os.path.join(dst_scripts, "metaclass.lua")
    if not os.path.exists(strict_p):
        print("  [SKIP] Real DST scripts not present")
        return
    script = f"""
dofile({strict_p!r})
global("DataDumper", "TestGlobal")
TestGlobal = 123
assert(not pcall(function() UNDECLARED_XYZ = 1 end))
dofile({dumper_p!r})
local s = DataDumper({{ a = 1, b = "hello", c = function(x) return x + 1 end }}, nil, false)
local t = assert(loadstring(s))()
assert(t.a == 1 and t.b == "hello" and t.c(9) == 10)
print("REAL_DST_SCRIPTS_OK")
"""
    out_sj = run([SJ, "-e", script]).strip()
    out_l51 = run([LUA51, "-e", script]).strip()
    assert out_sj == "REAL_DST_SCRIPTS_OK" and out_l51 == "REAL_DST_SCRIPTS_OK"
    print("  [PASS] Real DST scripts/strict.lua + scripts/dumper.lua (function serialization!)")


def test_require_luac():
    with tempfile.TemporaryDirectory() as td:
        mod_src = os.path.join(td, "mymod_src.lua")
        mod_luac = os.path.join(td, "mymod.lua")
        open(mod_src, "w").write("local M = {}; function M.add(a, b) return a + b end; return M\n")
        run([LUAC51, "-o", mod_luac, mod_src])
        script = f"""
package.path = {os.path.join(td, '?.lua')!r} .. ";" .. package.path
local M = require("mymod")
assert(M.add(19, 23) == 42)
print("REQUIRE_LUAC_OK")
"""
        assert run([SJ, "-e", script]).strip() == "REQUIRE_LUAC_OK"
        assert run([SJ, "-joff", "-e", script]).strip() == "REQUIRE_LUAC_OK"
    print("  [PASS] FR-2 require() loading precompiled .luac module via package.loaders")


def test_reporter_launcher():
    with tempfile.TemporaryDirectory() as td:
        exe = os.path.join(td, "starvejit-reporter")
        run(["gcc", "-O2", "-I" + os.path.join(ROOT, "vm", "src"),
             "-I" + os.path.join(ROOT, "dst", "telemetry"),
             "-I" + os.path.join(ROOT, "dst", "opt"),
             os.path.join(ROOT, "tests", "reporter", "test_launcher.c"),
             os.path.join(ROOT, "lib", "libstarvejit.a"), "-lm", "-ldl", "-o", exe])
        env = dict(os.environ, TMPDIR=td, HOME=td, STARVEJIT_REPORTS="1", STARVEJIT_DST_LOG="")
        for mode in ("closed-stdin", "stale"):
            assert "LAUNCHER_OK" in run([exe, mode], env=env)
        old, = [name for name in os.listdir(td) if name.startswith("starvejit_rt_") and name.endswith(".bin")]
        with open(os.path.join(td, old), "rb") as f:
            assert f.read() == b"stale"
    print("  [PASS] Linux reporter launcher with closed stdin and stale PID file")


def test_dst_plugins_c():
    src = os.path.join(ROOT, "tests", "c_api", "test_dst_plugins.c")
    plugin_src = os.path.join(ROOT, "dst", "plugins", "sj_dst_plugins.c")
    vm_inc = os.path.join(ROOT, "vm", "src")
    dst_inc = os.path.join(ROOT, "dst", "plugins")
    lib_a = os.path.join(ROOT, "lib", "libstarvejit.a")
    lib_dir = os.path.join(ROOT, "lib")
    with tempfile.TemporaryDirectory() as td:
        bin_st = os.path.join(td, "test_dst_plugins_static")
        run(["gcc", "-O2", "-Wall", "-Wextra", "-DSTARVEJIT=1",
             f"-I{vm_inc}", f"-I{dst_inc}", src, plugin_src, lib_a,
             "-lm", "-ldl", "-o", bin_st])
        for label, extra_env in (("mjit1", {"STARVEJIT_MJIT": "1"}),
                                 ("mjit0", {"STARVEJIT_MJIT": "0"}),
                                 ("joff",  {"STARVEJIT_MJIT": "0", "STARVEJIT_TEST_JOFF": "1"})):
            fixture_dir = os.path.join(td, f"fix_st_{label}")
            os.makedirs(fixture_dir, exist_ok=True)
            env = dict(os.environ, **extra_env)
            out = run([bin_st, fixture_dir], env=env, timeout=60)
            assert "DST_PLUGINS_OK" in out, f"Unexpected static output ({label}): {out!r}"
        so_path = os.path.join(lib_dir, "libstarvejit.so")
        if os.path.exists(so_path):
            bin_dyn = os.path.join(td, "test_dst_plugins_dyn")
            run(["gcc", "-O2", "-Wall", "-Wextra", "-DSTARVEJIT=1",
                 f"-I{vm_inc}", f"-I{dst_inc}", src, plugin_src,
                 f"-L{lib_dir}", "-lstarvejit", f"-Wl,-rpath,{lib_dir}",
                 "-lm", "-ldl", "-o", bin_dyn])
            fixture_dir = os.path.join(td, "fix_dyn")
            os.makedirs(fixture_dir, exist_ok=True)
            out_dyn = run([bin_dyn, fixture_dir], timeout=60)
            assert "DST_PLUGINS_OK" in out_dyn, f"Unexpected dyn output: {out_dyn!r}"
    print("  [PASS] DST Lua Plugin Host (Layer 1 isolated FFI + Layer 2 plugin.json/io2/ctx, static + dyn, MJIT=1/0)")


def test_dst_bindings():
    src = os.path.join(ROOT, "tests", "dst", "test_dst_bindings.c")
    vm_inc = os.path.join(ROOT, "vm", "src")
    dst_inc = os.path.join(ROOT, "dst", "inject")
    dst_lib = os.path.join(ROOT, "lib", "libstarvejit_dst_bindings.a")
    sj_lib = os.path.join(ROOT, "lib", "libstarvejit.a")
    with tempfile.TemporaryDirectory() as td:
        data_root = os.path.join(td, "data")
        mods_root = os.path.join(td, "mods")
        os.makedirs(os.path.join(data_root, "scripts"), exist_ok=True)
        os.makedirs(os.path.join(data_root, "unsafedata"), exist_ok=True)
        os.makedirs(os.path.join(mods_root, "testmod"), exist_ok=True)

        open(os.path.join(data_root, "scripts", "hello.lua"), "w").write(
            "local x = ...; return (x or 0) + 42\n"
        )
        open(os.path.join(data_root, "scripts", "bad_syntax.lua"), "w").write(
            "local x = ((\n"
        )
        mod_src = os.path.join(td, "modmain_src.lua")
        mod_luac = os.path.join(mods_root, "testmod", "modmain.lua")
        open(mod_src, "w").write(
            "local function f(...) return (arg[1] or 0) + (arg[3] or 0) end\n"
            "return f(...)\n"
        )
        run([LUAC51, "-o", mod_luac, mod_src])

        test_bin = os.path.join(td, "test_dst_bindings")
        run(["gcc", "-O2", f"-I{vm_inc}", f"-I{dst_inc}", src, dst_lib, sj_lib,
             "-lm", "-ldl", "-o", test_bin])
        out = run([test_bin, data_root, mods_root])
        assert "DST_BINDINGS_OK" in out
    print("  [PASS] PR-7 DST bindings (kleiloadlua .lua/.luac, kleifileexists, kleiregistermods, io.open sandbox, crash traceback)")


def test_hostile_luac_fuzz():
    def make_luac(insns, consts=None, maxstack=10, nups=0, numparams=0, is_vararg=0, sizep=0):
        consts = consts or []
        hdr = b"\x1bLua\x51\x00\x01\x04\x08\x04\x08\x00"
        body = bytearray()
        body += struct.pack("<Q", 0)
        body += struct.pack("<iiBBBB", 0, 0, nups, numparams, is_vararg, maxstack)
        body += struct.pack("<i", len(insns))
        for i in insns:
            body += struct.pack("<I", i)
        body += struct.pack("<i", len(consts))
        for c in consts:
            if c is None:
                body += b"\x00"
            elif isinstance(c, bool):
                body += struct.pack("<BB", 1, 1 if c else 0)
            elif isinstance(c, (int, float)):
                body += struct.pack("<Bd", 3, float(c))
            elif isinstance(c, bytes):
                body += struct.pack("<BQ", 4, len(c) + 1) + c + b"\x00"
        body += struct.pack("<i", sizep)
        body += struct.pack("<iii", 0, 0, 0)
        return hdr + bytes(body)

    def pack_abc(op, a, b, c):
        return (op & 0x3f) | ((a & 0xff) << 6) | ((c & 0x1ff) << 14) | ((b & 0x1ff) << 23)

    def pack_abx(op, a, bx):
        return (op & 0x3f) | ((a & 0xff) << 6) | ((bx & 0x3ffff) << 14)

    must_reject = [
        ("oob_reg_move", make_luac([pack_abc(0, 250, 251, 0), pack_abc(30, 0, 1, 0)], maxstack=2)),
        ("oob_upval", make_luac([pack_abc(4, 0, 200, 0), pack_abc(30, 0, 1, 0)], maxstack=2, nups=0)),
        ("huge_nups_200", make_luac([pack_abc(30, 0, 1, 0)], maxstack=2, nups=200)),
        ("oob_jump_neg", make_luac([pack_abx(22, 0, 0), pack_abc(30, 0, 1, 0)], maxstack=2)),
        ("oob_jump_pos", make_luac([pack_abx(22, 0, 262143), pack_abc(30, 0, 1, 0)], maxstack=2)),
        ("setlist_c0_trunc", make_luac([pack_abc(34, 0, 1, 0)], maxstack=2)),
        ("bad_gettable_k", make_luac([pack_abc(6, 0, 0, 256 + 99), pack_abc(30, 0, 1, 0)], maxstack=2)),
        ("maxstack_255", make_luac([pack_abc(0, 240, 241, 0), pack_abc(30, 0, 1, 0)], maxstack=255)),
        ("tforloop_a250", make_luac([pack_abc(33, 250, 0, 2), pack_abc(30, 0, 1, 0)], maxstack=255)),
        ("bad_string_sz", b"\x1bLua\x51\x00\x01\x04\x08\x04\x08\x00" + struct.pack("<Q", 0xffffffffffffffff)),
    ]
    with tempfile.TemporaryDirectory() as td:
        for name, blob in must_reject:
            p = os.path.join(td, name + ".luac")
            open(p, "wb").write(blob)
            out = run([SJ, "-e", f"local f, e = loadfile({p!r}); assert(f == nil and type(e) == 'string', {name!r})"], timeout=5)
            assert out == ""
    print(f"  [PASS] FR-3 Hostile/malformed .luac fuzz safety ({len(must_reject)} cases rejected cleanly)")


def test_cross_vm_tsetm_dump():
    dump_script = r"""
function ret_holes() return nil, 20, nil, 40, nil end
function ret_nested(a, b, ...) return a, b, ... end
function gh(x) return x, x+1, x+2 end
local function test_holes()
  local t = { 10, ret_holes() }
  return t[1], t[2], t[3], t[4], t[5], t[6]
end
local function test_nested()
  local t = { 10, 20, ret_nested(30, 40, ret_holes()) }
  return t[1], t[2], t[3], t[4], t[5], t[6], t[7], t[8]
end
local function test_varg(...)
  local t = { 10, 20, ... }
  return t[1], t[2], t[3], t[4], t[5], t[6]
end
local function test_big()
  local t = {
    1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,
    21,22,23,24,25,26,27,28,29,30,31,32,33,34,35,36,37,38,39,40,
    41,42,43,44,45,46,47,48,49,50,51,52,53,54,55, gh(56)
  }
  return #t, t[1], t[50], t[51], t[55], t[56], t[57], t[58]
end
local outdir = arg[1]
for name, fn in pairs({holes=test_holes, nested=test_nested, varg=test_varg, big=test_big}) do
  local f = assert(io.open(outdir .. "/" .. name .. ".luac", "wb"))
  f:write(string.dump(fn))
  f:close()
end
"""
    run_script = r"""
function ret_holes() return nil, 20, nil, 40, nil end
function ret_nested(a, b, ...) return a, b, ... end
function gh(x) return x, x+1, x+2 end
local d = arg[1]
print("holes:", assert(loadfile(d .. "/holes.luac"))())
print("nested:", assert(loadfile(d .. "/nested.luac"))())
print("varg:", assert(loadfile(d .. "/varg.luac"))(nil, 200, nil, 400))
print("big:", assert(loadfile(d .. "/big.luac"))())
"""
    with tempfile.TemporaryDirectory() as td:
        s1 = os.path.join(td, "dump.lua")
        s2 = os.path.join(td, "run.lua")
        open(s1, "w").write(dump_script)
        open(s2, "w").write(run_script)
        run([SJ, s1, td])
        out_51 = run([LUA51, s2, td])
        out_sj = run([SJ, s2, td])
        assert out_51 == out_sj, f"Cross-VM TSETM dump mismatch:\n{out_51}\nvs\n{out_sj}"
    print("  [PASS] PR-4 Cross-VM string.dump() BC_TSETM (nil holes, nested MULTRES, VARG, >50 elems) -> lua5.1")


def test_large_static_dump():
    """PR-4: string.dump() on huge static tables (>262,144 elements) and PROTO_FIXUP_RETURN CALLMT -> lua5.1."""
    with tempfile.TemporaryDirectory() as td:
        # 1. Synthetic 70,000-element static table (>65,536 KNUM boundary) + PROTO_FIXUP_RETURN CALLMT
        src = os.path.join(td, "big_static.lua")
        dumped = os.path.join(td, "big_static.luac")
        with open(src, "w") as f:
            f.write("local function g() return 10, 20 end\n")
            f.write("local function h(a, b) return a + b end\n")
            f.write("local function fix(flag)\n")
            f.write("  local cap = 7\n")
            f.write("  if flag then return h(g()) end\n")
            f.write("  local c = function() return cap end\n")
            f.write("  return c()\n")
            f.write("end\n")
            f.write("local data = {\n")
            row = ",".join(["0"] * 100) + ",\n"
            for _ in range(700):
                f.write(row)
            f.write("42 }\n")
            f.write("return #data, data[1], data[70001], fix(true), fix(false)\n")
        run([SJ, "-e",
             f"local fn = assert(loadfile({src!r})); "
             f"local bc = assert(string.dump(fn)); "
             f"assert(bc:sub(1, 5) == '\\27LuaQ'); "
             f"local fp = assert(io.open({dumped!r}, 'wb')); fp:write(bc); fp:close()"])
        out_51 = run([LUA51, "-e", f"print(assert(loadfile({dumped!r}))())"]).strip()
        out_sj = run([SJ, "-e", f"print(assert(loadfile({dumped!r}))())"]).strip()
        assert out_51 == out_sj == "70001\t0\t42\t30\t7", f"Mismatch: 51={out_51!r} sj={out_sj!r}"

        # 2. Real DST maxwellhome.lua (1.2 MB, 360,000-element table) + cozy_bunnymanbrain.lua if available
        dst_root = os.path.join(os.path.dirname(ROOT), "dst_source_pc_712555", "scripts")
        maxwell = os.path.join(dst_root, "map", "static_layouts", "maxwellhome.lua")
        cozy = os.path.join(dst_root, "brains", "cozy_bunnymanbrain.lua")
        if os.path.isfile(maxwell) and os.path.isfile(cozy):
            mw_out = os.path.join(td, "maxwellhome.luac")
            cz_out = os.path.join(td, "cozy.luac")
            run([SJ, "-e",
                 f"for _, pair in ipairs({{{{{maxwell!r}, {mw_out!r}}}, {{{cozy!r}, {cz_out!r}}}}}) do "
                 f"  local fn = assert(loadfile(pair[1])); "
                 f"  local bc = assert(string.dump(fn)); "
                 f"  assert(bc:sub(1, 5) == '\\27LuaQ'); "
                 f"  assert(loadstring(bc)); "
                 f"  local fp = assert(io.open(pair[2], 'wb')); fp:write(bc); fp:close(); "
                 f"end"], timeout=30)
            out_mw = run([LUA51, "-e",
                          f"local t = assert(loadfile({mw_out!r}))(); "
                          f"assert(loadfile({cz_out!r})); "
                          f"print(t.width, t.height, #t.layers[1].data)"], timeout=30).strip()
            assert out_mw == "600\t600\t360000", f"Unexpected maxwellhome output: {out_mw!r}"
    print("  [PASS] PR-4 Large static table (70k + DST maxwellhome.lua 360k) & CALLMT fixup string.dump -> lua5.1")


def test_r8_vm_opt():
    """Verify Round 8A: SJ_TAB_SELFIDX_BIT, 3-shape HREFK, maxrec=2000, 64-bit asm_href, TNEW & GC budget."""
    lua_test = os.path.join(ROOT, "tests", "conformance", "test_r8_vm_opt.lua")
    test_lua_file(lua_test, "CONFORMANCE_R8_VM_OPT_OK")
    env_on = os.environ.copy()
    env_on["STARVEJIT_TNEW_PRESIZE"] = "1"
    out_jit = run([SJ, lua_test], env=env_on, timeout=60)
    assert "CONFORMANCE_R8_VM_OPT_OK" in out_jit
    out_int = run([SJ, "-joff", lua_test], env=env_on, timeout=60)
    assert "CONFORMANCE_R8_VM_OPT_OK" in out_int
    print("  [PASS] test_r8_vm_opt.lua (STARVEJIT_TNEW_PRESIZE=1 JIT/interp)")

    src = os.path.join(ROOT, "tests", "c_api", "test_r8_vm_c.c")
    inc = os.path.join(ROOT, "vm", "src")
    lib_a = os.path.join(ROOT, "lib", "libstarvejit.a")
    lib_dir = os.path.join(ROOT, "lib")
    with tempfile.TemporaryDirectory() as td:
        bin_st = os.path.join(td, "test_r8_vm_c_static")
        run(["gcc", "-O2", "-Wall", "-Wextra", f"-I{inc}", src, lib_a, "-lm", "-ldl", "-o", bin_st])
        out = run([bin_st], timeout=60)
        assert "R8_VM_C_STRESS_OK" in out, f"Unexpected output: {out!r}"
        so_path = os.path.join(lib_dir, "libstarvejit.so")
        if os.path.exists(so_path):
            bin_dyn = os.path.join(td, "test_r8_vm_c_dyn")
            run(["gcc", "-O2", "-Wall", "-Wextra", f"-I{inc}", src, f"-L{lib_dir}", "-lstarvejit",
                 f"-Wl,-rpath,{lib_dir}", "-lm", "-ldl", "-o", bin_dyn])
            out_dyn = run([bin_dyn], timeout=60)
            assert "R8_VM_C_STRESS_OK" in out_dyn, f"Unexpected dyn output: {out_dyn!r}"
    print("  [PASS] Round 8A C-API stress suite (self-index C invalidation + GC budget scaling)")


def has_jit_compiled():
    out = run([SJ, "-e", "print(starvejit.status())"]).strip()
    return out.startswith("true")


def main():
    jit_compiled = has_jit_compiled()
    dst_lib = os.path.join(ROOT, "lib", "libstarvejit_dst_bindings.a")
    print("=== StarveJIT Standalone Conformance Suite (VER-1) ===")
    test_lua_file(os.path.join(ROOT, "tests", "conformance", "test_lua51_core.lua"),
                  "CONFORMANCE_LUA51_CORE_OK")
    test_lua_file(os.path.join(ROOT, "tests", "conformance", "test_dst_quirks.lua"),
                  "CONFORMANCE_DST_QUIRKS_OK")
    test_lua_file(os.path.join(ROOT, "tests", "conformance", "test_edge_cases.lua"),
                  "CONFORMANCE_EDGE_CASES_OK")
    test_lua_file(os.path.join(ROOT, "tests", "conformance", "test_dst_engine_quirks.lua"),
                  "CONFORMANCE_DST_ENGINE_QUIRKS_OK")
    test_lua_file(os.path.join(ROOT, "tests", "conformance", "test_encrypted_mod_quirks.lua"),
                  "CONFORMANCE_ENCRYPTED_MOD_QUIRKS_OK")
    test_lua_file(os.path.join(ROOT, "tests", "conformance", "test_trace_eviction.lua"),
                  "CONFORMANCE_TRACE_EVICTION_OK")
    test_lua_file(os.path.join(ROOT, "tests", "conformance", "test_polymorphic_pic.lua"),
                  "CONFORMANCE_POLYMORPHIC_PIC_OK")
    test_lua_file(os.path.join(ROOT, "tests", "conformance", "test_trackb_jit.lua"),
                  "CONFORMANCE_TRACKB_JIT_OK")
    test_lua_file(os.path.join(ROOT, "tests", "conformance", "test_gc_generational.lua"),
                  "CONFORMANCE_GC_GENERATIONAL_OK")
    test_lua_file(os.path.join(ROOT, "tests", "conformance", "test_gc_track_a.lua"),
                  "CONFORMANCE_GC_TRACK_A_OK")
    test_lua_file(os.path.join(ROOT, "tests", "conformance", "test_profiler.lua"),
                  "CONFORMANCE_PROFILER_OK")
    test_r1_vm_opt()
    test_translated_constants_and_dumps()
    test_r3_tnew()
    test_lua_file(os.path.join(ROOT, "tests", "conformance", "test_r7_vm_opt.lua"),
                  "CONFORMANCE_R7_VM_OPT_OK")
    test_r8_vm_opt()
    test_lua_file(os.path.join(ROOT, "tests", "conformance", "test_r8_trace_gc_safety.lua"),
                  "CONFORMANCE_R8_TRACE_GC_SAFETY_OK")
    test_lua_file(os.path.join(ROOT, "tests", "conformance", "test_r9_vm_opt.lua"),
                  "CONFORMANCE_R9_VM_OPT_OK")
    r10_path = os.path.join(ROOT, "tests", "conformance", "test_r10_vm_opt.lua")
    test_lua_file(r10_path, "CONFORMANCE_R10_VM_OPT_OK")
    env_r10 = os.environ.copy()
    env_r10["STARVEJIT_TNEW_PRESIZE"] = "1"
    assert "CONFORMANCE_R10_VM_OPT_OK" in run([SJ, r10_path], env=env_r10, timeout=60)
    assert "CONFORMANCE_R10_VM_OPT_OK" in run([SJ, "-joff", r10_path], env=env_r10, timeout=60)
    print("  [PASS] test_r10_vm_opt.lua (STARVEJIT_TNEW_PRESIZE=1 JIT/interp)")
    r11_path = os.path.join(ROOT, "tests", "conformance", "test_r11_vm_opt.lua")
    test_lua_file(r11_path, "CONFORMANCE_R11_VM_OPT_OK")
    assert "CONFORMANCE_R11_VM_OPT_OK" in run([SJ, r11_path], env=env_r10, timeout=60)
    assert "CONFORMANCE_R11_VM_OPT_OK" in run([SJ, "-joff", r11_path], env=env_r10, timeout=60)
    print("  [PASS] test_r11_vm_opt.lua (STARVEJIT_TNEW_PRESIZE=1 JIT/interp)")
    r12_path = os.path.join(ROOT, "tests", "conformance", "test_r12_vm_opt.lua")
    test_lua_file(r12_path, "CONFORMANCE_R12_VM_OPT_OK")
    assert "CONFORMANCE_R12_VM_OPT_OK" in run([SJ, r12_path], env=env_r10, timeout=60)
    assert "CONFORMANCE_R12_VM_OPT_OK" in run([SJ, "-joff", r12_path], env=env_r10, timeout=60)
    print("  [PASS] test_r12_vm_opt.lua (STARVEJIT_TNEW_PRESIZE=1 JIT/interp)")
    r25_path = os.path.join(ROOT, "tests", "conformance", "test_r25_vm_opt.lua")
    test_lua_file(r25_path, "R25_VM_OPT_OK")
    assert "R25_VM_OPT_OK" in run([SJ, r25_path], env=env_r10, timeout=60)
    assert "R25_VM_OPT_OK" in run([SJ, "-joff", r25_path], env=env_r10, timeout=60)
    env_r25_m0 = dict(env_r10, STARVEJIT_MJIT="0")
    assert "R25_VM_OPT_OK" in run([SJ, r25_path], env=env_r25_m0, timeout=60)
    print("  [PASS] test_r25_vm_opt.lua (STARVEJIT_TNEW_PRESIZE=1 JIT/interp + MJIT=0)")
    r26_path = os.path.join(ROOT, "tests", "conformance", "test_r26_vm_opt.lua")
    test_lua_file(r26_path, "R26_VM_OPT_OK")
    assert "R26_VM_OPT_OK" in run([SJ, r26_path], env=env_r10, timeout=60)
    assert "R26_VM_OPT_OK" in run([SJ, "-joff", r26_path], env=env_r10, timeout=60)
    assert "R26_VM_OPT_OK" in run([SJ, r26_path], env=env_r25_m0, timeout=60)
    print("  [PASS] test_r26_vm_opt.lua (STARVEJIT_TNEW_PRESIZE=1 JIT/interp + MJIT=0)")
    r27_path = os.path.join(ROOT, "tests", "conformance", "test_r27_vm_opt.lua")
    test_lua_file(r27_path, "R27_VM_OPT_OK")
    assert "R27_VM_OPT_OK" in run([SJ, r27_path], env=env_r10, timeout=60)
    assert "R27_VM_OPT_OK" in run([SJ, "-joff", r27_path], env=env_r10, timeout=60)
    assert "R27_VM_OPT_OK" in run([SJ, r27_path], env=env_r25_m0, timeout=60)
    print("  [PASS] test_r27_vm_opt.lua (STARVEJIT_TNEW_PRESIZE=1 JIT/interp + MJIT=0)")
    r28_path = os.path.join(ROOT, "tests", "conformance", "test_r28_vm_opt.lua")
    test_lua_file(r28_path, "R28_VM_OPT_OK")
    assert "R28_VM_OPT_OK" in run([SJ, r28_path], env=env_r10, timeout=60)
    assert "R28_VM_OPT_OK" in run([SJ, "-joff", r28_path], env=env_r10, timeout=60)
    assert "R28_VM_OPT_OK" in run([SJ, r28_path], env=env_r25_m0, timeout=60)
    print("  [PASS] test_r28_vm_opt.lua (STARVEJIT_TNEW_PRESIZE=1 JIT/interp + MJIT=0)")
    r29_path = os.path.join(ROOT, "tests", "conformance", "test_r29_vm_opt.lua")
    test_lua_file(r29_path, "R29_VM_OPT_OK")
    assert "R29_VM_OPT_OK" in run([SJ, r29_path], env=env_r10, timeout=60)
    assert "R29_VM_OPT_OK" in run([SJ, "-joff", r29_path], env=env_r10, timeout=60)
    assert "R29_VM_OPT_OK" in run([SJ, r29_path], env=env_r25_m0, timeout=60)
    print("  [PASS] test_r29_vm_opt.lua (STARVEJIT_TNEW_PRESIZE=1 JIT/interp + MJIT=0)")
    r30_path = os.path.join(ROOT, "tests", "conformance", "test_r30_vm_opt.lua")
    test_lua_file(r30_path, "R30_VM_OPT_OK")
    assert "R30_VM_OPT_OK" in run([SJ, r30_path], env=env_r10, timeout=60)
    assert "R30_VM_OPT_OK" in run([SJ, "-joff", r30_path], env=env_r10, timeout=60)
    assert "R30_VM_OPT_OK" in run([SJ, r30_path], env=env_r25_m0, timeout=60)
    print("  [PASS] test_r30_vm_opt.lua (STARVEJIT_TNEW_PRESIZE=1 JIT/interp + MJIT=0)")
    r31_path = os.path.join(ROOT, "tests", "conformance", "test_r31_vm_opt.lua")
    test_lua_file(r31_path, "R31_VM_OPT_OK")
    assert "R31_VM_OPT_OK" in run([SJ, r31_path], env=env_r10, timeout=60)
    assert "R31_VM_OPT_OK" in run([SJ, "-joff", r31_path], env=env_r10, timeout=60)
    assert "R31_VM_OPT_OK" in run([SJ, r31_path], env=env_r25_m0, timeout=60)
    print("  [PASS] test_r31_vm_opt.lua (STARVEJIT_TNEW_PRESIZE=1 JIT/interp + MJIT=0)")
    r32_path = os.path.join(ROOT, "tests", "conformance", "test_r32_vm_opt.lua")
    test_lua_file(r32_path, "R32_VM_OPT_OK")
    assert "R32_VM_OPT_OK" in run([SJ, r32_path], env=env_r10, timeout=60)
    assert "R32_VM_OPT_OK" in run([SJ, "-joff", r32_path], env=env_r10, timeout=60)
    assert "R32_VM_OPT_OK" in run([SJ, r32_path], env=env_r25_m0, timeout=60)
    print("  [PASS] test_r32_vm_opt.lua (STARVEJIT_TNEW_PRESIZE=1 JIT/interp + MJIT=0)")
    r33_path = os.path.join(ROOT, "tests", "conformance", "test_r33_vm_opt.lua")
    test_lua_file(r33_path, "R33_VM_OPT_OK")
    assert "R33_VM_OPT_OK" in run([SJ, r33_path], env=env_r10, timeout=60)
    assert "R33_VM_OPT_OK" in run([SJ, "-joff", r33_path], env=env_r10, timeout=60)
    assert "R33_VM_OPT_OK" in run([SJ, r33_path], env=env_r25_m0, timeout=60)
    env_r33_nosh = dict(os.environ, STARVEJIT_TNEW_PRESIZE="1", STARVEJIT_NO_SHAPE="1")
    env_r33_sh = dict(os.environ, STARVEJIT_TNEW_PRESIZE="1", STARVEJIT_SHAPE="1")
    assert "R33_VM_OPT_OK" in run([SJ, r33_path], env=env_r33_nosh, timeout=60)
    assert "R33_VM_OPT_OK" in run([SJ, r33_path], env=env_r33_sh, timeout=60)
    print("  [PASS] test_r33_vm_opt.lua (STARVEJIT_TNEW_PRESIZE=1 JIT/interp + MJIT=0 + SHAPE=0/1)")
    r34_path = os.path.join(ROOT, "tests", "conformance", "test_r34_vm_opt.lua")
    test_lua_file(r34_path, "CONFORMANCE_R34_VM_OPT_OK")
    trace_capi_path = os.path.join(ROOT, "tests", "conformance", "test_trace_capi_opt.lua")
    test_lua_file(trace_capi_path, "TRACE_CAPI_OPT_OK")
    assert "TRACE_CAPI_OPT_OK" in run([SJ, trace_capi_path], env=env_r25_m0, timeout=60)
    print("  [PASS] test_trace_capi_opt.lua (Items #7a/#7b/#7c JIT/interp + .luac + MJIT=0)")
    env_r34_sh = dict(os.environ, STARVEJIT_TNEW_PRESIZE="1", STARVEJIT_SHAPE="1", STARVEJIT_SLAB_RESERVE_MB="4")
    env_r34_sh_m0 = dict(os.environ, STARVEJIT_TNEW_PRESIZE="1", STARVEJIT_SHAPE="1", STARVEJIT_MJIT="0")
    assert "CONFORMANCE_R34_VM_OPT_OK" in run([SJ, r34_path], env=env_r10, timeout=60)
    assert "CONFORMANCE_R34_VM_OPT_OK" in run([SJ, "-joff", r34_path], env=env_r10, timeout=60)
    assert "CONFORMANCE_R34_VM_OPT_OK" in run([SJ, r34_path], env=env_r25_m0, timeout=60)
    assert "CONFORMANCE_R34_VM_OPT_OK" in run([SJ, r34_path], env=env_r34_sh, timeout=60)
    assert "CONFORMANCE_R34_VM_OPT_OK" in run([SJ, "-joff", r34_path], env=env_r34_sh, timeout=60)
    assert "CONFORMANCE_R34_VM_OPT_OK" in run([SJ, r34_path], env=env_r34_sh_m0, timeout=60)
    print("  [PASS] test_r34_vm_opt.lua (PRESIZE=1 + SHAPE=0/1 + MJIT=0/1 + SLAB_RESERVE_MB=4)")
    opt_trace_ir_path = os.path.join(ROOT, "tests", "conformance", "test_opt_trace_ir.lua")
    test_lua_file(opt_trace_ir_path, "CONFORMANCE_OPT_TRACE_IR_OK")
    assert "CONFORMANCE_OPT_TRACE_IR_OK" in run([SJ, opt_trace_ir_path], env=env_r25_m0, timeout=60)
    print("  [PASS] test_opt_trace_ir.lua (VM Opt #4 Slim OOP dispatch, JIT/interp/.luac/MJIT=0)")
    mjit_path = os.path.join(ROOT, "tests", "conformance", "test_mjit.lua")
    test_lua_file(mjit_path, "CONFORMANCE_MJIT_OK")
    if sys.platform.startswith("linux") and os.uname().machine == "x86_64":
        test_vm_table_paths()
        test_mjit_budget()
        path = os.path.join(ROOT, "tests", "conformance", "test_mjit_rearm.lua")
        env = dict(os.environ, STARVEJIT_MJIT="1", STARVEJIT_MJIT_HOTFUNC="4")
        with tempfile.TemporaryDirectory() as td:
            bc = os.path.join(td, "rearm.luac")
            run([LUAC51, "-o", bc, path])
            for case in (path, bc):
                assert "MJIT_REARM_OK" in run([SJ, case], env=env)
        print("  [PASS] MJIT off / on / flush (source + bytecode)")
        tree = os.path.join(ROOT, "tests", "conformance", "test_mjit_tree.lua")
        with tempfile.TemporaryDirectory() as td:
            bytecode = os.path.join(td, "tree.luac")
            stripped = os.path.join(td, "tree-stripped.luac")
            run([LUAC51, "-o", bytecode, tree])
            run([LUAC51, "-s", "-o", stripped, tree])
            for case in (tree, bytecode, stripped):
                for enabled in ("0", "1"):
                    opts = dict(env, STARVEJIT_MJIT=enabled, EXPECT_TREE="0")
                    assert "MJIT_TREE_OK" in run([SJ, case], env=opts)
                assert "MJIT_TREE_OK" in run([SJ, "-joff", case])
        print("  [PASS] Recursive Lua callbacks and overrides (source, bytecode, stripped)")
    env_mjit0 = dict(os.environ, STARVEJIT_MJIT="0")
    assert "CONFORMANCE_MJIT_OK" in run([SJ, mjit_path], env=env_mjit0, timeout=60)
    print("  [PASS] test_mjit.lua (STARVEJIT_MJIT=0 kill-switch)")
    test_hostile_luac_fuzz()
    test_cross_vm_tsetm_dump()
    test_large_static_dump()
    test_require_luac()
    test_260k_constants()
    test_c_api_embed()
    test_reporter_launcher()
    if jit_compiled:
        test_recff_c()
        test_vm_direct_reentry_c()
        test_opt_trace_ir_c()
    else:
        print("  [SKIP] Stage B recff_c + VM direct-reentry (interpreter-only build: LUAJIT_DISABLE_JIT)")
    test_r3_direct_bridge_c()
    test_r12_vm_c()
    test_r28_bridge_c()
    test_direct_tab_capi_c()
    test_r32_vm_c()
    test_r13_core_fast_c()
    test_gc_track_a_c()
    test_gc_track_a_remset_reduction()
    test_profiler_mt()
    run([sys.executable, os.path.join(ROOT, "tests", "test_sjcode.py")], timeout=30)
    print("  [PASS] SJCODE block parsing, source mapping and partial records")
    if jit_compiled:
        test_profiler_cli()
    else:
        print("  [SKIP] SJProf CLI JIT-abort checks (interpreter-only build: LUAJIT_DISABLE_JIT)")
    if os.path.exists(dst_lib):
        test_dst_bindings()
    else:
        print("  [SKIP] PR-7 DST bindings (libstarvejit_dst_bindings.a not built)")
    test_dst_plugins_c()
    test_real_dst_scripts()
    print("=== ALL CONFORMANCE TESTS PASSED! ===")


if __name__ == "__main__":
    main()
