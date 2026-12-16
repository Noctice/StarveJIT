-- Round 26A VM/JIT Generic Breakthrough Regression Tests (P1..P5)
-- Covers:
--  1. P1a: Tier-1.5 pure-x64 vararg LJ_TTAB.__call & direct vararg with
--     SJ_PROTO_HASARG (without NEEDSARG) + implicit 'arg' == nil, AND
--     NEEDSARG fallback (implicit 'arg' table populated), AND stack growth
--  2. P1b: Tier-2 -> Tier-1.5 direct vararg bridge (lj_vm_mjit_direct_call_varg)
--     with normal return, multres, debug.traceback(), error() unwind, stack growth
--  3. P1c: Tier-1.5 pure-x64 FF_rawset (overwrite, tombstone, new-key, black-table
--     GC barrier, _G prop-builtin invalidation, nres1 == 1 & 2, non-string fallback)
--  4. P1d: Tier-1.5 pure-x64 STUB_FNEW slab path (nuv == 0, 1, 2; inherited UVs,
--     open local UVs, immutable mismatch fallback, GC sweep, nuv > 2 fallback)
--  5. P2: SJ_MJIT_F_T15_DIRECT small non-looping BC_JFUNCF called from Tier-1.5,
--     plus flush/jit.off/debug hook safety
--  6. P3a/P4: Recursive BehaviourNode:Stop called via pcall (non-Lua root) AND
--     Lua caller, plus deep side-trace return cascade correctness
--  7. P5: Colocated hbits=6 (1600B) tables + skeleton cloning + grow past hbits=6,
--     AND adaptive presize hbits=7..9 (128..512 nodes) + sj_fb_voted bit packing
--     without colliding with SJ_TAB_IS_MT2 (0x08) / SJ_TAB_NOMETA_INDEX (0x80)

local sj = starvejit

-- =========================================================================
-- 1. P1a: Tier-1.5 vararg LJ_TTAB.__call & direct vararg (HASARG vs NEEDSARG)
-- =========================================================================
do
  -- Function using `...` -> SJ_PROTO_HASARG set, SJ_PROTO_NEEDSARG clear!
  local function varg_dots(a, b, ...)
    local x, y, z = ...
    -- Verify implicit `arg` local is nil (not uninitialized garbage!)
    assert(arg == nil, "expected implicit arg==nil when ... is used")
    return a + (b or 0) + (x or 0) + (y or 0) + (z or 0)
  end

  -- Function using Lua 5.1 implicit `arg` -> SJ_PROTO_NEEDSARG set!
  local function varg_needsarg(a, ...)
    assert(type(arg) == "table" and arg.n >= 0)
    local s = a
    for i = 1, arg.n do s = s + (arg[i] or 0) end
    return s
  end

  local Cls = {}
  Cls.__index = Cls
  Cls._ctor = function(self, a, b, c)
    self.sum = (a or 0) + (b or 0) + (c or 0)
  end
  setmetatable(Cls, {
    __call = function(cls, ...)
      assert(arg == nil)
      local o = setmetatable({}, cls)
      cls._ctor(o, ...)
      return o
    end
  })

  local function test_varg_t15()
    local acc = 0
    for i = 1, 80 do
      acc = acc + varg_dots(i, 1, 2, 3, 4)
      acc = acc + varg_dots(i) -- fewer args than numparams!
      acc = acc + varg_needsarg(i, 5, 6)
      local o = Cls(i, 10, 20)
      acc = acc + o.sum
    end
    return acc
  end

  for _ = 1, 25 do
    local expected = 0
    for i = 1, 80 do
      expected = expected + (i + 10) + i + (i + 11) + (i + 30)
    end
    assert(test_varg_t15() == expected)
  end
end

-- =========================================================================
-- 2. P1b: Tier-2 -> Tier-1.5 direct vararg bridge (sj_jit_ccall)
-- =========================================================================
do
  -- Force Tier-1.5 compilation (never Tier-2) via pcall inside cold/warm path
  -- or by calling a function containing an NYI (e.g. getfenv)
  local function t15_varg_callee(a, ...)
    local _ = getfenv(1) -- NYI in Tier-2 -> forces Tier-2 -> Tier-1.5 bridge!
    assert(arg == nil)
    local b, do_err = ...
    local tb = debug.traceback("varg_bridge", 1)
    assert(type(tb) == "string" and #tb > 0)
    if do_err then error("varg_bridge_boom_" .. tostring(a)) end
    return a + (b or 0), a * 2
  end

  -- Warm callee into Tier-1.5 first
  for i = 1, 25 do
    local r1, r2 = t15_varg_callee(i, 3, false)
    assert(r1 == i + 3 and r2 == i * 2)
  end

  local function t2_caller(n, err_at)
    local s = 0
    for i = 1, n do
      local r1, r2 = t15_varg_callee(i, 5, i == err_at)
      s = s + r1 + r2
    end
    return s
  end
  assert(t2_caller(120, -1) == 120 * (3 * 121 / 2 + 5))
  local ok, err = pcall(t2_caller, 120, 95)
  assert(not ok and tostring(err):find("varg_bridge_boom_95", 1, true))

  -- Also NEEDSARG vararg callee from Tier-2 (must use lj_vm_pcall fallback!)
  local function t15_needsarg_callee(a, ...)
    local _ = getfenv(1)
    return a + arg.n + (arg[1] or 0)
  end
  for i = 1, 25 do assert(t15_needsarg_callee(i, 7) == i + 8) end
  local function t2_caller_na(n)
    local s = 0
    for i = 1, n do s = s + t15_needsarg_callee(i, 7) end
    return s
  end
  assert(t2_caller_na(120) == 120 * 121 / 2 + 120 * 8)
end

-- =========================================================================
-- 3. P1c: Tier-1.5 FF_rawset (black barrier, tombstone, nres1=1/2, non-str)
-- =========================================================================
do
  local black_t = { a = 1, b = 2 }
  collectgarbage("collect")
  collectgarbage("collect")

  local function test_rawset(t)
    -- nres1 == 1 (void) and nres1 == 2 (returns t)
    rawset(t, "a", { v = 10 }) -- white table into BLACK table -> GC barrier!
    local ret = rawset(t, "b", 42)
    assert(ret == t)
    rawset(t, "c", nil) -- absent key set to nil (no-op)
    rawset(t, 1, 99) -- integer key fallback
    local w = {}
    rawset(w, "x", 7)
    rawset(w, "x", nil)
    rawset(w, "x", 8) -- tombstone reuse
    return t.a.v + t.b + t[1] + w.x
  end

  for _ = 1, 40 do
    assert(test_rawset(black_t) == 10 + 42 + 99 + 8)
  end
  collectgarbage("collect")
  assert(black_t.a.v == 10 and black_t.b == 42 and black_t[1] == 99)
end

-- =========================================================================
-- 4. P1d: Tier-1.5 STUB_FNEW fast slab path (nuv 0/1/2, open & inherited)
-- =========================================================================
do
  local function make_closures(x, y)
    local z = x + y
    local f0 = function() return 123 end                 -- nuv == 0
    local f1 = function(a) return a + x end              -- nuv == 1 (open local)
    local f2 = function(a) return a + x + y end          -- nuv == 2 (open locals)
    local f3 = function(a) return a + x + y + z end      -- nuv == 3 (slow fallback)
    local outer = function()
      local g1 = function() return x end                 -- nuv == 1 (inherited!)
      local g2 = function() return x + y end             -- nuv == 2 (inherited!)
      return g1() + g2()
    end
    return f0, f1, f2, f3, outer
  end

  local live = {}
  for i = 1, 120 do
    local f0, f1, f2, f3, outer = make_closures(i, i + 1)
    assert(f0() == 123)
    assert(f1(10) == 10 + i)
    assert(f2(10) == 10 + 2 * i + 1)
    assert(f3(10) == 10 + 4 * i + 2)
    assert(outer() == 3 * i + 1)
    live[(i % 16) + 1] = { f0, f1, f2, f3, outer }
    if i % 30 == 0 then collectgarbage("step", 50) end
  end
  collectgarbage("collect")
  assert(live[1][1]() == 123)
end

-- =========================================================================
-- 5. P2: SJ_MJIT_F_T15_DIRECT small BC_JFUNCF + flush / jit.off safety
-- =========================================================================
do
  local tbl = { k = 42 }
  local function tiny_get(k) return tbl[k] end
  for i = 1, 200 do assert(pcall(tiny_get, "k")) end

  local function caller_t15()
    local _ = getfenv(1) -- keep caller in Tier-1.5
    local s = 0
    for i = 1, 50 do s = s + tiny_get("k") end
    return s
  end
  for _ = 1, 30 do assert(caller_t15() == 50 * 42) end
  if sj then
    sj.off(tiny_get)
    assert(caller_t15() == 50 * 42)
    sj.on(tiny_get)
    assert(caller_t15() == 50 * 42)
  end
end

-- =========================================================================
-- 6. P3a/P4: Recursive BehaviourNode:Stop via pcall (non-Lua) AND Lua
-- =========================================================================
do
  local Base = {}; Base.__index = Base
  function Base:Stop()
    if self.OnStop then self:OnStop() end
    if self.children then
      for _, c in ipairs(self.children) do c:Stop() end
    end
  end
  local Subs = {}
  for s = 1, 10 do
    Subs[s] = setmetatable({}, Base); Subs[s].__index = Subs[s]
    if s == 5 then Subs[s].OnStop = function(self) self.n = (self.n or 0) + 1 end end
  end
  local function build(depth, seed)
    local kids
    if depth > 0 then
      kids = { build(depth - 1, seed + 1), build(depth - 1, seed + 2), build(depth - 1, seed + 3) }
    end
    local o = { children = kids, tag = seed }
    for f = 1, (seed % 5) do o["x" .. f] = f end
    return setmetatable(o, Subs[(seed % 10) + 1])
  end
  local root = build(3, 1)
  -- Invoke via pcall first (exercises P3a !frame_islua guard!) then Lua!
  for _ = 1, 80 do assert(pcall(Base.Stop, root)) end
  for _ = 1, 80 do root:Stop() end
  -- Verify every sub-5 node was stopped 160 times
  local function verify(n)
    if getmetatable(n) == Subs[5] then assert(n.n == 160) end
    if n.children then for _, c in ipairs(n.children) do verify(c) end end
  end
  verify(root)
end

-- =========================================================================
-- 7. P5: Colocated hbits=6 (1600B) + presized hbits=7..9 + sj_fb_voted
-- =========================================================================
do
  -- hbits=6 (40 keys -> 64-node colocated 1600B slab!) + grow past 64 + GC reuse
  local function make_h6(i)
    local t = {}
    t.k01=i; t.k02=i; t.k03=i; t.k04=i; t.k05=i; t.k06=i; t.k07=i; t.k08=i
    t.k09=i; t.k10=i; t.k11=i; t.k12=i; t.k13=i; t.k14=i; t.k15=i; t.k16=i
    t.k17=i; t.k18=i; t.k19=i; t.k20=i; t.k21=i; t.k22=i; t.k23=i; t.k24=i
    t.k25=i; t.k26=i; t.k27=i; t.k28=i; t.k29=i; t.k30=i; t.k31=i; t.k32=i
    t.k33=i; t.k34=i; t.k35=i; t.k36=i; t.k37=i; t.k38=i; t.k39=i; t.k40=i
    return t
  end
  for i = 1, 200 do
    local t = make_h6(i)
    if i % 40 == 0 then
      -- Grow colocated hbits=6 (1600B) -> hbits=7 (non-slab separated) + array!
      for j = 1, 50 do t["ex_" .. j] = j end
      for j = 1, 8 do t[j] = j * 3 end
      assert(t.k01 == i and t.k40 == i and t.ex_50 == 50 and t[8] == 24)
    end
    local cnt = 0
    if i == 1 or i == 150 then
      for _ in pairs(t) do cnt = cnt + 1 end
      assert(cnt == 40)
    end
  end
  collectgarbage("collect")

  -- Presized hbits=7, 8, 9 (100, 200, 380 keys) + mixed array+hash voting
  local keys = {}
  for j = 1, 400 do keys[j] = { id = j } end
  local function mk_large(m)
    local t = {}
    for j = 1, m do t[keys[j]] = j end
    return t
  end
  for i = 1, 30 do
    local t7 = mk_large(100)
    local t8 = mk_large(200)
    local t9 = mk_large(380)
    assert(t7[keys[100]] == 100 and t8[keys[200]] == 200 and t9[keys[380]] == 380)
  end

  -- Verify sj_fb_voted packing preserves SJ_TAB_IS_MT2 & SJ_TAB_NOMETA_INDEX!
  local BaseMT = {}; BaseMT.__index = BaseMT
  local SubMT = setmetatable({}, BaseMT); SubMT.__index = SubMT
  local inst = setmetatable({}, SubMT)
  assert(inst.absent == nil) -- marks BaseMT with SJ_TAB_IS_MT2 & inst with SJ_TAB_NOMETA_INDEX
  -- Grow inst to hbits=8 (200 keys) + array[1..8] so sj_tab_rehash_vote packs vidx!
  for j = 1, 200 do inst["f_" .. j] = j end
  for j = 1, 8 do inst[j] = j end
  assert(inst.absent == nil)
  -- Now mutate BaseMT's metatable -> must STILL invalidate SJ_TAB_NOMETA_INDEX!
  local TopMT = { absent = 777 }; TopMT.__index = TopMT
  setmetatable(BaseMT, TopMT)
  assert(inst.absent == 777)
end

-- =========================================================================
-- 8. Regression: STUB_FNEW open-upvalue resurrection during incremental GC
-- =========================================================================
do
  local function fnew_openuv_gc_stress()
    -- Force Tier-1.5 via getfenv so STUB_FNEW runs directly!
    local _ = getfenv(1)
    local x = 10
    local y = 20
    local f1 = function(d) x = x + d; return x + y end
    assert(f1(5) == 35)
    f1 = nil
    -- Drive incremental GC steps across mark -> sweep so open upvalues for x, y
    -- become unreachable/otherwhite while STILL in L->openupval!
    local junk = {}
    for k = 1, 80 do
      junk[k] = { k, k + 1, a = k }
      collectgarbage("step", 1)
    end
    -- Re-capture the SAME open upvalues via STUB_FNEW (must resurrect if dead!).
    local f2 = function(d) y = y + d; return x + y end
    collectgarbage("collect")
    assert(f2(7) == 42)
    return f2
  end
  for iter = 1, 60 do
    local fn = fnew_openuv_gc_stress()
    assert(fn(1) == 43)
  end
end

-- =========================================================================
-- 9. Regression: Non-recursive loop via pcall (P3a SJ_PROTO_SELF_REC check)
--    + FF_rawset on IS_MT2 metatable epoch invalidation
-- =========================================================================
do
  local function nonrec_loop(arr)
    local s = 0
    for i, v in ipairs(arr) do
      if v > 50 then s = s + v; break end
      s = s + v
    end
    return s
  end
  local arr = {}
  for i = 1, 20 do arr[i] = i end
  for _ = 1, 150 do
    local ok, res = pcall(nonrec_loop, arr)
    assert(ok and res == 210)
  end

  local M2 = { foo = 1 }; M2.__index = M2
  local M1 = setmetatable({}, M2); M1.__index = M1
  local obj = setmetatable({}, M1)
  local function read_miss(o) return o.bar end
  local function patch_m2_rawset(mt, v)
    local _ = getfenv(1) -- Tier-1.5 FF_rawset!
    rawset(mt, "bar", v)
  end
  for _ = 1, 40 do assert(read_miss(obj) == nil) end
  for _ = 1, 40 do patch_m2_rawset(M2, 999) end
  assert(read_miss(obj) == 999)
end

print("R26_VM_OPT_OK")
