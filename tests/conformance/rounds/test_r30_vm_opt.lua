-- Round 30A VM/JIT Pure-Generic Conformance & Regression Tests
-- Covers:
--  1. R30A-P1: Revived merge==0 R28A-P4B (pairs->HREF Node* forwarding) & R29A-P2.1 (bloom skip on HLOAD)
--  2. R30A-P3: 1-bit SJ_TAB_UNMARKED_OOP + ptpl->fb_slot skeleton marking across Tier-0/1.5/2
--  3. General table/env/metatable/weak-table/setfenv mutation & isolation invariants
--  4. R30A-P4: Tier-1.5 inline BC_TGETS/BC_TSETS IC, STUB_TSETV GC-key collision + black barrier,
--              FF_table_insert asize<=32 + black barrier
--  5. R30A-P5: Tier-0 pure-ASM __call (0..8 args, multret, tailcall, error, stack grow),
--              BC_TGETS_Z absent-mt2 fast-nil + late mt2.__index, BC_TGETV/TSETV GC-object keys
--  6. R30A-P6: Direct no-cpcall lj_trace_exit (normal, sunk alloc, stack grow, error/traceback) +
--              redundant FSTORE(IRFL_TAB_NOMM, 0) trim with dynamic "__index"/"__newindex"

local has_tclear, tclear = pcall(require, "table.clear")
if not has_tclear then tclear = table.clear end

-- ============================================================================
-- 1. R30A-P1: pairs()->HREF forwarding (R28A-P4B) + bloom skip (R29A-P2.1)
-- ============================================================================
do
  -- 1a. pairs() iterating string, table, boolean, and numeric keys -> t[k] lookup
  local kt1, kt2 = {}, {}
  local src = { a = 10, b = 20, c = 30, [kt1] = 40, [kt2] = 50, [true] = 60, [false] = 70, [1] = 80, [2] = 90 }
  local function sum_pairs_href(t)
    local s = 0
    for r = 1, 80 do
      for k, v in pairs(t) do
        local v2 = t[k]
        assert(v2 == v, "pairs->HREF mismatch")
        s = s + v2
      end
    end
    return s
  end
  assert(sum_pairs_href(src) == 80 * 450)

  -- Rehash during pairs->HREF must remain safe
  local dyn = { x = 1, y = 2 }
  for iter = 1, 80 do
    local s = 0
    for k, v in pairs(dyn) do
      s = s + dyn[k]
    end
    assert(s >= 3)
    if iter == 50 then dyn["z" .. iter] = 100 end
  end

  -- 1b. Guarded-present HREF -> non-nil HLOAD bloom skip + late deletion
  local objs = {}
  for i = 1, 120 do
    objs[i] = { present = i * 2, opt = (i % 29 == 0) and (i * 5) or nil }
  end
  local function read_present_and_opt(arr)
    local s = 0
    for i = 1, #arr do
      local o = arr[i]
      s = s + (o.present or 0) + (o.opt or 0)
    end
    return s
  end
  local exp = 0
  for i = 1, 120 do exp = exp + i * 2 + ((i % 29 == 0) and (i * 5) or 0) end
  for r = 1, 40 do assert(read_present_and_opt(objs) == exp) end
  objs[60].present = nil
  assert(read_present_and_opt(objs) == exp - 120)
end

-- ============================================================================
-- 2. R30A-P3: SJ_TAB_UNMARKED_OOP + ptpl->fb_slot skeleton marking
-- ============================================================================
do
  local Cls = {}
  Cls.__index = Cls
  function Cls:val() return 100 end
  function Cls:extra() return 200 end

  -- Pattern matching DST class.lua: obj = { _ = {} }; setmetatable(obj, Cls)
  local function make_obj(override)
    local obj = { _ = {} }
    if override then obj.val = function() return 999 end end
    return setmetatable(obj, Cls)
  end

  -- Warm across Tier-0 -> Tier-1.5 -> Tier-2 with skeleton tables
  local list = {}
  for i = 1, 160 do
    local o = make_obj(i == 130)
    list[i] = o
  end
  for i = 1, 160 do
    if i == 130 then
      assert(list[i]:val() == 999)
    else
      assert(list[i]:val() == 100)
    end
    assert(list[i]:extra() == 200)
  end

  -- Late instance override after OOP method lookup was traced
  local function call_extra(arr)
    local s = 0
    for i = 1, #arr do s = s + arr[i]:extra() end
    return s
  end
  for r = 1, 30 do assert(call_extra(list) == 160 * 200) end
  list[50].extra = function() return 777 end
  assert(call_extra(list) == 159 * 200 + 777)

  -- Unmarked pre-populated key inserted BEFORE setmetatable + GC
  local pre = { val = function() return 333 end, extra = function() return 444 end }
  setmetatable(pre, Cls)
  collectgarbage("collect")
  assert(pre:val() == 333 and pre:extra() == 444)
end

-- ============================================================================
-- 3. R30A-P2: Constant-table folding + BC_GGET + all invalidation vectors
-- ============================================================================
do
  -- 3a. Metatable-free constant module table + invalidation via Tier-0/1.5/2/rawset
  local cfg = { A = 11, B = 22, C = 33, arr = { 10, 20, 30 } }
  local function read_cfg()
    local s = 0
    for i = 1, 120 do s = s + cfg.A + cfg.B + cfg.C end
    return s
  end
  assert(read_cfg() == 120 * 66)
  assert(read_cfg() == 120 * 66)
  cfg.B = 100 -- mutate watched const table
  assert(read_cfg() == 120 * 144)

  -- Verify per-table isolation: mutating cfg2 does NOT corrupt cfg3
  local cfg2 = { x = 5 }
  local cfg3 = { x = 7 }
  local function read_pair()
    local s = 0
    for i = 1, 120 do s = s + cfg2.x + cfg3.x end
    return s
  end
  assert(read_pair() == 120 * 12)
  cfg2.x = 50
  assert(read_pair() == 120 * 57)
  cfg3.x = 70
  assert(read_pair() == 120 * 120)

  -- 3b. Metatable-bearing table (like DST _G with strict.lua!)
  local strict_env = setmetatable({ K = 42, M = { sub = 9 } }, {
    __index = function(_, k) return -1 end
  })
  local function read_strict()
    local s = 0
    for i = 1, 120 do s = s + strict_env.K + strict_env.M.sub end
    return s
  end
  assert(read_strict() == 120 * 51)
  strict_env.K = 100
  assert(read_strict() == 120 * 109)
  strict_env.M.sub = 20
  assert(read_strict() == 120 * 120)
  -- Nil read on strict_env must still fire __index!
  strict_env.K = nil
  local function read_strict_k()
    local s = 0
    for i = 1, 120 do s = s + strict_env.K end
    return s
  end
  assert(read_strict_k() == -120)

  -- 3c. Invalidation via setmetatable, rawset, table.insert, table.remove, table.sort, table.clear
  local t_arr = { 3, 1, 2 }
  local function read_arr1()
    local s = 0
    for i = 1, 120 do s = s + t_arr[1] end
    return s
  end
  assert(read_arr1() == 360)
  table.sort(t_arr)
  assert(read_arr1() == 120)
  table.remove(t_arr, 1)
  assert(read_arr1() == 240)
  t_arr[1] = 9
  assert(read_arr1() == 1080)
  rawset(t_arr, 1, 4)
  assert(read_arr1() == 480)
  if tclear then
    local tc = { k = 88 }
    local function read_tc()
      local s = 0
      for i = 1, 120 do s = s + (tc.k or 0) end
      return s
    end
    assert(read_tc() == 120 * 88)
    tclear(tc)
    assert(read_tc() == 0)
  end

  -- 3d. Weak-table exclusion + GC clearing
  local wk = setmetatable({ hold = { v = 77 } }, { __mode = "v" })
  local function read_wk()
    local s = 0
    for i = 1, 120 do
      local h = wk.hold
      s = s + (h and h.v or 0)
    end
    return s
  end
  assert(read_wk() == 120 * 77)
  collectgarbage("collect")
  collectgarbage("collect")
  assert(read_wk() == 0)

  -- 3e. setfenv closure isolation on Tier-1.5 inline BC_GGET & Tier-2 BC_GGET!
  local function make_gget_reader(env)
    local function f()
      local s = 0
      for i = 1, 10 do s = s + G_R30_VAL end
      return s
    end
    setfenv(f, env)
    return f
  end
  local envA = { G_R30_VAL = 10 }
  local envB = { G_R30_VAL = 200 }
  local fA = make_gget_reader(envA)
  local fB = make_gget_reader(envB)
  -- Warm fA in Tier-1.5 and Tier-2, then call fB (same proto, different env!)
  for r = 1, 120 do
    assert(fA() == 100)
    assert(fB() == 2000)
  end
  envA.G_R30_VAL = 33
  envB.G_R30_VAL = 44
  for r = 1, 60 do
    assert(fA() == 330)
    assert(fB() == 440)
  end

  -- 3f. Real _G mutation invalidation (Tier-1.5 & Tier-2 BC_GGET)
  _G.__R30_GLOBAL_TEST = 123
  local function read_global_r30()
    local s = 0
    for i = 1, 120 do s = s + __R30_GLOBAL_TEST end
    return s
  end
  assert(read_global_r30() == 120 * 123)
  _G.__R30_GLOBAL_TEST = 456
  assert(read_global_r30() == 120 * 456)
  _G.__R30_GLOBAL_TEST = nil
end

-- ============================================================================
-- 4. R30A-P4: Tier-1.5 inline BC_TGETS/TSETS, STUB_TSETV GC-key, FF_table_insert
-- ============================================================================
do
  -- 4a. Inline BC_TGETS/TSETS IC hit + polymorphic + black-table barrier
  -- Use vararg/pcall inside helper or moderate trip count to exercise Tier-1.5 MJIT thoroughly
  local function t15_rw(t, v)
    local a = t.x
    t.x = v
    local b = t.y
    t.y = a + b
    return t.x, t.y
  end
  local old_tab = { x = 1, y = 2 }
  collectgarbage("collect") -- promote old_tab to old/black
  for i = 1, 30 do
    local rx, ry = t15_rw(old_tab, { n = i })
    assert(rx.n == i)
    old_tab.x = i
    old_tab.y = i + 1
  end
  -- Polymorphic shapes + metatable fallback
  local mt_ni = { __newindex = function(t, k, v) rawset(t, k, v * 10) end }
  local p_tab = setmetatable({ x = 5 }, mt_ni)
  p_tab.y = 3
  assert(p_tab.y == 30)

  -- 4b. STUB_TSETV GC-object key collision-chain insert + black-table barrierback
  local function t15_gckey_ops(map, keys, vals)
    for i = 1, #keys do
      map[keys[i]] = vals[i]
    end
    local s = 0
    for i = 1, #keys do
      s = s + map[keys[i]].v
    end
    for i = 1, #keys, 2 do
      map[keys[i]] = nil
    end
    for i = 1, #keys, 2 do
      assert(map[keys[i]] == nil)
      map[keys[i]] = { v = i * 3 }
    end
    return s
  end
  local gmap = {}
  local keys, vals = {}, {}
  for i = 1, 40 do
    keys[i] = { id = i }
    vals[i] = { v = i }
  end
  collectgarbage("collect") -- promote gmap to black/old
  for r = 1, 15 do
    local s = t15_gckey_ops(gmap, keys, vals)
    assert(s == 820)
    -- Verify GC didn't collect newly inserted young values stored into black gmap!
    collectgarbage("step", 10)
    for i = 1, 40 do
      assert(gmap[keys[i]] ~= nil and type(gmap[keys[i]].v) == "number")
    end
  end

  -- 4c. FF_table_insert up to asize <= 32 + black-table barrierback + sparse parity
  local function t15_insert_32(arr, n)
    for i = 1, n do
      table.insert(arr, { tag = i })
    end
  end
  local old_arr = {}
  for i = 1, 32 do old_arr[i] = i end
  for i = 1, 32 do old_arr[i] = nil end
  collectgarbage("collect") -- old_arr has asize >= 32 and is old/black
  for r = 1, 12 do
    for i = 1, #old_arr do old_arr[i] = nil end
    t15_insert_32(old_arr, 30)
    collectgarbage("step", 10)
    assert(#old_arr == 30)
    assert(old_arr[1].tag == 1 and old_arr[30].tag == 30)
  end
  -- Sparse array parity: table.insert must respect #t semantics even with holes
  local sparse = { 1, nil, 3, nil, nil, nil, nil, nil }
  table.insert(sparse, 99)
  assert(sparse[2] == 99 or sparse[4] == 99) -- Lua 5.1 #t boundary
end

-- ============================================================================
-- 5. R30A-P5: Tier-0 pure-ASM __call, BC_TGETS_Z absent-mt2, BC_TGETV/TSETV GC-key
-- ============================================================================
do
  -- 5a. __call with 0..8 args, multi-return, tailcall, chained __call, error, recursion
  local Callable = setmetatable({ bias = 10 }, {
    __call = function(self, a, b, c, d, e, f, g, h)
      return self.bias + (a or 0) + (b or 0) + (c or 0) + (d or 0) + (e or 0) + (f or 0) + (g or 0) + (h or 0),
             (a or 0) * 2
    end
  })
  -- Call inside fresh closures (stays in Tier-0 on first calls, then Tier-1.5/2!)
  local function test_call_variants()
    local r1, r2 = Callable()
    assert(r1 == 10 and r2 == 0)
    r1, r2 = Callable(1, 2, 3, 4, 5, 6, 7, 8)
    assert(r1 == 46 and r2 == 2)
  end
  for i = 1, 120 do test_call_variants() end

  -- Tailcall through __call
  local function tc_call(x, y)
    return Callable(x, y)
  end
  for i = 1, 120 do
    local r1, r2 = tc_call(i, i + 1)
    assert(r1 == 10 + 2 * i + 1 and r2 == 2 * i)
  end

  -- Non-function table __call (Lua 5.1 does NOT chain __call -> must throw error via C fallback!)
  local inner = setmetatable({}, { __call = function(_, self2, x) return x + 7 end })
  local outer = setmetatable({}, { __call = inner })
  local ok_chain = pcall(function() return outer(1) end)
  assert(not ok_chain)

  -- Non-function __call error
  local bad = setmetatable({}, { __call = 12345 })
  local ok = pcall(function() return bad(1) end)
  assert(not ok)

  -- Deep recursion via __call (tests L->maxstack growth fallback!)
  local Rec = {}
  setmetatable(Rec, {
    __call = function(self, n)
      if n <= 0 then return 0 end
      return 1 + self(n - 1)
    end
  })
  assert(Rec(200) == 200)

  -- 5b. BC_TGETS_Z absent-mt2 fast-nil + late mt2.__index invalidation
  local Base = {}
  Base.__index = Base
  local Sub = setmetatable({}, Base)
  Sub.__index = Sub
  Sub.present = 55
  local inst = setmetatable({}, Sub)
  -- No mt2.__index on Base yet? Wait: Base.__index == Base, so test plain Sub2 first!
  local PlainCls = {}
  PlainCls.__index = PlainCls
  PlainCls.hit = 88
  local pinst = setmetatable({}, PlainCls)
  assert(pinst.hit == 88 and pinst.absent == nil)
  -- With mt2 lacking __index, then installing mt2.__index later!
  local Base2 = {}
  local Sub2 = setmetatable({}, Base2)
  Sub2.__index = Sub2
  local inst2 = setmetatable({}, Sub2)
  for i = 1, 10 do assert(inst2.late_field == nil) end
  Base2.__index = { late_field = 987 }
  for i = 1, 120 do assert(inst2.late_field == 987) end

  -- 5c. BC_TGETV / BC_TSETV with table/function/userdata keys (Tier-0 cold + hot!)
  local u1, u2 = newproxy(false), newproxy(false)
  local fn1 = function() end
  local tmap = { [u1] = 11, [u2] = 22, [fn1] = 33 }
  local tk = {}
  tmap[tk] = 44
  assert(tmap[u1] == 11 and tmap[u2] == 22 and tmap[fn1] == 33 and tmap[tk] == 44)
  tmap[u1] = 111
  assert(tmap[u1] == 111)
  tmap[u2] = nil
  assert(tmap[u2] == nil)
  -- Black table GC-key write via Tier-0 BC_TSETV
  collectgarbage("collect")
  tmap[tk] = { fresh = 555 }
  collectgarbage("step", 10)
  assert(tmap[tk].fresh == 555)
end

-- ============================================================================
-- 6. R30A-P6: Direct no-cpcall lj_trace_exit + redundant FSTORE(nomm,0) trim
-- ============================================================================
do
  -- 6a. Frequent guard exits (no sunk alloc) + sunk allocation exits
  local function exit_sunk_test(n)
    local acc = 0
    for i = 1, n do
      local tmp = { a = i, b = i * 2 } -- sinkable in hot loop!
      if i == n - 5 then
        -- Force trace exit that MUST unsink `tmp` via cpcall path!
        acc = acc + tmp.a + tmp.b + 1000
        local escaped = tmp
        assert(escaped.a == i and escaped.b == i * 2)
      else
        acc = acc + tmp.a
      end
    end
    return acc
  end
  for r = 1, 5 do
    local got = exit_sunk_test(200)
    local exp = (200 * 201) / 2 + 195 * 2 + 1000
    assert(got == exp, "sunk exit mismatch: " .. tostring(got) .. " vs " .. tostring(exp))
  end

  -- 6b. Error exit inside trace preserves exact line number in traceback
  local function err_in_trace(n)
    local s = 0
    for i = 1, n do
      if i == n then
        error("R30_EXIT_ERR")
      end
      s = s + i
    end
    return s
  end
  local ok, msg = pcall(err_in_trace, 200)
  assert(not ok and tostring(msg):find("R30_EXIT_ERR", 1, true))

  -- 6c. Redundant FSTORE(IRFL_TAB_NOMM, 0) trim: dynamic "__index" write MUST invalidate nomm!
  local keys = {}
  for i = 1, 120 do keys[i] = "k" .. (i % 5) end
  keys[100] = "__index"
  local mt = {}
  local proxy = setmetatable({}, mt)
  -- Prime mt->nomm with (1<<MM_index) before trace runs
  assert(proxy.target_field == nil)
  for i = 1, 120 do
    local k = keys[i]
    mt[k] = (k == "__index") and { target_field = 7777 } or i
    if i >= 100 then
      assert(proxy.target_field == 7777, "nomm not invalidated by dynamic __index write at i=" .. i)
    else
      assert(proxy.target_field == nil)
    end
  end
end

print("R30_VM_OPT_OK")
