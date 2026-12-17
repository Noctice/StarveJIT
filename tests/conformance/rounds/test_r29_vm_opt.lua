-- Round 29A VM/JIT Pure-Generic Conformance & Regression Tests
-- Covers:
--  1. R29A-P2.1: Bloom bypass on guarded-present HREF + preserved bloom on nil-probing optional fields
--  2. R29A-P2.3: fold_band_dom_cmp (dominated BIT.BAND equality/inequality folding across 0..511 & hi-bit)
--  3. R29A-P2.4: 2-instr tagged-TValue HLOAD/ALOAD/ULOAD + EQ(KGC) fusion (type/value mismatch, GC, side exit)
--  4. R29A-P1:   Zero-guard per-site SJMtSiteCache v2 (35-subclass poly, JIT/Tier-0/Tier-1.5/rawset/delete/
--                table.clear/weak-MT/ABA-free invalidation + zero trace explosion)
--  5. R29A-P3:   Pure-ASM Tier-0 fast paths (BC_TGETS_Z bloom + inline SELFIDX + base chain + nil fallback,
--                BC_TSETS_Z -> vm_newref_str_fast + rehash + GC write barrier + __newindex,
--                BC_TNEW/BC_TDUP small arrays 0..4, colocated hashes 1..6, mixed & large fallback)
--  6. R29A-P4.4: Unrolled zero-loop asize <= 4 nil-slot initialization ({nil,v}, {nil,nil,nil,v}, etc.)

local has_bit, bit = pcall(require, "bit")
local has_tclear, tclear = pcall(require, "table.clear")
if not has_tclear then tclear = table.clear end

-- ============================================================================
-- 1. R29A-P2.1: Guarded-present HREF bloom bypass vs nil-probing optional fields
-- ============================================================================
do
  local objs = {}
  for i = 1, 200 do
    local t = { present = i * 3, other = i }
    if i % 37 == 0 then t.opt_rare = i * 11 end
    objs[i] = t
  end

  local function sum_fields(arr)
    local s = 0
    for r = 1, 5 do
      for i = 1, #arr do
        local o = arr[i]
        s = s + o.present
        local opt = o.opt_rare
        if opt ~= nil then
          s = s + opt
        end
        if o.never_here ~= nil then
          s = s + o.never_here
        end
      end
    end
    return s
  end

  local expected = 0
  for r = 1, 5 do
    for i = 1, 200 do
      expected = expected + i * 3
      if i % 37 == 0 then expected = expected + i * 11 end
    end
  end

  for iter = 1, 40 do
    assert(sum_fields(objs) == expected, "P2.1 sum_fields mismatch")
  end

  -- Now dynamically populate opt_rare & never_here on a couple entries after JIT compiled
  objs[10].opt_rare = 1000
  objs[20].never_here = 2000
  assert(sum_fields(objs) == expected + 5 * 3000, "P2.1 late populate mismatch")

  -- Delete a present field on one object -> must take side exit cleanly (not crash or misread)
  objs[1].present = nil
  local ok = pcall(sum_fields, objs)
  assert(not ok, "P2.1 nil present field must raise arithmetic error")
end

-- ============================================================================
-- 2. R29A-P2.3: fold_band_dom_cmp (dominated bit.band EQ/NE folding)
-- ============================================================================
if has_bit then
  local band = bit.band

  local function classify_bits(x)
    local acc = 0
    -- Chain 1: EQ(band(x, 0x07), 0x05) implies band(x, 0x01)==1, band(x, 0x02)==0, band(x, 0x04)==4,
    --          band(x, 0x05)==5, band(x, 0x03)==1, and NE(band(x, 0x04), 0)
    if band(x, 0x07) == 0x05 then
      if band(x, 0x01) == 1 then acc = acc + 1 end
      if band(x, 0x01) == 0 then acc = acc + 10000 end
      if band(x, 0x02) == 0 then acc = acc + 2 end
      if band(x, 0x02) ~= 0 then acc = acc + 20000 end
      if band(x, 0x04) == 4 then acc = acc + 4 end
      if band(x, 0x04) ~= 0 then acc = acc + 8 end
      if band(x, 0x03) == 1 then acc = acc + 16 end
      if band(x, 0x05) == 5 then acc = acc + 32 end
      -- Undominated bit (0x08) must NOT be falsely folded!
      if band(x, 0x08) ~= 0 then acc = acc + 64 end
      if band(x, 0x0f) == 0x0d then acc = acc + 128 end
    end
    -- Chain 2: NE(band(x, 0x10), 0) implies single-bit band(x, 0x10)==0x10 and band(x, 0x10)~=0
    if band(x, 0x10) ~= 0 then
      if band(x, 0x10) == 0x10 then acc = acc + 256 end
      if band(x, 0x10) == 0 then acc = acc + 40000 end
      if band(x, 0x30) == 0x30 then acc = acc + 512 end
    end
    -- Chain 3: EQ(band(x, 0x0c), 0) implies band(x, 0x04)==0 and band(x, 0x08)==0
    if band(x, 0x0c) == 0 then
      if band(x, 0x04) ~= 0 then acc = acc + 80000 end
      if band(x, 0x08) == 0 then acc = acc + 1024 end
    end
    return acc
  end

  local function ref_classify(x)
    local b0 = x % 2
    local b1 = math.floor(x / 2) % 2
    local b2 = math.floor(x / 4) % 2
    local b3 = math.floor(x / 8) % 2
    local b4 = math.floor(x / 16) % 2
    local b5 = math.floor(x / 32) % 2
    local acc = 0
    if b0 == 1 and b1 == 0 and b2 == 1 then
      acc = acc + 1 + 2 + 4 + 8 + 16 + 32
      if b3 == 1 then acc = acc + 64 + 128 end
    end
    if b4 == 1 then
      acc = acc + 256
      if b5 == 1 then acc = acc + 512 end
    end
    if b2 == 0 and b3 == 0 then
      acc = acc + 1024
    end
    return acc
  end

  -- Train hot loops across all 0..511 combinations
  for iter = 1, 20 do
    for x = 0, 511 do
      assert(classify_bits(x) == ref_classify(x),
        "P2.3 classify_bits mismatch at x=" .. x)
    end
  end

  -- High-bit / signed 32-bit edge cases
  local function hi_bit_test(x)
    local s = 0
    if band(x, -2147483648) ~= 0 then -- 0x80000000
      if band(x, -2147483648) == -2147483648 then s = s + 1 end
      if band(x, -2147483648) == 0 then s = s + 100 end
    end
    if band(x, -1) == -1 then
      if band(x, 0x55555555) == 0x55555555 then s = s + 2 end
      if band(x, 0x100) == 0 then s = s + 200 end
    end
    return s
  end
  for iter = 1, 200 do
    assert(hi_bit_test(-1) == 3, "P2.3 hi_bit(-1)")
    assert(hi_bit_test(-2147483648) == 1, "P2.3 hi_bit(0x80000000)")
    assert(hi_bit_test(0) == 0, "P2.3 hi_bit(0)")
    assert(hi_bit_test(0x7fffffff) == 0, "P2.3 hi_bit(0x7fffffff)")
  end
end

-- ============================================================================
-- 3. R29A-P2.4: 2-instr tagged-TValue HLOAD/ALOAD/ULOAD + EQ(KGC) fusion
-- ============================================================================
do
  local SENTINEL_TAB = { tag = "sentinel" }
  local OTHER_TAB = { tag = "other" }
  local SENTINEL_FN = function() return 42 end
  local OTHER_FN = function() return 99 end
  local SENTINEL_STR = "r29_sentinel_str"
  local OTHER_STR = "r29_other_str"

  -- 3a. HLOAD + EQ(KGC) across matching object, same-type mismatch, and cross-type values
  local mixed_h = {}
  for i = 1, 200 do
    local m = i % 10
    if m < 6 then
      mixed_h[i] = { v = SENTINEL_TAB, f = SENTINEL_FN, s = SENTINEL_STR }
    elseif m == 6 then
      mixed_h[i] = { v = OTHER_TAB, f = OTHER_FN, s = OTHER_STR }
    elseif m == 7 then
      mixed_h[i] = { v = 123.5, f = nil, s = true }
    elseif m == 8 then
      mixed_h[i] = { v = false, f = "not_a_fn", s = 0 }
    else
      mixed_h[i] = { v = SENTINEL_FN, f = SENTINEL_TAB, s = SENTINEL_TAB }
    end
  end

  local function count_h(arr)
    local c1, c2, c3 = 0, 0, 0
    for i = 1, #arr do
      local o = arr[i]
      if o.v == SENTINEL_TAB then c1 = c1 + 1 end
      if o.f == SENTINEL_FN  then c2 = c2 + 1 end
      if o.s == SENTINEL_STR then c3 = c3 + 1 end
    end
    return c1, c2, c3
  end

  for iter = 1, 60 do
    local c1, c2, c3 = count_h(mixed_h)
    assert(c1 == 120 and c2 == 120 and c3 == 120,
      "P2.4 HLOAD+EQ(KGC) mismatch: " .. c1 .. "," .. c2 .. "," .. c3)
  end

  -- 3b. ALOAD + EQ(KGC) with mixed types + nil holes
  local arr_vals = {}
  for i = 1, 200 do
    local m = i % 5
    if m == 0 or m == 1 or m == 2 then arr_vals[i] = SENTINEL_TAB
    elseif m == 3 then arr_vals[i] = OTHER_TAB
    else arr_vals[i] = 3.14 end
  end
  arr_vals[199] = nil

  local function count_a(a)
    local c = 0
    for i = 1, 200 do
      if a[i] == SENTINEL_TAB then c = c + 1 end
    end
    return c
  end
  for iter = 1, 60 do
    assert(count_a(arr_vals) == 120, "P2.4 ALOAD+EQ(KGC) mismatch")
  end

  -- 3c. ULOAD + EQ(KGC) (mutable upvalue toggled across GC)
  local up_ref = SENTINEL_TAB
  local function check_up(n)
    local c = 0
    for i = 1, n do
      if up_ref == SENTINEL_TAB then c = c + 1 end
    end
    return c
  end
  for iter = 1, 20 do
    assert(check_up(100) == 100)
  end
  up_ref = OTHER_TAB
  assert(check_up(100) == 0, "P2.4 ULOAD mismatch after change to OTHER_TAB")
  up_ref = 42
  assert(check_up(100) == 0, "P2.4 ULOAD mismatch after change to number")
  up_ref = nil
  assert(check_up(100) == 0, "P2.4 ULOAD mismatch after change to nil")
  collectgarbage("collect")
  up_ref = SENTINEL_TAB
  assert(check_up(100) == 100, "P2.4 ULOAD mismatch after restore + GC")
end

-- ============================================================================
-- 4. R29A-P1: Zero-Guard Per-Site SJMtSiteCache v2 (35 subclasses + all invalidations)
-- ============================================================================
do
  local Base = {}
  Base.__index = Base
  function Base:InheritedOnly() return 9000 end

  local NCLS = 35
  local classes = {}
  local insts = {}
  for c = 1, NCLS do
    local MT = setmetatable({}, Base)
    MT.__index = MT
    local cid = c
    MT.tag_val = cid * 10
    function MT:Compute(x) return cid * 100 + x end
    classes[c] = MT
    insts[c] = setmetatable({ id = cid }, MT)
  end

  -- 4a. 35-subclass polymorphic dispatch (triggers SJMtSiteCache on HREF(mt, KSTR))
  local function poly_sum(list, reps)
    local s = 0
    for r = 1, reps do
      for i = 1, #list do
        local o = list[i]
        s = s + o.tag_val + o:Compute(1)
      end
    end
    return s
  end

  local expected_one = 0
  for c = 1, NCLS do expected_one = expected_one + c * 10 + (c * 100 + 1) end

  for iter = 1, 30 do
    assert(poly_sum(insts, 10) == expected_one * 10, "P1 35-subclass poly_sum mismatch")
  end

  -- 4b. Invalidation vector 1: JIT HSTORE mutation on MT
  local function mutate_mt_jit(mt, new_tag)
    for i = 1, 100 do
      mt.tag_val = new_tag
    end
  end
  mutate_mt_jit(classes[7], 7777)
  local exp2 = expected_one - 70 + 7777
  assert(poly_sum(insts, 10) == exp2 * 10, "P1 JIT HSTORE invalidation failed")
  classes[7].tag_val = 70

  -- 4c. Invalidation vector 2: Tier-0 BC_TSETS mutation on MT (via pcall/loadstring)
  local mut_t0 = loadstring("return function(mt, v) mt.tag_val = v end")()
  pcall(mut_t0, classes[13], 1313)
  assert(poly_sum(insts, 10) == (expected_one - 130 + 1313) * 10,
    "P1 Tier-0 BC_TSETS invalidation failed")
  classes[13].tag_val = 130

  -- 4d. Invalidation vector 3: MT key overwrite (function) & delete (nil)
  classes[5].Compute = function(self, x) return 55555 + x end
  assert(poly_sum(insts, 5) == (expected_one - 501 + 55556) * 5,
    "P1 MT method overwrite invalidation failed")
  classes[5].Compute = function(self, x) return 5 * 100 + x end

  -- Delete tag_val on class 9 (and inherit from Base)
  Base.tag_val = 9999
  classes[9].tag_val = nil
  assert(poly_sum(insts, 5) == (expected_one - 90 + 9999) * 5,
    "P1 MT key delete invalidation failed")
  classes[9].tag_val = 90
  Base.tag_val = nil

  -- 4e. Invalidation vector 4: rawset on MT
  rawset(classes[21], "tag_val", 2121)
  assert(poly_sum(insts, 5) == (expected_one - 210 + 2121) * 5,
    "P1 rawset invalidation failed")
  rawset(classes[21], "tag_val", 210)

  -- 4f. Invalidation vector 5: Late new key insert via vm_newref_str_fast / lj_tab_newkey
  local function read_late(list)
    local s = 0
    for r = 1, 20 do
      for i = 1, #list do
        local v = list[i].r29_late_mt_key
        if v then s = s + v end
      end
    end
    return s
  end
  for iter = 1, 20 do assert(read_late(insts) == 0) end
  classes[17].r29_late_mt_key = 4321
  assert(read_late(insts) == 20 * 4321, "P1 late MT key insert invalidation failed")
  classes[17].r29_late_mt_key = nil
  assert(read_late(insts) == 0, "P1 late MT key delete invalidation failed")

  -- 4g. Invalidation vector 6: table.clear(mt)
  if type(tclear) == "function" then
    local clr_mts = {}
    local clr_insts = {}
    for i = 1, 20 do
      local mt = {}
      mt.__index = mt
      mt.k = i * 5
      clr_mts[i] = mt
      clr_insts[i] = setmetatable({}, mt)
    end
    local function sum_clr(list)
      local s = 0
      for r = 1, 20 do
        for i = 1, #list do
          local v = list[i].k
          if v then s = s + v end
        end
      end
      return s
    end
    local exp_clr = 20 * (20 * 21 / 2) * 5
    for iter = 1, 20 do assert(sum_clr(clr_insts) == exp_clr) end
    tclear(clr_mts[10])
    assert(sum_clr(clr_insts) == exp_clr - 20 * 50, "P1 table.clear(mt) invalidation failed")
  end

  -- 4h. Invalidation vector 7: Weak-value metatable (__mode = "v") MUST NOT serve dead entries
  do
    local wm_insts = {}
    local keep_refs = {}
    for i = 1, 20 do
      local mt = setmetatable({}, { __mode = "v" })
      mt.__index = mt
      local payload = { n = i }
      mt.weak_payload = payload
      if i ~= 12 then keep_refs[i] = payload end
      wm_insts[i] = setmetatable({}, mt)
    end
    local function sum_weak(list)
      local s = 0
      for r = 1, 30 do
        for i = 1, #list do
          local p = list[i].weak_payload
          if p then s = s + p.n end
        end
      end
      return s
    end
    -- Before GC: all 20 alive (well, 12 might collect only on GC; warm first while holding 12)
    local hold12 = wm_insts[12].weak_payload
    for iter = 1, 20 do assert(sum_weak(wm_insts) == 30 * 210) end
    hold12 = nil
    collectgarbage("collect")
    collectgarbage("collect")
    assert(sum_weak(wm_insts) == 30 * (210 - 12), "P1 weak-value MT served collected value!")
    assert(keep_refs[1].n == 1)
  end

  -- 4i. Invalidation vector 8: MT freed + ABA pointer reuse across GC
  do
    local function make_batch(base_val)
      local list = {}
      for i = 1, 25 do
        local mt = {}
        mt.__index = mt
        mt.aba_v = base_val + i
        list[i] = setmetatable({}, mt)
      end
      return list
    end
    local function read_aba(list)
      local s = 0
      for r = 1, 20 do
        for i = 1, #list do s = s + list[i].aba_v end
      end
      return s
    end
    local b1 = make_batch(100)
    for iter = 1, 20 do assert(read_aba(b1) == 20 * (25 * 100 + 325)) end
    b1 = nil
    collectgarbage("collect")
    collectgarbage("collect")
    local b2 = make_batch(5000)
    for iter = 1, 20 do
      assert(read_aba(b2) == 20 * (25 * 5000 + 325), "P1 ABA freed MT reuse failed!")
    end
  end

  -- 4j. Invalidation vector 9: Tier-1.5 Method JIT write to EVER_MT
  do
    local function mjit_mutate(mt, v)
      -- pcall forces Tier-1.5 rather than Tier-2 trace recording
      local ok = pcall(function() end)
      if ok then mt.tag_val = v end
    end
    for i = 1, 80 do mjit_mutate(classes[3], 3333) end
    assert(poly_sum(insts, 5) == (expected_one - 30 + 3333) * 5,
      "P1 Tier-1.5 MT write invalidation failed")
    mjit_mutate(classes[3], 30)
  end
end

-- ============================================================================
-- 5. R29A-P3: Pure-ASM Tier-0 Fast Paths (TGETS_Z, TSETS_Z, TNEW, TDUP) & P4.4
-- ============================================================================
do
  -- Force Tier-0 execution inside pcall-wrapped closures (never trace-compiled)
  local BaseT0 = {}
  BaseT0.__index = BaseT0
  function BaseT0:BaseOnly() return 700 end

  local SubT0 = setmetatable({}, BaseT0)
  SubT0.__index = SubT0
  function SubT0:SubHit() return 300 end
  SubT0.nil_key = nil

  local FnIdxMT = {
    __index = function(t, k) return "fn_" .. tostring(k) end
  }

  local NewIdxLog = {}
  local NewIdxMT = {
    __newindex = function(t, k, v) NewIdxLog[k] = v end
  }

  local function tier0_exercise(iter)
    -- pcall barrier keeps this function in Tier-0 / Tier-1.5
    local ok = pcall(function() return iter end)
    assert(ok)

    -- P3.1: BC_TGETS_Z bloom miss -> SELFIDX hit, base chain hit, nil fallback, fn __index
    local o = setmetatable({ own = iter }, SubT0)
    assert(o.own == iter)
    assert(o:SubHit() == 300)
    assert(o:BaseOnly() == 700)
    assert(o.totally_absent == nil)
    assert(o.nil_key == nil)

    local fobj = setmetatable({ own = 1 }, FnIdxMT)
    assert(fobj.own == 1)
    assert(fobj.missing_key == "fn_missing_key")

    -- P3.2: BC_TSETS_Z -> vm_newref_str_fast (empty -> rehash -> black barrier -> __newindex)
    local t = {}
    t.k1 = iter
    t.k2 = iter + 1
    t.k3 = iter + 2
    t.k4 = iter + 3
    t.k5 = iter + 4
    t.k6 = iter + 5
    t.k7 = iter + 6
    t.k8 = iter + 7
    t.k9 = iter + 8
    assert(t.k1 == iter and t.k5 == iter + 4 and t.k9 == iter + 8)

    -- __newindex MUST NOT be bypassed by vm_newref_str_fast!
    local ni = setmetatable({}, NewIdxMT)
    ni.intercepted = iter * 2
    assert(rawget(ni, "intercepted") == nil, "P3.2 bypassed __newindex!")
    assert(NewIdxLog.intercepted == iter * 2, "P3.2 __newindex not invoked!")

    -- P3.3 + P4.4: BC_TNEW small arrays 0..4 (unrolled nil init!), 5..8, colocated hashes 1..6, mixed
    local e0 = {}
    assert(next(e0) == nil)
    local a1 = { iter }
    assert(a1[1] == iter and a1[2] == nil)
    local a2 = { nil, iter + 1 }
    assert(a2[1] == nil and a2[2] == iter + 1 and a2[3] == nil)
    local a3 = { nil, nil, iter + 2 }
    assert(a3[1] == nil and a3[2] == nil and a3[3] == iter + 2 and a3[4] == nil)
    local a4 = { nil, nil, nil, iter + 3 }
    assert(a4[1] == nil and a4[2] == nil and a4[3] == nil and a4[4] == iter + 3 and a4[5] == nil)
    local a5 = { nil, nil, nil, nil, iter + 4 }
    assert(a5[1] == nil and a5[4] == nil and a5[5] == iter + 4)

    -- Colocated hash TNEW (hbits 1..6 -> 2, 4, 8, 16, 32, 64 slots)
    local h1 = { a = iter }
    local h2 = { a = iter, b = 2, c = 3 }
    local h3 = { a = iter, b = 2, c = 3, d = 4, e = 5 }
    local h4 = { k1=iter,k2=2,k3=3,k4=4,k5=5,k6=6,k7=7,k8=8,k9=9 }
    assert(h1.a == iter and h2.c == 3 and h3.e == 5 and h4.k1 == iter and h4.k9 == 9)

    -- Mixed array + hash TNEW (must fall back cleanly to C)
    local mx = { iter, iter + 1, x = 10, y = 20 }
    assert(mx[1] == iter and mx[2] == iter + 1 and mx.x == 10 and mx.y == 20)

    -- BC_TDUP constant tables: small array (0..4), colocated hash (1..6), large/mixed
    local da0 = { 10 }
    local da2 = { 10, 20 }
    local da4 = { 10, 20, 30, 40 }
    local da5 = { 10, 20, 30, 40, 50 }
    local dh1 = { x = 1, y = 2 }
    local dh3 = { a = 1, b = 2, c = 3, d = 4, e = 5 }
    local dmx = { 1, 2, a = 10, b = 20 }
    da4[2] = iter
    dh3.c = iter
    assert(da0[1] == 10 and da2[2] == 20 and da4[2] == iter and da4[4] == 40 and da5[5] == 50)
    assert(dh1.y == 2 and dh3.c == iter and dh3.e == 5 and dmx[1] == 1 and dmx.b == 20)
  end

  for i = 1, 250 do
    tier0_exercise(i)
  end

  -- P3.2 GC write barrier stress: insert young tables into old tables via BC_TSETS_Z
  local old_tabs = {}
  for i = 1, 100 do old_tabs[i] = { seed = i } end
  collectgarbage("collect")
  collectgarbage("collect")
  -- old_tabs[i] are now old/black; insert fresh string keys holding young tables
  for i = 1, 100 do
    local ok = pcall(function()
      local t = old_tabs[i]
      t.young_child_a = { v = i * 7 }
      t.young_child_b = { v = i * 13 }
    end)
    assert(ok)
  end
  collectgarbage("step", 10)
  collectgarbage("collect")
  for i = 1, 100 do
    assert(old_tabs[i].young_child_a.v == i * 7, "P3.2 GC barrier lost young_child_a")
    assert(old_tabs[i].young_child_b.v == i * 13, "P3.2 GC barrier lost young_child_b")
  end
end

print("R29_VM_OPT_OK")
