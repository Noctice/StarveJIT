#!/usr/bin/env python3
"""StarveJIT Differential Test Harness (VER-1).

Compares StarveJIT (JIT ON, JIT OFF, .luac, stripped .luac, and cross-VM
string.dump -> real lua5.1) against reference PUC-Rio Lua 5.1 on identical
fixtures, including obfuscated/anti-decompiler bytecode fixtures.
"""

import os
import struct
import subprocess
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SJ = os.path.join(ROOT, "bin", "starvejit")
LUA51 = "lua5.1"
LUAC51 = "luac5.1"

FIXTURES = {
    "pairs_order_all_types": r"""
local function dump(tag, t)
  local r = {}
  for k, v in pairs(t) do r[#r+1] = tostring(k) .. "=" .. tostring(v) end
  print(tag .. ":" .. table.concat(r, ","))
end
dump("lit", { alpha=1, beta=2, gamma=3, delta=4, epsilon=5, zeta=6, [0]="z", [1]="o", [3]="t", [3.5]="f", [true]="T", [false]="F" })
local t = {}
for i = 1, 60 do t["k_"..i] = i end
for i = 1, 60, 3 do t["k_"..i] = nil end
for i = 61, 80 do t["k_"..i] = i end
dump("rehash", t)
local n = {}
for i = -20, 20 do n[i * 1.25] = i end
n[0] = 999
dump("floats", n)
""",
    "math_random_deterministic": r"""
math.randomseed(424242)
local out = {}
for i = 1, 300 do
  out[#out+1] = string.format("%.15g:%d:%d", math.random(), math.random(1000), math.random(-25, 25))
end
print(table.concat(out, ","))
""",
    "vararg_and_implicit_arg": r"""
local function f(a, ...)
  return a, arg.n, tostring(arg[1]), tostring(arg[2]), tostring(arg[3])
end
print(f("P", 10, nil, 30))
local function g(...)
  local inner = function() return arg.n, arg[1], arg[2] end
  return inner()
end
print(g("x", "y"))
local function h(...)
  local a, b = ...
  return tostring(arg), a, b
end
print(h(5, 6))
""",
    "tailcalls_and_debug_stack": r"""
local function snap()
  local r = {}
  for l = 1, 8 do
    local i = debug.getinfo(l, "Sluf")
    if not i then break end
    r[#r+1] = string.format("%d:%s:%s", l, i.what, i.func and "F" or "N")
  end
  return table.concat(r, "|")
end
local function c() return snap() end
local function b() return c() end
local function a() local r = b(); return r end
print("TC:", a())
local function n2() local r = snap(); return r end
local function n1() local r = n2(); return r end
print("NT:", n1())
-- C / fast function tail-call frame preservation (PR-1/PR-3)
local custom = { tag = "MY_MOD", getfenv = getfenv }
local function c_tail_fenv() return getfenv(1) end
setfenv(c_tail_fenv, custom)
print("CFENV:", c_tail_fenv().tag)
local function c_tail_info() return debug.getinfo(1, "Sn") end
local ci = c_tail_info()
print("CINFO:", ci.what, ci.name)
local function c_tail_pcall()
  return pcall(function()
    local i = debug.getinfo(3, "Sn")
    return i and i.name or "nil"
  end)
end
print("CPCALL:", c_tail_pcall())
local function inner_c() return debug.getinfo(1, "Sn"), debug.getinfo(2, "Sn") end
local function outer_l() return inner_c() end
local i1, i2 = outer_l()
print("L2C:", i1.what, tostring(i1.name), i2.what, string.format("%q", tostring(i2.name)))
""",
    "chunkid_short_src_parity": r"""
local function mk(n, base)
  local t = {}
  for i = 1, n do t[i] = string.char(base + ((i - 1) % 26)) end
  return table.concat(t)
end
for _, n in ipairs({0, 1, 42, 43, 44, 45, 47, 52, 53, 56, 59, 60, 63, 64, 72, 73, 79, 80}) do
  local ps = mk(n, 97)
  local fp = assert(loadstring("error('E')", ps))
  local okp, ep = pcall(fp)
  local _, sp = loadstring("return @", ps)
  local sp_pfx = sp:match("^(.-):1:")
  print("P", n, debug.getinfo(fp, "S").short_src, okp, ep, sp_pfx)

  local fa = assert(loadstring("error('E')", "@" .. ps))
  local oka, ea = pcall(fa)
  local _, sa = loadstring("return @", "@" .. ps)
  local sa_pfx = sa:match("^(.-):1:")
  print("A", n, debug.getinfo(fa, "S").short_src, oka, ea, sa_pfx)

  local fq = assert(loadstring("error('E')", "=" .. ps))
  local okq, eq = pcall(fq)
  local _, sq = loadstring("return @", "=" .. ps)
  local sq_pfx = sq:match("^(.-):1:")
  print("Q", n, debug.getinfo(fq, "S").short_src, okq, eq, sq_pfx)
end
local ctrl = {
  "a\tb",
  "a\001b",
  mk(20, 97) .. "\t" .. mk(22, 65),
  mk(20, 97) .. "\t" .. mk(23, 65),
  "a\nb",
  "a\rb",
  "\nabc",
  "\rabc",
  mk(43, 97) .. "\n",
  mk(43, 97) .. "\r",
  mk(42, 97) .. "\nz",
}
for i, s in ipairs(ctrl) do
  local f = assert(loadstring("error('E')", s))
  local ok, e = pcall(f)
  print("C", i, debug.getinfo(f, "S").short_src, ok, e)
end
""",
    "closures_upvalues_loops": r"""
local function mk(base)
  local acc = base
  return function(n)
    for i = 1, n do acc = acc + i end
    return acc
  end
end
local c1, c2 = mk(0), mk(100)
print(c1(100), c2(50), c1(50))
local function h() return 7, 8, 9 end
local function g(x, ...) return x + 1, ... end
local function f(a, b, c, d, e) return a, b, c, d, e end
print(f(1, g(2, h())))
local arr = { 10, 20, h() }
print(table.concat(arr, ","))
""",
    "metatables_coroutines_errors": r"""
local mt = {
  __add = function(a, b) return setmetatable({v = a.v + b.v}, getmetatable(a)) end,
  __tostring = function(a) return "V" .. a.v end,
}
local x = setmetatable({v = 12}, mt)
local y = setmetatable({v = 30}, mt)
print(tostring(x + y))
local co = coroutine.create(function()
  for i = 1, 5 do coroutine.yield(i * i) end
end)
local out = {}
while true do
  local ok, v = coroutine.resume(co)
  if not ok or v == nil then break end
  out[#out+1] = v
end
print(table.concat(out, ","))
""",
    "builtin_c_parity_and_hooks": r"""
local list = {
  {"string.len", string.len},
  {"math.deg", math.deg},
  {"math.rad", math.rad},
  {"table.foreach", table.foreach},
  {"table.foreachi", table.foreachi},
  {"table.getn", table.getn},
  {"table.remove", table.remove},
  {"print", print},
  {"pairs", pairs},
  {"ipairs", ipairs},
  {"math.random", math.random},
  {"type", type},
}
for _, item in ipairs(list) do
  local nm, fn = item[1], item[2]
  local info = debug.getinfo(fn, "SlL")
  local ok_d = pcall(string.dump, fn)
  local ok_s = pcall(setfenv, fn, {})
  local up_n = select("#", debug.getupvalue(fn, 1))
  print(string.format("%s:%s:%s:%s:%d:%d:%d:%s:%s:%s:%d",
    nm, info.what, info.source, info.short_src,
    info.linedefined, info.lastlinedefined, info.currentline,
    tostring(info.activelines), tostring(ok_d), tostring(ok_s), up_n))
end
table.foreach({1}, function()
  local ci = debug.getinfo(2, "Sl")
  print("FE:", ci.what, ci.source, ci.short_src, ci.linedefined, ci.lastlinedefined, ci.currentline)
end)
local h
local seen = {}
h = function()
  local inf = debug.getinfo(2, "f")
  if inf and inf.func == loadstring then
    local n1, v1 = debug.getlocal(2, 1)
    local r1 = debug.setlocal(2, 1, "return 777")
    local n2, v2 = debug.getlocal(2, 2)
    local has_h = false
    if type(v2) == "table" then
      for k, v in pairs(v2) do
        if type(k) == "userdata" and v == h then has_h = true end
      end
    end
    local n3 = debug.getlocal(2, 3)
    seen[#seen+1] = string.format("%s:%s:%s:%s:%s:%s:%s",
      tostring(n1), tostring(v1), tostring(r1), tostring(n2), type(v2), tostring(has_h), tostring(n3))
  end
end
debug.sethook(h, "c")
local ok, fn = pcall(loadstring, "return 111")
debug.sethook()
print("HOOK:", table.concat(seen, "|"), ok, fn and fn())
-- Anonymous builtin traceback parity ([C]: ?)
pcall(table.foreach, {1}, function()
  local tb = debug.traceback("TB")
  print("ANON_TB:", tb:find("\n\t[C]: ?\n\t[C]: in function 'pcall'", 1, true) ~= nil,
        tb:find(" at 0x", 1, true) == nil)
end)
-- Call hook local slots on table.remove(t) vs table.remove(t, 1)
local tr_out = {}
debug.sethook(function()
  local inf = debug.getinfo(2, "f")
  if inf and inf.func == table.remove then
    local n1, v1 = debug.getlocal(2, 1)
    local n2, v2 = debug.getlocal(2, 2)
    local n3, v3 = debug.getlocal(2, 3)
    tr_out[#tr_out+1] = string.format("%s:%s|%s:%s|%s:%s",
      tostring(n1), type(v1), tostring(n2), type(v2), tostring(n3), type(v3))
  end
end, "c")
table.remove({10, 20})
table.remove({10, 20}, 1)
debug.sethook()
print("TR_HOOK:", table.concat(tr_out, " // "))
-- Line hook non-duplication across builtins + callbacks
local lines = {}
local function cb() return nil end
debug.sethook(function(ev, ln) lines[#lines+1] = ln end, "l")
local _a = string.len("abc") + string.len("def")
local _b = table.foreach({1}, cb); local _x = 1
local _c = math.deg(1) + math.rad(2)
local _d = pcall(string.len, "xyz"); local _y = 2
debug.sethook()
print("LINES:", table.concat(lines, ","))
-- Per-thread concurrent hook masks, empty mask, counts, negative counts
local co = coroutine.create(function()
  local v = 1
  v = v + 1
  coroutine.yield(v)
  local s = 0
  for i = 1, 20 do s = s + i end
  return s
end)
local me, ce = {}, {}
local function hm(ev) me[ev] = (me[ev] or 0) + 1 end
local function hc(ev) ce[ev] = (ce[ev] or 0) + 1 end
debug.sethook(hm, "c")
debug.sethook(co, hc, "")
me = {}
local function ping() local p = 1; return p + 1 end
ping()
local _, mm1, mc1 = debug.gethook()
local _, cm1, cc1 = debug.gethook(co)
print("EMPTY_CO:", mm1, mc1, cm1, cc1, (me.call or 0) > 0)
debug.sethook(co, hc, "l")
me, ce = {}, {}
ping()
coroutine.resume(co)
local _, mm2, _ = debug.gethook()
local _, cm2, _ = debug.gethook(co)
debug.sethook(co)
local _, mm3, _ = debug.gethook()
print("DIFF_MASK:", mm2, cm2, mm3, (me.call or 0) > 0, me.line or 0, ce.call or 0, (ce.line or 0) > 0)
debug.sethook(hm, "", 5)
debug.sethook(co, hc, "", 2)
local _, _, c_m = debug.gethook()
local _, _, c_c = debug.gethook(co)
debug.sethook(co)
debug.sethook(hm, "c", -5)
local _, mn1, cn1 = debug.gethook()
debug.sethook(hm, "", -7)
local _, mn2, cn2 = debug.gethook()
debug.sethook()
print("COUNTS:", c_m, c_c, mn1, cn1, mn2, cn2)
""",
    "strfmt_and_tsetm_len": """
-- string.format %s / %q Lua 5.1 parity
local mt = setmetatable({}, { __tostring = function() return "FROM_MT" end })
local ud = newproxy(true)
getmetatable(ud).__tostring = function() return "FROM_UD" end
local vals = { "hi", 42, 3.5, true, false, {}, mt, ud, function() end }
for _, spec in ipairs({ "%s", "%8s", "%q" }) do
  local row = {}
  for i = 1, #vals do
    local ok, r = pcall(string.format, spec, vals[i])
    row[#row+1] = ok and ("OK:" .. r) or ("ERR:" .. (r:match("%((.-)%)") or r))
  end
  local okn, rn = pcall(string.format, spec, nil)
  row[#row+1] = okn and ("OK:" .. rn) or ("ERR:" .. (rn:match("%((.-)%)") or rn))
  print("FMT", spec, table.concat(row, "|"))
end
-- Hot loop side-exit parity for string.format("%s", x) and "%q"
local function fw(x) return string.format("=%s=", x) end
local function fq(x) return string.format("[%q]", x) end
for i = 1, 100 do assert(fw("a") == "=a=" and fq("a") == '["a"]') end
local okw, errw = pcall(fw, mt)
local okq, errq = pcall(fq, ud)
print("FMT_JIT:", okw, errw:match("%((.-)%)"), fw(7), okq, errq:match("%((.-)%)"), fq(7))

-- #t / unpack / pairs parity for { f() } / { ... } with nil holes
local function f0() end
local function f1() return "z" end
local function f3() return true, nil, "handoff" end
local function f5() return true, nil, nil, nil, "end" end
local function fnil() return true, nil, nil end
local function fvar(...) return { ... } end
local function fside(i)
  if i > 80 then return true, nil, "handoff" else return "short" end
end
local function pairs_sig(t)
  local p = {}
  for k, v in pairs(t) do p[#p+1] = tostring(k) .. "=" .. tostring(v) end
  return table.concat(p, ",")
end
for iter = 1, 150 do
  local t1 = { f3() }
  local a, b, c = unpack(t1)
  local t2 = { f5() }
  local t3 = { f0() }
  local t4 = { true, nil, "handoff", f0() }
  local t5 = { fnil() }
  local t6 = { a = 1, b = 2, f3() }
  local t7 = { [3] = "old", f3() }
  local t7b = { [2] = "old", f3() }
  local t8 = { [5] = true, f3() }
  local t9 = { [4] = true, f3() }
  local t10 = { [3] = "old", f1() }
  local t11 = fvar(true, nil, "handoff")
  local t12 = { 1, 2, 3, 4, 5, 6, 7, nil, 9, f0() }
  local t13 = { 1, 2, 3, 4, 5, 6, 7, nil, 9, f3() }
  local ts = { a = iter, [2] = "old", fside(iter) }
  if iter == 1 or iter == 150 then
    print("LEN", iter, #t1, tostring(a), tostring(b), tostring(c),
          #t2, #t3, #t4, #t5, #t6, #t7, #t7b, tostring(t7b[2]), #t8, #t9, #t10, #t11, #t12, #t13, #ts, tostring(ts[2]))
    print("PAIRS", iter, pairs_sig(t1), "|", pairs_sig(t6), "|", pairs_sig(t7), "|", pairs_sig(t7b), "|", pairs_sig(t8), "|", pairs_sig(t10), "|", pairs_sig(ts))
  end
end
""",
    "stage_a_jit_and_gsub": r"""
-- Differential test for BC_FNEW, BC_UCLO, PROTO_CHILD tailcalls, BC_VARG MULTRES, debug.setlocal, string.gsub
local puv = 7
local fns = {}
local holder = {}
local sum = 0
for i = 1, 150 do
  local a = i * 2
  fns[i] = function() return a + puv end
  holder[(i % 3) + 1] = function() return a end
  sum = sum + holder[(i % 3) + 1]()
end
print("FNEW", sum, fns[1](), fns[75](), fns[150]())

-- local function self-recursion
local rsum = 0
for i = 1, 120 do
  local base = i
  local function rec(n)
    if n <= 0 then return base end
    return n + rec(n - 1)
  end
  rsum = rsum + rec(3)
end
print("SELF", rsum)

-- BC_UCLO boundary with outer open upvalue & inner open upvalue after warmup
local function uclo_diff()
  local om = 0
  local og = function() return om end
  local cap = {}
  local function step(i)
    if i > 90 then
      local m0 = i * 3
      local m1 = i * 5
      cap[#cap+1] = function() m0 = m0 + 1; m1 = m1 + 2; return m0, m1 end
      m0 = m0 + 10
      return m0 + m1
    else
      local imm = i * 2
      return (function() return imm end)()
    end
  end
  local s = 0
  for i = 1, 140 do om = i; s = s + step(i) end
  local a1, b1 = cap[1]()
  local a2, b2 = cap[#cap]()
  print("UCLO", og(), s, #cap, a1, b1, a2, b2)
end
uclo_diff()

-- BC_VARG MULTRES at framedepth == 0
local function varg_loop(n, ...)
  local function f(...) return select("#", ...), select(1, ...), select(3, ...) end
  local acc = 0
  for i = 1, n do
    local c, x, z = f(...)
    acc = acc + c + (x or 0) + (z or 0)
  end
  return acc
end
print("VARG", varg_loop(120), varg_loop(120, 5), varg_loop(120, 5, nil, 7))

-- debug.setlocal on local captured by closure (interpreter parity)
local function setloc_test()
  local x = 10
  local f = function() return x end
  debug.setlocal(1, 1, 99)
  return x, f()
end
print("SETLOC", setloc_test())

-- string.gsub edge cases
local cases = {
  { "hello", "z", "X" },
  { "hello", "z", "%2" },
  { 12345, "9", "X" },
  { "a\\b\\\"c", "\\", "\\\\" },
  { "1.2.3.4", "%.", "-", 2 },
  { "a%b%c", "%%", "" },
  { "abc", "b", "[%0][%%]" },
  { "a\0b\0a", "a", "X" },
  { "a\0b", "\0", "!" },
  { "a\0b", "%z", "!" },
  { "ababa", "a", { a = "A" } },
  { "ababa", "a", function(m) return m:upper() end, 2 },
  { "abc", ".", "x" },
  { "aaa", "a", "b", 0 },
  { "aaa", "a", "b", -1 },
}
for idx = 1, #cases do
  local c = cases[idx]
  local r, n
  for iter = 1, 100 do
    r, n = string.gsub(c[1], c[2], c[3], c[4])
  end
  print("GSUB", idx, #r, r:gsub("%z", "<NUL>"), n)
end
""",
    "dst_engine_quirks": r"""
-- strict.lua _G metatable + debug.getinfo(2, "S").what
local decl = {}
setmetatable(_G, {
  __newindex = function(t, n, v)
    if not decl[n] then
      local w = debug.getinfo(2, "S").what
      if w ~= "main" and w ~= "C" then error("undecl_w:" .. n, 2) end
      decl[n] = true
    end
    rawset(t, n, v)
  end,
  __index = function(t, n)
    if not decl[n] and debug.getinfo(2, "S").what ~= "C" then error("undecl_r:" .. n, 2) end
    return rawget(t, n)
  end,
})
SJ_DIFF_DECL = 10
local ok_w = pcall(function() SJ_DIFF_BAD = 1 end)
local ok_r = pcall(function() return SJ_DIFF_BAD2 end)
setmetatable(_G, nil)
print("STRICT:", SJ_DIFF_DECL, ok_w, ok_r)
SJ_DIFF_DECL = nil

-- DST Class() + Vector3 metamethods + string.format("%s", obj) parity
local Vec = {}
Vec.__index = Vec
Vec.__add = function(a, b) return setmetatable({ x = a.x + b.x, y = a.y + b.y }, Vec) end
Vec.__sub = function(a, b) return setmetatable({ x = a.x - b.x, y = a.y - b.y }, Vec) end
Vec.__eq = function(a, b) return a.x == b.x and a.y == b.y end
Vec.__lt = function(a, b) return (a.x*a.x + a.y*a.y) < (b.x*b.x + b.y*b.y) end
Vec.__tostring = function(a) return string.format("V(%d,%d)", a.x, a.y) end
local v1 = setmetatable({ x = 3, y = 4 }, Vec)
local v2 = setmetatable({ x = 1, y = 2 }, Vec)
local ok_vf, err_vf = pcall(string.format, "%s", v1)
print("VEC:", tostring(v1 + v2), tostring(v1 - v2), v2 < v1, v1 == setmetatable({ x = 3, y = 4 }, Vec),
      ok_vf, err_vf:match("%((.-)%)"))

-- setfenv after hot loop + UpvalueHacker mutable upval (unstripped via loadstring;
-- note: on luac5.1 -s stripped protos, PUC-Rio 5.1 checks n > sizeupvalues -> nil)
local env1, env2 = { K = 7 }, { K = 42 }
local function gf() return K end
setfenv(gf, env1)
local s1, s2 = 0, 0
for i = 1, 100 do s1 = s1 + gf() end
setfenv(gf, env2)
for i = 1, 100 do s2 = s2 + gf() end
local uv_res = assert(loadstring([[
  local uv = 5
  local function set_uv(v) uv = v end
  local function read_uv() return uv end
  debug.setupvalue(read_uv, 1, 55)
  local r = read_uv()
  set_uv(5)
  return r
]]))()
print("HOOK:", s1, s2, uv_res)

-- UTF-8 %q, -0.0 key normalization, NaN key error
local cn = "登仙:古代松树\n\"ok\""
local cn2 = assert(loadstring("return " .. string.format("%q", cn)))()
local zt = {}; zt[0.0] = "Z"; zt[-0.0] = "NZ"
local zcnt = 0; for _ in pairs(zt) do zcnt = zcnt + 1 end
local ok_nan, err_nan = pcall(function() local t = {}; t[0/0] = 1 end)
print("DATA:", cn == cn2, zt[0], zt[-0.0], zcnt, ok_nan, err_nan:find("table index is NaN", 1, true) ~= nil)

-- Coroutine yield inside ipairs + debug.getinfo(co, ...)
local function co_work()
  local acc = 0
  for i, v in ipairs({ 10, 20, 30 }) do
    acc = acc + v
    coroutine.yield(i, acc)
  end
  return acc
end
local co = coroutine.create(co_work)
local co_out = {}
local ok_c, a, b = coroutine.resume(co)
local di = debug.getinfo(co, 1, "Sf")
co_out[#co_out+1] = string.format("%s:%s:%s:%s", tostring(ok_c), tostring(a), tostring(b), di and di.what or "nil")
while coroutine.status(co) ~= "dead" do
  local ok2, x, y = coroutine.resume(co)
  co_out[#co_out+1] = tostring(ok2) .. ":" .. tostring(x) .. ":" .. tostring(y)
end
print("CORO:", table.concat(co_out, "|"))

-- Legacy builtins, namespace hygiene, goto identifier
local u1, u2, u3 = unpack({ "a", nil, "c" }, 1, 3)
print("LEG:", table.maxn({ [50] = 1 }), math.mod(10, 3), tostring(u1), tostring(u2), tostring(u3),
      select("#", 1, nil, nil), tostring(_ENV), tostring(rawlen), tostring(bit32), tostring(table.pack),
      assert(loadstring("local goto = 9; return goto"))())
""",
    "encrypted_mod_vm_and_errors": r"""
-- Custom Lua-in-Lua VM loop + XOR decryption + custom 1/2/3/5-val TFORLOOP + errors
local function bxor8(a, b)
  local x, p = 0, 1
  for _ = 1, 8 do
    if (a % 2) ~= (b % 2) then x = x + p end
    a = math.floor(a / 2); b = math.floor(b / 2); p = p * 2
  end
  return x
end
local plain = string.rep("ABC123xyz|", 200)
local enc = {}
for i = 1, #plain do enc[i] = string.char(bxor8(string.byte(plain, i), (i * 37 + 91) % 256)) end
enc = table.concat(enc)
local dec = {}
for i = 1, #enc do dec[i] = string.char(bxor8(string.byte(enc, i), (i * 37 + 91) % 256)) end
print("DEC:", table.concat(dec) == plain, #plain)

-- Custom TFORLOOP iterators returning 1, 2, 3, 5 values
local function i1(s, p) local n = (p or 0) + 1; if n <= s then return n end end
local function i2(s, p) local n = (p or 0) + 1; if n <= s then return n, n*10 end end
local function i3(s, p) local n = (p or 0) + 1; if n <= s then return n, n*2, n*3 end end
local function i5(s, p) local n = (p or 0) + 1; if n <= s then return n, n+1, n+2, n+3, n+4 end end
local s1, s2, s3, s5 = 0, 0, 0, 0
for a in i1, 5, 0 do s1 = s1 + a end
for a, b in i2, 5, 0 do s2 = s2 + a + b end
for a, b, c in i3, 5, 0 do s3 = s3 + a + b + c end
for a, b, c, d, e in i5, 5, 0 do s5 = s5 + a + b + c + d + e end
print("TFOR:", s1, s2, s3, s5)

-- Streaming 1-byte load() on string.dump bytecode
local bc = string.dump(function(x, y) return x * 100 + y end)
local pos = 1
local f = assert(load(function()
  if pos > #bc then return nil end
  local ch = bc:sub(pos, pos); pos = pos + 1; return ch
end))
print("STREAM:", f(4, 2))

-- Non-string errors, error(msg, 0), nested xpcall returning non-string
local ok1, e1 = pcall(error, { code = 42 })
local ok2, e2 = pcall(error, "raw_err", 0)
local ok3, e3 = xpcall(function() error({ v = 7 }) end, function(e) return { w = e.v * 6 } end)
print("ERR:", ok1, e1.code, ok2, e2, ok3, e3.w)
""",
    "giant_table_constructor_32k_boundary": (
        "local dk = 'dyn_key'\n"
        "local function tail2() return 777001, 777002 end\n"
        "local t = { [0] = -9, tag = 'head', "
        + ",".join(str((i * 29) % 101) for i in range(1, 32769))
        + ", [dk] = 4242, mid = 'm', "
        + ",".join(str((i * 29) % 101) for i in range(32769, 33056))
        + ", tail2() }\n"
        "local b = { "
        + ",".join(str((i * 13) % 89) for i in range(1, 32768))
        + ", tail2() }\n"
        "print('GIANT32K:', #t, t[0], t.tag, t.mid, t[dk], "
        "t[1], t[255], t[256], t[32767], t[32768], t[32769], t[33055], t[33056], t[33057], tostring(t[33058]), "
        "#b, b[32767], b[32768], b[32769], tostring(b[32770]))\n"
    ),
}


def run(cmd):
    res = subprocess.run(cmd, capture_output=True, text=True, timeout=20)
    if res.returncode != 0:
        raise RuntimeError(f"Failed ({res.returncode}): {cmd}\n{res.stdout}\n{res.stderr}")
    return res.stdout


def test_obfuscated_bytecode():
    """Hand-crafted obfuscated / anti-decompiler Lua 5.1 bytecode fixtures."""
    def pack_abc(op, a=0, b=0, c=0):
        return (op & 0x3f) | ((a & 0xff) << 6) | ((c & 0x1ff) << 14) | ((b & 0x1ff) << 23)
    def pack_abx(op, a, bx):
        return (op & 0x3f) | ((a & 0xff) << 6) | ((bx & 0x3ffff) << 14)
    def pack_asbx(op, a, sbx):
        return pack_abx(op, a, sbx + 131071)

    def build_luac(code, consts, sizet_bytes=8, maxstack=16):
        hdr = b"\x1bLua\x51\x00\x01\x04" + bytes([sizet_bytes]) + b"\x04\x08\x00"
        body = bytearray()
        body += struct.pack("<Q" if sizet_bytes == 8 else "<I", 0)  # stripped source
        body += struct.pack("<ii", 0, 0)
        body += bytes([0, 0, 2, maxstack])
        body += struct.pack("<i", len(code))
        for ins in code:
            body += struct.pack("<I", ins)
        body += struct.pack("<i", len(consts))
        for c in consts:
            if c is None:
                body += bytes([0])
            elif isinstance(c, bool):
                body += bytes([1, 1 if c else 0])
            elif isinstance(c, (int, float)):
                body += bytes([3]) + struct.pack("<d", float(c))
            elif isinstance(c, str):
                b = c.encode() + b"\x00"
                body += bytes([4]) + struct.pack("<Q" if sizet_bytes == 8 else "<I", len(b)) + b
        body += struct.pack("<iiii", 0, 0, 0, 0)  # no children, stripped debug
        return hdr + bytes(body)

    # Fixture A1: Valid Lua 5.1 anti-decompiler bytecode (accepted by BOTH lua5.1 & StarveJIT):
    # stripped debug info, dead code, LOADBOOL C=1, unstructured JMP spaghetti.
    code_a1 = [
        pack_abx(1, 0, 0),          # [0] LOADK R0, 10
        pack_abx(1, 1, 1),          # [1] LOADK R1, 20
        pack_abc(24, 1, 0, 1),      # [2] LT 1, R0, R1 (10 < 20 true -> exec [3])
        pack_asbx(22, 0, 1),        # [3] JMP +1 -> [5]
        pack_abc(2, 2, 0, 1),       # [4] LOADBOOL R2, false, C=1 (skip [5])
        pack_abc(2, 2, 1, 0),       # [5] LOADBOOL R2, true
        pack_abc(26, 2, 0, 1),      # [6] TEST R2, C=1 (true -> exec [7])
        pack_asbx(22, 0, 1),        # [7] JMP +1 -> [9] (jump over dead code [8])
        pack_abx(1, 3, 2),          # [8] dead LOADK R3, 999
        pack_abc(12, 3, 0, 1),      # [9] ADD R3, R0, R1 (30)
        pack_abc(30, 2, 3, 0),      # [10] RETURN R2, R3
    ]
    luac64_valid = build_luac(code_a1, [10, 20, 999], sizet_bytes=8)

    # Fixture A2: Non-JMP after LT + 32-bit size_t=4 binary (strictly beyond 64-bit lua5.1 verifier)
    code_a2 = [
        pack_abx(1, 0, 0),          # [0] LOADK R0, 10
        pack_abx(1, 1, 1),          # [1] LOADK R1, 20
        pack_abc(24, 1, 0, 1),      # [2] LT 1, R0, R1 (followed by non-JMP!)
        pack_abc(2, 2, 1, 1),       # [3] LOADBOOL R2, true, C=1 (skip [4])
        pack_abc(2, 2, 0, 0),       # [4] LOADBOOL R2, false
        pack_abc(12, 3, 0, 1),      # [5] ADD R3, R0, R1 (30)
        pack_abc(30, 2, 3, 0),      # [6] RETURN R2, R3
    ]
    luac32_nonjmp = build_luac(code_a2, [10, 20, 999], sizet_bytes=4)

    # Fixture B: Non-canonical FORPREP/FORLOOP (FORPREP jumps over dead code to FORLOOP)
    code_b = [
        pack_abx(1, 0, 0),          # [0] R0 = 1 (init)
        pack_abx(1, 1, 1),          # [1] R1 = 10 (limit)
        pack_abx(1, 2, 0),          # [2] R2 = 1 (step)
        pack_abx(1, 4, 2),          # [3] R4 = 0 (sum)
        pack_asbx(32, 0, 2),        # [4] FORPREP R0 -> [7] (body starts at [6], dead at [5]!)
        pack_abx(1, 4, 1),          # [5] dead code!
        pack_abc(12, 4, 4, 3),      # [6] R4 = R4 + R3 (loop body)
        pack_asbx(31, 0, -2),       # [7] FORLOOP R0 -> [6] (non-canonical because FORPREP+1 != 6!)
        pack_abc(30, 4, 2, 0),      # [8] RETURN R4
    ]
    luac_for = build_luac(code_b, [1, 10, 0], sizet_bytes=8)

    # Fixture C: Dead-code padding after OP_RETURN + chained OP_LOADBOOL C=1 + OP_CLOSE A=0
    code_c = [
        pack_abc(2, 0, 1, 1),       # [0] LOADBOOL R0, true, C=1 (skip [1])
        pack_abc(2, 0, 0, 0),       # [1] trap LOADBOOL R0, false
        pack_abc(2, 1, 0, 1),       # [2] LOADBOOL R1, false, C=1 (skip [3])
        pack_abc(2, 1, 1, 0),       # [3] trap LOADBOOL R1, true
        pack_abx(1, 2, 0),          # [4] LOADK R2, 77
        pack_abc(35, 0, 0, 0),      # [5] CLOSE A=0
        pack_abc(30, 0, 4, 0),      # [6] RETURN R0, R1, R2
        pack_abx(1, 2, 1),          # [7] dead junk after RETURN
        pack_abc(12, 2, 2, 2),      # [8] dead junk after RETURN
        pack_abc(30, 0, 1, 0),      # [9] trailing RETURN
    ]
    luac_dead_loadbool_close = build_luac(code_c, [77, 999], sizet_bytes=8)

    # Fixture D: Non-canonical TFORLOOP (JMP over dead code to TFORLOOP + backward JMP)
    code_d = [
        pack_abc(10, 0, 4, 0),      # [0] NEWTABLE R0, 4
        pack_abx(1, 1, 0),          # [1] R1 = 10
        pack_abx(1, 2, 1),          # [2] R2 = 20
        pack_abx(1, 3, 2),          # [3] R3 = 30
        pack_abx(1, 4, 3),          # [4] R4 = 40
        pack_abc(34, 0, 4, 1),      # [5] SETLIST R0, 4, 1
        pack_abx(1, 1, 5),          # [6] R1 = 0 (sum)
        pack_abx(5, 2, 4),          # [7] GETGLOBAL R2, "ipairs"
        pack_abc(0, 3, 0, 0),       # [8] MOVE R3, R0
        pack_abc(28, 2, 2, 4),      # [9] CALL R2, 1, 3
        pack_asbx(22, 0, 2),        # [10] JMP +2 -> [13]
        pack_abx(1, 1, 3),          # [11] dead code
        pack_abc(12, 1, 1, 6),      # [12] R1 = R1 + R6
        pack_abc(33, 2, 0, 2),      # [13] TFORLOOP R2, 2
        pack_asbx(22, 0, -3),       # [14] JMP -3 -> [12]
        pack_abc(30, 1, 2, 0),      # [15] RETURN R1
    ]
    luac_tfor = build_luac(code_d, [10, 20, 30, 40, "ipairs", 0], sizet_bytes=8)

    with tempfile.TemporaryDirectory() as td:
        for label, blob, compare_l51 in [
            ("obf_antidecomp_64bit", luac64_valid, True),
            ("obf_nonjmp_32bit", luac32_nonjmp, False),
            ("obf_noncanon_for", luac_for, True),
            ("obf_dead_loadbool_close", luac_dead_loadbool_close, True),
            ("obf_noncanon_tfor", luac_tfor, True),
        ]:
            p = os.path.join(td, label + ".luac")
            open(p, "wb").write(blob)
            runner = f"local f = assert(loadfile({p!r})); print(f())"
            out_sj = run([SJ, "-e", runner]).strip()
            out_sj_off = run([SJ, "-joff", "-e", runner]).strip()
            assert out_sj == out_sj_off, f"{label} JIT vs interp mismatch"
            if compare_l51:
                out_l51 = run([LUA51, "-e", runner]).strip()
                assert out_sj == out_l51, f"{label}: SJ={out_sj!r} vs L51={out_l51!r}"
            else:
                assert out_sj == "true\t30", f"{label}: unexpected {out_sj!r}"
            print(f"  [DIFF PASS] {label} -> {out_sj!r}")


def main():
    print("=== StarveJIT Differential Test Harness vs PUC-Rio Lua 5.1 (VER-1) ===")
    with tempfile.TemporaryDirectory() as td:
        for name, src in FIXTURES.items():
            sp = os.path.join(td, name + ".lua")
            bp = os.path.join(td, name + ".luac")
            bsp = os.path.join(td, name + "_s.luac")
            dp = os.path.join(td, name + "_dumped.luac")
            open(sp, "w").write(src)
            run([LUAC51, "-o", bp, sp])
            run([LUAC51, "-s", "-o", bsp, sp])

            ref = run([LUA51, sp])
            ref_s = run([LUA51, bsp])
            sj_src = run([SJ, sp])
            sj_src_off = run([SJ, "-joff", sp])
            sj_bc = run([SJ, bp])
            sj_bc_off = run([SJ, "-joff", bp])
            sj_bc_s = run([SJ, bsp])

            # Cross-VM round-trip: StarveJIT loads source -> string.dump() -> real lua5.1 executes!
            dump_cmd = (
                f"local f = assert(loadfile({sp!r})); "
                f"local fp = assert(io.open({dp!r}, 'wb')); "
                f"fp:write(string.dump(f)); fp:close()"
            )
            run([SJ, "-e", dump_cmd])
            l51_from_sj_dump = run([LUA51, dp])

            for mode, out, expected in [
                ("src JIT", sj_src, ref),
                ("src -joff", sj_src_off, ref),
                (".luac JIT", sj_bc, ref),
                (".luac -joff", sj_bc_off, ref),
                ("stripped .luac", sj_bc_s, ref_s),
                ("SJ string.dump -> lua5.1", l51_from_sj_dump, ref),
            ]:
                if out != expected:
                    raise AssertionError(
                        f"DIFF MISMATCH on {name} [{mode}]:\n"
                        f"  REF: {expected[:200]!r}\n  GOT: {out[:200]!r}"
                    )
            print(f"  [DIFF PASS] {name} (6 modes exact match vs lua5.1)")

    test_obfuscated_bytecode()
    print("=== ALL DIFFERENTIAL TESTS MATCH PUC-Rio Lua 5.1 100%! ===")


if __name__ == "__main__":
    main()
