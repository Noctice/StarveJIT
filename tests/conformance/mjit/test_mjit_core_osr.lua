-- StarveJIT Conformance Suite: Tier-1 MJIT Core Bytecodes, OSR, Coroutines & Fast Paths
-- Sections 1-7, 9-15, 40 (split from test_mjit.lua).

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


print("CONFORMANCE_MJIT_CORE_OSR_OK")
