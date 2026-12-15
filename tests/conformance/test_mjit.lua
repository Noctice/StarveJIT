-- StarveJIT Conformance Suite: Tier-1 Baseline Method JIT (MJIT)
-- Tests every bytecode category, DWARF error unwinding & exact line numbers,
-- pcall/xpcall, coroutines across Tier-1 frames, upvalue closing (UCLO),
-- varargs (...), mutual tail calls (CALLT), all metamethods, GC & IC epoch
-- invalidation, debug hooks mid-execution OSR, and Tier-2 loop coexistence.

-- Helper to warm any function well past STARVEJIT_MJIT_HOTFUNC (default 4).
local function warm(fn, n, ...)
  local res
  for i = 1, (n or 12) do
    res = fn(...)
  end
  return res
end

-- 1. Constants, moves, unary, binary arithmetic, IEEE-754 & NaN semantics
do
  local function arith_all(a, b, s)
    local c1 = 12345          -- KSHORT
    local c2 = 123456.75      -- KNUM
    local c3 = "hello"        -- KSTR
    local p1, p2, p3 = nil, false, true  -- KPRI / KNIL
    local u1 = -a             -- UNM
    local u2 = not b          -- NOT
    local u3 = #s             -- LEN (string)
    local r1 = (a + 3.5) + (2.5 + b) + (a + b)       -- ADDVN/NV/VV
    local r2 = (a - 1.5) + (10.5 - b) + (a - b)      -- SUBVN/NV/VV
    local r3 = (a * 2.0) + (3.0 * b) + (a * b)       -- MULVN/NV/VV
    local r4 = (a / 2.0) + (12.0 / b) + (a / b)      -- DIVVN/NV/VV
    local r5 = (a % 3.0) + (11.0 % b) + (a % b)      -- MODVN/NV/VV
    local r6 = a ^ 2                                 -- POW
    assert(c1 == 12345 and c2 == 123456.75 and c3 == "hello")
    assert(p1 == nil and p2 == false and p3 == true)
    assert(u1 == -a and u2 == false and u3 == 5)
    return r1 + r2 + r3 + r4 + r5 + r6
  end
  local expected = arith_all(6, 4, "abcde")
  for i = 1, 20 do
    assert(arith_all(6, 4, "abcde") == expected)
  end

  -- NaN comparison parity across ISLT/ISGE/ISLE/ISGT/ISEQV/ISNEV/ISEQN/ISNEN
  local function cmp_nan(x, y)
    local out = 0
    if x < y then out = out + 1 end
    if x <= y then out = out + 2 end
    if x > y then out = out + 4 end
    if x >= y then out = out + 8 end
    if x == y then out = out + 16 end
    if x ~= y then out = out + 32 end
    if x == 0 then out = out + 64 end
    if x ~= 0 then out = out + 128 end
    return out
  end
  local nan = 0 / 0
  for i = 1, 20 do
    assert(cmp_nan(nan, 0) == 32 + 128)
    assert(cmp_nan(0, nan) == 32 + 64)
    assert(cmp_nan(nan, nan) == 32 + 128)
    assert(cmp_nan(-0.0, 0.0) == 2 + 8 + 16 + 64)
    assert(cmp_nan(1, 2) == 1 + 2 + 32 + 128)
    assert(cmp_nan(2, 1) == 4 + 8 + 32 + 128)
  end

  -- String comparisons & ISTC/ISFC short-circuit boolean expressions
  local function short_circuit(a, b, c)
    local x = a and b or c
    local y = (a or b) and c
    local lt = ("apple" < "banana")
    local le = ("apple" <= "apple")
    return x, y, lt, le
  end
  for i = 1, 20 do
    local x, y, lt, le = short_circuit(false, 10, 20)
    assert(x == 20 and y == 20 and lt == true and le == true)
    x, y = short_circuit(false, false, 20)
    assert(x == 20 and y == false)
    x, y = short_circuit(true, 10, 20)
    assert(x == 10 and y == 20)
  end
end

-- 2. Diamond control-flow merge (if/elseif/else chains without trace explosion)
do
  local function branchy(k, x)
    local acc = 0
    if k == "a" then
      acc = x + 1
    elseif k == "b" then
      acc = x * 2
    elseif k == "c" then
      acc = x - 3
    elseif k == "d" then
      acc = x / 2
    elseif k == "e" then
      acc = x + 100
    else
      acc = -x
    end
    if acc > 10 then
      acc = acc + 5
    else
      acc = acc - 5
    end
    return acc
  end
  local keys = { "a", "b", "c", "d", "e", "z" }
  for i = 1, 60 do
    local k = keys[(i % #keys) + 1]
    local r = branchy(k, i)
    local exp
    if k == "a" then exp = i + 1
    elseif k == "b" then exp = i * 2
    elseif k == "c" then exp = i - 3
    elseif k == "d" then exp = i / 2
    elseif k == "e" then exp = i + 100
    else exp = -i end
    exp = (exp > 10) and (exp + 5) or (exp - 5)
    assert(r == exp)
  end
end

-- 3. Exact error line numbers, debug.traceback, pcall & xpcall across deep Tier-1 recursion
do
  local err_line
  local function boom_inner(depth)
    if depth > 0 then
      return boom_inner(depth - 1) + 1
    end
    err_line = debug.getinfo(1, "l").currentline + 1
    error("MJIT_BOOM")
  end
  local function boom_mid(d)
    return boom_inner(d) + 0
  end
  local function boom_top(d)
    return boom_mid(d) + 0
  end

  -- Warm all three functions so they compile to Tier-1!
  for i = 1, 10 do
    local ok, msg = pcall(boom_top, 5)
    assert(not ok and msg:find("MJIT_BOOM", 1, true))
    assert(msg:find(":" .. tostring(err_line) .. ":", 1, true),
           "Expected exact line " .. tostring(err_line) .. " in: " .. tostring(msg))
  end

  -- Deep xpcall with traceback verifying all frames + line numbers!
  local tb
  local ok, res = xpcall(function()
    return boom_top(12) + 0
  end, function(e)
    tb = debug.traceback(e, 2)
    return "CAUGHT:" .. tostring(e)
  end)
  assert(not ok and res:find("CAUGHT:", 1, true) and res:find("MJIT_BOOM", 1, true))
  assert(tb:find("boom_inner", 1, true) and tb:find("boom_mid", 1, true) and tb:find("boom_top", 1, true))
  assert(tb:find(":" .. tostring(err_line) .. ":", 1, true))

  -- Error thrown from arithmetic / table index inside Tier-1
  local function bad_index(t)
    return t.x
  end
  for i = 1, 10 do
    assert(bad_index({ x = 7 }) == 7)
  end
  local ok2, msg2 = pcall(bad_index, nil)
  assert(not ok2 and msg2:find("nil", 1, true))
end

-- 4. Coroutines: coroutine.yield / resume across deep Tier-1 frames + pcall + metamethods!
do
  local function co_leaf(n)
    local sum = 0
    for i = 1, n do
      local v = coroutine.yield(i * 10)
      sum = sum + v
    end
    return sum
  end
  local function co_mid(n)
    return co_leaf(n) + 1
  end
  local function co_top(n)
    return co_mid(n) * 2
  end

  -- Warm in multiple coroutines so co_top, co_mid, co_leaf all compile to Tier-1!
  for run = 1, 10 do
    local co = coroutine.create(co_top)
    local ok, y1 = coroutine.resume(co, 3)
    assert(ok and y1 == 10)
    local ok2, y2 = coroutine.resume(co, 100)
    assert(ok2 and y2 == 20)
    local ok3, y3 = coroutine.resume(co, 200)
    assert(ok3 and y3 == 30)
    local ok4, final = coroutine.resume(co, 300)
    assert(ok4 and final == ((100 + 200 + 300) + 1) * 2)
  end

  -- Yield inside pcall inside Tier-1!
  local function co_pcall_fn(x)
    local ok, r = pcall(function(a)
      local b = coroutine.yield(a + 1)
      return b * 3
    end, x)
    assert(ok)
    return r + 5
  end
  for run = 1, 10 do
    local co = coroutine.create(co_pcall_fn)
    local ok1, v1 = coroutine.resume(co, 7)
    assert(ok1 and v1 == 8)
    local ok2, v2 = coroutine.resume(co, 10)
    assert(ok2 and v2 == 35)
  end

  -- Yield inside __index metamethod called from Tier-1!
  local yield_mt = {
    __index = function(t, k)
      local v = coroutine.yield("mm:" .. k)
      return v
    end
  }
  local function co_mm_get(obj)
    return obj.alpha + obj.beta
  end
  for run = 1, 10 do
    local obj = setmetatable({}, yield_mt)
    local co = coroutine.create(co_mm_get)
    local ok1, k1 = coroutine.resume(co, obj)
    assert(ok1 and k1 == "mm:alpha")
    local ok2, k2 = coroutine.resume(co, 11)
    assert(ok2 and k2 == "mm:beta")
    local ok3, res = coroutine.resume(co, 31)
    assert(ok3 and res == 42)
  end
end

-- 5. Upvalues (UGET/USETV/USETS/USETN/USETP/UCLO/FNEW)
do
  local function make_closures(n)
    local list = {}
    for i = 1, n do
      local v = i
      local tag = "init"
      list[i] = function(op, arg)
        if op == "add" then
          v = v + arg
          return v
        elseif op == "setstr" then
          tag = "updated"
          return tag
        elseif op == "setnum" then
          v = 999
          return v
        elseif op == "clear" then
          tag = nil
          return tag
        end
        return v, tag
      end
    end
    return list
  end
  for run = 1, 10 do
    local list = make_closures(5)
    assert(list[1]("add", 10) == 11)
    assert(list[5]("add", 10) == 15)
    assert(list[2]("setstr") == "updated")
    assert(list[3]("setnum") == 999)
    assert(list[2]("clear") == nil)
    local v, t = list[4]("get")
    assert(v == 4 and t == "init")
  end
end

-- 6. Varargs (PROTO_VARARG, VARG, CALLM, RETM, TSETM)
do
  local function sum_varg(head, ...)
    local t = { head, ... }   -- TSETM
    local s = 0
    for i = 1, #t do s = s + t[i] end
    return s, select("#", ...)
  end
  local function forward_retm(a, ...)
    return a, ...             -- RETM
  end
  local function callm_wrapper(...)
    return sum_varg(10, forward_retm(...))   -- CALLM + CALLMT
  end
  for i = 1, 20 do
    local s, cnt = sum_varg(1, 2, 3, 4, 5)
    assert(s == 15 and cnt == 4)
    local r1, r2, r3 = forward_retm("x", 10, 20)
    assert(r1 == "x" and r2 == 10 and r3 == 20)
    local cs, ccnt = callm_wrapper(1, 2, 3)
    assert(cs == 16 and ccnt == 3)
  end
end

-- 7. Mutual tail calls (CALLT) in O(1) C stack + Lua 5.1 tail-call traceback
do
  local tc_a, tc_b
  function tc_a(n)
    if n <= 0 then return "A_DONE" end
    return tc_b(n - 1)
  end
  function tc_b(n)
    if n <= 0 then return "B_DONE" end
    return tc_a(n - 1)
  end
  -- 50,000 mutual tail calls would blow any C stack if not O(1)!
  for i = 1, 10 do
    assert(tc_a(50000) == "A_DONE")
    assert(tc_b(50001) == "A_DONE")
  end

  -- Verify tail call preserves Lua 5.1 "(tail call): ?" in debug.traceback
  local function tc_err()
    return debug.traceback("TC_TRACE", 1)
  end
  local function tc_mid()
    return tc_err()
  end
  for i = 1, 10 do
    local tr = tc_mid()
    assert(tr:find("tail call", 1, true), "Missing tail call in traceback:\n" .. tr)
  end
end

-- 8. Tables, Inline Caches, OOP self-indexing, Metamethods, GC & IC Epoch Invalidation!
do
  -- Self-indexing OOP class (DST Class() pattern)
  local function make_class(name, bonus)
    local C = {}
    C.__index = C
    function C:compute(x)
      return self.base + x + bonus
    end
    C.name = name
    return C
  end

  local classes = {}
  for i = 1, 20 do
    classes[i] = make_class("Cls" .. i, i)
  end

  local function poly_dispatch(obj, x)
    return obj:compute(x) + obj.base
  end

  -- Run polymorphic dispatch across 20 classes (tests both IC hit and IC miss/update!)
  for iter = 1, 50 do
    for i = 1, 20 do
      local o = setmetatable({ base = i * 10 }, classes[i])
      assert(poly_dispatch(o, 5) == i * 10 + 5 + i + i * 10)
    end
  end

  -- GC & IC Epoch Invalidation Stress:
  -- Populate IC with a metatable, drop all references to the metatable, collectgarbage(),
  -- allocate fresh metatables (reusing freed memory!), and verify ZERO stale IC hits / UAF!
  local function read_magic(o)
    return o.magic
  end
  for round = 1, 30 do
    local mt = {}
    mt.__index = mt
    mt.magic = round * 100 + 7
    local obj = setmetatable({}, mt)
    for k = 1, 10 do
      assert(read_magic(obj) == round * 100 + 7)
    end
    -- Drop mt & obj and force full GC so mt is freed (bumping sj_mjit_gc_epoch!)
    mt = nil
    obj = nil
    collectgarbage("collect")
    -- Also mutate a live self-indexing metatable to verify SJ_TAB_SELFIDX_BIT invalidation!
    local mt2 = {}
    mt2.__index = mt2
    mt2.magic = 42
    local obj2 = setmetatable({}, mt2)
    assert(read_magic(obj2) == 42)
    mt2.__index = { magic = 99 }   -- Clears SJ_TAB_SELFIDX_BIT!
    assert(read_magic(obj2) == 99)
  end

  -- TGETB/TSETB/TGETV/TSETV including key 0 (StarveJIT Lua 5.1 hash-part parity!)
  local function arr_ops(t, idx, v)
    t[0] = v + 100
    t[1] = v
    t[2] = v + 1
    t[idx] = v + 2
    return t[0] + t[1] + t[2] + t[idx]
  end
  for i = 1, 20 do
    local t = { 1, 2, 3, 4 }
    assert(arr_ops(t, 3, i) == (i + 100) + i + (i + 1) + (i + 2))
  end

  -- __add, __sub, __eq, __lt, __le, __concat, __call, __newindex, __len
  local box_mt
  box_mt = {
    __add = function(a, b) return setmetatable({ v = a.v + b.v }, box_mt) end,
    __eq = function(a, b) return a.v == b.v end,
    __lt = function(a, b) return a.v < b.v end,
    __le = function(a, b) return a.v <= b.v end,
    __concat = function(a, b) return tostring(a.v) .. "-" .. tostring(b.v) end,
    __call = function(a, k) return a.v * k end,
    __newindex = function(a, k, val) rawset(a, "mm_" .. k, val) end,
  }
  local function mm_exercise(a, b)
    local c = a + b
    local eq = (a == setmetatable({ v = a.v }, box_mt))
    local lt = (a < b)
    local le = (a <= b)
    local cat = a .. b
    local callv = a(3)
    a.extra = 77
    return c.v, eq, lt, le, cat, callv, a.mm_extra
  end
  for i = 1, 20 do
    local a = setmetatable({ v = 10 }, box_mt)
    local b = setmetatable({ v = 25 }, box_mt)
    local cv, eq, lt, le, cat, callv, mmex = mm_exercise(a, b)
    assert(cv == 35 and eq == true and lt == true and le == true and
           cat == "10-25" and callv == 30 and mmex == 77)
  end
end

-- 9. Loops (FORI/FORL, pairs/ISNEXT/ITERN/ITERL, custom iterator/ITERC, while/LOOP)
--    AND Tier-2 Tracing JIT Coexistence!
do
  local function sum_for(n)
    local s = 0
    for i = 1, n do
      s = s + i
    end
    for i = n, 1, -2 do
      s = s + i
    end
    return s
  end
  for run = 1, 10 do
    assert(sum_for(10) == 55 + (10 + 8 + 6 + 4 + 2))
  end
  -- Hot loop (10,000 iters) inside Tier-1 function -> OSR-exits cleanly into Tier-2!
  assert(sum_for(10000) == 50005000 + 25005000)

  -- pairs() (ISNEXT/ITERN) + custom iterator (ITERC)
  local function sum_pairs(t)
    local s = 0
    for k, v in pairs(t) do
      s = s + v
    end
    return s
  end
  local function custom_iter(lim)
    local i = 0
    return function()
      i = i + 1
      if i <= lim then return i, i * 2 end
    end
  end
  local function sum_custom(n)
    local s = 0
    for k, v in custom_iter(n) do
      s = s + k + v
    end
    return s
  end
  local pt = { a = 1, b = 2, c = 3, 10, 20, 30 }
  for run = 1, 20 do
    assert(sum_pairs(pt) == 66)
    assert(sum_custom(5) == 45)
  end
end

-- 10. Debug hooks enabled mid-execution inside Tier-1 (OSR exit parity!)
do
  local hook_lines = 0
  local function hooked_work(n)
    local s = 0
    for i = 1, n do
      s = s + i
      if i == 5 then
        debug.sethook(function() hook_lines = hook_lines + 1 end, "l")
      end
    end
    debug.sethook()
    return s
  end
  -- Warm first without triggering hook, then trigger hook mid-loop!
  for run = 1, 10 do
    assert(hooked_work(3) == 6)
  end
  hook_lines = 0
  assert(hooked_work(10) == 55)
  assert(hook_lines >= 5, "Debug line hook did not fire after mid-loop enable: " .. hook_lines)
end

-- 11. GC stress during Tier-1 execution (allocation + barrier + stack resize)
do
  local function gc_alloc_stress(n)
    local acc = {}
    for i = 1, n do
      local t = { a = i, b = "s" .. i }
      acc[i] = t
    end
    return #acc, acc[n].a
  end
  for run = 1, 10 do
    local len, last = gc_alloc_stress(200)
    assert(len == 200 and last == 200)
  end
  collectgarbage("collect")
end

-- 12. ALL LJLIB_LUA (BC_ISTYPE/BC_ISNUM) and LJLIB_ASM fast functions called from Tier-1!
do
  local function call_all_builtins(t, s, x)
    -- LJLIB_LUA builtins (use BC_ISTYPE / BC_ISNUM / BC_TGETR / BC_TSETR)
    local n = table.getn(t)
    assert(n == 3)
    local fsum = 0
    table.foreachi(t, function(i, v) fsum = fsum + i * v end)
    assert(fsum == 1 * 10 + 2 * 20 + 3 * 30)
    local ksum = 0
    table.foreach(t, function(k, v) ksum = ksum + v end)
    assert(ksum == 60)
    assert(string.len(s) == 5)
    assert(string.len(12345) == 5) -- BC_ISTYPE number->string coercion!
    assert(math.abs(math.deg(math.rad(x)) - x) < 1e-9)
    assert(math.abs(math.deg("3.141592653589793") - 180) < 1e-9) -- BC_ISNUM str->num!

    -- LJLIB_ASM fast functions (ffid > FF_C)
    assert(type(t) == "table" and type(s) == "string" and type(x) == "number")
    rawset(t, "rk", x)
    assert(rawget(t, "rk") == x)
    rawset(t, "rk", nil)
    local mt = { tag = 7 }
    assert(setmetatable(t, mt) == t and getmetatable(t) == mt)
    setmetatable(t, nil)
    assert(select("#", 1, 2, 3) == 3 and select(2, "a", "b", "c") == "b")
    assert(tonumber("42") == 42 and tostring(42) == "42")
    assert(math.abs(-x) == x and math.floor(3.7) == 3 and math.ceil(3.2) == 4)
    assert(math.sqrt(16) == 4 and math.min(5, 2, 8) == 2 and math.max(5, 2, 8) == 8)
    assert(string.byte("ABC", 2) == 66 and string.char(65, 66) == "AB" and string.sub(s, 2, 4) == "bcd")
    local a, b, c = unpack(t)
    assert(a == 10 and b == 20 and c == 30)
    local nk, nv = next(t)
    assert(nk ~= nil and nv ~= nil)
    local psum, isum = 0, 0
    for _, v in pairs(t) do psum = psum + v end
    for _, v in ipairs(t) do isum = isum + v end
    assert(psum == 60 and isum == 60)
    assert(assert(99) == 99)
    local ok1, r1 = pcall(table.getn, t)
    assert(ok1 and r1 == 3)
    local ok2, e2 = pcall(table.getn, 123)
    assert(not ok2 and tostring(e2):find("table expected", 1, true))
    local ok3, r3 = xpcall(function() return table.getn(t) + 1 end, function(e) return e end)
    assert(ok3 and r3 == 4)
    return n + fsum + psum + isum
  end

  local tbl = { 10, 20, 30 }
  for i = 1, 25 do
    assert(call_all_builtins(tbl, "abcde", 45) == 3 + 140 + 60 + 60)
  end
end

-- 13. Verify MJIT actually compiled functions when enabled (via starvejit.util)
do
  local ok, jutil = pcall(require, "starvejit.util")
  if ok and jutil and jutil.mjitstats then
    local st = jutil.mjitstats()
    if st.enabled then
      -- Only assert compiled > 0 if JIT engine is on (not -joff)
      local okj, sj = pcall(require, "starvejit")
      if okj and sj and sj.status and sj.status() then
        assert(st.compiled > 0, "Expected MJIT compiled > 0")
        assert(st.mcode_bytes > 0, "Expected MJIT mcode_bytes > 0")
      end
    end
  end
end

-- 14. V2 3-Tier Adaptive Promotion (Tier-0 -> Tier-1 -> Tier-2 BC_JFUNCF + Tier-1 caller dispatch)
do
  local function t2_promo_leaf(a, b)
    return a * 5 + b * 3 + 1
  end
  local function t1_calls_promoted(x)
    -- Both normal BC_CALL and tail-call BC_CALLT to a Tier-2 promoted callee!
    local v = t2_promo_leaf(x, x + 1)
    return t2_promo_leaf(v, 2)
  end
  -- Warm via pcall so outer loop never traces; ONLY t2_promo_leaf promotes via STUB_T2_PROMOTE.
  local sum = 0
  for i = 1, 90 do
    local ok, v = pcall(t2_promo_leaf, i, i + 2)
    assert(ok and v == i * 5 + (i + 2) * 3 + 1)
    sum = sum + v
  end
  -- Now call t2_promo_leaf from a Tier-1 compiled function (BC_CALL + BC_CALLT to BC_JFUNCF).
  for i = 1, 30 do
    local expect_inner = i * 5 + (i + 1) * 3 + 1
    local expect_outer = expect_inner * 5 + 2 * 3 + 1
    assert(t1_calls_promoted(i) == expect_outer)
  end
end

-- 15. V2 Hot FF_* Fast-Path Edge Cases (table.insert, rawget/set, get/setmt, rawequal, select, assert, type)
do
  local function v2_ff_stress(n)
    -- table.insert 2-arg fast append (growing across array sizes + GC objects) & 3-arg insert
    local arr = {}
    for i = 1, n do
      table.insert(arr, { idx = i })
    end
    assert(#arr == n and arr[n].idx == n)
    table.insert(arr, 1, { idx = 0 })
    assert(#arr == n + 1 and arr[1].idx == 0 and arr[2].idx == 1)

    -- rawget / rawset bypassing __index & __newindex + GC write barrier (white key & value on black table)
    local mm_fired = 0
    local raw_t = setmetatable({}, {
      __index = function() mm_fired = mm_fired + 1; return "MM" end,
      __newindex = function() mm_fired = mm_fired + 1 end,
    })
    local k_white = "k_" .. tostring(n)
    local v_white = { val = n }
    assert(rawset(raw_t, k_white, v_white) == raw_t)
    assert(rawget(raw_t, k_white) == v_white)
    assert(mm_fired == 0)
    rawset(raw_t, k_white, nil)
    assert(rawget(raw_t, k_white) == nil and mm_fired == 0)

    -- getmetatable / setmetatable including protected __metatable
    local prot_mt = { __metatable = "LOCKED" }
    local pt = setmetatable({}, prot_mt)
    assert(getmetatable(pt) == "LOCKED")
    local ok_prot, err_prot = pcall(setmetatable, pt, {})
    assert(not ok_prot and tostring(err_prot):find("protected metatable", 1, true))

    -- rawequal bypassing __eq
    local eq_mt = { __eq = function() return true end }
    local a1 = setmetatable({}, eq_mt)
    local a2 = setmetatable({}, eq_mt)
    assert(a1 == a2 and not rawequal(a1, a2) and rawequal(a1, a1))

    -- select negative index, out-of-range, and '#'
    assert(select("#", 10, 20, 30, 40) == 4)
    local s1, s2 = select(-2, 10, 20, 30, 40)
    assert(s1 == 30 and s2 == 40)
    assert(select(10, 1, 2) == nil)

    -- assert multi-return & falsy error
    local x1, x2, x3 = assert(11, 22, 33)
    assert(x1 == 11 and x2 == 22 and x3 == 33)
    local ok_a = pcall(assert, false, "boom")
    assert(not ok_a)

    -- type across all types
    local co = coroutine.create(function() end)
    assert(type(nil) == "nil" and type(true) == "boolean" and type(1.5) == "number")
    assert(type("hi") == "string" and type(arr) == "table" and type(v2_ff_stress) == "function")
    assert(type(co) == "thread")
    return #arr
  end
  for round = 1, 20 do
    if round % 5 == 0 then collectgarbage("step", 10) end
    assert(v2_ff_stress(30 + round) == 31 + round)
  end
end

-- 16. V2 Dynamic String-Key STUB_TGETV / STUB_TSETV Fast Paths (hits, misses, MT, tombstones, GC)
do
  local function dyn_str_ops(t, k1, k2, k_miss, v)
    t[k1] = v
    local a = t[k1]
    local b = t[k_miss]
    t[k2] = { a = a, b = b }
    return a, b, t[k2].a
  end
  local plain = { alpha = 1, beta = 2 }
  for i = 1, 30 do
    local a, b, c = dyn_str_ops(plain, "alpha", "beta", "nonexistent_" .. i, i * 10)
    assert(a == i * 10 and b == nil and c == i * 10)
  end
  -- Table with __index & __newindex + tombstone test (setting nil then setting via TSETV must trigger __newindex!)
  local ni_log = {}
  local mt_tbl = setmetatable({ exist = 10 }, {
    __index = function(_, k) return "idx:" .. k end,
    __newindex = function(self, k, v) ni_log[#ni_log + 1] = k; rawset(self, k, v) end,
  })
  local function dyn_mm_ops(t, k_ex, k_new, v)
    local r1 = t[k_ex]
    local r2 = t[k_new]
    t[k_ex] = nil      -- tombstone!
    t[k_ex] = v        -- must fire __newindex because slot is tombstone!
    return r1, r2, t[k_ex]
  end
  for i = 1, 15 do
    ni_log = {}
    local r1, r2, r3 = dyn_mm_ops(mt_tbl, "exist", "missing", i + 100)
    assert(r2 == "idx:missing" and r3 == i + 100 and #ni_log == 1 and ni_log[1] == "exist")
    assert(r1 == (i == 1 and 10 or (i + 99)))
  end
end

-- 17. V3 Generic Property-Proxy Metatable Fast-Path (SJ_TAB_PROP_PROXY) Exhaustive Parity!
do
  local function pp_index(t, k)
    local p = rawget(t, "_")[k]
    if p ~= nil then
      return p[1]
    end
    return getmetatable(t)[k]
  end
  local function pp_newindex(t, k, v)
    local p = rawget(t, "_")[k]
    if p == nil then
      rawset(t, k, v)
    else
      local old = p[1]
      p[1] = v
      p[2](t, v, old)
    end
  end
  local function pp_onreadonly(t, v, old)
    assert(v == old, "Cannot change read only property")
  end

  local setter_log = {}
  local cls = { __index = pp_index, __newindex = pp_newindex }
  function cls:Sum()
    return self.a + self.b + self.temp
  end

  local function exercise_pp(i)
    local o = { _ = {
      temp = { 0, function(self, v, old) setter_log[#setter_log + 1] = old .. "->" .. v end },
      ro   = { 42, pp_onreadonly },
    } }
    setmetatable(o, cls)
    o.a = i
    o.b = i * 2
    o.temp = i + 5
    assert(o.a == i and o.b == i * 2 and o.temp == i + 5 and o.ro == 42)
    assert(o:Sum() == i + i * 2 + (i + 5))
    -- Read-only setter must still throw via exact Lua __newindex!
    o.ro = 42
    local ok_ro, err_ro = pcall(function() o.ro = 99 end)
    assert(not ok_ro and tostring(err_ro):find("Cannot change read only property", 1, true))
    -- Runtime addsetter / removesetter mutation on t._ (Insight-style dynamic props!)
    local dyn_hit = 0
    o._.dyn = { 10, function(_, v) dyn_hit = v end }
    o.dyn = 77
    assert(o.dyn == 77 and dyn_hit == 77)
    rawset(o, "dyn", o._.dyn[1])
    o._.dyn = nil
    o.dyn = 88
    assert(o.dyn == 88 and dyn_hit == 77)
    return o
  end

  -- Test across Interpreter, Tier-1, Tier-2, AND GC write barriers (old/black object + white fields)
  local keep = {}
  for i = 1, 80 do
    setter_log = {}
    local o = exercise_pp(i)
    assert(#setter_log == 1 and setter_log[1] == ("0->" .. tostring(i + 5)))
    if i == 10 then
      keep[1] = o
      collectgarbage("collect")  -- promote keep[1] to black/old
    end
  end
  -- Write young/white string key & table value onto old/black prop-proxy object -> verify GC barrier!
  local wkey = "white_key_" .. tostring(12345)
  local wval = { payload = "alive_after_gc" }
  keep[1][wkey] = wval
  wval = nil
  collectgarbage("collect")
  collectgarbage("collect")
  assert(keep[1][wkey].payload == "alive_after_gc")

  -- Monkey-patching _G.rawset must immediately bypass fast-path and invoke custom rawset!
  local custom_rawset_hits = 0
  local orig_rawset = rawset
  _G.rawset = function(t, k, v)
    custom_rawset_hits = custom_rawset_hits + 1
    return orig_rawset(t, k, v)
  end
  local o_mp = setmetatable({ _ = {} }, cls)
  o_mp.mp_field = 555
  _G.rawset = orig_rawset
  assert(custom_rawset_hits >= 1 and o_mp.mp_field == 555)

  -- Debug call hook must still observe __index / __newindex calls!
  local hook_calls = 0
  local o_hk = setmetatable({ _ = {} }, cls)
  debug.sethook(function() hook_calls = hook_calls + 1 end, "c")
  o_hk.hk_x = 12
  local hk_m = o_hk.Sum
  debug.sethook()
  assert(hook_calls >= 2 and hk_m == cls.Sum and o_hk.hk_x == 12)

  -- Custom __index / __newindex that looks similar MUST NOT falsely match!
  local custom_hits = 0
  local custom_cls = {
    __index = function(t, k) custom_hits = custom_hits + 1; return "custom:" .. k end,
    __newindex = function(t, k, v) custom_hits = custom_hits + 1; rawset(t, k, v + 1) end,
  }
  local o_c = setmetatable({ _ = {} }, custom_cls)
  o_c.z = 10
  assert(o_c.z == 11 and o_c.miss == "custom:miss" and custom_hits == 2)
end

-- 18. V3 Tier-2 -> Tier-1 Native Call Bridge (BC_FNEW / PROTO_NOJIT / Recursive Callees!)
do
  -- 18a. floater._ctor pattern: mutable captured upvalue BC_FNEW called from hot Tier-2 loop
  local function floater_ctor(obj, x)
    local acc = x
    obj.inc = function(d) acc = acc + d; return acc end
    acc = acc + 10
    return acc, acc * 2
  end
  local sum1, sum2 = 0, 0
  for i = 1, 500 do
    local o = {}
    local a, b = floater_ctor(o, i)
    sum1 = sum1 + a + o.inc(3)
    sum2 = sum2 + b
  end
  local e1, e2 = 0, 0
  for i = 1, 500 do
    e1 = e1 + (i + 10) + (i + 13)
    e2 = e2 + (i + 10) * 2
  end
  assert(sum1 == e1 and sum2 == e2)

  -- 18b. Error thrown inside bridged BC_FNEW callee unwinds cleanly through Tier-2 trace!
  local function fnew_maybe_err(x)
    local c = x
    local f = function() c = c + 1; return c end
    if x == 250 then error("BRIDGE_BOOM") end
    c = c + 5
    return f()
  end
  local ok_b, err_b = pcall(function()
    local s = 0
    for i = 1, 400 do
      s = s + fnew_maybe_err(i)
    end
    return s
  end)
  assert(not ok_b and tostring(err_b):find("BRIDGE_BOOM", 1, true))

  -- 18c. Recursive tree traversal called from hot Tier-2 loop!
  local function tree_sum(node)
    local s = node.v
    if node.ch then
      for i = 1, #node.ch do
        s = s + tree_sum(node.ch[i])
      end
    end
    return s
  end
  local function make_tree(d)
    if d == 0 then return { v = 1 } end
    return { v = d, ch = { make_tree(d - 1), make_tree(d - 1) } }
  end
  local root = make_tree(4)
  local expected_one = tree_sum(root)
  local total = 0
  for i = 1, 400 do
    total = total + tree_sum(root)
  end
  assert(total == expected_one * 400)
end

-- 19. Track 17A: Per-closure TNEW(0,0) feedback (1-site, 2-site, template, presized, array) + TNEW(asize>0,0)
do
  -- Single-site template-eligible closure (same fixed string keys -> tpl_state == 3)
  local function make_fixed_obj(x)
    local o = {}
    o.a = x
    o.b = x + 1
    o.c = x + 2
    o.d = x + 3
    o.e = x + 4
    o.f = x + 5
    return o
  end
  -- Single-site polymorphic non-template closure (varying keys -> tpl_state == 4, hbits > 0)
  local function make_poly_obj(i)
    local o = {}
    o["k" .. (i % 7)] = i
    o["m" .. (i % 11)] = i * 2
    o["n" .. (i % 13)] = i * 3
    o["p" .. (i % 17)] = i * 4
    o["q" .. (i % 19)] = i * 5
    return o
  end
  -- Two-site closure (must NOT confuse site 1 and site 2 via fn->l.sj_tnew_pcoffs!)
  local function make_two_sites(i)
    local a = {}
    a.x = i; a.y = i + 1; a.z = i + 2
    local b = {}
    b[1] = i; b[2] = i + 1; b[3] = i + 2; b[4] = i + 3
    local c = { nil, i }  -- BC_TNEW(asize=3, hbits=0) -> STUB_TNEW_ARR
    return a, b, c
  end
  local s = 0
  for i = 1, 300 do
    local o1 = make_fixed_obj(i)
    local o2 = make_poly_obj(i)
    local a, b, c = make_two_sites(i)
    s = s + o1.a + o1.f + o2["k" .. (i % 7)] + a.z + b[4] + c[2]
  end
  assert(s > 0)
  -- Verify GC safety after many slab/skel allocations
  collectgarbage("collect")
end

-- 20. Track 17A: Tier-2 Property-Proxy Metatable Fast-Path + Live Invalidation + Coroutine Yield Safety
do
  local function pp_index(t, k)
    local p = rawget(t, "_")[k]
    if p ~= nil then return p[1] end
    return getmetatable(t)[k]
  end
  local function pp_newindex(t, k, v)
    local p = rawget(t, "_")[k]
    if p == nil then
      rawset(t, k, v)
    else
      local old = p[1]
      p[1] = v
      p[2](t, v, old)
    end
  end
  local base_cls = { base_val = 777 }
  base_cls.__index = base_cls
  local cls = setmetatable({ __index = pp_index, __newindex = pp_newindex }, base_cls)
  function cls:GetVal() return self.x + self.prop + self.base_val end

  -- Hot Tier-2 loop doing __newindex rawset + __index method + __index prop[1] + inheritance!
  local objs = {}
  for i = 1, 120 do
    local o = setmetatable({ _ = { prop = { i * 10, function() end } } }, cls)
    objs[i] = o
  end
  local acc = 0
  for round = 1, 4 do
    for i = 1, 120 do
      local o = objs[i]
      o.x = i + round          -- __newindex (first round: missing key -> rawset; later: direct hit)
      o.y = nil                -- missing key nil write (no-op)
      acc = acc + o:GetVal()   -- __index method + __index prop[1] + __index inherited base_val!
    end
  end
  assert(acc > 0)

  -- Live invalidation after Tier-2 traces AND Tier-1 prop-proxy paths are hot!
  local live_setter_calls = 0
  local hot_obj = objs[1]
  hot_obj._.fresh = { 5, function(self, v, old) live_setter_calls = live_setter_calls + (v - old) end }
  local function write_fresh(o, v) o.fresh = v; return o.fresh end
  for i = 1, 100 do
    assert(write_fresh(hot_obj, 5 + i) == 5 + i)
  end
  assert(live_setter_calls == 100)

  -- Coroutine yield inside a property setter MUST NOT corrupt `old` (cframe_canyield check)!
  local co_old_seen, co_v_seen = nil, nil
  local co_obj = setmetatable({ _ = {
    yp = { 100, function(self, v, old)
      co_old_seen = old
      co_v_seen = v
      coroutine.yield("YIELDED")
    end }
  } }, cls)
  local function set_in_co(o, v) o.yp = v; return o.yp end
  -- Warm up set_in_co into Tier-1 first!
  for i = 1, 40 do
    local dummy = setmetatable({ _ = { yp = { i, function() end } } }, cls)
    assert(set_in_co(dummy, i + 1) == i + 1)
  end
  local co = coroutine.create(function() return set_in_co(co_obj, 250) end)
  local ok1, yv = coroutine.resume(co)
  assert(ok1 and yv == "YIELDED" and co_old_seen == 100 and co_v_seen == 250)
  local ok2, rv = coroutine.resume(co)
  assert(ok2 and rv == 250 and co_obj.yp == 250)

  -- Live _G.getmetatable / _G.rawget / mt.__metatable mutation after hot Tier-1/Tier-2!
  local orig_getmt = getmetatable
  local custom_mt_tbl = { GetVal = function() return 99999 end }
  _G.getmetatable = function() return custom_mt_tbl end
  assert(objs[2]:GetVal() == 99999)
  _G.getmetatable = orig_getmt
  assert(objs[2]:GetVal() ~= 99999)

  -- Adding __metatable on cls must immediately disable prop-proxy __index bypass!
  cls.__metatable = { GetVal = function() return 88888 end }
  assert(objs[3]:GetVal() == 88888)
  cls.__metatable = nil
end

-- 21. Track 17A: Tier-1.5 BC_GGET IC Invalidation (_G rehash, nil + __index, setfenv, jit.flush)
do
  _G.__sj_gget_ic_val = 42
  local function read_g()
    return __sj_gget_ic_val
  end
  for i = 1, 60 do assert(read_g() == 42) end
  -- Force _G rehash by inserting 250 fresh globals
  for i = 1, 250 do _G["__sj_rehash_g_" .. i] = i end
  _G.__sj_gget_ic_val = 99
  for i = 1, 30 do assert(read_g() == 99) end
  -- Swap function environment via setfenv!
  local env2 = { __sj_gget_ic_val = 777 }
  setfenv(read_g, env2)
  for i = 1, 30 do assert(read_g() == 777) end
  -- Environment with __index when key becomes nil
  setmetatable(env2, { __index = function() return 1234 end })
  env2.__sj_gget_ic_val = nil
  for i = 1, 30 do assert(read_g() == 1234) end
  -- Clean up _G
  _G.__sj_gget_ic_val = nil
  for i = 1, 250 do _G["__sj_rehash_g_" .. i] = nil end
  if jit and jit.flush then
    jit.flush()
    assert(read_g() == 1234)
  end
end

-- 22. Track 17A: Tier-1.5 Inline TSETS/TSETV Empty-Slot + Collision + Tombstone + GC Barrier
do
  local function fill_and_mutate(t, prefix)
    t.f1 = 1; t.f2 = 2; t.f3 = 3; t.f4 = 4
    t.f5 = 5; t.f6 = 6; t.f7 = 7; t.f8 = 8
    t.f3 = nil          -- create tombstone
    t.f3 = 33           -- tombstone reuse!
    t.missing_nil = nil -- nil to missing key = no-op
    t[prefix .. "a"] = { v = 10 }
    t[prefix .. "b"] = { v = 20 }
    t[prefix .. "a"] = nil
    t[prefix .. "a"] = { v = 100 }
    return t.f1 + t.f3 + t.f8 + t[prefix .. "a"].v + t[prefix .. "b"].v
  end
  local old_t = {}
  old_t.seed = 1
  collectgarbage("collect")  -- promote old_t to black/old
  for i = 1, 80 do
    local fresh = {}
    assert(fill_and_mutate(fresh, "p" .. i .. "_") == 1 + 33 + 8 + 100 + 20)
    if i % 10 == 0 then
      assert(fill_and_mutate(old_t, "old_" .. i .. "_") == 1 + 33 + 8 + 100 + 20)
      collectgarbage("step", 5)
    end
  end
  collectgarbage("collect")
  assert(old_t.old_80_a.v == 100 and old_t.old_80_b.v == 20)
end

-- 23. Track 17A: Direct Native Tier-2 -> Tier-1 Trampoline (Stack Growth + Vararg + Deep Recursion)
do
  -- Deep recursion with stack growth inside Tier-1 called from Tier-2 loop!
  local function deep_rec(n)
    local a, b, c, d = n, n + 1, n + 2, n + 3
    if n <= 0 then return a + b + c + d end
    return deep_rec(n - 1) + 1
  end
  local sum_rec = 0
  for i = 1, 300 do
    sum_rec = sum_rec + deep_rec(40)
  end
  assert(sum_rec == (0 + 1 + 2 + 3 + 40) * 300)

  -- Vararg bridged function called from Tier-2 loop (must route via vm_pcall safely)
  local function varg_bridge(tag, ...)
    local c = tag
    local f = function() return c end  -- forces BC_FNEW -> bridged!
    local n = select("#", ...)
    local s = f()
    for i = 1, n do s = s + (select(i, ...) or 0) end
    return s
  end
  local vs = 0
  for i = 1, 300 do
    vs = vs + varg_bridge(i, 1, 2, 3)
  end
  assert(vs == (300 * 301) / 2 + 6 * 300)
end

-- 24. Track 17A: lj_tab_isempty / next(t) / table.remove (Draining Hash, [false] key, Edge Cases!)
do
  -- 24a. Drain a 1024-entry hash table one-by-one checking BOTH `next(t) == nil` and `not next(t)`!
  local function drain_test(use_bool_cmp)
    local h = {}
    local keys = {}
    for i = 1, 600 do
      local k = "ent_" .. i
      h[k] = i
      keys[i] = k
    end
    local non_empty_cnt, empty_cnt = 0, 0
    for i = 1, 600 do
      h[keys[i]] = nil
      if use_bool_cmp then
        if not next(h) then empty_cnt = empty_cnt + 1 else non_empty_cnt = non_empty_cnt + 1 end
      else
        if next(h) == nil then empty_cnt = empty_cnt + 1 else non_empty_cnt = non_empty_cnt + 1 end
      end
    end
    assert(non_empty_cnt == 599 and empty_cnt == 1)
  end
  for r = 1, 4 do
    drain_test(false)
    drain_test(true)
  end

  -- 24b. CRITICAL semantic edge case: table with ONLY `[false] = 1`!
  -- `next(t) == nil` MUST be false, while `if next(t) then` MUST be false (because key `false` is falsy)!
  local tf = { [false] = 123 }
  local function check_false_key(t)
    local is_nil = (next(t) == nil)
    local is_truthy = false
    if next(t) then is_truthy = true end
    return is_nil, is_truthy
  end
  for i = 1, 200 do
    local is_nil, is_truthy = check_false_key(tf)
    assert(is_nil == false and is_truthy == false)
  end
  -- Now switch from normal table to [false] table inside a hot Tier-2 loop!
  local normal_t = { a = 1 }
  for i = 1, 200 do
    local cur = (i == 180) and tf or normal_t
    local is_nil, is_truthy = check_false_key(cur)
    if i == 180 then
      assert(is_nil == false and is_truthy == false)
    else
      assert(is_nil == false and is_truthy == true)
    end
  end

  -- 24c. table.remove fast path in Tier-1 (pop, shift, empty, out-of-range, nil pos)
  local function test_tremove()
    local a = { 10, 20, 30, 40, 50 }
    assert(table.remove(a) == 50 and #a == 4)
    assert(table.remove(a, 1) == 10 and #a == 3 and a[1] == 20 and a[3] == 40)
    assert(table.remove(a, nil) == 40 and #a == 2)
    assert(table.remove(a, 0) == nil and #a == 2)
    assert(table.remove(a, 99) == nil and #a == 2)
    assert(select("#", table.remove(a, 99)) == 0)
    local empty = {}
    assert(select("#", table.remove(empty)) == 0)
    return a[1] + a[2]
  end
  for i = 1, 60 do
    assert(test_tremove() == 50)
  end
end

-- 25. Track 18A: Re-entrant Nested Tier-2 <-> Tier-1 Execution (Depth 1..12, pcall, Uncaught Error, Stack Grow, Deferred Flush!)
do
  -- 25a. T2_outer -> T1_mid (BC_FNEW) -> T2_inner (hot loop) -> T1_leaf (BC_FNEW)
  local function leaf_fnew(x, do_err)
    local cap = x
    local f = function() cap = cap + 1; return cap end
    if do_err then error("DEPTH2_BOOM_" .. tostring(x)) end
    return f()
  end

  local function inner_t2_loop(n, err_at)
    local s = 0
    for i = 1, n do
      s = s + leaf_fnew(i, i == err_at)
    end
    return s
  end

  -- Pre-warm inner_t2_loop into Tier-2!
  assert(inner_t2_loop(120, -1) == 120 * 121 / 2 + 120)

  local function mid_t1_bridge(n, err_at, catch_inner)
    local tag = n
    local f = function() return tag end  -- BC_FNEW -> bridged to Tier-1
    if catch_inner then
      local ok, res = pcall(inner_t2_loop, n, err_at)
      if not ok then
        return f() + (tostring(res):find("DEPTH2_BOOM_", 1, true) and 100000 or -1)
      end
      return f() + res
    else
      return f() + inner_t2_loop(n, err_at)
    end
  end

  -- Normal nested T2 -> T1 -> T2 -> T1
  local acc = 0
  for i = 1, 200 do
    acc = acc + mid_t1_bridge(20, -1, false)
  end
  assert(acc == 200 * (20 + (20 * 21 / 2 + 20)))

  -- Error thrown at depth 2 caught by pcall at depth 1 (depth 0 outer T2 trace MUST continue cleanly!)
  local caught_acc = 0
  for i = 1, 150 do
    caught_acc = caught_acc + mid_t1_bridge(20, (i == 100) and 15 or -1, true)
  end
  assert(caught_acc == 149 * (20 + (20 * 21 / 2 + 20)) + (20 + 100000))

  -- Uncaught error thrown at depth 2 unwinds cleanly all the way out of depth 0 outer T2 trace!
  local ok_unc, err_unc = pcall(function()
    local s = 0
    for i = 1, 150 do
      s = s + mid_t1_bridge(20, (i == 120) and 12 or -1, false)
    end
    return s
  end)
  assert(not ok_unc and tostring(err_unc):find("DEPTH2_BOOM_12", 1, true))

  -- Deep mutual recursion exceeding SJ_CCALL_MAX_DEPTH (= 8) safely falls back at depth >= 8!
  local mut_b
  local function mut_a(d)
    local k = d
    local f = function() return k end
    if d <= 0 then return f() end
    return f() + mut_b(d - 1)
  end
  mut_b = function(d)
    local s = 0
    for i = 1, 2 do
      if d > 0 then s = s + mut_a(d - 1) end
    end
    return s + d
  end
  local m_exp = mut_a(10)
  local m_sum = 0
  for i = 1, 120 do
    m_sum = m_sum + mut_a(10)
  end
  assert(m_sum == m_exp * 120)

  -- Stack reallocation inside depth 2 (deep recursion inside inner T2 -> T1)
  local function grow_rec(n)
    local a, b, c, d, e = n, n + 1, n + 2, n + 3, n + 4
    if n <= 0 then return a + b + c + d + e end
    return grow_rec(n - 1) + 1
  end
  local function mid_grow(n)
    local f = function() return 1 end
    return f() + grow_rec(n)
  end
  local g_sum = 0
  for i = 1, 150 do
    g_sum = g_sum + mid_grow((i == 120) and 180 or 10)
  end
  assert(g_sum == 149 * (1 + 10 + 10) + (1 + 10 + 180))

  -- Deferred jit.flush() triggered inside depth 2 must wait until depth == 0 and never crash!
  if jit and jit.flush then
    local function leaf_flush(do_flush)
      local f = function() return 7 end
      if do_flush then jit.flush() end
      return f()
    end
    local function inner_flush(do_flush)
      local s = 0
      for i = 1, 60 do
        s = s + leaf_flush(do_flush and i == 40)
      end
      return s
    end
    inner_flush(false)
    local function mid_flush(do_flush)
      local f = function() return 3 end
      return f() + inner_flush(do_flush)
    end
    local fl_sum = 0
    for i = 1, 120 do
      fl_sum = fl_sum + mid_flush(i == 100)
    end
    assert(fl_sum == 120 * (3 + 60 * 7))
  end
end

-- 26. Track 18A: Recursive BRIDGE_ME BC_JITERL (BehaviourNode:Stop pattern) + STUB_ITERC FF_ipairs_aux Edge Cases
do
  local Node = {}
  Node.__index = Node
  function Node:Stop()
    local cnt = 1
    if self.children then
      for i, child in ipairs(self.children) do
        cnt = cnt + child:Stop()
      end
    end
    return cnt
  end
  local function build_bt(depth, fanout)
    local n = setmetatable({ id = depth }, Node)
    if depth > 0 then
      n.children = {}
      for i = 1, fanout do
        n.children[i] = build_bt(depth - 1, fanout)
      end
    end
    return n
  end
  local bt_root = build_bt(3, 3)  -- 1 + 3 + 9 + 27 = 40 nodes
  -- First warm up Node:Stop's inner ipairs loop directly so BC_JITERL compiles!
  local flat = setmetatable({ children = {} }, Node)
  for i = 1, 80 do flat.children[i] = setmetatable({}, Node) end
  for i = 1, 5 do assert(flat:Stop() == 81) end
  -- Now call recursive bt_root:Stop() from a hot Tier-2 outer loop!
  local stop_sum = 0
  for i = 1, 300 do
    stop_sum = stop_sum + bt_root:Stop()
  end
  assert(stop_sum == 300 * 40)

  -- STUB_ITERC FF_ipairs_aux edge cases (empty, hole, hash-part integer keys, rb == 2, custom iter)
  local function test_iterc_edges()
    local s1 = 0
    for i, v in ipairs({}) do s1 = s1 + i + v end
    assert(s1 == 0)

    local s2 = 0
    for i, v in ipairs({ 10, 20, nil, 40 }) do s2 = s2 + i * 100 + v end
    assert(s2 == 110 + 220)

    -- Hash-part integer keys (hmask != 0) must still iterate properly!
    local ht = { a = 1, b = 2, c = 3 }
    ht[1] = 11; ht[2] = 22; ht[3] = 33
    local s3 = 0
    for i, v in ipairs(ht) do s3 = s3 + i * 100 + v end
    assert(s3 == 111 + 222 + 333)

    -- Single loop variable (rb == 2: `for i in ipairs(t)`)
    local s4 = 0
    for i in ipairs({ "a", "b", "c", "d" }) do s4 = s4 + i end
    assert(s4 == 10)

    -- Custom iterator (non-ipairs) via BC_ITERC
    local function range_it(lim, cur)
      cur = cur + 1
      if cur <= lim then return cur, cur * 10 end
    end
    local s5 = 0
    for k, v in range_it, 5, 0 do s5 = s5 + k + v end
    assert(s5 == 15 + 150)
    return s2 + s3 + s4 + s5
  end
  for i = 1, 60 do
    assert(test_iterc_edges() == 330 + 666 + 10 + 165)
  end
end

-- 27. Track 18A: 1-Byte g->sj_prop_builtins_ok Live Invalidation (All 4 Tiers) + Polymorphic hmask IR_HREF
do
  local function pp_idx(t, k)
    local p = rawget(t, "_")[k]
    if p ~= nil then return p[1] end
    return getmetatable(t)[k]
  end
  local function pp_newidx(t, k, v)
    local p = rawget(t, "_")[k]
    if p == nil then
      rawset(t, k, v)
    else
      local old = p[1]
      p[1] = v
      p[2](t, v, old)
    end
  end
  local cls = { __index = pp_idx, __newindex = pp_newidx }
  function cls:Read() return self.val end

  -- Create objects with 4 different hmask sizes (polymorphic hmask test for IR_HREF(t, pkey)!)
  local poly_objs = {}
  local sizes = { 1, 4, 16, 40 }
  for i = 1, 160 do
    local o = { _ = { val = { i, function() end } } }
    local nf = sizes[((i - 1) % 4) + 1]
    for f = 1, nf do o["pad_" .. f] = f end
    setmetatable(o, cls)
    poly_objs[i] = o
  end

  local s = 0
  for r = 1, 3 do
    for i = 1, 160 do
      local o = poly_objs[i]
      o.dyn_w = i + r
      s = s + o:Read() + o.dyn_w
    end
  end
  assert(s > 0)

  -- Live invalidation of g->sj_prop_builtins_ok INSIDE an already-compiled hot Tier-2 trace!
  local orig_rawget = rawget
  local orig_rawset = rawset
  local orig_getmt = getmetatable
  local rg_hits, rs_hits, gm_hits = 0, 0, 0
  local patch_rg = function(t, k) rg_hits = rg_hits + 1; return orig_rawget(t, k) end
  local patch_rs = function(t, k, v) rs_hits = rs_hits + 1; return orig_rawset(t, k, v) end
  local patch_gm = function(t) gm_hits = gm_hits + 1; return orig_getmt(t) end

  -- 27a. Mutate _G.rawset via direct Tier-2 GSET mid-loop!
  for i = 1, 160 do
    local o = setmetatable({ _ = {} }, cls)
    if i == 120 then _G.rawset = patch_rs end
    o.k_live = i
  end
  _G.rawset = orig_rawset
  assert(rs_hits >= 41)

  -- 27b. Mutate _G["rawget"] via dynamic TSETV mid-loop!
  local k_rg = "rawget"
  for i = 1, 160 do
    local o = poly_objs[i]
    if i == 120 then _G[k_rg] = patch_rg end
    local v = o.val
    assert(v == i)
  end
  _G.rawget = orig_rawget
  assert(rg_hits >= 41)

  -- 27c. Mutate _G.getmetatable via C rawset(_G, ...) mid-loop!
  for i = 1, 160 do
    local o = poly_objs[i]
    if i == 120 then orig_rawset(_G, "getmetatable", patch_gm) end
    local m = o.Read
    assert(m == cls.Read)
  end
  _G.getmetatable = orig_getmt
  assert(gm_hits >= 41)
end

-- 28. Track 18A: Dual-Site TNEW(0,0) Feedback in Same Closure (class.lua `obj = {}` + `obj._ = {}`)
do
  local function make_dual_obj(i)
    local obj = {}
    obj.a = i; obj.b = i + 1; obj.c = i + 2; obj.d = i + 3
    obj.e = i + 4; obj.f = i + 5; obj.g = i + 6; obj.h = i + 7
    obj._ = {}
    obj._.p1 = { i, 1 }
    obj._.p2 = { i + 1, 2 }
    local arr = {}
    arr[1] = i; arr[2] = i * 2; arr[3] = i * 3; arr[4] = i * 4
    return obj, arr
  end
  local tot = 0
  for i = 1, 400 do
    local o, a = make_dual_obj(i)
    tot = tot + o.a + o.h + o._.p1[1] + o._.p2[1] + a[4]
  end
  assert(tot == 400 * 401 / 2 * 8 + 400 * (7 + 1))
  collectgarbage("collect")
end

-- 29. Track 19A: Multi-Hop OOP Inheritance in Tier-1.5 STUB_TGETS & STUB_TGETV + Cycle Detection!
do
  -- 5-level self-indexing OOP hierarchy (Base -> L2 -> L3 -> L4 -> L5)
  local Base = { base_m = 100, shared = 1 }; Base.__index = Base
  local L2 = setmetatable({ l2_m = 200 }, Base); L2.__index = L2
  local L3 = setmetatable({ l3_m = 300 }, L2); L3.__index = L3
  local L4 = setmetatable({ l4_m = 400 }, L3); L4.__index = L4
  local L5 = setmetatable({ l5_m = 500, shared = 5 }, L4); L5.__index = L5

  -- Forced Tier-1.5 via BC_FNEW so STUB_TGETS & STUB_TGETV execute directly!
  local function lookup_chain(obj, k1, k2, k_miss)
    local f = function() return 0 end
    local a = obj.base_m + obj.l2_m + obj.l3_m + obj.l4_m + obj.l5_m + obj.shared
    local b = (obj.OnStop == nil) and 1 or 0
    local c = obj[k1] + obj[k2] + ((obj[k_miss] == nil) and 1 or 0)
    return a + b + c + f()
  end

  local inst = setmetatable({ own = 7 }, L5)
  for i = 1, 80 do
    assert(lookup_chain(inst, "base_m", "l3_m", "no_such_prop") == (100+200+300+400+500+5) + 1 + (100+300+1))
  end

  -- Prop-proxy subclass inheriting from multi-hop self-indexing base class!
  local function pp_idx(t, k)
    local p = rawget(t, "_")[k]
    if p ~= nil then return p[1] end
    return getmetatable(t)[k]
  end
  local PPSub = setmetatable({ __index = pp_idx, sub_v = 77 }, L3)
  local pp_inst = setmetatable({ _ = { hp = { 50, function() end } } }, PPSub)
  local function pp_chain(o)
    local f = function() return 0 end
    return o.base_m + o.l2_m + o.l3_m + o.sub_v + o.hp + ((o.missing_x == nil) and 1 or 0) + f()
  end
  for i = 1, 60 do
    assert(pp_chain(pp_inst) == 100 + 200 + 300 + 77 + 50 + 1)
  end

  -- Cyclic __index chain (>8 hops) MUST still raise "loop in gettable" cleanly!
  local cyc1, cyc2 = {}, {}
  cyc1.__index = cyc1; cyc2.__index = cyc2
  setmetatable(cyc1, cyc2); setmetatable(cyc2, cyc1)
  local cyc_obj = setmetatable({}, cyc1)
  local function read_cyc(o) local f = function() return 0 end; return o.nope, f() end
  local ok_c, err_c = pcall(read_cyc, cyc_obj)
  assert(not ok_c and tostring(err_c):find("loop in gettable", 1, true))
end

-- 30. Track 19A: Tier-2 Dynamic String IR_NEWREF + GC-Object (TAB/FUNC) IR_NEWREF + Black->White GC Barrier!
do
  -- 30a. Dynamic string keys (empty mainpos, collisions, rehash, black table + white/old strings)
  local keys = {}
  for i = 1, 80 do keys[i] = "dyn_k_" .. tostring(i) end

  local function fill_dyn_str(t, n, val_base)
    for i = 1, n do
      t[keys[i]] = val_base + i
    end
  end
  for r = 1, 10 do
    local fresh = {}
    fill_dyn_str(fresh, 60, r * 1000)
    assert(fresh[keys[1]] == r * 1000 + 1 and fresh[keys[60]] == r * 1000 + 60)
  end

  -- Old/black table receiving newly-allocated WHITE dynamic string keys -> GC write barrier test!
  local old_str_tab = { seed = 1 }
  collectgarbage("collect")  -- promote old_str_tab to black/old
  local white_keys = {}
  for i = 1, 120 do
    local wk = "wk_" .. tostring(i) .. "_" .. tostring(i * 17)
    white_keys[i] = wk
    old_str_tab[wk] = i * 3
  end
  collectgarbage("collect")
  collectgarbage("collect")
  for i = 1, 120 do
    assert(old_str_tab[white_keys[i]] == i * 3)
  end

  -- 30b. GCtab* and GCfunc* keys in Tier-2 IR_NEWREF (including t[t] = v, collisions, rehash, GC barrier!)
  local tab_keys = {}
  local fn_keys = {}
  for i = 1, 80 do
    tab_keys[i] = { id = i }
    fn_keys[i] = function() return i end
  end

  local old_gc_tab = { seed = 1 }
  collectgarbage("collect")  -- promote old_gc_tab to black/old

  for r = 1, 8 do
    local m = {}
    for i = 1, 60 do
      m[tab_keys[i]] = i * 10
      m[fn_keys[i]] = i * 20
    end
    m[m] = 9999  -- self-key edge case (ir->op1 == ir->op2)!
    assert(m[tab_keys[1]] == 10 and m[tab_keys[60]] == 600)
    assert(m[fn_keys[1]] == 20 and m[fn_keys[60]] == 1200)
    assert(m[m] == 9999)
  end

  -- Insert brand-new WHITE table/closure keys into OLD/BLACK table inside hot Tier-2 loop!
  local saved_white_tabs = {}
  for i = 1, 100 do
    local wt = { tag = i }
    saved_white_tabs[i] = wt
    old_gc_tab[wt] = i * 7
  end
  collectgarbage("collect")
  collectgarbage("collect")
  for i = 1, 100 do
    assert(old_gc_tab[saved_white_tabs[i]] == i * 7)
  end
end

-- 31. Track 19A: Tier-2 Register-Preserving Polymorphic TNEW(0,0) Fast Stub (lj_vm_tnew_fb_fast)
do
  -- Mimics DST Class() factory: 12 distinct closures sharing ONE proto (PROTO_CLC_POLY!)
  -- covering: empty {}, array {}, small hash (hcolo), large hash (hbits=4/5), and template!
  local function make_factory(kind)
    return function(i)
      local t = {}
      if kind == "empty" then
        -- stays empty {} (tpl_state == 0, hbits == 0, asize_idx == 0)
      elseif kind == "arr" then
        t[1] = i; t[2] = i + 1; t[3] = i + 2; t[4] = i + 3
      elseif kind == "small_skel" then
        t.a = i; t.b = i + 1; t.c = i + 2
      elseif kind == "big_skel" then
        t.f1 = i; t.f2 = i; t.f3 = i; t.f4 = i; t.f5 = i; t.f6 = i
        t.f7 = i; t.f8 = i; t.f9 = i; t.f10 = i; t.f11 = i; t.f12 = i
      else
        -- polymorphic keys -> tpl_state == 4 (non-template presized hash)
        t["p" .. (i % 7)] = i
        t["q" .. (i % 11)] = i + 1
        t["r" .. (i % 13)] = i + 2
        t["s" .. (i % 17)] = i + 3
      end
      return t
    end
  end

  local factories = {
    make_factory("empty"),
    make_factory("arr"),
    make_factory("small_skel"),
    make_factory("big_skel"),
    make_factory("poly"),
    make_factory("small_skel"),
    make_factory("big_skel"),
    make_factory("empty"),
  }
  -- Warm up all closures and verify exact results & preserved FP XMM registers across TNEW_FB!
  local fp_acc = 0.25
  for i = 1, 300 do
    local f = factories[((i - 1) % #factories) + 1]
    local x1, x2, x3 = i * 1.5, i * 0.25, i * 0.125
    local t = f(i)
    fp_acc = fp_acc + x1 + x2 + x3
    local k = ((i - 1) % #factories) + 1
    if k == 2 then assert(t[4] == i + 3)
    elseif k == 3 or k == 6 then assert(t.a == i and t.c == i + 2)
    elseif k == 4 or k == 7 then assert(t.f1 == i and t.f12 == i)
    elseif k == 5 then assert(t["p" .. (i % 7)] == i)
    end
  end
  assert(fp_acc > 1000.0)
  collectgarbage("collect")
end

-- 32. Track 19A: LUNROLL Inside Called Function Auto-Marks BRIDGE_ME Cleanly!
do
  local function multi_loop_callee(n)
    local s = 0
    for i = 1, n do s = s + i end
    for i = 1, n do s = s + i * 2 end
    return s
  end
  local acc = 0
  for i = 1, 200 do
    acc = acc + multi_loop_callee(15)
  end
  assert(acc == 200 * (120 + 240))
end

-- 33. Track 20A-1: Register-Preserving IR_ALEN (len / len_hint) & lj_tab_remove_shift_fast
do
  -- 33a. Diverse array sizes (0, 1, 2, 7, 16, 65) + hash-part integer keys + XMM preservation
  local htab = {}
  htab[1] = 10; htab[2] = 20; htab[3] = 30; htab.extra = true
  local arrays = {
    {},
    {1},
    {1, 2},
    {1, 2, 3, 4, 5, 6, 7},
    {1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16},
    htab,
  }
  local big = {}
  for i = 1, 65 do big[i] = i end
  arrays[7] = big
  local expected = { 0, 1, 2, 7, 16, 3, 65 }

  local function sum_lens(list, x, y, z)
    local tot = 0
    for i = 1, #list do
      local t = list[i]
      tot = tot + #t
    end
    return tot + x + y + z
  end
  for iter = 1, 200 do
    local res = sum_lens(arrays, 0.25, 0.5, 0.75)
    assert(res == (0 + 1 + 2 + 7 + 16 + 3 + 65) + 1.5)
  end

  -- 33b. RemoveByValue (first, middle, last, duplicates, empty) with live FP XMM values!
  local function remove_by_value(t, value)
    if t ~= nil then
      for i = #t, 1, -1 do
        if t[i] == value then
          table.remove(t, i)
        end
      end
    end
  end
  local f1, f2, f3 = function() end, function() end, function() end
  local fp_sum = 0.0
  for iter = 1, 200 do
    local a, b, c = iter * 0.5, iter * 0.25, iter * 0.125
    local t1 = { f1, f2, f1, f3, f1 }
    remove_by_value(t1, f1)
    assert(#t1 == 2 and t1[1] == f2 and t1[2] == f3)
    remove_by_value(t1, f3)
    assert(#t1 == 1 and t1[1] == f2)
    remove_by_value(t1, f2)
    assert(#t1 == 0)
    remove_by_value(t1, f1)
    assert(#t1 == 0)
    fp_sum = fp_sum + a + b + c
  end
  assert(fp_sum == 200 * 201 / 2 * 0.875)
end

-- 34. Track 20A-2: Skeleton Cloner + Dynamic-Str HREF Bloom + GC-Key NEWREF Collisions + Poly TNEW Fold
do
  -- 34a. High-collision GCtab*/GCfunc* IR_NEWREF (64 distinct table & func keys -> chains!)
  local gkeys = {}
  for i = 1, 64 do
    gkeys[i] = (i % 2 == 0) and { id = i } or (function() return i end)
  end
  local function fill_gc_keys(t, ks)
    for i = 1, #ks do
      t[ks[i]] = i
    end
  end
  for iter = 1, 150 do
    local w = {}
    fill_gc_keys(w, gkeys)
    local cnt = 0
    for i = 1, 64 do
      assert(w[gkeys[i]] == i)
      cnt = cnt + 1
    end
    assert(cnt == 64)
  end

  -- 34b. Dynamic string IR_HREF bloom bypass (both negative misses and positive hits + mid-loop add!)
  local dyn_t = { alpha = 11, beta = 22, gamma = 33 }
  local dkeys = { "alpha", "nope1", "beta", "nope2", "gamma", "nope3", "delta" }
  local function probe_dyn(t, ks)
    local s = 0
    for i = 1, #ks do
      local v = t[ks[i]]
      if v then s = s + v end
    end
    return s
  end
  for iter = 1, 200 do
    if iter == 150 then dyn_t.delta = 44 end
    local expected_sum = (iter >= 150) and 110 or 66
    assert(probe_dyn(dyn_t, dkeys) == expected_sum)
  end

  -- 34c. Polymorphic CALLA(lj_tab_new_fb_jit) TBAR/alias folding & GC safety across collectgarbage("step")
  local function make_poly_ctor(mode)
    return function(v1, v2)
      local o = {}
      if mode == 1 then
        o.a = v1; o.b = v2; o.c = v1 + v2
      elseif mode == 2 then
        o.k1 = v1; o.k2 = v2; o.k3 = 3; o.k4 = 4; o.k5 = 5; o.k6 = 6; o.k7 = 7; o.k8 = 8; o.k9 = 9
      else
        o[1] = v1; o[2] = v2
      end
      return o
    end
  end
  local p1, p2, p3 = make_poly_ctor(1), make_poly_ctor(2), make_poly_ctor(3)
  local retained = {}
  for iter = 1, 250 do
    local o1 = p1(iter, iter * 2)
    local o2 = p2(iter, iter * 3)
    local o3 = p3(iter, iter * 4)
    assert(o1.a == iter and o1.b == iter * 2 and o1.c == iter * 3)
    assert(o2.k1 == iter and o2.k2 == iter * 3 and o2.k9 == 9)
    assert(o3[1] == iter and o3[2] == iter * 4)
    if iter % 25 == 0 then
      retained[#retained + 1] = { o1 = o1, o2 = o2, o3 = o3 }
      collectgarbage("step", 2)
    end
  end
  collectgarbage("collect")
  assert(retained[#retained].o1.a == 250 and retained[#retained].o2.k2 == 750 and retained[#retained].o3[2] == 1000)
end

-- 35. Track 20A-3: Tier-1.5 STUB_TGETS_IC / STUB_TSETS_IC Adversarial Invalidation + FF_assert
do
  local BaseA = {}; BaseA.__index = BaseA
  function BaseA:tag() return "A" end
  local BaseB = {}; BaseB.__index = BaseB
  function BaseB:tag() return "B" end
  local Sub = setmetatable({}, BaseA); Sub.__index = Sub

  local function read_tag(o)
    local r = assert(o:tag(), "missing tag")
    assert(r ~= nil)
    return r
  end
  local function rw_field(o, v)
    o.val = v
    return o.val
  end

  local inst = setmetatable({ val = 0 }, Sub)
  -- Warm Tier-1.5 and populate 2-hop OOP IC (Sub -> BaseA) and own-field IC!
  for i = 1, 60 do
    assert(read_tag(inst) == "A")
    assert(rw_field(inst, i) == i)
  end

  -- 35a. Mid-flight subclass override MUST immediately override cached 2-hop BaseA:tag()!
  function Sub:tag() return "SUB_OVERRIDE" end
  for i = 1, 40 do
    assert(read_tag(inst) == "SUB_OVERRIDE")
  end

  -- 35b. Removing subclass override MUST fall back to BaseA:tag() again!
  Sub.tag = nil
  for i = 1, 40 do
    assert(read_tag(inst) == "A")
  end

  -- 35c. Reparenting Sub -> BaseB via setmetatable MUST immediately see BaseB:tag()!
  setmetatable(Sub, BaseB)
  for i = 1, 40 do
    assert(read_tag(inst) == "B")
  end

  -- 35d. Own-field IC across table resize (hmask change) + black GC barrier!
  for i = 1, 40 do
    inst["extra_" .. i] = i
    assert(rw_field(inst, 1000 + i) == 1000 + i)
  end
  collectgarbage("collect")
  assert(rw_field(inst, { nested = 99 }).nested == 99)

  -- 35e. FF_assert error throwing on false/nil in Tier-1.5!
  local function check_assert_fail(x)
    assert(x, "EXPECTED_ASSERT_ERR")
    return 1
  end
  for i = 1, 40 do assert(check_assert_fail(true) == 1) end
  local ok1, err1 = pcall(check_assert_fail, false)
  local ok2, err2 = pcall(check_assert_fail, nil)
  assert(not ok1 and tostring(err1):find("EXPECTED_ASSERT_ERR", 1, true))
  assert(not ok2 and tostring(err2):find("EXPECTED_ASSERT_ERR", 1, true))
end

-- 36. Track 20A Regression: Tier-2 patches BC_ITERN / down-recursive BC_RET* to BC_JLOOP
--     BEFORE Tier-1.5 compiles the proto -> mjit_compile_proto MUST unwrap BC_JLOOP via
--     mjit_orig_loop_ins() instead of miscompiling BC_ITERN as a no-op BC_LOOP (infinite spin!).
do
  -- 36a. BC_ITERN patched to BC_JLOOP on call #1, then Tier-1.5 compiles proto on call #10,
  --      then jit.flush() unpatches BC_JLOOP back to BC_ITERN and runs in Tier-1.5!
  local big = {}
  for i = 1, 200 do big["comp_" .. i] = i end

  local function find_comp(comps, target)
    local found = nil
    for k, v in pairs(comps) do
      if v == target then
        found = k
        break
      end
    end
    return found
  end

  -- Call 1..3: 200 iterations per call makes Tier-2 compile BC_ITERN -> BC_JLOOP BEFORE
  -- find_comp hits Tier-1.5 hotfunc threshold!
  assert(find_comp(big, 199) == "comp_199")
  assert(find_comp(big, 200) == "comp_200")
  -- Calls 4..30: Tier-1.5 compiles find_comp WHILE pc holds BC_JLOOP(BC_ITERN)!
  for i = 1, 30 do
    assert(find_comp(big, (i % 200) + 1) == "comp_" .. ((i % 200) + 1))
  end
  -- Flush Tier-2 traces so BC_JLOOP unpatches back to BC_ITERN and Tier-1.5 executes
  -- its compiled loop natively (would infinite-loop forever if BC_ITERN was miscompiled!).
  if jit and jit.flush then jit.flush() end
  local small = { a = 10, b = 20, c = 30 }
  for i = 1, 50 do
    assert(find_comp(small, 20) == "b")
    assert(find_comp(small, 999) == nil)
  end

  -- 36b. Down-recursive BC_RET1 patched to BC_JLOOP before Tier-1.5 compiles the proto!
  local function down_rec(n)
    if n <= 0 then return 0 end
    return down_rec(n - 1) + 1
  end
  -- Single deep call triggers Tier-2 down-recursion trace (patches BC_RET1 -> BC_JLOOP)
  -- before down_rec is compiled by Tier-1.5!
  assert(down_rec(150) == 150)
  for i = 1, 40 do
    assert(down_rec(10) == 10)
  end
  if jit and jit.flush then jit.flush() end
  for i = 1, 40 do
    assert(down_rec(12) == 12)
  end
end

-- 37. Track 20A Regression: STUB_TGETS_IC SJMjitIC.mt GC & slab-reuse (ABA) safety
do
  local function call_m(o)
    return o:m()
  end
  for round = 1, 30 do
    local Base = { m = function() return round * 100 end }
    Base.__index = Base
    local Sub = setmetatable({}, Base)
    Sub.__index = Sub
    local obj = setmetatable({}, Sub)
    for j = 1, 20 do
      assert(call_m(obj) == round * 100)
    end
    -- Drop metatables and force GC + slab reuse with new metatables of different shapes!
    Base, Sub, obj = nil, nil, nil
    collectgarbage("collect")
    local noise = {}
    for k = 1, 16 do
      local t = { a = k, b = k + 1, c = k + 2, d = k + 3 }
      t.__index = t
      noise[k] = t
    end
    local Alt = { m = function() return -round end, x = 1, y = 2 }
    Alt.__index = Alt
    local alt_obj = setmetatable({}, Alt)
    assert(call_m(alt_obj) == -round)
  end
end

-- 38. Track 21A-1: Tier-2 Register-Preserving lj_vm_tab_isempty_fast (next(t) == nil)
do
  local drained = { a = 1, b = 2, c = 3, d = 4 }
  drained.a = nil; drained.b = nil; drained.c = nil; drained.d = nil
  local arr0 = {}; arr0[0] = "zero"
  local sparse = { nil, nil, nil, nil, nil, nil, nil, 99 }
  local big_empty = {}
  for i = 1, 40 do big_empty[i] = i end
  for i = 1, 40 do big_empty[i] = nil end
  local big_last = {}
  for i = 1, 40 do big_last[i] = nil end
  big_last[40] = 777
  local fkey = { [false] = 1 }

  local cases = {
    { {}, true },
    { drained, true },
    { big_empty, true },
    { arr0, false },
    { { 42 }, false },
    { sparse, false },
    { big_last, false },
    { { k = "v" }, false },
    { fkey, false },
  }

  local function check_all_isempty(list, a, b, c, d)
    local empties = 0
    local s = a + b
    for i = 1, #list do
      local entry = list[i]
      local t = entry[1]
      local exp = entry[2]
      local is_e = (next(t) == nil)
      assert(is_e == exp)
      if is_e then
        empties = empties + 1
        s = s + c
      else
        s = s + d
      end
      -- Also test `if next(t) then` with [false]=1 edge case!
      if t == fkey then
        assert(next(t) == false)
      end
    end
    return empties, s
  end

  for iter = 1, 150 do
    local e, s = check_all_isempty(cases, 1.25, 2.5, 0.5, 0.25)
    assert(e == 3)
    assert(s == 1.25 + 2.5 + 3 * 0.5 + 6 * 0.25)
  end
end

-- 39. Track 21A-2: Tier-1.5 STUB_TSETB / STUB_TSETV nil-slot writes, MT parity & GC barrier
do
  local ok_jit, jmod = pcall(require, "jit")
  if not ok_jit and type(starvejit) == "table" then ok_jit, jmod = true, starvejit end
  local function make_prop_pairs(props)
    local out = {}
    for k, v in pairs(props) do
      out[k] = { nil, v }
    end
    return out
  end
  if ok_jit and jmod.off then jmod.off(make_prop_pairs) end

  local props = { hp = 100, mp = 50, spd = 6, dmg = 34 }
  for i = 1, 50 do
    local p = make_prop_pairs(props)
    assert(p.hp[1] == nil and p.hp[2] == 100)
    assert(p.spd[1] == nil and p.spd[2] == 6)
    assert(p.dmg[1] == nil and p.dmg[2] == 34)
  end

  -- Metatable __newindex & __index MUST still fire on nil array slots and dynamic string keys!
  local ni_log = {}
  local mt_ni = {
    __newindex = function(t, k, v) ni_log[#ni_log + 1] = tostring(k) .. "=" .. tostring(v) end,
    __index = function(t, k) return "idx:" .. tostring(k) end,
  }
  local mt_plain = { foo = 1 } -- no __newindex, no __index

  local function tset_tget_mix(t, k_int, k_str, v)
    t[2] = v
    t[k_int] = v
    t[k_str] = v
    return t[2], t[5]
  end
  if ok_jit and jmod.off then jmod.off(tset_tget_mix) end

  local obj_plain = setmetatable({ 1, nil, 3 }, mt_plain)
  local obj_ni = setmetatable({ 1, nil, 3 }, mt_ni)
  for i = 1, 30 do
    -- Warm up with plain table first (nomm has no __newindex/__index)
    local a, b = tset_tget_mix(obj_plain, 3, "dyn_" .. (i % 4), i)
    assert(a == i and b == nil)
    assert(obj_plain[3] == i and obj_plain["dyn_" .. (i % 4)] == i)
  end
  -- Now pass table WITH __newindex and __index -> MUST invoke metamethods!
  ni_log = {}
  local r1, r2 = tset_tget_mix(obj_ni, 4, "hello", 99)
  assert(r1 == "idx:2" and r2 == "idx:5")
  assert(#ni_log == 3 and ni_log[1] == "2=99" and ni_log[2] == "4=99" and ni_log[3] == "hello=99")

  -- GC-black old table receiving brand-new WHITE table via STUB_TSETB nil-slot write!
  local old_arr = { 1, nil, 3, nil }
  collectgarbage("collect")
  local function set_slot2(t, val)
    t[2] = val
    t[4] = val
  end
  if ok_jit and jmod.off then jmod.off(set_slot2) end
  for i = 1, 30 do
    set_slot2(old_arr, { magic = i * 11 })
  end
  collectgarbage("collect")
  collectgarbage("collect")
  assert(old_arr[2].magic == 330 and old_arr[4].magic == 330)
end

-- 40. Track 21A-3 & 21A-4: Pure-x64 __call, PROTO_VARARG, STUB_VARG, STUB_CALLM, FF_next, SJ_MJIT_F_TINY
do
  local ok_jit, jmod = pcall(require, "jit")
  if not ok_jit and type(starvejit) == "table" then ok_jit, jmod = true, starvejit end

  -- 40a. Class.__call (PROTO_VARARG) + STUB_VARG + STUB_CALLM -> fixed-arg & vararg _ctor!
  local function make_class(ctor, props)
    local c = {}
    c.__index = c
    c._ctor = ctor
    local mt = {}
    mt.__call = function(cls, ...)
      local obj = {}
      if props then
        obj._ = {}
        for k, v in pairs(props) do
          obj._[k] = { nil, v }
        end
      end
      setmetatable(obj, cls)
      if cls._ctor then
        cls._ctor(obj, ...)
      end
      return obj
    end
    return setmetatable(c, mt)
  end

  local C1 = make_class(function(self, a, b, c)
    self.sum = (a or 0) + (b or 0) + (c or 0)
  end, { x = 10, y = 20 })

  local C2 = make_class(function(self, first, ...)
    local a, b, c, d = ...
    self.first = first
    self.vsum = (a or 0) + (b or 0) + (c or 0) + (d or 0)
  end)

  -- Fixed-arg __call (non-vararg!)
  local FixCall = setmetatable({}, {
    __call = function(self, x, y) return (x or 0) * 10 + (y or 0) end
  })

  -- Non-function __call table MUST bail to C and raise Lua 5.1 "attempt to call" error!
  local NonFnCall = setmetatable({}, { __call = setmetatable({}, { __call = function() return 1 end }) })

  -- Error thrown deep inside __call + PROTO_VARARG -> verify DWARF CFA unwinding!
  local ErrClass = make_class(function(self, bomb)
    if bomb then error("BOOM_21A") end
    self.ok = true
  end)

  local function drive_calls(iter)
    local o1 = C1(1, 2, 3)
    assert(o1.sum == 6 and o1._.x[2] == 10 and o1._.y[2] == 20)
    local o1_zero = C1()
    assert(o1_zero.sum == 0)
    local o2 = C2(5, 10, 20, 30)
    assert(o2.first == 5 and o2.vsum == 60)
    assert(FixCall(3, 4) == 34)
    assert(FixCall(3) == 30)
    local ok_nf, err_nf = pcall(function() return NonFnCall(100) end)
    assert(not ok_nf and tostring(err_nf):find("attempt to call", 1, true))
    local ok_e, msg_e = pcall(ErrClass, iter == 25)
    if iter == 25 then
      assert(not ok_e and tostring(msg_e):find("BOOM_21A", 1, true))
    else
      assert(ok_e and msg_e.ok == true)
    end
  end
  if ok_jit and jmod.off then jmod.off(drive_calls) end
  for i = 1, 40 do
    drive_calls(i)
  end

  -- 40b. STUB_VARG + STUB_CALLM with many varargs (including stack growth!) + Lua 5.1 implicit `arg`!
  local function sum_all(...)
    local n = select("#", ...)
    local s = 0
    for i = 1, n do s = s + select(i, ...) end
    return s, n
  end
  local function fwd_all(tag, ...)
    local a, b, c = ...
    local s, n = sum_all(...)
    return tag, s, n, (a or 0) + (b or 0) + (c or 0)
  end
  local function implicit_arg(...)
    return arg.n, arg[1], arg[2]
  end
  if ok_jit and jmod.off then
    jmod.off(sum_all); jmod.off(fwd_all); jmod.off(implicit_arg)
  end
  local big_args = {}
  for i = 1, 180 do big_args[i] = i end
  for i = 1, 30 do
    local t, s, n, s3 = fwd_all("ok", 10, 20, 30, 40)
    assert(t == "ok" and s == 100 and n == 4 and s3 == 60)
    local t0, s0, n0, s30 = fwd_all("z")
    assert(t0 == "z" and s0 == 0 and n0 == 0 and s30 == 0)
    local an, a1, a2 = implicit_arg(7, 8, 9)
    assert(an == 3 and a1 == 7 and a2 == 8)
  end
  -- 180 varargs forces stack growth in STUB_VARG / STUB_CALLM!
  local tb, sb, nb, s3b = fwd_all("big", unpack(big_args))
  assert(tb == "big" and sb == 180 * 181 / 2 and nb == 180 and s3b == 6)

  -- 40c. Tier-1.5 FF_next(t) / FF_next(t, nil) (1 and 2 results + array[0] + hash + empty + next(t,k))
  local function test_next_t15(t)
    local k1 = next(t)
    local k2, v2 = next(t, nil)
    assert(k1 == k2)
    if k2 ~= nil then
      assert(t[k2] == v2)
    end
    return k1, v2
  end
  if ok_jit and jmod.off then jmod.off(test_next_t15) end
  local t_a0 = {}; t_a0[0] = "z0"
  local t_dr = { x = 1, y = 2 }; t_dr.x = nil; t_dr.y = nil
  for i = 1, 40 do
    local k, v
    k, v = test_next_t15({})
    assert(k == nil and v == nil)
    k, v = test_next_t15(t_dr)
    assert(k == nil and v == nil)
    k, v = test_next_t15(t_a0)
    assert(k == 0 and v == "z0")
    k, v = test_next_t15({ 11, 22 })
    assert(k == 1 and v == 11)
    k, v = test_next_t15({ only = 55 })
    assert(k == "only" and v == 55)
  end

  -- 40d. Tier-1.5 -> Tier-2 BC_JFUNCF direct lj_vm_call path (fixed nres1 > 0 + tail call)
  local reg = { alpha = 101, beta = 202 }
  local function t2_get(k)
    local v = reg[k]
    if v == nil then return 0 end
    return v
  end
  -- Promote t2_get to Tier-2 BC_JFUNCF first!
  local t2s = 0
  for i = 1, 200 do t2s = t2s + t2_get((i % 2 == 0) and "alpha" or "beta") end
  assert(t2s == 100 * 101 + 100 * 202)
  local function call_t2_from_t15(k)
    return t2_get(k) + t2_get("missing")
  end
  local function tail_t2_from_t15(k)
    return t2_get(k)
  end
  if ok_jit and jmod.off then
    jmod.off(call_t2_from_t15); jmod.off(tail_t2_from_t15)
  end
  for i = 1, 40 do
    assert(call_t2_from_t15("alpha") == 101)
    assert(tail_t2_from_t15("beta") == 202)
  end
end

-- 41. Track 22A: Pure-x64 Generic FF_C Direct Call, Direct BC_JFUNCF Dispatch,
--     Unified STUB_TNEW_ZERO steady-state empty {} & Polymorphic rec_tnew!
do
  local ok_jit, jmod = pcall(require, "jit")
  if not ok_jit and type(starvejit) == "table" then ok_jit, jmod = true, starvejit end

  -- 41a. Pure-x64 Generic FF_C (bc_cfunc_int): void, 1-ret, multi-ret, MULTRET, error unwind!
  local function test_gen_c(s, list, bad_pat)
    -- nres1 == 1 (void call)
    table.remove(list, 1)
    -- nres1 == 2 (1 result)
    local sub = string.sub(s, 2, 4)
    -- nres1 == 4 (3 results -> 2 actual + 1 nil-fill)
    local a, b, c = string.find(s, "cde")
    -- nres1 == 0 (MULTRET into table constructor via BC_TSETM!)
    local mr = { string.byte(s, 1, 3) }
    -- Error unwind from C function through STUB_CALL (verifies CFA = rsp + 16!)
    if bad_pat then
      return string.find(s, "[unclosed")
    end
    return sub, a, b, c, mr[1], mr[2], mr[3]
  end
  if ok_jit and jmod.off then jmod.off(test_gen_c) end

  for i = 1, 40 do
    local l = { 10, 20, 30 }
    local sub, a, b, c, b1, b2, b3 = test_gen_c("abcdef", l, false)
    assert(#l == 2 and l[1] == 20)
    assert(sub == "bcd" and a == 3 and b == 5 and c == nil)
    assert(b1 == 97 and b2 == 98 and b3 == 99)
  end
  local ok_ce, err_ce = pcall(test_gen_c, "abcdef", { 1, 2 }, true)
  assert(not ok_ce and tostring(err_ce):find("malformed pattern", 1, true))

  -- 41b. Direct BC_JFUNCF dispatch: multi-ret + error unwind + stack growth!
  local function t2_multi(x, bomb)
    if bomb then error("T2_BOOM_22A") end
    return x + 1, x + 2
  end
  for i = 1, 200 do
    local p, q = t2_multi(i, false)
    assert(p == i + 1 and q == i + 2)
  end
  local function t15_call_t2(x, bomb)
    t2_multi(x, false) -- nres1 == 1
    local a, b, c = t2_multi(x, bomb) -- nres1 == 4 (2 results + nil)
    return a, b, c
  end
  if ok_jit and jmod.off then jmod.off(t15_call_t2) end
  for i = 1, 30 do
    local a, b, c = t15_call_t2(i, false)
    assert(a == i + 1 and b == i + 2 and c == nil)
  end
  local ok_t2e, err_t2e = pcall(t15_call_t2, 5, true)
  assert(not ok_t2e and tostring(err_t2e):find("T2_BOOM_22A", 1, true))

  -- 41c. Unified STUB_TNEW_ZERO steady-state empty {} + polymorphic Class(props) presize!
  local function make_empty_t15()
    return {}
  end
  if ok_jit and jmod.off then jmod.off(make_empty_t15) end
  for i = 1, 100 do
    local t = make_empty_t15()
    assert(type(t) == "table" and next(t) == nil)
  end
end

-- 42. Track 23A: Compact HLOAD(IRT_NIL, HREF(tab, str)) Stubs, Register-Preserving
--     lj_vm_next_fast, Loop modset Precision, and IR_TBAR Coalescing / tab-first Order!
do
  -- 42a. HLOAD(IRT_NIL, HREF(tab, str)): bloom miss, saturated bloom collision,
  --      tombstones (val==nil), dynamic string keys, and live GPR/XMM side-exit!
  local sat = {}
  for i = 1, 64 do sat["sat_key_" .. i] = i end  -- saturates all 32 bloom bits!
  sat.tomb_const = 123; sat.tomb_const = nil      -- tombstone with key present, val == nil
  sat.tomb_dyn = 456; sat.tomb_dyn = nil

  local sparse = { a = 1 }
  local empty = {}
  local objs = { empty, sparse, sat }
  local dyn_keys = { "absent_dyn_1", "tomb_dyn", "absent_dyn_2" }

  local function probe_absent(list, dkeys, flip_at)
    local f1, f2, f3, f4, f5, f6 = 1.25, 2.5, 3.75, 4.125, 5.5, 6.25
    local hits = 0
    for iter = 1, 180 do
      if iter == flip_at then
        sat.const_miss = 99
        sat.absent_dyn_2 = 77
      end
      for j = 1, #list do
        local t = list[j]
        local v1 = t.const_miss
        local v2 = t.tomb_const
        local v3 = t[dkeys[(iter % 3) + 1]]
        if v1 then hits = hits + v1 end
        if v2 then hits = hits + v2 end
        if v3 then hits = hits + v3 end
      end
      f1 = f1 + 0.5; f2 = f2 + 0.25; f3 = f3 + 0.125
      f4 = f4 + 0.5; f5 = f5 + 0.25; f6 = f6 + 0.125
    end
    return hits, f1 + f2 + f3 + f4 + f5 + f6
  end

  local h, fsum = probe_absent(objs, dyn_keys, 120)
  -- flip_at = 120: iterations 120..180 (61 iters) see sat.const_miss=99;
  -- dkeys[(iter%3)+1] == "absent_dyn_2" when iter%3 == 2 (iters 122,125,...,179 -> 20 iters)
  assert(h == 61 * 99 + 20 * 77)
  local exp_fsum = (1.25+2.5+3.75+4.125+5.5+6.25) + 180 * (0.5+0.25+0.125)*2
  assert(math.abs(fsum - exp_fsum) < 1e-9)

  -- Clean up sat keys for re-entry
  sat.const_miss = nil; sat.absent_dyn_2 = nil

  -- 42b. Register-preserving lj_vm_next_fast: array, hash, mixed, sparse holes,
  --      empty, 10 live XMM float accumulators, deletion, and invalid-key error!
  local arr_only = { 10, 20, 30, 40, 50 }
  local hash_only = { a = 1, b = 2, c = 3, d = 4, e = 5, f = 6 }
  local mixed = { 100, 200, nil, 400, x = 7, y = 8, z = 9 }
  local sparse_arr = { [1] = 3, [4] = 6, [9] = 12 }
  local mt_empty = {}
  local all_tabs = { arr_only, hash_only, mixed, sparse_arr, mt_empty }

  local function sum_pairs_xmm(tabs)
    local a1, a2, a3, a4, a5, a6, a7, a8 = 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0
    local kcnt = 0
    for r = 1, 150 do
      for ti = 1, #tabs do
        for k, v in pairs(tabs[ti]) do
          kcnt = kcnt + 1
          a1 = a1 + v
          a2 = a2 + v * 0.5
          a3 = a3 + v * 0.25
          a4 = a4 + v * 0.125
          a5 = a5 + 1.0
          a6 = a6 + (type(k) == "number" and k or 0)
          a7 = a7 + v * 2.0
          a8 = a8 + 0.5
        end
      end
    end
    return kcnt, a1, a2, a3, a4, a5, a6, a7, a8
  end

  local kcnt, a1, a2, a3, a4, a5, a6, a7, a8 = sum_pairs_xmm(all_tabs)
  local per_kcnt = 5 + 6 + 6 + 3 + 0
  local per_vsum = (10+20+30+40+50) + (1+2+3+4+5+6) + (100+200+400+7+8+9) + (3+6+12)
  local per_nksum = (1+2+3+4+5) + (1+2+4) + (1+4+9)
  assert(kcnt == 150 * per_kcnt)
  assert(a1 == 150 * per_vsum)
  assert(a2 == 150 * per_vsum * 0.5)
  assert(a3 == 150 * per_vsum * 0.25)
  assert(a4 == 150 * per_vsum * 0.125)
  assert(a5 == 150 * per_kcnt)
  assert(a6 == 150 * per_nksum)
  assert(a7 == 150 * per_vsum * 2.0)
  assert(a8 == 150 * per_kcnt * 0.5)

  -- Invalid key to next() in a hot loop MUST still raise error cleanly!
  local function bad_next_loop(t)
    local last = nil
    for i = 1, 100 do
      local k = (i == 90) and "no_such_key_xyz" or nil
      last = next(t, k)
    end
    return last
  end
  local ok_bn, err_bn = pcall(bad_next_loop, hash_only)
  assert(not ok_bn and tostring(err_bn):find("invalid key", 1, true))

  -- Mid-iteration key deletion under pairs()
  for r = 1, 100 do
    local dt = { a = 1, b = 2, c = 3, d = 4 }
    local s = 0
    for k, v in pairs(dt) do
      s = s + v
      dt[k] = nil
    end
    assert(s == 10 and next(dt) == nil)
  end

  -- 42c. IR_TBAR coalescing + tab->marked-first ordering GC stress
  --      (young white tables + aged black tables + loop-boundary mutations!)
  local function init_20_fields(o, idx)
    o.k1 = { v = idx + 1 }
    o.k2 = "s_" .. idx
    o.k3 = function() return idx end
    o.k4 = idx * 2
    o.k5 = { v = idx + 5 }
    o.k6 = idx * 3
    o.k7 = { v = idx + 7 }
    o.k8 = "t_" .. idx
    o.k9 = idx
    o.k10 = { v = idx + 10 }
    o.k11 = idx + 11; o.k12 = idx + 12; o.k13 = idx + 13; o.k14 = idx + 14
    o.k15 = { v = idx + 15 }
    o.k16 = idx + 16; o.k17 = idx + 17; o.k18 = idx + 18; o.k19 = idx + 19
    o.k20 = { v = idx + 20 }
    return o
  end

  -- Young tables + periodic aging into old generation + GC stress
  local old_pool = {}
  for i = 1, 80 do old_pool[i] = { seed = i } end
  collectgarbage("collect")  -- promote old_pool[*] to old/black generation!

  local retained = {}
  for i = 1, 240 do
    -- Mutate an OLD/BLACK table with 20 mixed fields (tests coalesced TBAR on black table!)
    local ot = old_pool[((i - 1) % #old_pool) + 1]
    init_20_fields(ot, i)
    -- Also initialize a brand-new WHITE table with 20 mixed fields
    local yt = init_20_fields({}, i + 1000)
    if i % 10 == 0 then
      retained[#retained + 1] = yt
      collectgarbage("step", 2)
    end
  end
  collectgarbage("collect")
  collectgarbage("collect")
  -- Verify EVERY retained old and young table survived GC completely intact!
  for idx = 1, #old_pool do
    local ot = old_pool[idx]
    local last_i = 160 + idx  -- last write to slot idx in 1..240
    assert(ot.k1.v == last_i + 1)
    assert(ot.k2 == "s_" .. last_i)
    assert(ot.k3() == last_i)
    assert(ot.k15.v == last_i + 15)
    assert(ot.k20.v == last_i + 20)
  end
  assert(retained[#retained].k1.v == 1241 and retained[#retained].k20.v == 1260)

  -- Loop-boundary TBAR safety: table allocated outside loop, mutated each iter with GC!
  local outer_t = { anchor = true }
  collectgarbage("collect")
  for i = 1, 200 do
    outer_t.cur = { n = i }
    outer_t.str = "loop_" .. i
    if i % 20 == 0 then collectgarbage("step", 3) end
  end
  collectgarbage("collect")
  assert(outer_t.cur.n == 200 and outer_t.str == "loop_200")
end

-- ============================================================================
-- 43. Round 24A: Polymorphic pairs/IFORL/IITERL unrolling, tab_isempty folding,
--     polymorphic property-proxy guard, SJ_TAB_NOMETA_INDEX invalidation, and
--     polymorphic OOP receiver HREF promotion.
-- ============================================================================
do
  -- 43a. Polymorphic closure pairs() inline unrolling (0..16 props + 13-bc body)
  local function make_factory(props)
    local c = {}
    c.__index = function(t, k)
      local p = rawget(t, "_")[k]
      if p ~= nil then return p[1] end
      return getmetatable(t)[k]
    end
    c.__newindex = function(t, k, v)
      local p = rawget(t, "_")[k]
      if p == nil then rawset(t, k, v)
      else local old = p[1]; p[1] = v; p[2](t, v, old) end
    end
    local mt = {}
    mt.__call = function(cls, val)
      local obj = {}
      if props ~= nil then
        obj._ = {}
        for k, v in pairs(props) do
          obj._[k] = { nil, v }
        end
      end
      setmetatable(obj, c)
      obj.base_val = val
      return obj
    end
    setmetatable(c, mt)
    return c
  end
  local prop_hits = 0
  local function on_p(self, v, old) prop_hits = prop_hits + v - (old or 0) end
  local factories = {}
  local prop_counts = { 0, 1, 3, 6, 12, 16 }
  for i = 1, #prop_counts do
    local pr = {}
    for p = 1, prop_counts[i] do pr["p" .. p] = on_p end
    factories[i] = make_factory(pr)
  end
  for r = 1, 120 do
    for i = 1, #factories do
      local o = factories[i](r)
      assert(o.base_val == r)
      if prop_counts[i] >= 1 then
        o.p1 = 5
        assert(o.p1 == 5)
        o.p1 = 7
        assert(o.p1 == 7)
      end
      if prop_counts[i] >= 16 then
        o.p16 = 3
        assert(o.p16 == 3)
      end
    end
  end
  assert(prop_hits == 120 * (5 * 7 + 3))

  -- Wider pairs() loop body (12+ bytecodes, like GoToState SGTagsToEntTags)
  local tag_map = { busy = "B", idle = "I", attack = "A", moving = "M" }
  local function apply_tags(dst, active)
    for k, v in pairs(tag_map) do
      if active[k] then
        dst[v] = (dst[v] or 0) + 1
      else
        dst[v] = (dst[v] or 0)
      end
    end
  end
  local acc = {}
  local act = { busy = true, attack = true }
  for r = 1, 200 do apply_tags(acc, act) end
  assert(acc.B == 200 and acc.A == 200 and acc.I == 0 and acc.M == 0)

  -- 43b. Blacklisted BC_IFORL / BC_IITERL inline unrolling (0..25 elements)
  local function remove_by_val(t, val)
    for i, v in ipairs(t) do
      if v == val then
        table.remove(t, i)
        break
      end
    end
  end
  local function sum_small_for(n)
    local s = 0
    for i = 1, n do s = s + i end
    return s
  end
  -- First warm up small helpers so their inner loops blacklist if leaving early
  for r = 1, 100 do
    local arr = { 10, 20, 30 }
    remove_by_val(arr, 20)
    assert(#arr == 2 and arr[1] == 10 and arr[2] == 30)
  end
  local tot_for = 0
  for r = 1, 200 do
    local n = (r == 195) and 25 or ((r % 4) + 1)
    tot_for = tot_for + sum_small_for(n)
    local arr = { 1, 2, 3, 4 }
    if r == 190 then
      arr = {}
      for j = 1, 25 do arr[j] = j end
      remove_by_val(arr, 24)
      assert(#arr == 24)
    else
      remove_by_val(arr, (r % 5))
      assert(#arr == ((r % 5 == 0) and 4 or 3))
    end
  end
  assert(tot_for > 0)

  -- 43c. sj_tab_proven_nonempty (next(t) == nil / if next(t)) soundness
  local empty_cnt, nonempty_cnt = 0, 0
  local function check_remove_and_next(t, k, do_clear)
    local v = t[k]
    if v then
      if do_clear then t[k] = nil end
      if next(t) == nil then empty_cnt = empty_cnt + 1
      else nonempty_cnt = nonempty_cnt + 1 end
    end
  end
  for r = 1, 200 do
    local t = { a = 1 }
    check_remove_and_next(t, "a", (r % 2 == 0))
  end
  assert(empty_cnt == 100 and nonempty_cnt == 100)

  -- Weak table GC between read and next(t) == nil must NOT fold across GC!
  local wt = setmetatable({}, { __mode = "v" })
  local weak_empties = 0
  for r = 1, 120 do
    wt.k = { x = r }
    local tmp = wt.k
    assert(tmp.x == r)
    tmp = nil
    if r >= 100 then
      collectgarbage("collect")
    end
    if next(wt) == nil then weak_empties = weak_empties + 1 end
  end
  assert(weak_empties == 21)

  -- Table with only key `false`: `if next(t)` is falsy, `next(t) == nil` is false!
  local ft = { [false] = 123 }
  local ft_truthy, ft_isnil = 0, 0
  for r = 1, 120 do
    assert(ft[false] == 123)
    if next(ft) then ft_truthy = ft_truthy + 1 end
    if next(ft) == nil then ft_isnil = ft_isnil + 1 end
  end
  assert(ft_truthy == 0 and ft_isnil == 0)

  -- 43d. Polymorphic property-proxy guard + setfenv soundness
  local F1 = make_factory({ a = on_p })
  local F2 = make_factory({ a = on_p })
  local F3 = make_factory({ a = on_p })
  local custom_rawset_calls = 0
  local custom_env = setmetatable({
    rawget = rawget,
    getmetatable = getmetatable,
    rawset = function(t, k, v)
      custom_rawset_calls = custom_rawset_calls + 1
      return rawset(t, k, v)
    end,
  }, { __index = _G })
  local objs_d = { F1(1), F2(2), F3(3) }
  for r = 1, 150 do
    if r == 100 then
      setfenv(getmetatable(objs_d[2]).__newindex, custom_env)
    end
    for i = 1, 3 do
      objs_d[i]["dyn_" .. r] = r
    end
  end
  assert(custom_rawset_calls == 51)

  -- 43e. SJ_TAB_NOMETA_INDEX + SJ_TAB_IS_MT2 adversarial invalidation
  local function make_oop_cls(nf)
    local c = {}
    c.__index = c
    local mt2 = { __call = function(cls, id)
      local o = { id = id }
      for f = 1, nf do o["f" .. f] = f end
      return setmetatable(o, cls)
    end }
    return setmetatable(c, mt2), mt2
  end
  local C_A, MT2_A = make_oop_cls(3)
  local C_B, MT2_B = make_oop_cls(12)
  local oA = C_A(1)
  local oB = C_B(2)
  -- Warm up absent lookups through obj -> C -> MT2 (sets SJ_TAB_NOMETA_INDEX!)
  local sum_e = 0
  for r = 1, 200 do
    local o = (r % 2 == 0) and oA or oB
    local x = o.ghost
    if x then sum_e = sum_e + x end
  end
  assert(sum_e == 0)
  -- Adversarial #1: reparent C_A via setmetatable(C_A, new_mt2) inside a hot loop
  local sum_e1 = 0
  for r = 1, 200 do
    if r == 120 then
      setmetatable(C_A, { __index = { ghost = 7 } })
    end
    local o = (r % 2 == 0) and oA or oB
    local x = o.ghost
    if x then sum_e1 = sum_e1 + x end
  end
  assert(sum_e1 == 41 * 7)  -- even r in 120..200 => 41 hits!
  -- Adversarial #2: mutate MT2_B.__index directly (must trip sj_mt2_index_epoch!)
  local sum_e2 = 0
  for r = 1, 200 do
    if r == 120 then
      MT2_B.__index = { ghost = 11 }
    end
    local x = oB.ghost
    if x then sum_e2 = sum_e2 + x end
  end
  assert(sum_e2 == 81 * 11)
  -- Adversarial #3: brand-new class after epoch flip still works 100%
  local C_C, MT2_C = make_oop_cls(6)
  local oC = C_C(3)
  local sum_e3 = 0
  for r = 1, 200 do
    if r == 100 then rawset(MT2_C, "__index", { ghost = 5 }) end
    local x = oC.ghost
    if x then sum_e3 = sum_e3 + x end
  end
  assert(sum_e3 == 101 * 5)

  -- 43f. Polymorphic OOP receiver HREF promotion across 16 subclasses with varying hmask
  local PolySubs, poly_objs = {}, {}
  for i = 1, 16 do
    local c = {}
    c.__index = c
    local tag = i
    c.Compute = function(self)
      return self.x + self.y + tag
    end
    PolySubs[i] = c
    local o = { x = i * 2, y = i * 3 }
    for f = 1, (i % 4) * 6 + 1 do o["pad_" .. i .. "_" .. f] = f end
    poly_objs[i] = setmetatable(o, c)
  end
  local poly_sum = 0
  for r = 1, 200 do
    for i = 1, 16 do
      poly_sum = poly_sum + poly_objs[i]:Compute()
    end
  end
  assert(poly_sum == 200 * (16 * 17 / 2) * 6)
end

-- 44. Track 2 Items #1 & #8: Loop-proto T2 guard, BC_JFUNCF auto-demotion,
--     STUB_TAILCALL_REC fast/slow parity, inline STUB_LOOP_T2, cold-tail outlining,
--     rax_slot carry, and >64bc compact TGETS/TSETS IC diet!
do
  local ok_u, jutil = pcall(require, "starvejit.util")
  local ok_s, sj = pcall(require, "starvejit")
  local jit_on = ok_s and sj and sj.status and sj.status()
  local mjit_on = ok_u and jutil and jutil.mjitstats and jutil.mjitstats().enabled and jit_on

  -- 44a. Item #1a: Loop-containing proto (PriorityNode:Visit pattern) must NOT
  --      get trapped in a short early-return BC_JFUNCF root trace!
  local function priority_visit(self, mode)
    if self.status == "READY" then
      self.status = "RUNNING"
    end
    if mode == 0 then
      return 1
    end
    local s = 0
    local ch = self.children
    for i = 1, #ch do
      local c = ch[i]
      if c.ok then s = s + c.v end
    end
    return s
  end
  local pnode = {
    status = "READY",
    children = { { ok = true, v = 3 }, { ok = false, v = 99 }, { ok = true, v = 7 }, { ok = true, v = 5 } },
  }
  -- Warm up with 250 early-return calls first (would have armed STUB_T2_PROMOTE before #1a)
  local pv_op0 = (ok_u and jutil and jutil.funcbc) and (jutil.funcbc(priority_visit, 0) % 256) or nil
  local pv_sum = 0
  local function drive_pv()
    for r = 1, 250 do
      pnode.status = "READY"
      pv_sum = pv_sum + priority_visit(pnode, 0)
    end
  end
  if jit_on and sj.off then sj.off(drive_pv) end
  drive_pv()
  assert(pv_sum == 250)
  if mjit_on and pv_op0 then
    local pv_op1 = jutil.funcbc(priority_visit, 0) % 256
    assert(pv_op1 == pv_op0,
           string.format("loop-proto priority_visit promoted to op=%d (expected %d)", pv_op1, pv_op0))
  end
  -- Now alternate early return & loop body 600 times
  for r = 1, 600 do
    pnode.status = (r % 2 == 0) and "READY" or "RUNNING"
    pv_sum = pv_sum + priority_visit(pnode, r % 2)
  end
  assert(pv_sum == 250 + 300 * 1 + 300 * 15)

  -- 44b. Item #1b: Thrashing short BC_JFUNCF LJ_TRLINK_RETURN root trace auto-demotes
  --      back to BC_FUNCF (SJ_MJIT_F_NO_T2_FUNC) while staying inlineable by callers!
  --      Use a 20-step distinct tail-call chain on slow==1 so the side trace
  --      deterministically hits LUNROLL -> SNAPCOUNT_DONE (even with #7a soft-cuts).
  local tc_chain = {}
  tc_chain[21] = function(x) return x end
  for k = 20, 1, -1 do
    local nxt = tc_chain[k + 1]
    tc_chain[k] = function(x) return nxt(x + 1) end
  end
  local tc_entry = tc_chain[1]
  local function thrash_jfuncf(x, slow)
    if slow == 0 then
      return x + 1
    end
    return tc_entry(x)
  end
  local th_op0 = (ok_u and jutil and jutil.funcbc) and (jutil.funcbc(thrash_jfuncf, 0) % 256) or nil
  local ts = 0
  local th_op1, th_op2
  local function drive_thrash()
    -- Warm up slow==0 path so MJIT promotes thrash_jfuncf to BC_JFUNCF LJ_TRLINK_RETURN
    for i = 1, 200 do
      ts = ts + thrash_jfuncf(i, 0)
    end
    if th_op0 then th_op1 = jutil.funcbc(thrash_jfuncf, 0) % 256 end
    -- Hammer slow==1 >= 400 times: side trace hits LUNROLL -> SNAPCOUNT_DONE -> auto-demotes!
    for i = 1, 400 do
      ts = ts + thrash_jfuncf(i, 1)
    end
    if th_op0 then th_op2 = jutil.funcbc(thrash_jfuncf, 0) % 256 end
  end
  if jit_on and sj.off then sj.off(drive_thrash) end
  drive_thrash()
  if mjit_on and th_op0 then
    assert(th_op1 ~= th_op0, "expected thrash_jfuncf to promote to BC_JFUNCF")
    assert(th_op2 == th_op0,
           string.format("expected thrash_jfuncf to auto-demote to op=%d, got %d", th_op0, th_op2))
  end
  -- Verify a caller loop can STILL inline thrash_jfuncf(i, 0) after demotion!
  local inline_sum = 0
  for i = 1, 300 do
    inline_sum = inline_sum + thrash_jfuncf(i, 0)
  end
  assert(ts == (200 * 201 / 2 + 200) + (400 * 401 / 2 + 400 * 20))
  assert(inline_sum == 300 * 301 / 2 + 300)

  -- 44c. Item #8: STUB_TAILCALL_REC fast-path count++, nested push, >16 realloc,
  --      error-unwind stale-entry prune, and exact debug.getinfo tail-call parity!
  local function tc_countdown(n, acc, inspect_n)
    if n <= 0 then
      if inspect_n then
        local info1 = debug.getinfo(1, "S")
        assert(info1 and info1.what == "Lua", "level 1 must be Lua")
        for lv = 2, inspect_n + 1 do
          local ti = debug.getinfo(lv, "S")
          assert(ti and ti.what == "tail",
                 string.format("expected tail at level %d, got %s", lv, tostring(ti and ti.what)))
        end
        local caller = debug.getinfo(inspect_n + 2, "S")
        assert(caller and caller.what == "main",
               string.format("expected main at level %d, got %s", inspect_n + 2, tostring(caller and caller.what)))
      end
      return acc
    end
    return tc_countdown(n - 1, acc + 1, inspect_n)
  end
  -- Warm up MJIT and exercise same-frame count++ fast path
  for r = 1, 20 do
    assert(tc_countdown(25, 0, nil) == 25)
  end
  assert(tc_countdown(10, 0, 10) == 10)

  -- Nested tailcalls across 24 distinct stack frames (> initial sj_tc_cap=16 -> realloc slow path!)
  local tc_leaf
  tc_leaf = function(k, throw_err)
    if k <= 0 then
      if throw_err then error("TC_UNWIND_SENTINEL", 0) end
      local i1 = debug.getinfo(1, "S")
      local i2 = debug.getinfo(2, "S")
      return (i1 and i1.what == "Lua" and i2 and i2.what == "tail") and 1 or -1000
    end
    return tc_leaf(k - 1, throw_err)
  end
  local tc_nest
  tc_nest = function(depth, throw_err)
    if depth <= 0 then
      return tc_leaf(3, throw_err)
    end
    local sub = tc_nest(depth - 1, throw_err)
    return sub + tc_leaf(2, false)
  end
  -- Warm into MJIT
  for r = 1, 15 do
    assert(tc_nest(4, false) == 5)
  end
  -- 24 nested frames (forces sj_tc realloc from 16 -> 32)
  assert(tc_nest(24, false) == 25)
  -- Throw inside deep nested tailcall (leaves stale sj_tc entries above pcall frame!)
  local ok_uerr, uerr = pcall(tc_nest, 22, true)
  assert(not ok_uerr and uerr == "TC_UNWIND_SENTINEL")
  -- Immediately run a shallower tailcall (exercises STUB_TAILCALL_REC stale-prune slow path!)
  assert(tc_countdown(5, 0, 5) == 5)

  -- 44d. Item #8: rax_slot carry + cold-tail outlining across TGETS/TSETS/UNM/ARITH/CALL/CALLT/FORI
  local unm_mt = {
    __unm = function(self) return -self.v * 10 end,
    __add = function(a, b)
      local av = type(a) == "table" and a.v or a
      local bv = type(b) == "table" and b.v or b
      return av + bv + 100
    end,
    __index = function(t, k)
      if k == "virt" then return t.v * 3 end
    end,
    __newindex = function(t, k, val)
      rawset(t, "ni_" .. k, val)
    end,
  }
  local upv_sink = 0
  local function rax_callee(x) return x + 7 end
  local function rax_tail_callee(x) return x * 2 end
  local function rax_stress(o, flag, num_or_box, lim_str)
    -- KPRI -> NOT -> IST
    local b = not flag
    local r = 0
    if b then r = r + 1 end
    -- TGETS -> TGETS -> ISEQP(nil)
    local sub = o.sub
    if sub ~= nil then
      local val = sub.val
      if val ~= nil then r = r + val end
    end
    -- TGETS -> USETV
    local tmp = o.v
    upv_sink = tmp
    -- TGETS -> LEN
    r = r + #o.str
    -- TGETS -> UNM (both fast numeric and cold __unm metamethod)
    local u = -o.uval
    r = r + u
    -- Binary arith (fast numeric + cold __add metamethod)
    r = r + (num_or_box + 5)
    -- TSETS with ra == rb (self-referential slot) and cold __newindex
    o.self_ref = o
    o.fresh = 42
    -- FORI cold string-to-number coercion path
    for i = "1", lim_str, "1" do
      r = r + i
    end
    -- TGETS -> CALL -> TGETS -> CALLT
    local fn1 = o.fn1
    r = r + fn1(r)
    local fn2 = o.fn2
    return fn2(r)
  end
  for iter = 1, 30 do
    local is_box = (iter % 5 == 0)
    local box = setmetatable({ v = 4 }, unm_mt)
    local o = setmetatable({
      v = iter,
      str = "abcd",
      sub = (iter % 3 ~= 0) and { val = 10 } or nil,
      uval = is_box and box or 3,
      self_ref = false,
      fn1 = rax_callee,
      fn2 = rax_tail_callee,
    }, unm_mt)
    local got = rax_stress(o, (iter % 2 == 0), is_box and box or 2, "3")
    local exp = ((iter % 2 == 0) and 0 or 1)
              + ((iter % 3 == 0) and 0 or 10)
              + 4
              + (is_box and -40 or -3)
              + (is_box and 109 or 7)
              + 6
    exp = (exp + (exp + 7)) * 2
    assert(got == exp, string.format("rax_stress iter=%d got=%s exp=%s", iter, tostring(got), tostring(exp)))
    assert(upv_sink == iter and o.self_ref == o and o.ni_fresh == 42 and o.virt == iter * 3)
  end

  -- 44e. Item #8: Large proto (> 64 bytecodes) mixing non-loop compact TGETS/TSETS
  --      stubs with inner-loop inline IC fast paths!
  local lines = { "return function(inst, cfg, n)" }
  for f = 1, 30 do
    lines[#lines + 1] = string.format("  inst.f%d = cfg.f%d + %d", f, f, f)
  end
  lines[#lines + 1] = "  local s = 0"
  lines[#lines + 1] = "  for i = 1, n do"
  lines[#lines + 1] = "    s = s + inst.f1 + inst.f15 + inst.f30"
  lines[#lines + 1] = "    inst.acc = s"
  lines[#lines + 1] = "  end"
  lines[#lines + 1] = "  return inst.acc + inst.f10"
  lines[#lines + 1] = "end"
  local big_ctor = assert(loadstring(table.concat(lines, "\n")))()
  local big_cfg, big_inst = {}, {}
  for f = 1, 30 do big_cfg["f" .. f] = f * 2 end
  for r = 1, 30 do
    local res = big_ctor(big_inst, big_cfg, 10)
    -- f1=3, f15=45, f30=90 -> sum=138 * 10 = 1380; f10=30 -> 1410
    assert(res == 1410, "big_ctor mismatch: " .. tostring(res))
  end

  -- 44f. Item #8: All loop forms (FORL, while/LOOP, pairs/ITERN, custom/ITERL)
  --      exercising inline hotcount countdown + Tier-2 promotion + OSR!
  local function all_loops(t, n)
    local s = 0
    for i = 1, n do s = s + i end
    local k = 0
    while k < n do k = k + 1; s = s + k end
    for _, v in pairs(t) do s = s + v end
    local idx = 0
    local function gen(_, prev)
      idx = idx + 1
      if idx <= 5 then return idx, idx * 3 end
    end
    for a, b in gen, nil, nil do s = s + a + b end
    return s
  end
  local lt = { a = 10, b = 20, c = 30 }
  for r = 1, 25 do
    assert(all_loops(lt, 40) == 820 + 820 + 60 + 60)
  end
  -- Hot promotion across >56 iters
  assert(all_loops(lt, 500) == 125250 + 125250 + 60 + 60)

  -- 44g. starvejit.profile (SIGPROF / HOOK_PROFILE) sampling visibility inside
  --      a blacklisted BC_IFORL MJIT loop (OFS_DISP_ACTIVE check in cold_not_orig)!
  do
    local ok_p, prof = pcall(require, "starvejit.profile")
    if ok_p and prof and prof.start and mjit_on and ok_u and jutil and jutil.funcbc then
      local function blk_prof_h() return 1 end
      sj.off(blk_prof_h)
      local function spin_iforl(n, blk)
        local s = 0
        for i = 1, n do
          if blk then
            s = s + blk_prof_h()
          else
            s = s + i
          end
        end
        return s
      end
      local forl_pc, op0
      for p = 1, 30 do
        local b = jutil.funcbc(spin_iforl, p)
        if b and (b % 256 == 87) then forl_pc = p; op0 = b % 256 end
      end
      for k = 1, 6 do spin_iforl(2, false) end
      spin_iforl(200000, true)
      if forl_pc then
        local op1 = jutil.funcbc(spin_iforl, forl_pc) % 256
        assert(op1 == op0 + 1, "expected spin_iforl loop to blacklist to BC_IFORL")
      end
      local cbs, in_spin = 0, 0
      prof.start("i1", function(th, samples)
        cbs = cbs + 1
        local st = prof.dumpstack(th, "f", 4)
        if st and st:find("spin_iforl", 1, true) then
          in_spin = in_spin + samples
        end
      end)
      local r = spin_iforl(10000000, false)
      prof.stop()
      assert(r == 10000000 * 10000001 / 2)
      assert(cbs >= 2 and in_spin > 0,
             string.format("expected profiler samples inside blacklisted BC_IFORL (cbs=%d in_spin=%d)", cbs, in_spin))
    end
  end

  -- Verify flush cleanly resets SJ_MJIT_F_NO_T2_FUNC without crash
  if jit_on and sj.flush then
    sj.flush()
    assert(thrash_jfuncf(10, 0) == 11)
    assert(priority_visit(pnode, 1) == 15)
  end
  local _ = mjit_on
end

print("CONFORMANCE_MJIT_OK")
