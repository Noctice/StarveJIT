#!/usr/bin/env python3
"""StarveJIT Windows x86-64 Conformance & Regression Test Runner (PLAT-2).

Runs bin/starvejit.exe under Wine or Proton Wine and verifies full Lua 5.1
source + precompiled .luac parity, hostile .luac rejection, cross-VM
string.dump() -> native lua5.1, 260k constants, and JIT speedup.
"""

import os
import shutil
import struct
import subprocess
import sys
import tempfile
import time

os.environ.setdefault("STARVEJIT_REPORTS", "0")

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SJ_EXE = os.path.join(ROOT, "bin", "starvejit.exe")
PROXY_DLL = os.path.join(ROOT, "lib", "win64", "dbghelp.dll")
INSTALL_SH = os.path.join(ROOT, "dst", "scripts", "starvejit-dst-win64-install")
UNINSTALL_SH = os.path.join(ROOT, "dst", "scripts", "starvejit-dst-win64-uninstall")
WIN64_CC = shutil.which("x86_64-w64-mingw32-gcc")
LUAC51 = "luac5.1"
LUA51 = "lua5.1"


def find_wine():
    candidates = [
        os.environ.get("STARVEJIT_WINE"),
        shutil.which("wine64"),
        shutil.which("wine"),
    ]
    # Also scan common Steam Proton locations (standard + libraryfolders.vdf)
    steam_roots = [
        os.path.expanduser("~/.local/share/Steam"),
        os.path.expanduser("~/.steam/steam"),
        os.path.expanduser("~/.var/app/com.valvesoftware.Steam/.local/share/Steam"),
    ]
    lib_dirs = []
    for sr in steam_roots:
        if os.path.isdir(sr):
            lib_dirs.append(sr)
            vdf = os.path.join(sr, "steamapps", "libraryfolders.vdf")
            if os.path.isfile(vdf):
                try:
                    import re
                    with open(vdf, "r", encoding="utf-8", errors="ignore") as f:
                        for m in re.finditer(r'"path"\s+"([^"]+)"', f.read()):
                            lib_dirs.append(m.group(1).replace("\\\\", "\\"))
                except OSError:
                    pass
    for ld in lib_dirs:
        for proton in ("Proton - Experimental", "Proton 9.0 (Beta)", "Proton 9.0", "Proton 8.0"):
            for wb in ("wine64", "wine"):
                candidates.append(os.path.join(ld, "steamapps", "common", proton, "files", "bin", wb))
    for c in candidates:
        if c and os.path.isfile(c) and os.access(c, os.X_OK):
            return c
    raise RuntimeError("No Wine/Proton runtime found for Win64 testing (set STARVEJIT_WINE)")


WINE = find_wine()


def wine_env():
    env = os.environ.copy()
    env["WINEDEBUG"] = "-all"
    env["STARVEJIT_REPORTS"] = "0"
    env.setdefault("DISPLAY", "")
    return env


def capture(cmd, env, timeout, cwd=None):
    # Wine services can inherit pipe writers after the test executable exits.
    # Wait for the executable itself, without waiting for unrelated pipe EOF.
    with tempfile.TemporaryFile(mode="w+", encoding="utf-8", errors="replace") as out, \
            tempfile.TemporaryFile(mode="w+", encoding="utf-8", errors="replace") as err:
        res = subprocess.run(cmd, stdout=out, stderr=err, env=env, timeout=timeout, cwd=cwd)
        out.seek(0)
        err.seek(0)
        return subprocess.CompletedProcess(cmd, res.returncode, out.read(), err.read())


def run(cmd, env=None, timeout=60):
    res = capture(cmd, env, timeout)
    if res.returncode != 0:
        raise RuntimeError(
            f"Command failed ({res.returncode}): {' '.join(cmd)}\n"
            f"STDOUT:\n{res.stdout}\nSTDERR:\n{res.stderr}"
        )
    return res.stdout.replace("\r\n", "\n")


def run_sj(args, timeout=60, extra_env=None):
    env = wine_env()
    if extra_env:
        env.update(extra_env)
    return run([WINE, SJ_EXE] + args, env=env, timeout=timeout)


def test_lua_file(path, expected_marker):
    name = os.path.basename(path)
    out = run_sj([path])
    assert expected_marker in out, f"{name} (Win64 JIT): missing {expected_marker}"
    out = run_sj(["-joff", path])
    assert expected_marker in out, f"{name} (Win64 -joff): missing {expected_marker}"
    with tempfile.TemporaryDirectory() as td:
        bc = os.path.join(td, name + ".luac")
        run([LUAC51, "-o", bc, path])
        out = run_sj([bc])
        assert expected_marker in out, f"{name} (Win64 .luac JIT): missing {expected_marker}"
        out = run_sj(["-joff", bc])
        assert expected_marker in out, f"{name} (Win64 .luac -joff): missing {expected_marker}"
    print(f"  [PASS] {name} (Win64 source JIT/interp + .luac JIT/interp)")


def test_hostile_luac():
    def make_luac(insns, maxstack=2, nups=0):
        hdr = b"\x1bLua\x51\x00\x01\x04\x08\x04\x08\x00"
        body = bytearray()
        body += struct.pack("<Q", 0)
        body += struct.pack("<iiBBBB", 0, 0, nups, 0, 0, maxstack)
        body += struct.pack("<i", len(insns))
        for i in insns:
            body += struct.pack("<I", i)
        body += struct.pack("<iiiiii", 0, 0, 0, 0, 0, 0)
        return hdr + bytes(body)

    def pack_abc(op, a, b, c):
        return (op & 0x3f) | ((a & 0xff) << 6) | ((c & 0x1ff) << 14) | ((b & 0x1ff) << 23)

    cases = [
        ("oob_reg", make_luac([pack_abc(0, 250, 251, 0), pack_abc(30, 0, 1, 0)])),
        ("oob_upval", make_luac([pack_abc(4, 0, 200, 0), pack_abc(30, 0, 1, 0)])),
        ("huge_nups", make_luac([pack_abc(30, 0, 1, 0)], nups=200)),
        ("bad_str_sz", b"\x1bLua\x51\x00\x01\x04\x08\x04\x08\x00" + struct.pack("<Q", 0xffffffffffffffff)),
    ]
    with tempfile.TemporaryDirectory() as td:
        for name, blob in cases:
            p = os.path.join(td, name + ".luac")
            open(p, "wb").write(blob)
            out = run_sj(["-e", f"local f, e = loadfile({p!r}); assert(f == nil and type(e) == 'string', {name!r})"])
            assert out.strip() == ""
    print(f"  [PASS] Win64 hostile .luac safety ({len(cases)} cases rejected cleanly)")


def test_cross_vm_dump_and_260k():
    with tempfile.TemporaryDirectory() as td:
        src = os.path.join(td, "big.lua")
        dumped = os.path.join(td, "big.luac")
        with open(src, "w") as f:
            f.write("local function g() return 10, 20 end\n")
            f.write("local function h(a, b) return a + b end\n")
            f.write("local function f(flag) local c=7; if flag then return h(g()) end; return (function() return c end)() end\n")
            f.write("local t = {\n")
            for i in range(70000):
                f.write(f"  {i % 97},\n")
            f.write("  42 }\n")
            f.write("return #t, t[1], t[70001], f(true), f(false)\n")
        run_sj(["-e",
                f"local fn = assert(loadfile({src!r})); "
                f"local bc = assert(string.dump(fn)); "
                f"assert(bc:sub(1, 5) == '\\27LuaQ'); "
                f"local fp = assert(io.open({dumped!r}, 'wb')); fp:write(bc); fp:close()"])
        out_51 = run([LUA51, "-e", f"print(assert(loadfile({dumped!r}))())"]).strip()
        out_w64 = run_sj(["-e", f"print(assert(loadfile({dumped!r}))())"]).strip()
        assert out_51 == out_w64 == "70001\t0\t42\t30\t7", f"mismatch: {out_51!r} vs {out_w64!r}"

        # 260k constants in single function
        p260 = os.path.join(td, "k260.lua")
        bc260 = os.path.join(td, "k260.luac")
        lines = ["local function bigk()", "  local t = {"]
        lines += [f'    "k{i}",' for i in range(260000)]
        lines += ["  }", "  return #t, t[1], t[131072], t[260000]", "end", "print(bigk())"]
        open(p260, "w").write("\n".join(lines))
        run([LUAC51, "-o", bc260, p260])
        out_l51 = run([LUA51, p260]).strip()
        out_w64_src = run_sj([p260]).strip()
        out_w64_bc = run_sj([bc260]).strip()
        assert out_w64_src == out_l51 and out_w64_bc == out_l51
    print("  [PASS] Win64 cross-VM string.dump() -> lua5.1 & 260,000 constants")


def test_jit_speedup():
    code = (
        "local t0 = os.clock(); "
        "local s = 0; "
        "for i = 1, 50000000 do s = s + i * 0.5 - (i - 1) * 0.25 end; "
        "local dt = os.clock() - t0; "
        "assert(s > 3.12e14 and s < 3.13e14); "
        "print(string.format('%.4f', dt))"
    )
    dt_jit = float(run_sj(["-e", code]).strip().splitlines()[-1])
    dt_int = float(run_sj(["-joff", "-e", code]).strip().splitlines()[-1])
    ratio = dt_int / max(dt_jit, 0.0001)
    assert ratio > 2.5, f"Expected Win64 JIT speedup >2.5x, got jit={dt_jit:.4f}s interp={dt_int:.4f}s ({ratio:.1f}x)"
    print(f"  [PASS] Win64 JIT active & fast: JIT={dt_jit:.4f}s vs interp={dt_int:.4f}s ({ratio:.1f}x speedup)")


def test_win64_gather():
    with tempfile.TemporaryDirectory() as td:
        for name, marker in (("test_win64_gather", "WIN_GATHER_OK"),
                             ("test_guid_lookup", "GUID_LOOKUP_OK"),
                             ("test_r13_core_fast_c", "R13_CORE_FAST_C_OK")):
            exe = os.path.join(td, name + ".exe")
            run([WIN64_CC, "-O2", "-fno-strict-aliasing", "-DSTARVEJIT=1",
                 "-I" + os.path.join(ROOT, "vm", "src"),
                 "-I" + os.path.join(ROOT, "dst", "opt"),
                 "-I" + os.path.join(ROOT, "dst", "inject"),
                 os.path.join(ROOT, "tests", "c_api", name + ".c"),
                 os.path.join(ROOT, "lib", "libstarvejit_win64.a"),
                 "-static-libgcc", "-lm", "-o", exe])
            assert marker in run([WINE, exe], env=wine_env())
    print("  [PASS] Win64 ordered GUID gathers, rebinding and Lua method identity")


def test_dbghelp_proxy():
    if not os.path.isfile(PROXY_DLL) or not WIN64_CC:
        print("  [SKIP] Win64 dbghelp.dll proxy forwarding test (missing dbghelp.dll or mingw gcc)")
        return
    c_src = r"""
#include <windows.h>
#include <dbghelp.h>
#include <stdio.h>

static int g_cb_count = 0;

static BOOL CALLBACK my_cb(PVOID param, PMINIDUMP_CALLBACK_INPUT input,
                           PMINIDUMP_CALLBACK_OUTPUT output) {
  (void)input; (void)output;
  if (param == (PVOID)0x12345678ULL) g_cb_count++;
  return TRUE;
}

int main(void) {
  HMODULE h = GetModuleHandleA("dbghelp.dll");
  char modpath[MAX_PATH] = {0};
  GetModuleFileNameA(h, modpath, MAX_PATH);
  if (!strstr(modpath, "proxy_test")) {
    printf("FAIL: unexpected dbghelp path: %s\n", modpath);
    return 10;
  }
  BOOL init_ok = SymInitialize(GetCurrentProcess(), NULL, FALSE);
  MINIDUMP_CALLBACK_INFORMATION cbi;
  cbi.CallbackRoutine = my_cb;
  cbi.CallbackParam = (PVOID)0x12345678ULL;
  HANDLE hf = CreateFileA("proxy_test.dmp", GENERIC_WRITE, 0, NULL,
                          CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
  if (hf == INVALID_HANDLE_VALUE) return 11;
  BOOL dump_ok = MiniDumpWriteDump(GetCurrentProcess(), GetCurrentProcessId(),
                                   hf, MiniDumpNormal, NULL, NULL, &cbi);
  DWORD sz = GetFileSize(hf, NULL);
  CloseHandle(hf);
  BOOL clean_ok = SymCleanup(GetCurrentProcess());
  printf("PROXY_OK init=%d dump=%d sz=%lu cb=%d clean=%d\n",
         init_ok, dump_ok, (unsigned long)sz, g_cb_count, clean_ok);
  return (init_ok && dump_ok && sz > 0 && g_cb_count > 0 && clean_ok) ? 0 : 12;
}
"""
    with tempfile.TemporaryDirectory(prefix="sj_proxy_test_") as td:
        pdir = os.path.join(td, "proxy_test")
        os.makedirs(pdir)
        shutil.copy2(PROXY_DLL, os.path.join(pdir, "dbghelp.dll"))
        c_path = os.path.join(pdir, "t.c")
        exe_path = os.path.join(pdir, "t.exe")
        open(c_path, "w").write(c_src)
        run([WIN64_CC, "-O2", c_path, "-ldbghelp", "-o", exe_path])
        env = wine_env()
        env["WINEDLLOVERRIDES"] = "dbghelp=n,b"
        res = capture([WINE, exe_path], cwd=pdir, env=env, timeout=30)
        assert res.returncode == 0, f"dbghelp proxy test failed ({res.returncode}): {res.stdout}\n{res.stderr}"
        assert "PROXY_OK" in res.stdout, f"Missing PROXY_OK: {res.stdout}"
        # Also verify native-only override (no builtin system32 dbghelp) returns cleanly without infinite loop
        env_n = wine_env()
        env_n["WINEDLLOVERRIDES"] = "dbghelp=n"
        res_n = capture([WINE, exe_path], cwd=pdir, env=env_n, timeout=15)
        assert res_n.returncode == 12, f"Expected clean rc=12 with dbghelp=n, got {res_n.returncode}"
    print("  [PASS] Win64 dbghelp.dll proxy forwarding (SymInitialize, 7-arg MiniDumpWriteDump + callback, SymCleanup, no-loop guard)")


def test_install_uninstall_scripts():
    if not os.path.isfile(PROXY_DLL):
        print("  [SKIP] Win64 install/uninstall script test (missing dbghelp.dll)")
        return
    with tempfile.TemporaryDirectory(prefix="sj_inst_test_") as td:
        dst_dir = os.path.join(td, "dst")
        os.makedirs(os.path.join(dst_dir, "bin64"))
        open(os.path.join(dst_dir, "bin64", "dontstarve_steam_x64.exe"), "wb").write(b"MZ")
        compat_dir = os.path.join(td, "compat")
        os.makedirs(os.path.join(compat_dir, "pfx"))
        reg_path = os.path.join(compat_dir, "pfx", "user.reg")
        orig_reg = (
            'WINE REGISTRY Version 2\n'
            '[Software\\\\Wine\\\\AppDefaults\\\\dontstarve_steam_x64.exe\\\\DllOverrides] 1700000000\n'
            '#time=1da000000000000\n'
            '"dinput8"="native,builtin"\n'
            '"winmm"="native"\n'
            '\n'
            '[Software\\\\Wine\\\\DllOverrides] 1700000000\n'
            '"foo"="bar"\n'
        )
        open(reg_path, "w").write(orig_reg)

        run([INSTALL_SH, dst_dir, compat_dir])
        after1 = open(reg_path).read()
        assert os.path.isfile(os.path.join(dst_dir, "bin64", "dbghelp.dll"))
        assert '"dinput8"="native,builtin"' in after1, "install wiped dinput8!"
        assert '"winmm"="native"' in after1, "install wiped winmm!"
        assert '#time=1da000000000000' in after1, "install wiped #time!"
        assert after1.count('"dbghelp"="native,builtin"') == 2, f"expected 2 dbghelp entries:\n{after1}"

        # Idempotency check
        run([INSTALL_SH, dst_dir, compat_dir])
        after2 = open(reg_path).read()
        assert after2 == after1, "install is not idempotent!"

        # Simulate Wine adding a #time=... metadata line under the server DllOverrides section.
        srv_hdr = '[Software\\\\Wine\\\\AppDefaults\\\\dontstarve_dedicated_server_nullrenderer_x64.exe\\\\DllOverrides]'
        idx = after1.index(srv_hdr)
        nl = after1.index('\n', idx) + 1
        open(reg_path, "w").write(after1[:nl] + "#time=1da000000000001\n" + after1[nl:])

        # Uninstall must preserve dinput8/winmm section while removing #time-only server section
        run([UNINSTALL_SH, dst_dir, compat_dir])
        after_un = open(reg_path).read()
        assert not os.path.exists(os.path.join(dst_dir, "bin64", "dbghelp.dll"))
        assert '"dbghelp"' not in after_un, f"uninstall left dbghelp:\n{after_un}"
        assert '"dinput8"="native,builtin"' in after_un, f"uninstall wiped dinput8:\n{after_un}"
        assert '"winmm"="native"' in after_un, f"uninstall wiped winmm:\n{after_un}"
        assert 'dontstarve_dedicated_server_nullrenderer_x64.exe' not in after_un, f"uninstall left empty server section:\n{after_un}"
        assert '#time=1da000000000001' not in after_un, f"uninstall left orphan #time:\n{after_un}"
        assert '"foo"="bar"' in after_un
        # Proton uninstall must clean StarveJIT/ and user.reg even if dbghelp.dll is deleted
        run([INSTALL_SH, dst_dir, compat_dir])
        os.makedirs(os.path.join(dst_dir, "bin64", "StarveJIT"), exist_ok=True)
        for fn in ("StarveJITReporter.exe", "reporter.version", "dsn.txt"):
            open(os.path.join(dst_dir, "bin64", "StarveJIT", fn), "wb").write(b"fixture")
        os.remove(os.path.join(dst_dir, "bin64", "dbghelp.dll"))
        run([UNINSTALL_SH, dst_dir, compat_dir])
        assert not os.path.exists(os.path.join(dst_dir, "bin64", "StarveJIT")), "uninstall leaked StarveJIT/!"
        assert not os.path.exists(reg_path + ".starvejit.json"), "uninstall leaked user.reg.starvejit.json!"
        assert '"dbghelp"' not in open(reg_path).read(), "uninstall leaked dbghelp override!"
        # Verify Windows installer/uninstaller .bat strict CRLF + ASCII-only & install.ps1 UTF-8 BOM
        for bat_name in ("starvejit-dst-win64-install.bat", "starvejit-dst-win64-uninstall.bat"):
            bat_bytes = open(os.path.join(ROOT, "dst", "scripts", bat_name), "rb").read()
            assert bat_bytes.replace(b"\r\n", b"").count(b"\n") == 0, f"{bat_name} has bare LF!"
            assert bat_bytes.replace(b"\r\n", b"").count(b"\r") == 0, f"{bat_name} has bare CR!"
            assert not bat_bytes.startswith(b"\xef\xbb\xbf"), f"{bat_name} must not have UTF-8 BOM!"
            assert all(b < 128 for b in bat_bytes), f"{bat_name} must be strictly ASCII-only!"
        ps1_bytes = open(os.path.join(ROOT, "tools", "install.ps1"), "rb").read()
        assert ps1_bytes.startswith(b"\xef\xbb\xbf"), "tools/install.ps1 must keep UTF-8 BOM for PowerShell 5.1!"
        # A third-party proxy must survive an upgrade and repeated removal.
        dll = os.path.join(dst_dir, "bin64", "dbghelp.dll")
        original = b"other DLL with a reference to StarveJIT"
        with open(dll, "wb") as f:
            f.write(original)
        run([UNINSTALL_SH, dst_dir, compat_dir])
        assert open(dll, "rb").read() == original
        os.remove(reg_path + ".starvejit.bak")
        with open(reg_path, "w") as f:
            f.write(orig_reg.replace('"winmm"', '"dbghelp"="builtin"\n"winmm"'))
        run([INSTALL_SH, dst_dir, compat_dir])
        run([INSTALL_SH, dst_dir, compat_dir])
        run([UNINSTALL_SH, dst_dir, compat_dir])
        run([UNINSTALL_SH, dst_dir, compat_dir])
        assert open(dll, "rb").read() == original
        assert '"dbghelp"="builtin"' in open(reg_path).read()
        with open(dll + ".bak", "wb") as f:
            f.write(b"older backup")
        assert capture([INSTALL_SH, dst_dir, compat_dir], os.environ, 30).returncode != 0
        assert open(dll, "rb").read() == original
        assert open(dll + ".bak", "rb").read() == b"older backup"
    print("  [PASS] Win64 install/uninstall scripts (preserves existing DllOverrides, idempotent, clean removal)")


def main():
    print(f"=== StarveJIT Windows x86-64 Conformance Suite (wine={WINE}) ===")
    assert os.path.isfile(SJ_EXE), f"Missing {SJ_EXE} — run 'make vm-win64' first"
    ver = run_sj(["-e", "assert(_VERSION == 'Lua 5.1' and _G.jit == nil and starvejit and starvejit.status()); print('OK')"]).strip()
    assert ver == "OK", f"Unexpected version/stealth check: {ver!r}"
    print("  [PASS] Win64 version & stealth (_VERSION=='Lua 5.1', _G.jit==nil, starvejit.status()==true)")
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
    test_lua_file(os.path.join(ROOT, "tests", "conformance", "test_gc_generational.lua"),
                  "CONFORMANCE_GC_GENERATIONAL_OK")
    test_lua_file(os.path.join(ROOT, "tests", "conformance", "test_profiler.lua"),
                  "CONFORMANCE_PROFILER_OK")
    test_lua_file(os.path.join(ROOT, "tests", "conformance", "test_r1_vm_opt.lua"),
                  "CONFORMANCE_R1_VM_OPT_OK")
    r3_tnew_path = os.path.join(ROOT, "tests", "conformance", "test_r3_tnew.lua")
    test_lua_file(r3_tnew_path, "CONFORMANCE_R3_TNEW_OK")
    out_r3_jit = run_sj([r3_tnew_path], extra_env={"STARVEJIT_TNEW_PRESIZE": "1"})
    assert "CONFORMANCE_R3_TNEW_OK" in out_r3_jit, "test_r3_tnew.lua (Win64 PRESIZE=1 JIT) failed"
    out_r3_int = run_sj(["-joff", r3_tnew_path], extra_env={"STARVEJIT_TNEW_PRESIZE": "1"})
    assert "CONFORMANCE_R3_TNEW_OK" in out_r3_int, "test_r3_tnew.lua (Win64 PRESIZE=1 interp) failed"
    print("  [PASS] test_r3_tnew.lua (Win64 STARVEJIT_TNEW_PRESIZE=1 JIT/interp)")
    test_lua_file(os.path.join(ROOT, "tests", "conformance", "test_r8_trace_gc_safety.lua"),
                  "CONFORMANCE_R8_TRACE_GC_SAFETY_OK")
    test_lua_file(os.path.join(ROOT, "tests", "conformance", "test_r9_vm_opt.lua"),
                  "CONFORMANCE_R9_VM_OPT_OK")
    r10_path = os.path.join(ROOT, "tests", "conformance", "test_r10_vm_opt.lua")
    test_lua_file(r10_path, "CONFORMANCE_R10_VM_OPT_OK")
    assert "CONFORMANCE_R10_VM_OPT_OK" in run_sj([r10_path], extra_env={"STARVEJIT_TNEW_PRESIZE": "1"})
    assert "CONFORMANCE_R10_VM_OPT_OK" in run_sj(["-joff", r10_path], extra_env={"STARVEJIT_TNEW_PRESIZE": "1"})
    print("  [PASS] test_r10_vm_opt.lua (Win64 STARVEJIT_TNEW_PRESIZE=1 JIT/interp)")
    r11_path = os.path.join(ROOT, "tests", "conformance", "test_r11_vm_opt.lua")
    test_lua_file(r11_path, "CONFORMANCE_R11_VM_OPT_OK")
    assert "CONFORMANCE_R11_VM_OPT_OK" in run_sj([r11_path], extra_env={"STARVEJIT_TNEW_PRESIZE": "1"})
    assert "CONFORMANCE_R11_VM_OPT_OK" in run_sj(["-joff", r11_path], extra_env={"STARVEJIT_TNEW_PRESIZE": "1"})
    print("  [PASS] test_r11_vm_opt.lua (Win64 STARVEJIT_TNEW_PRESIZE=1 JIT/interp)")
    r12_path = os.path.join(ROOT, "tests", "conformance", "test_r12_vm_opt.lua")
    test_lua_file(r12_path, "CONFORMANCE_R12_VM_OPT_OK")
    assert "CONFORMANCE_R12_VM_OPT_OK" in run_sj([r12_path], extra_env={"STARVEJIT_TNEW_PRESIZE": "1"})
    assert "CONFORMANCE_R12_VM_OPT_OK" in run_sj(["-joff", r12_path], extra_env={"STARVEJIT_TNEW_PRESIZE": "1"})
    print("  [PASS] test_r12_vm_opt.lua (Win64 STARVEJIT_TNEW_PRESIZE=1 JIT/interp)")
    test_hostile_luac()
    test_cross_vm_dump_and_260k()
    test_jit_speedup()
    test_win64_gather()
    test_dbghelp_proxy()
    test_install_uninstall_scripts()
    print("=== ALL WIN64 CONFORMANCE TESTS PASSED! ===")


if __name__ == "__main__":
    main()
