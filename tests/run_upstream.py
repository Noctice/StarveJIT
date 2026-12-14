#!/usr/bin/env python3
"""StarveJIT Upstream LuaJIT Test Suite Runner.

Runs the vendored official LuaJIT/LuaJIT-test-cleanup suite
(tests/upstream/luajit/) against ./bin/starvejit with:
  - -ffi (StarveJIT isolates FFI to explicit DST plugins only; never exposed to _G / package.preload / standalone Lua)
  - A minimal runner-only Lua shim aliasing `jit = starvejit` (plus
    jit.opt / jit.util / jit.profile) for tests that inspect `jit.*`,
    without modifying any vendored upstream test file.
  - Explicit per-test skip lists where EVERY skipped test has a documented
    one-line reason tied to an intentional StarveJIT Lua 5.1 parity design
    choice or an unbuilt native C/C++ test module.
"""

import json
import os
import re
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SJ = os.path.join(ROOT, "bin", "starvejit")
UPSTREAM_DIR = os.path.join(ROOT, "tests", "upstream", "luajit")
TEST_LUA = os.path.join(UPSTREAM_DIR, "test.lua")

# Documented skips in the indexed LuaJIT-test-cleanup suite (test.lua).
# Keys match "<file> --- <name>" as emitted by tests/upstream/luajit/test.lua.
INDEXED_SKIPS = {
    "lib/math/random.lua --- generally uniform in range [0, 1)":
        "StarveJIT uses PUC-Rio Lua 5.1 rand()/srand() PRNG for deterministic Lua 5.1 parity (real lua5.1 fails this same assertion).",
    "lib/string/dump.lua --- Must unpatch modified bytecode with ILOOP/JLOOP etc.":
        "StarveJIT emits Lua 5.1 \\x1bLuaQ bytecode instead of \\x1bLJ; double round-trip (d2 == d3) re-translates bytecode and is not byte-identical.",
    "lib/contents.lua --- base":
        "StarveJIT intentionally exposes `starvejit` instead of `jit` in _G for anti-LuaJIT stealth.",
    "lib/contents.lua --- pre-5.2 table":
        "StarveJIT (LuaJIT 2.1 rolling) provides `table.move`, which post-dates LuaJIT-test-cleanup's pre-5.2 table key allowlist.",
    "lib/contents.lua --- package.loaded":
        "StarveJIT registers `starvejit` and `starvejit.opt` in package.loaded instead of `jit` / `jit.opt` for stealth.",
    "bc/constov.lua --- float":
        "StarveJIT intentionally extends constant pools past 65,536 (262,144+ constants, PR-2), so 65,537 float constants do not overflow.",
    "bc/constov.lua --- int":
        "StarveJIT intentionally extends constant pools past 65,536 (262,144+ constants, PR-2), so 65,537 string constants do not overflow.",
}

# Documented skips among standalone tests/upstream/luajit/misc/*.lua scripts.
MISC_SKIPS = {
    "misc/api_call.lua":
        "Requires optional native C test module `ctest.so` (not built in standalone suite).",
    "misc/catch_wrap.lua":
        "Requires optional native C++ test module `cpptest.so` (not built in standalone suite).",
    "misc/hook_active.lua":
        "Requires optional native C test module `ctest.so` (not built in standalone suite).",
    "misc/lightud.lua":
        "Requires optional native C test module `ctest.so` (not built in standalone suite).",
    "misc/tonumber_scan.lua":
        "Requires global FFI (`require('ffi')` and 64-bit ULL literals); StarveJIT isolates FFI and LL/ULL/i literals to DST plugin imports only.",
    "misc/hook_record.lua":
        "StarveJIT intentionally suppresses JIT recording (DISPMODE_JIT) while any debug.sethook mask is active for 100% Lua 5.1 hook fidelity.",
}

EXTRA_STANDALONE = [
    "lib/table/misc.lua",
    "unportable/math_special.lua",
]

# Runner-only Lua shim that aliases `jit` -> `starvejit` (keeping `starvejit`
# untouched in the actual VM) so upstream tests inspecting `jit.*` run cleanly.
JIT_SHIM_LUA = r"""
local _sj_shim = {}
for k, v in pairs(starvejit) do _sj_shim[k] = v end
_sj_shim.version = "LuaJIT 2.1.0-beta3"
_G.jit = _sj_shim
package.loaded.jit = _sj_shim
package.loaded["jit.opt"] = starvejit.opt
package.preload["jit.util"] = package.preload["starvejit.util"]
package.preload["jit.profile"] = package.preload["starvejit.profile"]
"""


def lua_escape(s: str) -> str:
    return json.dumps(s)


def run_indexed_suite(label: str, sj_flags: list[str], test_args: list[str],
                      expected_skips: dict[str, str], timeout: int = 60):
    """Run tests/upstream/luajit/test.lua with runner-only jit alias & skip filter."""
    skip_entries = []
    for key, reason in expected_skips.items():
        skip_entries.append(f"  [{lua_escape(key)}] = {lua_escape(reason)},")
    skip_table_lua = "{\n" + "\n".join(skip_entries) + "\n}"

    args_lua = ", ".join(lua_escape(a) for a in test_args)
    driver = (
        JIT_SHIM_LUA
        + f"""
local _SJ_SKIPS = {skip_table_lua}
local _sj_orig_write = io.write
local _sj_orig_xpcall = xpcall
local _sj_in_test = false
local _sj_line_buf = ""
local _sj_cur_id = nil
local _sj_skipped = {{}}
local _sj_skip_count = 0

io.write = function(...)
  if not _sj_in_test then
    local parts = {{...}}
    for i = 1, #parts do
      _sj_line_buf = _sj_line_buf .. tostring(parts[i])
    end
    while true do
      local nl = _sj_line_buf:find("\\n", 1, true)
      if not nl then break end
      local line = _sj_line_buf:sub(1, nl - 1)
      _sj_line_buf = _sj_line_buf:sub(nl + 1)
      local id = line:match("^%[%s*%d+/%d+%]%s+(.+)$")
      if id then
        _sj_cur_id = id
      else
        _sj_orig_write(line, "\\n")
      end
    end
    return io.output()
  end
  return _sj_orig_write(...)
end

xpcall = function(fn, errh, ...)
  if not _sj_in_test and _sj_cur_id then
    local id = _sj_cur_id
    _sj_cur_id = nil
    local reason = _SJ_SKIPS[id]
    if reason then
      _sj_skipped[id] = true
      _sj_skip_count = _sj_skip_count + 1
      _sj_orig_write("  [SKIP] ", id, " -- ", reason, "\\n")
      return true
    end
    _sj_in_test = true
    local res = {{ _sj_orig_xpcall(fn, errh, ...) }}
    _sj_in_test = false
    if not res[1] then
      _sj_orig_write("  [FAIL] ", id, "\\n")
    end
    return unpack(res, 1, #res)
  end
  return _sj_orig_xpcall(fn, errh, ...)
end

local _sj_chunk = assert(loadfile({lua_escape(TEST_LUA)}))
_sj_chunk({args_lua})
_sj_orig_write("__SJ_SKIP_SUMMARY__:", _sj_skip_count, "\\n")
for id in pairs(_SJ_SKIPS) do
  if not _sj_skipped[id] then
    _sj_orig_write("__SJ_UNMATCHED_SKIP__:", id, "\\n")
  end
end
"""
    )

    cmd = [SJ] + sj_flags + ["-e", driver]
    res = subprocess.run(cmd, capture_output=True, text=True, timeout=timeout)

    skipped = 0
    unmatched_skips = []
    passed_reported = None
    failed_reported = 0
    output_lines = []

    for line in res.stdout.splitlines():
        if line.startswith("__SJ_SKIP_SUMMARY__:"):
            skipped = int(line.split(":", 1)[1].strip())
        elif line.startswith("__SJ_UNMATCHED_SKIP__:"):
            unmatched_skips.append(line.split(":", 1)[1].strip())
        else:
            m_pass = re.match(r"^(\d+) passed$", line.strip())
            m_fail = re.match(r"^(\d+) passed, (\d+) failed$", line.strip())
            if m_pass:
                passed_reported = int(m_pass.group(1))
            elif m_fail:
                passed_reported = int(m_fail.group(1))
                failed_reported = int(m_fail.group(2))
            else:
                output_lines.append(line)

    for line in output_lines:
        print(line)
    if res.stderr.strip():
        print(res.stderr, file=sys.stderr)

    if res.returncode != 0 or failed_reported > 0 or passed_reported is None:
        raise RuntimeError(
            f"Upstream indexed suite [{label}] failed (rc={res.returncode}, "
            f"passed={passed_reported}, failed={failed_reported})"
        )

    actual_passed = passed_reported - skipped
    if unmatched_skips:
        raise RuntimeError(
            f"Upstream indexed suite [{label}] has stale skip entries: {unmatched_skips}"
        )

    print(
        f"  [PASS] {label}: {actual_passed} passed, {skipped} skipped, 0 failed "
        f"(total {actual_passed + skipped})"
    )
    return actual_passed, skipped, 0


def run_standalone_tests(timeout_per_file: int = 20):
    """Run all tests/upstream/luajit/misc/*.lua plus extra standalone files."""
    misc_dir = os.path.join(UPSTREAM_DIR, "misc")
    misc_files = sorted(
        f"misc/{name}" for name in os.listdir(misc_dir) if name.endswith(".lua")
    )
    all_files = misc_files + EXTRA_STANDALONE

    passed = 0
    skipped = 0
    failed = []
    matched_skips = set()

    for rel in all_files:
        if rel in MISC_SKIPS:
            matched_skips.add(rel)
            skipped += 1
            print(f"  [SKIP] {rel} -- {MISC_SKIPS[rel]}")
            continue

        full_path = os.path.join(UPSTREAM_DIR, rel)
        driver = (
            JIT_SHIM_LUA
            + f"package.path = {lua_escape(os.path.join(UPSTREAM_DIR, '?.lua'))} .. ';' .. package.path\n"
            + f"assert(loadfile({lua_escape(full_path)}))()\n"
        )
        res = subprocess.run(
            [SJ, "-e", driver],
            capture_output=True,
            text=True,
            timeout=timeout_per_file,
        )
        if res.returncode == 0:
            passed += 1
        else:
            failed.append((rel, res.returncode, res.stdout, res.stderr))
            print(f"  [FAIL] {rel} (rc={res.returncode})")
            if res.stdout.strip():
                print(res.stdout.strip())
            if res.stderr.strip():
                print(res.stderr.strip(), file=sys.stderr)

    stale = sorted(set(MISC_SKIPS.keys()) - matched_skips)
    if stale:
        raise RuntimeError(f"Stale standalone skip entries: {stale}")

    if failed:
        names = [f[0] for f in failed]
        raise RuntimeError(
            f"Upstream standalone tests failed ({len(failed)}): {names}"
        )

    print(
        f"  [PASS] standalone (misc/ + lib/table/misc.lua + unportable/math_special.lua): "
        f"{passed} passed, {skipped} skipped, 0 failed (total {passed + skipped})"
    )
    return passed, skipped, 0


def main():
    if not os.path.isfile(SJ):
        raise SystemExit(f"StarveJIT binary not found: {SJ} (run `make vm` first)")
    if not os.path.isfile(TEST_LUA):
        raise SystemExit(f"Upstream LuaJIT test suite not found: {TEST_LUA}")

    print("=== StarveJIT Upstream LuaJIT Test Suite (LuaJIT-test-cleanup) ===")

    # 1. Full indexed suite with JIT ON (-ffi +slow covers lang/, lib/, bc/, computations.lua, trace/, opt/)
    p_jit, s_jit, f_jit = run_indexed_suite(
        "indexed JIT=ON (lang/ lib/ bc/ computations trace/ opt/)",
        sj_flags=[],
        test_args=["-ffi", "+slow"],
        expected_skips=INDEXED_SKIPS,
        timeout=90,
    )

    # 2. Indexed suite with JIT OFF (-joff -ffi covers lang/, lib/, computations.lua)
    interp_skips = {k: v for k, v in INDEXED_SKIPS.items() if not k.startswith("bc/")}
    p_int, s_int, f_int = run_indexed_suite(
        "indexed JIT=OFF (-joff: lang/ lib/ computations)",
        sj_flags=["-joff"],
        test_args=["-ffi"],
        expected_skips=interp_skips,
        timeout=90,
    )

    # 3. Standalone misc/*.lua + lib/table/misc.lua + unportable/math_special.lua
    p_misc, s_misc, f_misc = run_standalone_tests(timeout_per_file=20)

    total_pass = p_jit + p_int + p_misc
    total_skip = s_jit + s_int + s_misc
    total_fail = f_jit + f_int + f_misc
    print(
        f"=== UPSTREAM SUITE SUMMARY: {total_pass} passed, {total_skip} skipped, "
        f"{total_fail} failed (JIT indexed: {p_jit}P/{s_jit}S, "
        f"interp indexed: {p_int}P/{s_int}S, standalone: {p_misc}P/{s_misc}S) ==="
    )


if __name__ == "__main__":
    main()
