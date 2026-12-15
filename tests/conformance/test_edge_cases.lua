-- StarveJIT Edge-Case & Regression Test Suite
-- Covers empty/corrupt inputs, PR-2 boundary limits (200 locals, 160 upvals),
-- stripped string.dump(fn, true), require() on .luac, debug.getlocal/setlocal
-- with tail calls, and dynamic float hash key JIT regression (asm_href DIV).

-- 1. Empty source & empty chunk
do
  local f = assert(loadstring(""))
  assert(f() == nil)
  local d = string.dump(f)
  assert(string.sub(d, 1, 5) == "\27LuaQ")
  local f2 = assert(loadstring(d))
  assert(f2() == nil)
end

-- 2. Corrupt / truncated \x1bLuaQ inputs must cleanly return nil, err (no crash!)
do
  local bad_payloads = {
    "\27Lua",
    "\27LuaQ",
    "\27LuaQ\0\1\4\8\4\8\0",
    "\27LuaQ\0\1\4\8\4\8\0\0\0\0",
    "\27LuaQ\0\1\4\8\4\8\0\255\255\255\255\255\255\255\255",
    "\27LuaR\0\1\4\8\4\8\0", -- wrong Lua version (5.2)
    "\27LJ\2\0\0\0",         -- invalid LuaJIT bytecode
  }
  for i = 1, #bad_payloads do
    local fn, err = loadstring(bad_payloads[i])
    assert(fn == nil and type(err) == "string", "corrupt payload #" .. i .. " should fail cleanly")
  end
end

-- 3. string.dump(fn, true) stripped dump round-trip
do
  local function compute(a, b)
    local x = a * 3 + b
    local y = 0
    for i = 1, 5 do y = y + x + i end
    return y
  end
  local d_full = string.dump(compute, false)
  local d_strip = string.dump(compute, true)
  assert(string.sub(d_strip, 1, 5) == "\27LuaQ")
  assert(#d_strip <= #d_full)
  local fn_s = assert(loadstring(d_strip))
  assert(fn_s(4, 7) == compute(4, 7))
end

-- 4. PR-2: 200 local variables in a single function (Lua 5.1 LUAI_MAXVARS)
do
  local lines = { "local function f200()" }
  local sum_expr = {}
  for i = 1, 199 do
    lines[#lines + 1] = string.format("  local v%d = %d", i, i)
    sum_expr[#sum_expr + 1] = "v" .. i
  end
  lines[#lines + 1] = "  return " .. table.concat(sum_expr, " + ")
  lines[#lines + 1] = "end"
  lines[#lines + 1] = "return f200()"
  local fn = assert(loadstring(table.concat(lines, "\n")))
  assert(fn() == 199 * 200 / 2)
end

-- 5. PR-2 + Live DST weather.lua parity: 160 upvalues in a single function!
do
  local lines = {}
  local sum_expr = {}
  for i = 1, 159 do
    lines[#lines + 1] = string.format("local u%d = %d", i, i)
    sum_expr[#sum_expr + 1] = "u" .. i
  end
  lines[#lines + 1] = "local function f159()"
  lines[#lines + 1] = "  local s = 0"
  lines[#lines + 1] = "  for k = 1, 10 do s = s + " .. table.concat(sum_expr, " + ") .. " end"
  lines[#lines + 1] = "  return s"
  lines[#lines + 1] = "end"
  lines[#lines + 1] = "return f159()"
  local fn = assert(loadstring(table.concat(lines, "\n")))
  assert(fn() == 10 * (159 * 160 / 2))
end

-- 6. JIT asm_href dynamic float hash lookup regression test (caught via live DST!)
-- Exercises register pressure + float keys + +-0.0 + hash chains inside hot JIT loops.
do
  local t1, t2, t3 = {}, {}, {}
  for i = 1, 200 do
    local k = i * 1.25 + 0.125
    t1[k] = i
    t2[-k] = i * 2
    t3[k + 0.0625] = i * 3
  end
  t1[0.0] = 777
  local sum = 0
  for iter = 1, 50 do
    for i = 1, 200 do
      local k = i * 1.25 + 0.125
      local a = t1[k] or 0
      local b = t2[-k] or 0
      local c = t3[k + 0.0625] or 0
      local z = t1[-0.0] or 0
      local miss = t1[k + 9999.5] or 1
      sum = sum + a + b + c + z + miss
    end
  end
  assert(sum == 50 * (6 * (200 * 201 / 2) + 200 * 777 + 200), "got " .. tostring(sum))
end

-- 7. debug.getlocal / debug.setlocal reflection across normal & tail-call frames
do
  local function inner(p)
    local loc_a = p + 10
    local n1, v1 = debug.getlocal(1, 1)
    local n2, v2 = debug.getlocal(1, 2)
    assert(n1 == "p" and v1 == 5)
    assert(n2 == "loc_a" and v2 == 15)
    debug.setlocal(1, 2, 99)
    return loc_a
  end
  local function outer_tail(x)
    return inner(x)
  end
  assert(outer_tail(5) == 99)
end

-- 8. Uninitialized local registers in .luac (luac5.1 elides LOADNIL at pc==0)
do
  local function dirty(a, b, c, d) return a + b + c + d end
  local function fresh_uninit()
    local x, y, z
    return x, y, z
  end
  local function ret_leading_nil()
    return nil, 200, nil, 400
  end
  dirty(111, 222, 333, 444)
  local x, y, z = fresh_uninit()
  assert(x == nil and y == nil and z == nil, "stale stack slots leaked into uninitialized locals")
  local a, b, c, d = ret_leading_nil()
  assert(a == nil and b == 200 and c == nil and d == 400, "stale stack slot leaked into leading nil return")
end

-- 9. string.dump() BC_TSETM with nil holes, nested MULTRES, and varargs
do
  _G.__sj_ret_holes = function() return nil, 20, nil, 40, nil end
  _G.__sj_ret_nested = function(a, b, ...) return a, b, ... end
  local function make_holes()
    return { 10, _G.__sj_ret_holes() }
  end
  local function make_nested()
    return { 10, 20, _G.__sj_ret_nested(30, 40, _G.__sj_ret_holes()) }
  end
  local function make_varg(...)
    return { 10, 20, ... }
  end
  local f1 = assert(loadstring(string.dump(make_holes)))
  local t1 = f1()
  assert(t1[1] == 10 and t1[2] == nil and t1[3] == 20 and t1[4] == nil and t1[5] == 40 and t1[6] == nil)

  local f2 = assert(loadstring(string.dump(make_nested)))
  local t2 = f2()
  assert(t2[1] == 10 and t2[2] == 20 and t2[3] == 30 and t2[4] == 40 and t2[5] == nil and t2[6] == 20 and t2[7] == nil and t2[8] == 40)

  local f3 = assert(loadstring(string.dump(make_varg)))
  local t3 = f3(nil, 200, nil, 400)
  assert(t3[1] == 10 and t3[2] == 20 and t3[3] == nil and t3[4] == 200 and t3[5] == nil and t3[6] == 400)
  _G.__sj_ret_holes = nil
  _G.__sj_ret_nested = nil
end

-- 10. Child proto string.dump() preserves inherited parent chunk source (both .lua & .luac)
do
  local function child_boom() error("boom_src_check") end
  local info_orig = debug.getinfo(child_boom, "S")
  local f2 = assert(loadstring(string.dump(child_boom)))
  local info_dump = debug.getinfo(f2, "S")
  assert(info_dump.source == info_orig.source,
         "dumped child source mismatch: " .. tostring(info_dump.source) .. " vs " .. tostring(info_orig.source))
end

-- 11. math.randomseed() with unsigned 32-bit seeds >= 2^31 (no 32-bit signed saturation!)
do
  math.randomseed(3000000000)
  local a1, a2 = math.random(), math.random()
  math.randomseed(3500000000)
  local b1, b2 = math.random(), math.random()
  assert(a1 ~= b1 or a2 ~= b2, "seeds >= 2^31 collapsed to identical PRNG sequence")
  math.randomseed(3000000000)
  assert(math.random() == a1 and math.random() == a2, "seed 3000000000 not deterministic")
end

-- 12. JIT tail-call side-exit preserves Lua 5.1 virtual (tail call) frame
do
  local function tb(i)
    if i == 200 then return debug.getinfo(2, "S").what end
    return i + 1
  end
  local function ta(i) return tb(i) end
  local res
  for i = 1, 200 do res = ta(i) end
  assert(res == "tail", "JIT tail-call side-exit lost tail frame: got " .. tostring(res))
end

-- 13. locvars PC mapping accuracy in .luac tracebacks (no premature next-local name)
do
  local function callee_fail() error("locvar_err") end
  local ok, tb = xpcall(function()
    local my_func = callee_fail
    local next_local = my_func()
    return next_local
  end, debug.traceback)
  assert(not ok)
  assert(string.find(tb, "in function 'my_func'", 1, true), "bad traceback funcname: " .. tb)
end

-- 14. PR-3 / PR-1: Tail-calling C / fast functions preserves Lua caller frame
do
  -- 14a. getfenv(1) in C tailcall
  local custom = { tag = "MY_MOD", getfenv = getfenv }
  local function c_tail_fenv() return getfenv(1) end
  setfenv(c_tail_fenv, custom)
  assert(c_tail_fenv().tag == "MY_MOD", "C tailcall getfenv(1) lost caller frame")

  -- 14b. debug.getinfo(1, "Sn") in C tailcall
  local function c_tail_info() return debug.getinfo(1, "Sn") end
  local info = c_tail_info()
  assert(info.what == "Lua" and info.name == "c_tail_info",
         "C tailcall debug.getinfo(1) got " .. tostring(info.what) .. "/" .. tostring(info.name))

  -- 14c. pcall() in C tailcall preserves caller at level 3
  local function c_tail_pcall()
    return pcall(function()
      local i = debug.getinfo(3, "Sn")
      return i and i.name or "nil"
    end)
  end
  local ok_p, nm_p = c_tail_pcall()
  assert(ok_p == true and nm_p == "c_tail_pcall",
         "C tailcall pcall lost caller frame: " .. tostring(nm_p))

  -- 14d. Lua tailcall -> Lua callee -> C tailcall preserves both callee and virtual tail frame
  local function inner_c()
    return debug.getinfo(1, "Sn"), debug.getinfo(2, "Sn")
  end
  local function outer_l() return inner_c() end
  local i1, i2 = outer_l()
  assert(i1.what == "Lua" and i1.name == nil, "tail-called callee should have nil name")
  assert(i2.what == "tail" and i2.name == "", "virtual tail frame missing")

  -- 14e. Vararg caller tail-calling C function
  local function varg_c(...) return debug.getinfo(1, "Sn") end
  local vi = varg_c(10, 20, 30)
  assert(vi.what == "Lua" and vi.name == "varg_c")

  -- 14f. PROTO_FIXUP_RETURN: C tailcall BEFORE first nested closure
  local function fixup_c_tail(flag)
    if flag then return debug.getinfo(1, "Sn") end
    local x = 77
    local closure = function() return x end
    return closure()
  end
  local fi = fixup_c_tail(true)
  assert(fi.what == "Lua" and fi.name == "fixup_c_tail")
  assert(fixup_c_tail(false) == 77)

  -- 14g. Hot JIT loop with fast-function tailcall & pcall side-exit
  local function hot_abs(v) return math.abs(v) end
  local acc = 0
  for k = 1, 2000 do acc = acc + hot_abs(-k) end
  assert(acc == 2001000)

  local function hot_pcall(fn, k) return pcall(fn, k) end
  local side_name
  for k = 1, 2000 do
    local ok_h, v = hot_pcall(function(x)
      if x == 1999 then return debug.getinfo(3, "Sn").name end
      return x + 1
    end, k)
    assert(ok_h)
    if k == 1999 then side_name = v end
  end
  assert(side_name == "hot_pcall", "JIT pcall tailcall side-exit lost caller: " .. tostring(side_name))

  -- 14h. Coroutine yield in C tailcall
  local co = coroutine.create(function()
    local function helper() return coroutine.yield("ping") end
    return helper()
  end)
  local ok1, v1 = coroutine.resume(co)
  local ok2, v2 = coroutine.resume(co, "pong")
  assert(ok1 and v1 == "ping" and ok2 and v2 == "pong")
end

-- 15. PR-4: string.dump() on PROTO_FIXUP_RETURN with BC_CALLMT (cozy_bunnymanbrain pattern)
do
  local function pair_vals() return 10, 20 end
  local function add_two(a, b) return a + b end
  local function callmt_before_closure(flag)
    local captured = 5
    if flag then
      return add_two(pair_vals())
    end
    local f = function() return captured end
    return f()
  end
  local dumped = assert(string.dump(callmt_before_closure))
  assert(dumped:sub(1, 5) == "\27LuaQ")
  local f2 = assert(loadstring(dumped))
  assert(f2(false) == 5)
end

-- 16. PR-1/PR-3: Open upvalues stay open during C/fast tail-calls and close on RETM / Lua tail-call
do
  local saved_get, saved_set, saved_lua
  local function clobber(a, b, c, d, e) return a + b + c + d + e end

  local function f_getlocal()
    local x = 10
    local function inc()
      x = x + 5
      local n, v = debug.getlocal(3, 1)
      return n, v, x
    end
    saved_get = function() return x end
    return pcall(inc)
  end
  local ok1, n1, v1, x1 = f_getlocal()
  clobber(1, 2, 3, 4, 5)
  assert(ok1 and n1 == "x" and v1 == 15 and x1 == 15 and saved_get() == 15,
         "open upvalue closed prematurely before C tailcall getlocal")

  local function f_setlocal()
    local x = 10
    local function mutate()
      debug.setlocal(3, 1, 99)
      return x
    end
    saved_set = function() return x end
    return pcall(mutate)
  end
  local ok2, x2 = f_setlocal()
  clobber(1, 2, 3, 4, 5)
  assert(ok2 and x2 == 99 and saved_set() == 99,
         "open upvalue closed prematurely before C tailcall setlocal")

  -- PROTO_FIXUP_RETURN variant: C tailcall before later closure
  local function f_fixup_upval(flag)
    local x = 10
    if flag then
      return pcall(function()
        x = x + 7
        local n, v = debug.getlocal(3, 2)
        return n, v, x
      end)
    end
    local c = function() return x end
    return c()
  end
  local ok3, n3, v3, x3 = f_fixup_upval(true)
  assert(ok3 and n3 == "x" and v3 == 17 and x3 == 17 and f_fixup_upval(false) == 10)

  -- Lua tailcall must still close open upvalues before frame collapse
  local function lua_callee(cb)
    local a, b, c = 999, 888, 777
    return cb() + a - a + b - b + c - c
  end
  local function lua_tail_close()
    local x = 42
    saved_lua = function() return x end
    return lua_callee(saved_lua)
  end
  assert(lua_tail_close() == 42 and saved_lua() == 42)

  -- Hot JIT loop with PROTO_CHILD C and Lua tailcalls
  local closures = {}
  local function id(v) return v end
  local function hot_c(i)
    local x = i
    closures[i] = function() return x end
    return pcall(function() x = x + 1; return x end)
  end
  local function hot_l(i)
    local x = i * 10
    closures[1000 + i] = function() return x end
    return id(x)
  end
  local s1, s2 = 0, 0
  for i = 1, 200 do
    local okh, vh = hot_c(i)
    assert(okh)
    s1 = s1 + vh
    s2 = s2 + hot_l(i)
  end
  for i = 1, 200 do
    assert(closures[i]() == i + 1 and closures[1000 + i]() == i * 10)
  end
  assert(s1 == 20300 and s2 == 201000)
end

-- 17. PR-4: string.dump() must not corrupt captured locals mutated by __newindex
do
  local function f_newindex()
    local k = 1
    local t = setmetatable({}, {
      __newindex = function() k = 99999 end,
    })
    k = 32767
    t[k] = 1
    k = 32768
    return k
  end
  assert(f_newindex() == 32768)
  local dumped = assert(string.dump(f_newindex))
  local f2 = assert(loadstring(dumped))
  assert(f2() == 32768, "string.dump() corrupted captured local across __newindex")
end

-- 18. FR-2/PR-4: Adjacent independent MULTRES chains (forward .luac + reverse string.dump)
do
  local function adjacent_chains()
    local src = "return 10, 20"
    local function g(a, b, c, d)
      return tostring(a) .. ":" .. tostring(b) .. ":" .. tostring(c) .. ":" .. tostring(d)
    end
    local function h(x, y, z) return x, y, z end
    return g("H1", h("H2", assert(loadstring(src))()))
  end
  assert(adjacent_chains() == "H1:H2:10:20")
  local dumped = assert(string.dump(adjacent_chains))
  local f2 = assert(loadstring(dumped))
  assert(f2() == "H1:H2:10:20", "adjacent MULTRES chains corrupted by string.dump()")

  local src2 = "return 77, 88"
  local function join3(a, b, c) return a .. ":" .. tostring(b) .. ":" .. tostring(c) end
  assert(join3("HDR", assert(loadstring(src2))()) == "HDR:77:88")
end

-- 19. PR-3/PR-4: Bytecode builtins (LJLIB_LUA) must behave as Lua 5.1 C functions
do
  local builtins = {
    { "string.len", string.len },
    { "math.deg", math.deg },
    { "math.rad", math.rad },
    { "table.foreach", table.foreach },
    { "table.foreachi", table.foreachi },
    { "table.getn", table.getn },
    { "table.remove", table.remove },
  }
  if table.move then
    builtins[#builtins + 1] = { "table.move", table.move }
  end
  for _, b in ipairs(builtins) do
    local name, fn = b[1], b[2]
    local info = debug.getinfo(fn, "SlufL")
    assert(info.what == "C", name .. " what=" .. tostring(info.what))
    assert(info.source == "=[C]", name .. " source=" .. tostring(info.source))
    assert(info.short_src == "[C]", name .. " short_src=" .. tostring(info.short_src))
    assert(info.linedefined == -1, name .. " linedefined=" .. tostring(info.linedefined))
    assert(info.lastlinedefined == -1, name .. " lastlinedefined=" .. tostring(info.lastlinedefined))
    assert(info.currentline == -1, name .. " currentline=" .. tostring(info.currentline))
    assert(info.nups == 0, name .. " nups=" .. tostring(info.nups))
    assert(info.activelines == nil, name .. " activelines should be nil")
    assert(info.func == fn)

    local ok_d = pcall(string.dump, fn)
    assert(not ok_d, name .. " should not be dumpable via string.dump")

    local ok_s = pcall(setfenv, fn, {})
    assert(not ok_s, name .. " should reject setfenv")
    assert(getfenv(fn) == getfenv(0), name .. " getfenv mismatch")
  end

  -- Active frame introspection and traceback inside table.foreach
  local caller_info, tb_str
  table.foreach({ 1 }, function()
    caller_info = debug.getinfo(2, "Sl")
    tb_str = debug.traceback("CHK")
  end)
  assert(caller_info.what == "C" and caller_info.source == "=[C]" and
         caller_info.short_src == "[C]" and caller_info.linedefined == -1 and
         caller_info.lastlinedefined == -1 and caller_info.currentline == -1)
  assert(not string.find(tb_str, "[builtin:", 1, true), "traceback leaked builtin: " .. tb_str)
  assert(string.find(tb_str, "[C]: in function 'foreach'", 1, true), "bad traceback: " .. tb_str)

  -- Anonymous table.foreach traceback must not OOB-read fn->c.f or emit [builtin#] / at 0x
  local anon_tb
  pcall(table.foreach, { 1 }, function()
    anon_tb = debug.traceback("ANON")
  end)
  assert(string.find(anon_tb, "\n\t[C]: ?\n\t[C]: in function 'pcall'", 1, true),
         "bad anonymous builtin traceback: " .. anon_tb)
  assert(not string.find(anon_tb, " at 0x", 1, true), "traceback leaked pointer: " .. anon_tb)
  assert(not string.find(anon_tb, "[builtin", 1, true), "traceback leaked builtin: " .. anon_tb)

  -- Line hooks must NOT fire duplicate line events after returning from LJLIB_LUA builtins
  local seen_lines = {}
  local function noop_cb() return nil end
  debug.sethook(function(ev, ln)
    if ev == "line" then seen_lines[#seen_lines + 1] = ln end
  end, "l")
  local _la = string.len("abc") + string.len("def")
  local _lb = math.deg(1) + math.rad(2)
  local _lc = table.foreach({ 1 }, noop_cb); local _lc2 = 1
  local _ld, _ldv = pcall(string.len, "xyz"); local _ld2 = _ldv + 1
  debug.sethook()
  assert(_la == 6 and _lb > 0 and _lc == nil and _lc2 == 1 and _ld and _ld2 == 4)
  -- Verify no adjacent duplicate line numbers were emitted on the builtin lines
  for idx = 2, #seen_lines do
    assert(seen_lines[idx] ~= seen_lines[idx - 1],
           "duplicate line hook emitted for line " .. tostring(seen_lines[idx]))
  end

  -- Call hook on LJLIB_LUA builtin with omitted optional arg (table.remove(t)) must not
  -- pad an extra nil local before the PUC-Rio Lua 5.1 hook table slot
  local tr_slots = {}
  local tr_hook
  tr_hook = function()
    local inf = debug.getinfo(2, "f")
    if inf and inf.func == table.remove then
      local n1, v1 = debug.getlocal(2, 1)
      local n2, v2 = debug.getlocal(2, 2)
      local n3, v3 = debug.getlocal(2, 3)
      tr_slots[#tr_slots + 1] = { n1, type(v1), n2, type(v2), n3, type(v3) }
    end
  end
  debug.sethook(tr_hook, "c")
  table.remove({ 10, 20 })
  table.remove({ 10, 20 }, 1)
  debug.sethook()
  assert(#tr_slots == 2)
  -- 1-arg call: slot 1 = t (table), slot 2 = hook_table (table), slot 3 = nil
  assert(tr_slots[1][1] == "(*temporary)" and tr_slots[1][2] == "table" and
         tr_slots[1][3] == "(*temporary)" and tr_slots[1][4] == "table" and
         tr_slots[1][5] == nil)
  -- 2-arg call: slot 1 = t (table), slot 2 = pos (number), slot 3 = hook_table (table)
  assert(tr_slots[2][1] == "(*temporary)" and tr_slots[2][2] == "table" and
         tr_slots[2][3] == "(*temporary)" and tr_slots[2][4] == "number" and
         tr_slots[2][5] == "(*temporary)" and tr_slots[2][6] == "table")

  -- Debug hooks ("crl") must report C frame and never emit line=0 inside builtins
  local bad_line_in_builtin = false
  local saw_len_call, saw_len_ret = false, false
  local function exercise_builtins()
    local a = string.len("abcd")
    local b = math.deg(1)
    local t = { 1, 2 }
    table.remove(t)
    return a + math.floor(b) + #t
  end
  debug.sethook(function(ev, line)
    local i = debug.getinfo(2, "nSl")
    if i and i.name == "len" then
      if ev == "line" then bad_line_in_builtin = true end
      assert(i.what == "C" and i.short_src == "[C]" and i.currentline == -1)
      if ev == "call" then saw_len_call = true end
      if ev == "return" then saw_len_ret = true end
    end
    if ev == "line" and line == 0 then bad_line_in_builtin = true end
  end, "crl")
  local ex_res = exercise_builtins()
  debug.sethook()
  assert(ex_res == 62)
  assert(not bad_line_in_builtin, "bogus line hook inside builtin")
  assert(saw_len_call and saw_len_ret, "missing call/return hook for string.len")

  -- Count hook must not fire inside builtins and must not wrap hookcount
  local count_hits = 0
  local count_in_builtin = false
  debug.sethook(function()
    count_hits = count_hits + 1
    local i = debug.getinfo(2, "S")
    if i and i.what == "C" then count_in_builtin = true end
  end, "", 1)
  local s_acc = 0
  for k = 1, 10 do s_acc = s_acc + string.len("xyz") + math.floor(math.deg(0)) end
  debug.sethook()
  assert(s_acc == 30)
  assert(not count_in_builtin, "count hook fired inside C/builtin frame")
  assert(count_hits >= 10, "count hook stopped firing after builtin")
end

-- 20. PR-3: debug.getupvalue / debug.setupvalue must return nothing for C functions (Lua 5.1)
do
  local cfuncs = {
    print, math.random, math.randomseed, pairs, ipairs, type, newproxy,
    string.len, table.remove, pcall, loadstring, debug.getinfo,
  }
  for _, fn in ipairs(cfuncs) do
    assert(select("#", debug.getupvalue(fn, 1)) == 0)
    assert(select("#", debug.setupvalue(fn, 1, "nope")) == 0)
  end
  -- Ensure C upvalues were not corrupted
  assert(type(math.random()) == "number")
  assert(type(42) == "number")
  -- Lua closures still work normally
  local x = 10
  local function cl() return x end
  local n, v = debug.getupvalue(cl, 1)
  assert(n == "x" and v == 10)
  assert(debug.setupvalue(cl, 1, 99) == "x")
  assert(cl() == 99)
end

-- 21. PR-3: PUC-Rio Lua 5.1 hookf hook-table stack slot & per-thread gethook/sethook
do
  local seen_arg1, seen_tbl_ok, seen_slot3_nil = nil, false, false
  local hook_fn
  hook_fn = function()
    local inf = debug.getinfo(2, "f")
    if inf and inf.func == loadstring then
      local n1, v1 = debug.getlocal(2, 1)
      seen_arg1 = (n1 == "(*temporary)" and v1 == "return 12345")
      assert(debug.setlocal(2, 1, "return 54321") == "(*temporary)")
      local n2, v2 = debug.getlocal(2, 2)
      if n2 == "(*temporary)" and type(v2) == "table" then
        for k, v in pairs(v2) do
          if type(k) == "userdata" and v == hook_fn then
            seen_tbl_ok = true
          end
        end
      end
      local n3 = debug.getlocal(2, 3)
      seen_slot3_nil = (n3 == nil)
    end
  end
  debug.sethook(hook_fn, "c")
  local ok_ls, fn_ls = pcall(loadstring, "return 12345")
  debug.sethook()
  assert(ok_ls and type(fn_ls) == "function")
  assert(fn_ls() == 54321, "debug.setlocal in call hook did not modify loadstring arg")
  assert(seen_arg1, "debug.getlocal(2, 1) mismatch")
  assert(seen_tbl_ok, "debug.getlocal(2, 2) missing PUC-Rio Lua 5.1 hook table entry")
  assert(seen_slot3_nil, "debug.getlocal(2, 3) should be nil")

  -- Per-thread gethook/sethook isolation (masks, empty mask, counts, and negative counts)
  local co = coroutine.create(function()
    local x = 1
    x = x + 1
    coroutine.yield(x)
    local s = 0
    for i = 1, 20 do s = s + i end
    return s
  end)
  local main_evs, co_evs = {}, {}
  local main_hook = function(ev) main_evs[ev] = (main_evs[ev] or 0) + 1 end
  local co_hook = function(ev) co_evs[ev] = (co_evs[ev] or 0) + 1 end
  debug.sethook(main_hook, "c")
  local f_m, m_m, c_m = debug.gethook()
  assert(f_m == main_hook and m_m == "c" and c_m == 0)
  local f_co, m_co, c_co = debug.gethook(co)
  assert(f_co == nil and m_co == "" and c_co == 0)
  -- Setting an empty mask on co must NOT kill main's active hook
  debug.sethook(co, co_hook, "")
  main_evs = {}
  local function ping() local a = 1; local b = 2; return a + b end
  ping()
  assert((main_evs.call or 0) > 0, "setting empty mask on co killed main hook")
  local f_m2, m_m2, c_m2 = debug.gethook()
  assert(f_m2 == main_hook and m_m2 == "c" and c_m2 == 0)
  -- Setting a different mask ("l") on co must NOT clobber main's "c" mask or leak line events
  debug.sethook(co, co_hook, "l")
  main_evs, co_evs = {}, {}
  local fm3, mm3, cm3 = debug.gethook()
  local fc3, mc3, cc3 = debug.gethook(co)
  assert(fm3 == main_hook and mm3 == "c" and cm3 == 0)
  assert(fc3 == co_hook and mc3 == "l" and cc3 == 0)
  ping()
  local ok_r1, v_r1 = coroutine.resume(co)
  assert(ok_r1 and v_r1 == 2)
  assert((main_evs.call or 0) > 0 and (main_evs.line or 0) == 0,
         "main hook contaminated by co line mask")
  assert((co_evs.call or 0) == 0 and (co_evs.line or 0) > 0,
         "co hook contaminated by main call mask")
  -- Clearing co's hook must preserve main's "c" hook and mask
  debug.sethook(co)
  local fm4, mm4, cm4 = debug.gethook()
  assert(fm4 == main_hook and mm4 == "c" and cm4 == 0)
  main_evs = {}
  ping()
  assert((main_evs.call or 0) > 0 and (main_evs.line or 0) == 0,
         "clearing co hook broke main hook")
  -- Concurrent differing count hooks on main (5) and co (2)
  local m_cnt, c_cnt = 0, 0
  debug.sethook(function() m_cnt = m_cnt + 1 end, "", 5)
  debug.sethook(co, function() c_cnt = c_cnt + 1 end, "", 2)
  local _, _, mc5 = debug.gethook()
  local _, _, cc5 = debug.gethook(co)
  assert(mc5 == 5 and cc5 == 2)
  local acc_m = 0
  for i = 1, 20 do acc_m = acc_m + i end
  local ok_r2, v_r2 = coroutine.resume(co)
  assert(ok_r2 and v_r2 == 210 and acc_m == 210)
  assert(m_cnt > 0 and c_cnt > 0)
  debug.sethook(co)
  -- Negative count preservation
  debug.sethook(main_hook, "c", -5)
  local fn_neg, mn_neg, cn_neg = debug.gethook()
  assert(fn_neg == main_hook and mn_neg == "c" and cn_neg == -5)
  debug.sethook(main_hook, "", -7)
  local fn_neg2, mn_neg2, cn_neg2 = debug.gethook()
  assert(fn_neg2 == main_hook and mn_neg2 == "" and cn_neg2 == -7)
  debug.sethook()
  assert(debug.gethook() == nil)
end

-- 23. Lua 5.1 parity: string.format %s / %q reject non-string/non-number (no __tostring coercion)
do
  local mt = setmetatable({}, { __tostring = function() return "FROM_MT" end })
  local ud = newproxy(false)
  local ud_mt = newproxy(true)
  getmetatable(ud_mt).__tostring = function() return "FROM_UD" end
  local bad_vals = {
    { {}, "table" },
    { mt, "table" },
    { true, "boolean" },
    { false, "boolean" },
    { function() end, "function" },
    { coroutine.create(function() end), "thread" },
    { ud, "userdata" },
    { ud_mt, "userdata" },
  }
  for _, spec in ipairs({ "%s", "%10s", "%q" }) do
    for _, bv in ipairs(bad_vals) do
      local ok, err = pcall(string.format, spec, bv[1])
      assert(not ok and type(err) == "string" and err:find("string expected, got " .. bv[2], 1, true),
             "expected Lua 5.1 error for " .. spec .. " with " .. bv[2] .. ", got: " .. tostring(ok) .. " " .. tostring(err))
    end
    local ok_nil, err_nil = pcall(string.format, spec, nil)
    assert(not ok_nil and err_nil:find("string expected, got nil", 1, true),
           "expected string expected, got nil for " .. spec .. ", got: " .. tostring(err_nil))
    local ok_miss = pcall(string.format, spec)
    assert(not ok_miss, "expected error for missing arg with " .. spec)
  end
  -- Strings and numbers must still coerce identically to Lua 5.1
  assert(string.format("%s|%10s|%q|%q", "hi", 42, "a\"b", 7) == "hi|        42|\"a\\\"b\"|\"7\"")

  -- Hot JIT loops warming up %s, %10s, %q, and multi-arg format then side-exiting on numbers/non-strings
  local function fmt_wrap(x) return string.format("val=%s", x) end
  local function fmt_qwrap(x) return string.format("q=%q", x) end
  local function fmt_wwrap(x) return string.format("w=%10s", x) end
  local function fmt_2(a, b) return string.format("%s|%s", a, b) end
  for i = 1, 120 do
    assert(fmt_wrap("ok") == "val=ok")
    assert(fmt_qwrap("a\"b") == "q=\"a\\\"b\"")
    assert(fmt_wwrap("hi") == "w=        hi")
    assert(fmt_2("a", "b") == "a|b")
  end
  assert(fmt_wrap(99) == "val=99")
  assert(fmt_qwrap(7) == "q=\"7\"")
  assert(fmt_wwrap(42) == "w=        42")
  assert(fmt_2(1, "b") == "1|b" and fmt_2("a", 2) == "a|2")
  for _, fn in ipairs({ fmt_wrap, fmt_qwrap, fmt_wwrap }) do
    for _, bv in ipairs({ { {}, "table" }, { mt, "table" }, { ud_mt, "userdata" }, { true, "boolean" } }) do
      local ok_j, err_j = pcall(fn, bv[1])
      assert(not ok_j and err_j:find("string expected, got " .. bv[2], 1, true))
    end
    local ok_jn, err_jn = pcall(fn, nil)
    assert(not ok_jn and err_jn:find("string expected, got nil", 1, true))
  end
  local ok_j2, err_j2 = pcall(fmt_2, "ok", {})
  assert(not ok_j2 and err_j2:find("#3", 1, true) and err_j2:find("string expected, got table", 1, true))
end

-- 24. Lua 5.1 parity: #t and unpack(t) on array-constructed { f() } / { ... } with nil holes
do
  local function f0() end
  local function f1() return "z" end
  local function f3() return true, nil, "handoff" end
  local function f5() return true, nil, nil, nil, "end" end
  local function fnil() return true, nil, nil end
  local function f20()
    return 1, nil, 3, nil, 5, nil, 7, nil, 9, nil, 11, nil, 13, nil, 15, nil, 17, nil, 19, "twenty"
  end
  local function fvar(...) return { ... } end
  local function fvar_mix(...) return { true, nil, "a", ... } end

  -- Exercise both interpreter and JIT-compiled hot loops (including colocated array separation & hash keys)
  for iter = 1, 200 do
    local t1 = { f3() }
    local a, b, c = unpack(t1)
    assert(#t1 == 3 and a == true and b == nil and c == "handoff",
           "iter=" .. iter .. " #t1=" .. #t1)

    local t2 = { f5() }
    assert(#t2 == 5 and t2[1] == true and t2[5] == "end")

    local t3 = { f0() }
    assert(#t3 == 0)

    local t4 = { true, nil, "handoff", f0() }
    assert(#t4 == 3)

    local t5 = { fnil() }
    assert(#t5 == 1)

    local t6 = { a = 1, b = 2, f3() }
    assert(#t6 == 3 and t6.a == 1 and t6.b == 2 and t6[3] == "handoff")

    local t7 = { [3] = "old", f3() }
    assert(#t7 == 3 and t7[3] == "handoff")

    local t7b = { [2] = "old", f3() }
    assert(#t7b == 3 and t7b[1] == true and t7b[2] == nil and t7b[3] == "handoff")

    local t8 = { [5] = true, f3() }
    assert(#t8 == 3 and t8[5] == true)

    local t9 = { [4] = true, f3() }
    assert(#t9 == 4 and t9[4] == true)

    local t10 = { [3] = "old", f1() }
    assert(#t10 == 1 and t10[1] == "z" and t10[3] == "old")

    local t11 = { "p", "q", f20() }
    assert(#t11 == 22 and t11[1] == "p" and t11[2] == "q" and t11[3] == 1 and t11[4] == nil and t11[22] == "twenty")

    local t12 = fvar(true, nil, "handoff")
    assert(#t12 == 3 and t12[3] == "handoff")

    local t13 = fvar_mix()
    assert(#t13 == 3 and t13[3] == "a")

    local t14 = fvar_mix(nil, "tail")
    assert(#t14 == 5 and t14[5] == "tail")

    local t15 = { 1, 2, 3, 4, 5, 6, 7, nil, 9, f0() }
    assert(#t15 == 9)

    local t16 = { 1, 2, 3, 4, 5, 6, 7, nil, 9, f3() }
    assert(#t16 == 12)
  end

  -- Side traces starting inside f() before BC_TSETM (SLOAD table, hash+TSETM, colocated separation, 3->0 ret)
  local function f_side1(i)
    if i > 80 then return true, nil, "handoff" else return "short" end
  end
  local function f_side2(i)
    if i > 80 then
      return 1, nil, 3, nil, 5, nil, 7, nil, 9, nil, 11, nil, 13, nil, 15, nil, 17, "eighteen"
    else
      return "x"
    end
  end
  local function f_side3(i)
    if i > 80 then return else return true, nil, "handoff" end
  end
  for i = 1, 200 do
    local s1 = { a = i, [2] = "old", f_side1(i) }
    assert(s1.a == i)
    if i > 80 then
      assert(#s1 == 3 and s1[1] == true and s1[2] == nil and s1[3] == "handoff")
    else
      assert(#s1 == 2 and s1[1] == "short" and s1[2] == "old")
    end

    local s2 = { "p", nil, "q", f_side2(i) }
    if i > 80 then
      assert(#s2 == 21 and s2[1] == "p" and s2[2] == nil and s2[3] == "q" and s2[4] == 1 and s2[5] == nil and s2[21] == "eighteen")
    else
      assert(#s2 == 4 and s2[1] == "p" and s2[2] == nil and s2[3] == "q" and s2[4] == "x")
    end

    local s3 = { true, nil, "pre", f_side3(i) }
    if i > 80 then
      assert(#s3 == 3 and s3[1] == true and s3[2] == nil and s3[3] == "pre" and s3[4] == nil)
    else
      assert(#s3 == 6 and s3[1] == true and s3[2] == nil and s3[3] == "pre" and s3[4] == true and s3[5] == nil and s3[6] == "handoff")
    end
  end

  -- Aggressive GC stress: BLACK table before BC_TSETM storing freshly allocated white objects
  collectgarbage("setpause", 0)
  collectgarbage("setstepmul", 1000)
  local keep = {}
  local function f_gc(i)
    local a = { v = i }
    local b = { v = i + 1, s = "hello_" .. i }
    if i % 7 == 0 then collectgarbage("step", 20) end
    return a, nil, b, "tail_" .. i
  end
  for i = 1, 200 do
    keep[i] = { k = "k_" .. i, [2] = { old = i }, f_gc(i) }
  end
  collectgarbage("collect")
  for i = 1, 200 do
    local kt = keep[i]
    assert(#kt == 4 and kt.k == "k_" .. i and kt[1].v == i and kt[2] == nil
           and kt[3].v == i + 1 and kt[3].s == "hello_" .. i and kt[4] == "tail_" .. i)
  end
  collectgarbage("setpause", 200)
  collectgarbage("setstepmul", 200)

  -- >50 fixed elements + multret (Lua 5.1 OP_SETLIST batch boundary)
  local t50 = {
    1,2,3,4,5,6,7,8,9,10, 11,12,13,14,15,16,17,18,19,20,
    21,22,23,24,25,26,27,28,29,30, 31,32,33,34,35,36,37,38,39,40,
    41,42,43,44,45,46,47,48,49,50, f3()
  }
  assert(#t50 == 53 and t50[51] == true and t50[52] == nil and t50[53] == "handoff")

  -- >256 fixed elements + multret (BC_TSETV -> BC_TSETM path) + string.dump round-trip
  local parts260 = { "return function()\n  local function g3() return true, nil, \"handoff\" end\n  local t = {" }
  for i = 1, 260 do
    parts260[#parts260 + 1] = (i == 259) and "nil," or (tostring(i) .. ",")
  end
  parts260[#parts260 + 1] = "g3()}\n  return #t, t[1], t[258], t[259], t[260], t[261], t[262], t[263]\nend"
  local fn260 = assert(loadstring(table.concat(parts260)))()
  for _, fn in ipairs({ fn260, assert(loadstring(string.dump(fn260))) }) do
    local n, a1, a258, a259, a260, a261, a262, a263 = fn()
    assert(n == 263 and a1 == 1 and a258 == 258 and a259 == nil and a260 == 260
           and a261 == true and a262 == nil and a263 == "handoff")
  end
end

-- =========================================================================
-- Stage A JIT Regression Tests: BC_FNEW, BC_UCLO, PROTO_CHILD tailcall/RETM,
-- BC_VARG MULTRES at framedepth==0, and string.gsub 1-byte fast path
-- =========================================================================
do
  -- 1. BC_FNEW: zero, parent, and immutable local upvalues in hot loops
  local parent_uv = 100
  local fns_zero, fns_local, fns_mixed = {}, {}, {}
  for i = 1, 200 do
    local a = i * 2
    local b = "s" .. i
    fns_zero[i] = function() return 42 end
    fns_local[i] = function() return a, b end
    fns_mixed[i] = function(k) return parent_uv + a + k end
  end
  for i = 1, 200 do
    assert(fns_zero[i]() == 42)
    local ra, rb = fns_local[i]()
    assert(ra == i * 2 and rb == "s" .. i)
    assert(fns_mixed[i](3) == 100 + i * 2 + 3)
  end

  -- 2. BC_FNEW stored into table / passed through dynamic slot & called on-trace
  -- (Exercises rec_upvalue preclosed detection & non-constification)
  local holder = {}
  local sum_tbl = 0
  for i = 1, 200 do
    local x = i * 3
    holder[(i % 4) + 1] = function() return x end
    local f = holder[(i % 4) + 1]
    sum_tbl = sum_tbl + f()
  end
  assert(sum_tbl == 3 * 200 * 201 / 2)

  -- 2b. Nested outer -> mid -> inner closures capturing preclosed local upvalue
  -- (inner captures x as a parent upvalue, NOT PROTO_UV_PRECLOSE, must still emit UREFC)
  local nested_sum = 0
  for i = 1, 200 do
    local x = i * 5
    local function mid()
      local function inner()
        return x
      end
      return inner()
    end
    nested_sum = nested_sum + mid()
  end
  assert(nested_sum == 5 * 200 * 201 / 2)

  -- 2c. Pre-existing open upvalue on immutable local BEFORE loop + closure inside loop
  local function pre_open_loop(val)
    local pre = function() return val end
    local tbl = {}
    local s = 0
    for i = 1, 200 do
      tbl[1] = function() return val + i end
      s = s + tbl[1]()
    end
    return pre(), s
  end
  local pv, ps = pre_open_loop(10)
  assert(pv == 10 and ps == 200 * 10 + 200 * 201 / 2)

  -- 3. local function f() self-recursion & nested capture (VSTACK_SELF_FN)
  local rec_sum = 0
  for i = 1, 200 do
    local base = i
    local function fact_add(n)
      if n <= 0 then return base end
      return n + fact_add(n - 1)
    end
    local function outer_self()
      return function() return outer_self end
    end
    rec_sum = rec_sum + fact_add(4)
    assert(outer_self()() == outer_self)
  end
  assert(rec_sum == 200 * 10 + 200 * 201 / 2)

  -- 4. for-loop closures: immutable loop var vs mutated loop var vs generic for
  local for_imm = {}
  for i = 1, 150 do
    for_imm[i] = function() return i end
  end
  for i = 1, 150 do assert(for_imm[i]() == i) end

  local for_mut = {}
  for i = 1, 150 do
    local v = i
    for_mut[i] = function() return v end
    v = v + 1000
  end
  for i = 1, 150 do assert(for_mut[i]() == i + 1000) end

  local gsrc = { a = 10, b = 20, c = 30, d = 40 }
  for iter = 1, 100 do
    local gres = {}
    for k, v in pairs(gsrc) do
      gres[k] = function() return k, v + iter end
    end
    for k, v in pairs(gsrc) do
      local rk, rv = gres[k]()
      assert(rk == k and rv == v + iter)
    end
  end

  -- 5. BC_UCLO / rec_guard_no_openuv boundary: active open upvalue at ra / ra+1 / below ra
  local function test_uclo_boundary()
    local outer_mut = 0
    local outer_get = function() return outer_mut end
    local captured = {}
    local function inner(i)
      -- Slot 0 (i) is below inner block locals; slot 1 (m0) and slot 2 (m1) are in inner block
      local dummy = 0
      if i > 120 then
        local m0 = i * 10
        local m1 = i * 100
        captured[#captured + 1] = function()
          m0 = m0 + 1
          m1 = m1 + 2
          return m0, m1
        end
        m0 = m0 + 5
        m1 = m1 + 6
      else
        local imm = i * 7
        dummy = (function() return imm end)()
      end
      return dummy
    end
    local dsum = 0
    for i = 1, 200 do
      outer_mut = i
      dsum = dsum + inner(i)
    end
    assert(outer_get() == 200)
    assert(dsum == 7 * 120 * 121 / 2)
    assert(#captured == 80)
    for idx = 1, 80 do
      local i = 120 + idx
      local a, b = captured[idx]()
      assert(a == i * 10 + 6 and b == i * 100 + 8)
      local a2, b2 = captured[idx]()
      assert(a2 == i * 10 + 7 and b2 == i * 100 + 10)
    end
  end
  test_uclo_boundary()

  -- 6. PROTO_CHILD tailcalls and BC_RETM (with and without open upvalues)
  local function tail_target(x, y) return x + y, x - y end
  local function proto_child_tc(i, capture_mut)
    local a = i
    if capture_mut then
      local mut = i * 2
      local f = function() return mut end
      mut = mut + 1
      return f, tail_target(a, 1)
    end
    local cb = function() return a end
    return tail_target(cb(), 5)
  end
  for i = 1, 200 do
    if i <= 150 then
      local s, d = proto_child_tc(i, false)
      assert(s == i + 5 and d == i - 5)
    else
      local f, s, d = proto_child_tc(i, true)
      assert(f() == i * 2 + 1 and s == i + 1 and d == i - 1)
    end
  end

  -- 7. BC_VARG MULTRES at framedepth == 0 (0, <numparams, 1, 3, nil holes, mixed types)
  local function pack_varg(a, b, ...)
    local function collect(...) return select("#", ...), { ... } end
    return a, b, collect(...)
  end
  -- Also test direct loop inside vararg function (framedepth == 0 root trace!)
  local function loop_varg_multres(n, ...)
    local function sink(...)
      local c = select("#", ...)
      local s = c
      if c >= 1 and type(select(1, ...)) == "number" then s = s + select(1, ...) end
      if c >= 3 and type(select(3, ...)) == "number" then s = s + select(3, ...) end
      return s
    end
    local acc = 0
    for i = 1, n do
      acc = acc + sink(...)
    end
    return acc
  end
  assert(loop_varg_multres(150) == 0)
  assert(loop_varg_multres(150, 10) == 150 * 11)
  assert(loop_varg_multres(150, 10, nil, 20) == 150 * 33)
  assert(loop_varg_multres(150, "str", nil, 5, true, {}) == 150 * 10)
  for i = 1, 150 do
    local a, b, cnt, t = pack_varg(1)
    assert(a == 1 and b == nil and cnt == 0 and #t == 0)
    local a2, b2, cnt2, t2 = pack_varg(1, 2, 10, nil, "z")
    assert(a2 == 1 and b2 == 2 and cnt2 == 3 and t2[1] == 10 and t2[2] == nil and t2[3] == "z")
  end

  -- 8. GC stress inside rec_fnew loops (verifies IR_OBAR & as->gcsteps on preclosed upvalues)
  collectgarbage("setpause", 0)
  collectgarbage("setstepmul", 1000)
  local gc_fns = {}
  for i = 1, 400 do
    local tab = { v = i, tag = "tag_" .. i }
    local str = "str_" .. i
    gc_fns[i] = function() return tab.v, tab.tag, str end
    if i % 13 == 0 then collectgarbage("step", 10) end
  end
  collectgarbage("collect")
  for i = 1, 400 do
    local v, tag, s = gc_fns[i]()
    assert(v == i and tag == "tag_" .. i and s == "str_" .. i)
  end
  collectgarbage("setpause", 200)
  collectgarbage("setstepmul", 200)

  -- 9. string.gsub 1-byte literal fast path edge cases
  for i = 1, 150 do
    -- Zero matches (including invalid %2 repl which must not error on 0 matches, and number arg1)
    local r, n = string.gsub("hello world", "z", "X")
    assert(r == "hello world" and n == 0)
    r, n = string.gsub("hello", "z", "%2")
    assert(r == "hello" and n == 0)
    r, n = string.gsub(12345, "9", "X")
    assert(type(r) == "string" and r == "12345" and n == 0)
    r, n = string.gsub("aaa", "a", "b", 0)
    assert(r == "aaa" and n == 0)
    r, n = string.gsub("aaa", "a", "b", -5)
    assert(r == "aaa" and n == 0)
    r, n = string.gsub("", "a", "b")
    assert(r == "" and n == 0)

    -- 1-byte literal & escaped punctuation with plain string/number/empty replacement
    r, n = string.gsub('a\\b"c\nd', "\\", "\\\\")
    assert(r == 'a\\\\b"c\nd' and n == 1)
    r, n = string.gsub("1.2.3.4", "%.", "-", 2)
    assert(r == "1-2-3.4" and n == 2)
    r, n = string.gsub("a%b%c", "%%", "")
    assert(r == "abc" and n == 2)
    r, n = string.gsub("a+b+c", "%+", 9)
    assert(r == "a9b9c" and n == 2)

    -- Replacement containing % captures must NOT skip capture expansion
    r, n = string.gsub("abc", "b", "[%0][%%]")
    assert(r == "a[b][%]c" and n == 1)

    -- NUL bytes in source and pattern
    r, n = string.gsub("a\0b\0a", "a", "X")
    assert(r == "X\0b\0X" and n == 2)
    r, n = string.gsub("a\0b", "\0", "!")
    assert(r == "!a!\0!b!" and n == 4) -- Lua 5.1: "\0" acts as empty pattern ""
    r, n = string.gsub("a\0b", "%z", "!")
    assert(r == "a!b" and n == 1)

    -- Table and function replacements with 1-byte literal pattern
    r, n = string.gsub("ababa", "a", { a = "A" })
    assert(r == "AbAbA" and n == 3)
    r, n = string.gsub("ababa", "z", function() error("should not run") end)
    assert(r == "ababa" and n == 0)
    r, n = string.gsub("ababa", "a", function(m) return m:upper() end, 2)
    assert(r == "AbAba" and n == 2)

    -- Magic single chars must NOT use literal fast path
    r, n = string.gsub("abc", ".", "x")
    assert(r == "xxx" and n == 3)
    r, n = string.gsub("abc", "^", ">")
    assert(r == ">abc" and n == 1)
    r, n = string.gsub("abc", "$", "<")
    assert(r == "abc<" and n == 1)
  end

  -- 9. Regression: stale TREF_FRAME gap clear on .luac high scratch regs + child upvals
  do
    local t = {}
    for i = 1, 2000 do
      t[i] = string.format("%d", i)
      if i % 100 == 0 then t[i] = "x" end
    end
    do
      local a0, a1, a2, a3, a4, a5, a6, a7 = 1, 2, 3, 4, 5, 6, 7, 8
      local f = function() return a0, a1, a2, a3, a4, a5, a6, a7 end
      local r0, _, _, _, _, _, _, r7 = f()
      assert(r0 == 1 and r7 == 8)
    end
    assert(t[100] == "x" and t[101] == "101")
  end

  -- 10. Regression: string.dump(fn, true) preserves fixed prefix of { "A", f() } on .luac protos
  do
    _G.__sj_tsetm_prefix_h = function() return nil, "B", nil, "D", nil end
    local function fn()
      local t = { "A", _G.__sj_tsetm_prefix_h() }
      return #t, t[1], t[2], t[3], t[4], t[5]
    end
    local function check_fn(f)
      local n, v1, v2, v3, v4, v5 = f()
      assert(n == 3 and v1 == "A" and v2 == nil and v3 == "B" and v4 == nil and v5 == "D")
    end
    check_fn(fn)
    check_fn(assert(loadstring(string.dump(fn, false))))
    check_fn(assert(loadstring(string.dump(fn, true))))
    _G.__sj_tsetm_prefix_h = nil
  end

  -- 11. Regression: debug.setupvalue invalidates JIT-constified immutable upvalue (UpvalueHacker parity)
  do
    local x = 10
    local function f() return x end
    local function run(n)
      local s = 0
      for i = 1, n do s = s + f() end
      return s
    end
    assert(run(200) == 2000)
    debug.setupvalue(f, 1, 99)
    assert(run(200) == 19800, "debug.setupvalue returned stale constified upvalue")
    -- Also test on rec_fnew preclosed closure created in hot loop
    local fns = {}
    for i = 1, 200 do
      local y = i
      fns[i] = function() return y end
    end
    local target_fn = fns[150]
    local function run2(n)
      local s = 0
      for i = 1, n do s = s + target_fn() end
      return s
    end
    assert(run2(200) == 30000)
    debug.setupvalue(target_fn, 1, 777)
    assert(run2(200) == 155400, "debug.setupvalue on rec_fnew closure returned stale value")
  end

  -- 12. STARVEJIT-3Z: Zero-overhead jump-island relaxation (> +-32767 jumps)
  do
    local has_goto = (loadstring("::a:: goto b ::b::") ~= nil)
    local function rep_add(n)
      return string.rep("x=x+1;", n)
    end
    local function check_all_modes(src, verifier, label)
      local fn, err = loadstring(src, "=" .. label)
      assert(fn, label .. " compile failed: " .. tostring(err))
      verifier(fn, label .. " [src]")
      local dumped = assert(string.dump(fn), label .. " string.dump failed")
      local fn_rt = assert(loadstring(dumped, "=" .. label .. "_rt"))
      verifier(fn_rt, label .. " [dump]")
      local dumped_s = assert(string.dump(fn, true), label .. " string.dump(strip) failed")
      local fn_rts = assert(loadstring(dumped_s, "=" .. label .. "_rts"))
      verifier(fn_rts, label .. " [strip]")
    end

    -- 12a. Exact jump-distance boundaries: 32766, 32767, 32768, 32769, 50000, 100000
    for _, n in ipairs({32766, 32767, 32768, 32769, 50000, 100000}) do
      local src = "local c = ...; local x = 0; if c then " .. rep_add(n) .. " end; return x"
      local fn = assert(loadstring(src, "=bound_" .. n))
      assert(fn(false) == 0, "3Z bound false failed at " .. n)
      assert(fn(true) == n, "3Z bound true failed at " .. n)
      if n == 32768 or n == 50000 then
        local fn2 = assert(loadstring(assert(string.dump(fn))))
        assert(fn2(false) == 0 and fn2(true) == n, "3Z bound dump failed at " .. n)
      end
    end

    -- 12b. Multi-branch if / elseif / else chain (wide jmp_append)
    do
      local src = table.concat({
        "local c = ...; local x = 0",
        "if c == 1 then x = 100",
        "elseif c == 2 then " .. rep_add(35000),
        "elseif c == 3 then " .. rep_add(35000) .. " x = x + 7",
        "else x = -1 end",
        "return x",
      }, "\n")
      check_all_modes(src, function(fn, tag)
        assert(fn(1) == 100 and fn(2) == 35000 and fn(3) == 35007 and fn(9) == -1, tag)
      end, "3z_if_elseif")
    end

    -- 12c. Wide while & repeat..until (preceding loop before BC_LOOP + hotcount + upvals)
    do
      local src = table.concat({
        "local n, heavy = ...",
        "local pre = 0; while pre < 5 do pre = pre + 1 end",
        "local x, it = 0, 0",
        "while it < n do",
        "  it = it + 1",
        "  if heavy then " .. rep_add(35000) .. " end",
        "  x = x + 1",
        "end",
        "return pre, it, x",
      }, "\n")
      check_all_modes(src, function(fn, tag)
        local p, it, x = fn(0, false); assert(p == 5 and it == 0 and x == 0, tag)
        p, it, x = fn(2, true); assert(p == 5 and it == 2 and x == 70002, tag)
        p, it, x = fn(80, false); assert(p == 5 and it == 80 and x == 80, tag)
      end, "3z_wide_while")

      local src_rep = table.concat({
        "local n, heavy = ...",
        "local pre = 0; while pre < 3 do pre = pre + 1 end",
        "local x, it = 0, 0; local fns = {}",
        "repeat",
        "  it = it + 1; local cap = it * 10",
        "  fns[it] = function() return cap end",
        "  if heavy then " .. rep_add(35000) .. " end",
        "  x = x + 1",
        "until it >= n",
        "local s = 0; for i = 1, #fns do s = s + fns[i]() end",
        "return pre, it, x, s",
      }, "\n")
      check_all_modes(src_rep, function(fn, tag)
        local p, it, x, s = fn(3, true); assert(p == 3 and it == 3 and x == 105003 and s == 60, tag)
        p, it, x, s = fn(70, false); assert(p == 3 and it == 70 and x == 70 and s == 24850, tag)
      end, "3z_wide_repeat")
    end

    -- 12d. Wide forward & backward goto (LuaJIT/StarveJIT)
    if has_goto then
      local src_goto = table.concat({
        "local mode = ...; local x, it = 0, 0",
        "if mode == 'fwd' then goto done end",
        "::again::",
        "it = it + 1",
        "if mode == 'heavy' then " .. rep_add(35000) .. " end",
        "x = x + 1",
        "if it < 3 then goto again end",
        "::done::",
        "return it, x",
      }, "\n")
      local fn = assert(loadstring(src_goto, "=3z_wide_goto"))
      local it, x = fn("fwd"); assert(it == 0 and x == 0)
      it, x = fn("heavy"); assert(it == 3 and x == 105003)
      it, x = fn("fast"); assert(it == 3 and x == 3)
    end

    -- 12e. Wide numeric `for` (pos/neg step, 0-trip, break, upval, inner JIT loop, hotcount, nested)
    do
      local src = table.concat({
        "local start, stop, step, heavy, brk = ...",
        "local x, sum_i, inner_sum = 0, 0, 0; local fns = {}",
        "for i = start, stop, step do",
        "  sum_i = sum_i + i",
        "  fns[#fns + 1] = function() return i end",
        "  if brk and i == brk then break end",
        "  if heavy then " .. rep_add(35000) .. " end",
        "  local sub = 0; for j = 1, 100 do sub = sub + j end",
        "  inner_sum = inner_sum + sub",
        "end",
        "local cs = 0; for k = 1, #fns do cs = cs + fns[k]() end",
        "return x, sum_i, cs, inner_sum",
      }, "\n")
      check_all_modes(src, function(fn, tag)
        local x, si, cs, is = fn(10, 1, 1, false, nil)
        assert(x == 0 and si == 0 and cs == 0 and is == 0, tag .. " 0-trip")
        x, si, cs, is = fn(1, 3, 1, true, nil)
        assert(x == 105000 and si == 6 and cs == 6 and is == 15150, tag .. " pos")
        x, si, cs, is = fn(5, 1, -2, true, nil)
        assert(x == 105000 and si == 9 and cs == 9 and is == 15150, tag .. " neg")
        x, si, cs, is = fn(1, 5, 1, false, 3)
        assert(x == 0 and si == 6 and cs == 6 and is == 10100, tag .. " break")
        x, si, cs, is = fn(1, 70, 1, false, nil)
        assert(x == 0 and si == 2485 and cs == 2485 and is == 353500, tag .. " hot")
      end, "3z_wide_for_num")

      local src_nest = table.concat({
        "local heavy = ...; local x, cnt = 0, 0",
        "for i = 1, 2 do",
        "  if heavy then " .. rep_add(18000) .. " end",
        "  for j = 1, 2 do",
        "    if heavy then " .. rep_add(35000) .. " end",
        "    cnt = cnt + i * 10 + j",
        "  end",
        "  if heavy then " .. rep_add(18000) .. " end",
        "end",
        "return x, cnt",
      }, "\n")
      check_all_modes(src_nest, function(fn, tag)
        local x, c = fn(false); assert(x == 0 and c == 66, tag)
        x, c = fn(true); assert(x == 212000 and c == 66, tag)
      end, "3z_nested_for")
    end

    -- 12f. Wide generic `for`: pairs (ISNEXT/ITERN), custom iterator (JMP/ITERC), despecialized ISNEXT
    do
      local src_pairs = table.concat({
        "local t, heavy, bk = ...; local x, s, n = 0, 0, 0",
        "for k, v in pairs(t) do",
        "  n = n + 1; s = s + v",
        "  if bk and k == bk then break end",
        "  if heavy then " .. rep_add(35000) .. " end",
        "end",
        "return x, s, n",
      }, "\n")
      local t_small = { a = 10, b = 20, c = 30 }
      local t_hot = {}; for i = 1, 70 do t_hot[i] = i end
      check_all_modes(src_pairs, function(fn, tag)
        local x, s, n = fn({}, false, nil); assert(x == 0 and s == 0 and n == 0, tag)
        x, s, n = fn(t_small, true, nil); assert(x == 105000 and s == 60 and n == 3, tag)
        x, s, n = fn(t_small, false, "b"); assert(x == 0 and n >= 1 and n <= 3, tag)
        x, s, n = fn(t_hot, false, nil); assert(x == 0 and s == 2485 and n == 70, tag)
      end, "3z_wide_pairs")

      local src_iterc = table.concat({
        "local lim, heavy, bk = ...",
        "local function myit(st, prev) local nx = prev + 1; if nx > st then return nil end; return nx, nx * 2 end",
        "local x, s, n = 0, 0, 0",
        "for k, v in myit, lim, 0 do",
        "  n = n + 1; s = s + v",
        "  if bk and k == bk then break end",
        "  if heavy then " .. rep_add(35000) .. " end",
        "end",
        "return x, s, n",
      }, "\n")
      check_all_modes(src_iterc, function(fn, tag)
        local x, s, n = fn(0, false, nil); assert(x == 0 and s == 0 and n == 0, tag)
        x, s, n = fn(3, true, nil); assert(x == 105000 and s == 12 and n == 3, tag)
        x, s, n = fn(10, false, 4); assert(x == 0 and s == 20 and n == 4, tag)
        x, s, n = fn(70, false, nil); assert(x == 0 and s == 4970 and n == 70, tag)
      end, "3z_wide_iterc")

      local src_despec = table.concat({
        "local lim, heavy = ...",
        "local function pairs(n) local i = 0; return function() i = i + 1; if i <= n then return i, i * 3 end end end",
        "local x, s = 0, 0",
        "for k, v in pairs(lim) do s = s + v; if heavy then " .. rep_add(35000) .. " end end",
        "return x, s",
      }, "\n")
      check_all_modes(src_despec, function(fn, tag)
        local x, s = fn(0, false); assert(x == 0 and s == 0, tag)
        x, s = fn(3, true); assert(x == 105000 and s == 18, tag)
        x, s = fn(70, false); assert(x == 0 and s == 7455, tag)
      end, "3z_wide_despec")
    end

    -- 12g. BC_UCLO: fs_fixup_ret early return > 35000 insns before first closure
    do
      local src = table.concat({
        "local early, heavy = ...; local x = 42",
        "if early then return x, 'early' end",
        "if heavy then " .. rep_add(36000) .. " end",
        "local function getter() return x end",
        "x = x + 1",
        "return getter(), 'late'",
      }, "\n")
      check_all_modes(src, function(fn, tag)
        local v, w = fn(true, false); assert(v == 42 and w == "early", tag)
        v, w = fn(false, false); assert(v == 43 and w == "late", tag)
        v, w = fn(false, true); assert(v == 36043 and w == "late", tag)
      end, "3z_fixup_ret_uclo")
    end

    -- 12h. Live registers across islands + wide and/or short-circuit
    do
      local src = table.concat({
        "local c1, c2, c3, heavy = ...",
        "local a1,a2,a3,a4,a5,a6,a7,a8,a9,a10 = 1,2,3,4,5,6,7,8,9,10",
        "local b1,b2,b3,b4,b5,b6,b7,b8,b9,b10 = 11,12,13,14,15,16,17,18,19,20",
        "local x = 0",
        "if c1 and c2 and c3 then if heavy then " .. rep_add(36000) .. " end; x = x + 100 end",
        "local acc = 0",
        "for i = 1, 100 do acc = acc + a1+a2+a3+a4+a5+a6+a7+a8+a9+a10+b1+b2+b3+b4+b5+b6+b7+b8+b9+b10 end",
        "return x, acc",
      }, "\n")
      check_all_modes(src, function(fn, tag)
        local x, acc = fn(false, true, true, false); assert(x == 0 and acc == 21000, tag)
        x, acc = fn(true, true, true, true); assert(x == 36100 and acc == 21000, tag)
      end, "3z_live_regs")
    end

    -- 12i. Borderline multi-pass convergence (32762-insn if & 32760-insn for pushed past 32767)
    do
      local src = table.concat({
        "local m, a, b = ...; local x = 0",
        "if m == 1 then",
        "  if a then " .. rep_add(32762) .. " end",
        "  if b then x = x + 10 else x = x + 20 end",
        "  " .. rep_add(5000),
        "elseif m == 2 then",
        "  for i = 1, 2 do if a then " .. rep_add(32760) .. " end; x = x + i end",
        "  " .. rep_add(5000),
        "elseif m == 3 then x = 999 end",
        "return x",
      }, "\n")
      check_all_modes(src, function(fn, tag)
        assert(fn(1, false, true) == 5010, tag)
        assert(fn(1, true, false) == 37782, tag)
        assert(fn(2, false, false) == 5003, tag)
        assert(fn(2, true, false) == 2 * 32760 + 3 + 5000, tag)
        assert(fn(3, false, false) == 999, tag)
      end, "3z_borderline_conv")
    end

    -- 12j. debug.getinfo line numbers & debug.getlocal visibility across islands
    do
      local lines = {
        "local flag = ...",
        "local x = 0",
        "local pre_var = 'hello'",
        "local l_before = debug.getinfo(1, 'l').currentline",
        "local l_inside, n_in, v_in",
        "if flag then",
      }
      local chunk100 = string.rep("x=x+1;", 100)
      for i = 1, 360 do lines[#lines + 1] = chunk100 end
      lines[#lines + 1] = "  local inner_var = 'world'"
      lines[#lines + 1] = "  l_inside = debug.getinfo(1, 'l').currentline"
      lines[#lines + 1] = "  for idx = 1, 20 do local nm, vl = debug.getlocal(1, idx); if not nm then break end; if nm == 'inner_var' then n_in, v_in = nm, vl end end"
      lines[#lines + 1] = "end"
      lines[#lines + 1] = "local l_after = debug.getinfo(1, 'l').currentline"
      lines[#lines + 1] = "local n_pre, v_pre"
      lines[#lines + 1] = "for idx = 1, 20 do local nm, vl = debug.getlocal(1, idx); if not nm then break end; if nm == 'pre_var' then n_pre, v_pre = nm, vl end end"
      lines[#lines + 1] = "return x, l_before, l_inside, l_after, n_in, v_in, n_pre, v_pre"
      local fn = assert(loadstring(table.concat(lines, "\n"), "=3z_debug"))
      local x, lb, li, la, nin, vin, npre, vpre = fn(true)
      assert(x == 36000 and lb == 4 and li == 368 and la == 371)
      assert(nin == "inner_var" and vin == "world" and npre == "pre_var" and vpre == "hello")
      local x2, lb2, li2, la2, _, _, npre2, vpre2 = fn(false)
      assert(x2 == 0 and lb2 == 4 and li2 == nil and la2 == 371 and npre2 == "pre_var" and vpre2 == "hello")
      local fn_rt = assert(loadstring(assert(string.dump(fn))))
      local xr, lbr, lir, lar = fn_rt(true)
      assert(xr == 36000 and lbr == 4 and lir == 368 and lar == 371)
    end

    -- 12k. Raw Lua 5.1 .luac with un-relaxed >32767 jumps & FORPREP/FORLOOP (exercises sj_luac51.c Pass 3!)
    do
      local hdr = string.dump(function() end):sub(1, 12)
      if hdr:sub(1, 5) == "\27LuaQ" and hdr:byte(7) == 1 and hdr:byte(8) == 4 and hdr:byte(10) == 4 and hdr:byte(11) == 8 then
        local sz_t = hdr:byte(9)
        local function u32le(v)
          local b0 = v % 256; v = math.floor(v / 256)
          local b1 = v % 256; v = math.floor(v / 256)
          local b2 = v % 256; v = math.floor(v / 256)
          local b3 = v % 256
          return string.char(b0, b1, b2, b3)
        end
        local function iABC(op, a, b, c) return u32le(op + a * 64 + c * 16384 + b * 8388608) end
        local function iABx(op, a, bx) return u32le(op + a * 64 + bx * 16384) end
        local function iAsBx(op, a, sbx) return u32le(op + a * 64 + (sbx + 131071) * 16384) end
        -- Function(flag): R0=flag, R1=acc(0), R2=1, R3=3, R4=1; if flag: for 1..3 do 35000 adds end; return R1
        -- K0=0.0, K1=1.0, K2=3.0
        local N = 35000
        local add_ins = iABC(12, 1, 1, 256 + 1) -- OP_ADD R1 = R1 + K1
        local code = {
          iABx(1, 1, 0),             -- 0: LOADK R1, K0 (0)
          iABC(26, 0, 0, 0),         -- 1: TEST R0, 0 (if falsy skip next? no: if R0==0 jump)
          iAsBx(22, 0, N + 5),       -- 2: JMP +(N+5) -> pc N+8 (RETURN)
          iABx(1, 2, 1),             -- 3: LOADK R2, K1 (1)
          iABx(1, 3, 2),             -- 4: LOADK R3, K2 (3)
          iABx(1, 4, 1),             -- 5: LOADK R4, K1 (1)
          iAsBx(32, 2, N),           -- 6: FORPREP R2, +N -> pc N+7 (FORLOOP)
          string.rep(add_ins, N),    -- 7..N+6: N x ADD R1, R1, K1
          iAsBx(31, 2, -(N + 1)),    -- N+7: FORLOOP R2, -(N+1) -> pc 7
          iABC(30, 1, 2, 0),         -- N+8: RETURN R1, 1
        }
        local ncode = N + 9
        local z_szt = string.rep("\0", sz_t)
        local k0 = "\3\0\0\0\0\0\0\0\0"     -- 0.0
        local k1 = "\3\0\0\0\0\0\0\240\63"  -- 1.0
        local k2 = "\3\0\0\0\0\0\0\8\64"    -- 3.0
        local blob = table.concat({
          hdr,
          z_szt,                     -- source = NULL
          u32le(0), u32le(0),        -- linedefined, lastlinedefined
          "\0\1\0\8",                -- nups=0, numparams=1, is_vararg=0, maxstacksize=8
          u32le(ncode),
          table.concat(code),
          u32le(3), k0, k1, k2,      -- 3 constants
          u32le(0),                  -- 0 child protos
          u32le(0), u32le(0), u32le(0), -- no debug info
        })
        local fn_raw = assert(loadstring(blob, "=3z_raw_luac51"))
        assert(fn_raw(false) == 0, "3Z raw luac51 false failed")
        assert(fn_raw(true) == 3 * N, "3Z raw luac51 true failed: got " .. tostring(fn_raw(true)))
      end
    end

    -- 12l. Syntax error unwind leak safety after wide jump
    do
      local bad_src = "local x = 0; if true then " .. rep_add(36000) .. " end; local = ???"
      for i = 1, 20 do
        local fn, err = loadstring(bad_src, "=3z_bad_wide")
        assert(fn == nil and type(err) == "string")
      end
    end

    -- 12m. Regression (#278 Finding #1): borderline custom-iterator `for` whose
    -- head_pc (BC_JMP -> ITERC) lands right before Step B anchor pos=24000
    -- must never detach from body_start or emit positive-bc_j ITERL on string.dump.
    do
      for _, pad in ipairs({23985, 23989, 23993}) do
        local src = table.concat({
          "local outer, lim, heavy = ...",
          "local function myiter(st, p) local nx = p + 1; if nx > st then return nil end; return nx, nx * 2 end",
          "local x, s = 0, 0",
          "if outer then",
          "  if heavy then " .. rep_add(pad) .. " end",
          "  for k, v in myiter, lim, 0 do",
          "    s = s + v",
          "    if heavy then " .. rep_add(32762) .. " end",
          "  end",
          "end",
          "return x, s",
        }, "\n")
        check_all_modes(src, function(fn, tag)
          local x, s = fn(false, 80, false)
          assert(x == 0 and s == 0, tag .. " outer=false")
          x, s = fn(true, 2, true)
          assert(x == pad + 2 * 32762 and s == 6, tag .. " heavy")
          x, s = fn(true, 80, false)
          assert(x == 0 and s == 6480, tag .. " hot1")
          if starvejit and starvejit.flush then starvejit.flush() end
          x, s = fn(true, 80, false)
          assert(x == 0 and s == 6480, tag .. " hot2_postflush")
        end, "3z_border_iterc_" .. pad)
      end
    end

    -- 12n. Regression (#278 Finding #2a): borderline `while` with multi-insn cond
    -- where BC_LOOP fits (<=32767) while backward end_jmp overflows (<-32768).
    do
      local src = table.concat({
        "local lim, heavy = ...",
        "local x, it, a, b = 0, 0, 1, 2",
        "while (it + a - a + b - b) < lim and (it >= 0) and (lim > 0) do",
        "  it = it + 1",
        "  if heavy then " .. rep_add(32762) .. " end",
        "  x = x + 1",
        "end",
        "return it, x",
      }, "\n")
      check_all_modes(src, function(fn, tag)
        local it, x = fn(0, false); assert(it == 0 and x == 0, tag .. " 0-trip")
        it, x = fn(2, true); assert(it == 2 and x == 2 * 32762 + 2, tag .. " heavy")
        it, x = fn(80, false); assert(it == 80 and x == 80, tag .. " hot")
      end, "3z_border_while_2a")
    end

    -- 12o. Regression (#278 Finding #2b): short hot `while`/`repeat` whose
    -- after_loop lands right on Step B anchor pos=24000 inside an outer wide `if`.
    do
      for _, pad in ipairs({23985, 23990, 23995}) do
        local src = table.concat({
          "local outer, heavy, n = ...",
          "local x, s = 0, 0",
          "if outer then",
          "  if heavy then " .. rep_add(pad) .. " end",
          "  local i = 0; while i < n do i = i + 1; s = s + i end",
          "  local j = 0; repeat j = j + 1; s = s + j until j >= n",
          "  if heavy then " .. rep_add(22000) .. " end",
          "end",
          "return x, s",
        }, "\n")
        check_all_modes(src, function(fn, tag)
          local x, s = fn(false, false, 80); assert(x == 0 and s == 0, tag .. " skip")
          x, s = fn(true, false, 80); assert(x == 0 and s == 6480, tag .. " hot")
          x, s = fn(true, true, 5); assert(x == pad + 22000 and s == 30, tag .. " heavy")
        end, "3z_anchor_while_2b_" .. pad)
      end
    end
  end
end

-- ============================================================================
-- Section 13: recff_metacall C/fast tailcall frame parity (STARVEJIT-4B & 4A)
-- ============================================================================
do
  -- 13a. STARVEJIT-4B: cbase=2 nested caller + tostring(obj) with fast/C __tostring
  local function run_4b(mm, exp)
    local obj = setmetatable({ only = 1 }, { __tostring = mm })
    local got
    local function inner(a, b) got = tostring(b); return end
    local function outer(a, b) inner(a, b); return end
    local src = {}
    for i = 1, 160 do src[i] = "outer(1, obj)" end
    assert(loadstring("local outer, obj = ...;\n" .. table.concat(src, "\n")))(outer, obj)
    assert(got == exp)
    for i = 1, 160 do outer(i, obj); assert(got == exp) end
  end
  run_4b(type, "table")
  run_4b(next, "only")
  run_4b(io.type, nil)
  run_4b(function() return "lua_mm" end, "lua_mm")

  -- 13b. STARVEJIT-4A: recff_metacall followed by side-exit into BC_GGET
  _G.__SJ_EDGE_4A = 777
  local function run_4a(ff0, mm)
    local obj = setmetatable({ k = 1 }, { __tostring = mm })
    local cfg = { trigger = 0 }
    local _tostr = tostring
    local function mid(ff, b, c, d, c2)
      local s = _tostr(b)
      if c.trigger == 1 then return __SJ_EDGE_4A end
      return collectgarbage("count"), s
    end
    local function top()
      local r = mid(ff0, obj, cfg, 0, cfg)
      return r
    end
    local src = {}
    for i = 1, 140 do src[i] = "top()" end
    src[141] = "cfg.trigger = 1; return top()"
    local res = assert(loadstring("local top, cfg = ...;\n" .. table.concat(src, "\n")))(top, cfg)
    assert(res == 777)
  end
  run_4a(type, type)
  run_4a(print, io.type)
  _G.__SJ_EDGE_4A = nil

  -- 13c. Tail-call `return tostring(obj)` / `return pairs(t)` / `return ipairs(t)`
  local o_fast = setmetatable({}, { __tostring = type })
  local o_c = setmetatable({}, { __tostring = io.type })
  local o_lua = setmetatable({ s = "ok" }, { __tostring = function(t) return t.s end })
  local function tc_ts(x) return tostring(x) end
  local function tc_ts_v(...) return tostring(...) end
  local function tc_p(t) return pairs(t) end
  local function tc_ip(t) return ipairs(t) end
  local t_arr = { 3, 5, 7 }
  for i = 1, 160 do
    assert(tc_ts(o_fast) == "table")
    assert(tc_ts(o_c) == nil)
    assert(tc_ts(o_lua) == "ok")
    assert(tc_ts_v(o_fast) == "table")
    assert(tc_ts_v(o_c) == nil)
    local acc = 0
    for k, v in tc_p(t_arr) do acc = acc + k * v end
    for k, v in tc_ip(t_arr) do acc = acc + k * v end
    assert(acc == 68)
  end
end

print("CONFORMANCE_EDGE_CASES_OK")
