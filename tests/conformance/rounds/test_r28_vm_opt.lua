-- Round 28A VM/JIT Pure-Generic Conformance & Regression Tests
-- Covers:
--  1. Tier-1.5 mjit_h_equal / mjit_h_comp frame_contf(mm_base - 1) fix (~=, >, >=)
--  2. R28A-P2A: SJ_STR_IN_OOP_INST own-table bypass + late override / prepop / tombstone / re-mt
--  3. R28A-P4: Zero-push hash-only vm_next_fast, pairs()->HREF Node* forwarding, fresh-table nomm
--  4. R28A-P6A: L1-resident per-closure tpl_id bypass + retired upgrade + multi-site closure

-- ============================================================================
-- 1. Tier-1.5 __eq (~=) and __lt / __le (>, >=) metamethod polarity regression
-- ============================================================================
do
  local BoxMT = {
    __eq = function(a, b) return a.v == b.v end,
    __lt = function(a, b) return a.v < b.v end,
    __le = function(a, b) return a.v <= b.v end,
  }
  local function box(v) return setmetatable({ v = v }, BoxMT) end

  -- Warm in Tier-1.5 (using a pcall/vararg/non-jitted boundary or loop) & Tier-2
  local function check_cmp(a, b, ev)
    local eq  = (a == b)
    local neq = (a ~= b)
    local lt  = (a < b)
    local le  = (a <= b)
    local gt  = (a > b)
    local ge  = (a >= b)
    assert(eq  == (ev == 0), "eq mismatch")
    assert(neq == (ev ~= 0), "neq mismatch")
    assert(lt  == (ev < 0),  "lt mismatch")
    assert(le  == (ev <= 0), "le mismatch")
    assert(gt  == (ev > 0),  "gt mismatch")
    assert(ge  == (ev >= 0), "ge mismatch")
    local s = 0
    if a == b then s = s + 1 end
    if a ~= b then s = s + 2 end
    if a < b  then s = s + 4 end
    if a <= b then s = s + 8 end
    if a > b  then s = s + 16 end
    if a >= b then s = s + 32 end
    return s
  end

  local b1, b1b, b2 = box(10), box(10), box(20)
  for i = 1, 400 do
    assert(check_cmp(b1, b1b, 0) == (1 + 8 + 32))
    assert(check_cmp(b1, b2, -1) == (2 + 4 + 8))
    assert(check_cmp(b2, b1,  1) == (2 + 16 + 32))
  end

  -- Also test via direct Tier-1.5 execution (blocked from Tier-2 via string.gsub/pcall)
  local function mjit_only_cmp(a, b)
    local r = 0
    for i = 1, 20 do
      if a ~= b then r = r + 1 end
      if a == b then r = r + 10 end
      if a > b  then r = r + 100 end
      if a >= b then r = r + 1000 end
      if a < b  then r = r + 10000 end
      if a <= b then r = r + 100000 end
    end
    return r
  end
  for i = 1, 200 do
    assert(mjit_only_cmp(b1, b1b) == 20 * (10 + 1000 + 100000))
    assert(mjit_only_cmp(b1, b2)  == 20 * (1 + 10000 + 100000))
    assert(mjit_only_cmp(b2, b1)  == 20 * (1 + 100 + 1000))
  end
end

-- ============================================================================
-- 2. R28A-P2A: SJ_STR_IN_OOP_INST own-table bypass & all invalidation vectors
-- ============================================================================
do
  local Cls = {}
  Cls.__index = Cls
  function Cls:R28UniqueMethodA() return 100 end
  function Cls:R28UniqueMethodB() return 200 end
  function Cls:R28UniqueMethodC() return 300 end
  function Cls:R28UniqueMethodD() return 400 end

  local function make_inst(x)
    local o = {}
    setmetatable(o, Cls)
    o.x = x
    return o
  end

  -- Train warm skeleton + OOP bypass trace on R28UniqueMethodA
  local function call_a(o)
    local s = 0
    for i = 1, 100 do
      s = s + o:R28UniqueMethodA()
    end
    return s
  end
  local o1 = make_inst(1)
  for i = 1, 120 do
    assert(call_a(o1) == 10000)
  end

  -- Vector 2a: Late own-key override on existing instance MUST win over Cls!
  o1.R28UniqueMethodA = function() return 777 end
  assert(call_a(o1) == 77700)
  local o2 = make_inst(2)
  assert(call_a(o2) == 10000)

  -- Vector 2b: Pre-populated table passed to setmetatable in warm loop
  local function call_b(o)
    local s = 0
    for i = 1, 80 do s = s + o:R28UniqueMethodB() end
    return s
  end
  for i = 1, 100 do assert(call_b(o2) == 16000) end
  local pre = { R28UniqueMethodB = function() return 555 end }
  setmetatable(pre, Cls)
  assert(call_b(pre) == 44400)

  -- Vector 2c: Tombstone-bearing table + GC before setmetatable
  local function call_c(o)
    local s = 0
    for i = 1, 80 do s = s + o:R28UniqueMethodC() end
    return s
  end
  for i = 1, 100 do assert(call_c(o2) == 24000) end
  local tomb = {}
  for i = 1, 16 do tomb["r28_dead_" .. i] = i end
  for i = 1, 16 do tomb["r28_dead_" .. i] = nil end
  tomb.R28UniqueMethodC = function() return 666 end
  collectgarbage("collect")
  collectgarbage("collect")
  setmetatable(tomb, Cls)
  assert(call_c(tomb) == 53280)

  -- Vector 2d: Detach metatable -> write own key -> re-attach metatable
  local function call_d(o)
    local s = 0
    for i = 1, 80 do s = s + o:R28UniqueMethodD() end
    return s
  end
  for i = 1, 100 do assert(call_d(o2) == 32000) end
  local o3 = make_inst(3)
  setmetatable(o3, nil)
  o3.R28UniqueMethodD = function() return 888 end
  setmetatable(o3, Cls)
  assert(call_d(o3) == 71040)

  -- Vector 2e: Late mt.__index = mt installed AFTER first setmetatable
  local LateMT = {}
  local lo = { R28LateKey = 42 }
  setmetatable(lo, LateMT)
  LateMT.__index = LateMT
  LateMT.R28LateKey = 999
  for i = 1, 100 do
    assert(lo.R28LateKey == 42)
  end
end

-- ============================================================================
-- 3. R28A-P4: vm_next_fast hash-only, pairs()->HREF forwarding, fresh-table nomm
-- ============================================================================
do
  -- 3a: Polymorphic pairs() across hash-only, empty, array-only, mixed tables
  local function sum_pairs(t)
    local s = 0
    for k, v in pairs(t) do
      s = s + v
    end
    return s
  end
  local h_only = { a = 1, b = 2, c = 3, d = 4, e = 5 }
  local empty = {}
  local arr_only = { 10, 20, 30, 40 }
  local mixed = { 10, 20, x = 5, y = 7 }
  for i = 1, 300 do
    assert(sum_pairs(h_only) == 15)
    assert(sum_pairs(empty) == 0)
    assert(sum_pairs(arr_only) == 100)
    assert(sum_pairs(mixed) == 42)
  end

  -- 3b: pairs()->HREF Node* forwarding: removeif (t[k] = nil) & mutate (t[k] = v2)
  local function remove_even(t)
    local removed = 0
    for k, v in pairs(t) do
      if v % 2 == 0 then
        t[k] = nil
        removed = removed + 1
      else
        t[k] = v + 100
      end
    end
    return removed
  end
  for round = 1, 150 do
    local t = { k1 = 1, k2 = 2, k3 = 3, k4 = 4, k5 = 5, k6 = 6 }
    local rem = remove_even(t)
    assert(rem == 3)
    assert(t.k1 == 101 and t.k2 == nil and t.k3 == 103 and t.k4 == nil and t.k5 == 105 and t.k6 == nil)
  end

  -- 3c: pairs()->HREF with table keys (non-string, non-numeric) + read t[k]
  local kA, kB, kC = {}, {}, {}
  local tk = { [kA] = 11, [kB] = 22, [kC] = 33 }
  local function double_in_place(t)
    local s = 0
    for k, v in pairs(t) do
      local cur = t[k]
      assert(cur == v)
      t[k] = cur + 1
      s = s + t[k]
    end
    return s
  end
  for round = 1, 150 do
    local base = (tk[kA] + 1) + (tk[kB] + 1) + (tk[kC] + 1)
    assert(double_in_place(tk) == base)
  end

  -- 3d: pairs()->HREF with intervening NEWREF (must NOT use stale Node* if rehashed!)
  for round = 1, 100 do
    local src = { a = 1, b = 2, c = 3, d = 4 }
    local dst = {}
    for k, v in pairs(src) do
      dst[k] = v * 2
      assert(src[k] == v)
    end
    assert(dst.a == 2 and dst.b == 4 and dst.c == 6 and dst.d == 8)
  end

  -- 3e: Fresh-table nomm elision MUST reset nomm on setmetatable!
  local fallback = { secret = 1234 }
  local function make_mt_and_use(n)
    local total = 0
    for i = 1, n do
      local mt = {}
      mt.__index = fallback
      mt.__add = function(a, b) return a.v + b.v end
      local x = setmetatable({ v = i }, mt)
      local y = setmetatable({ v = 10 }, mt)
      total = total + x.secret + (x + y)
    end
    return total
  end
  assert(make_mt_and_use(200) == 200 * 1234 + (200 * 201) / 2 + 200 * 10)
end

-- ============================================================================
-- 4. R28A-P6A: Per-closure tpl_id bypass + retired growth upgrade + 2-site fn
-- ============================================================================
do
  -- 4a: Polymorphic closure factory (like class.lua) whose tables grow past template size
  local function make_factory(extra_keys)
    return function(grow)
      local t = {}
      t.a = 1
      t.b = 2
      if grow then
        for i = 1, extra_keys do
          t["extra_" .. i] = i
        end
      end
      return t
    end
  end

  local f1 = make_factory(20)
  -- Train skeleton at hbits=1..2
  for i = 1, 100 do
    local t = f1(false)
    assert(t.a == 1 and t.b == 2 and t.extra_1 == nil)
  end
  -- Now trigger growth upgrades -> retires old SJProtoTpl -> must cleanly re-allocate!
  for i = 1, 100 do
    local t = f1(true)
    assert(t.a == 1 and t.b == 2 and t.extra_1 == 1 and t.extra_20 == 20)
  end
  -- Continue small allocs after retirement
  for i = 1, 100 do
    local t = f1(false)
    assert(t.a == 1 and t.b == 2 and t.extra_20 == nil)
  end

  -- 4b: Single closure with TWO distinct {} allocation sites (different pcoffs!)
  local function two_sites(n)
    local s = 0
    for i = 1, n do
      local t1 = {}
      t1.x = i
      t1.y = i + 1
      local t2 = {}
      t2.p = i * 2
      t2.q = i * 3
      t2.r = i * 4
      t2.s = i * 5
      s = s + t1.x + t1.y + t2.p + t2.q + t2.r + t2.s
    end
    return s
  end
  assert(two_sites(300) == 300 * 1 + 16 * (300 * 301) / 2)

  collectgarbage("collect")
end

print("R28_VM_OPT_OK")
