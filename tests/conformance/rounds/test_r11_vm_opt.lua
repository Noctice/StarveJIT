-- Round 11 Track 11A VM/JIT Conformance & Regression Tests:
--   1. sj_str_bloom + sj_freetop_ofs inside 64B GCtab (negative/positive lookups,
--      insert/delete/rehash/clear, 100k keys, GC sweep, tdup/tnew/skel, newref collisions & Brent)
--   2. ipairs hmask == 0 fast termination (pure array, mixed array+hash, dynamic #t+1 hash add)
--   3. Up-returned side-trace loop-cut (retdepth > 0) determinism & correctness
--   4. Small-table pairs() inline unrolling at framedepth > 0 (Class.__call + dynamic props)
--   5. NEWREF alias disambiguation (aa_table), aa_escape cache & O(1) IR_CALLS barrier caches
--   6. RWX MCode slab compilation, side-trace patching & eviction stress

local function assert_eq(a, b, msg)
  if a ~= b then
    error((msg or "assert_eq failed") .. ": got " .. tostring(a) .. ", expected " .. tostring(b), 2)
  end
end

-- =========================================================================
-- 1. sj_str_bloom + sj_freetop_ofs (64B GCtab)
-- =========================================================================
do
  -- 1a. Polymorphic negative + positive string lookups via IR_HREF (heterogeneous shapes)
  local shapes = {
    {},                              -- hmask == 0 (empty)
    { 1, 2, 3 },                     -- array-only, hmask == 0
    { a = 1 },                       -- colo hash hbits=1
    { b = 2, c = 3, d = 4 },         -- colo hash hbits=2
    { e = 5, f = 6, g = 7, h = 8, i = 9 }, -- colo hash hbits=3
    { OnStop = function(x) return x + 10 end, children = { 1, 2 } },
    { k1=1,k2=2,k3=3,k4=4,k5=5,k6=6,k7=7,k8=8,k9=9,k10=10,k11=11,k12=12 }, -- sep hash hbits=4
  }
  -- Add a table with present-but-nil tombstone key
  local tomb = { OnStop = function(x) return x + 100 end, children = { 9 }, extra = 1 }
  tomb.OnStop = nil
  tomb.children = nil
  shapes[#shapes + 1] = tomb

  local function probe_nodes(list, iters)
    local hits_stop, hits_ch, sum = 0, 0, 0
    for r = 1, iters do
      for idx = 1, #list do
        local n = list[idx]
        local os = n.OnStop
        if os then
          hits_stop = hits_stop + 1
          sum = sum + os(r)
        end
        local ch = n.children
        if ch then
          hits_ch = hits_ch + #ch
        end
        if n.nonexistent_alpha then sum = sum + 1 end
        if n.nonexistent_beta then sum = sum + 2 end
        if n.nonexistent_gamma then sum = sum + 4 end
      end
    end
    return hits_stop, hits_ch, sum
  end

  local hs1, hc1, s1 = probe_nodes(shapes, 200)
  assert_eq(hs1, 200, "bloom hits_stop")
  assert_eq(hc1, 400, "bloom hits_ch")
  assert_eq(s1, 200 * 10 + (200 * 201) / 2, "bloom sum")

  -- Dynamically add keys to previously empty / negative tables and re-probe!
  shapes[1].OnStop = function(x) return x + 3 end
  shapes[2].children = { 7, 8, 9 }
  shapes[3].nonexistent_beta = true
  local hs2, hc2, s2 = probe_nodes(shapes, 100)
  assert_eq(hs2, 200, "bloom post-insert hits_stop")
  assert_eq(hc2, 500, "bloom post-insert hits_ch")
  assert_eq(s2, 100 * 13 + 2 * (100 * 101) / 2 + 200, "bloom post-insert sum")

  -- 1b. Insert, delete, re-insert, rehash, GC sweep with TNEW/TDUP/newref collisions
  local function make_tdup_small(i)
    local t = { x = i, y = i * 2 }
    if i % 3 == 0 then t.z = i * 3 end
    if i % 5 == 0 then t.w = i * 4; t.x = nil end
    return t
  end
  local function make_tdup_big(i)
    local t = {
      a=i, b=i+1, c=i+2, d=i+3, e=i+4, f=i+5, g=i+6, h=i+7,
      k=i+8, m=i+9, n=i+10, p=i+11
    }
    if i % 4 == 0 then t.extra_key = i * 7 end
    return t
  end
  local acc = 0
  for i = 1, 500 do
    local t1 = make_tdup_small(i)
    local t2 = make_tdup_big(i)
    acc = acc + (t1.x or 0) + t1.y + (t1.z or 0) + (t1.w or 0)
    acc = acc + t2.a + t2.p + (t2.extra_key or 0)
    assert(t1.missing == nil and t2.missing == nil, "bloom false positive leaked value")
    if i % 50 == 0 then collectgarbage("step", 2) end
  end
  assert(acc > 0, "tdup bloom acc")

  -- 1c. Collision + Brent + black-table barrier + sj_freetop_ofs stress in JIT newref
  local function build_many_keys(n)
    local t = {}
    for i = 1, n do
      t["k_" .. i] = i
      t.fixed_a = i
      t.fixed_b = i + 1
      t.fixed_c = i + 2
      t.fixed_d = i + 3
      t.fixed_e = i + 4
      t.fixed_f = i + 5
      t.fixed_g = i + 6
      t.fixed_h = i + 7
    end
    return t
  end
  local big = build_many_keys(400)
  for i = 1, 400 do
    assert_eq(big["k_" .. i], i, "big key " .. i)
  end
  assert_eq(big.fixed_h, 407, "big fixed_h")
  -- Trigger GC to turn `big` black, then insert more keys via JIT newref_str_fast/slow
  collectgarbage("collect")
  for i = 1, 200 do
    big["post_gc_" .. i] = i * 3
    if i % 2 == 0 then
      big["k_" .. i] = nil
    end
  end
  for i = 1, 200 do
    assert_eq(big["post_gc_" .. i], i * 3, "post_gc key " .. i)
  end
  for i = 1, 200 do
    if i % 2 == 0 then
      assert_eq(big["k_" .. i], nil, "deleted key " .. i)
    else
      assert_eq(big["k_" .. i], i, "surviving key " .. i)
    end
  end

  -- 1d. 100,000 keys insert -> verify -> half delete -> rehash -> verify
  local huge = {}
  local N = 100000
  for i = 1, N do
    huge["s" .. i] = i
  end
  for i = 1, N, 97 do
    assert_eq(huge["s" .. i], i, "100k check " .. i)
    assert_eq(huge["nope" .. i], nil, "100k miss " .. i)
  end
  for i = 2, N, 2 do
    huge["s" .. i] = nil
  end
  -- Force rehash with new inserts
  for i = 1, 1000 do
    huge["rehash_" .. i] = -i
  end
  for i = 1, N, 99 do
    if i % 2 == 0 then
      assert_eq(huge["s" .. i], nil, "100k post-rehash del " .. i)
    else
      assert_eq(huge["s" .. i], i, "100k post-rehash live " .. i)
    end
  end
  for i = 1, 1000 do
    assert_eq(huge["rehash_" .. i], -i, "100k rehash key " .. i)
  end
  huge = nil
  collectgarbage("collect")
end

-- =========================================================================
-- 2. ipairs hmask == 0 Fast Termination (Pure, Mixed, Dynamic #t+1 Hash Key)
-- =========================================================================
do
  local function sum_ipairs(t)
    local s, c = 0, 0
    for i, v in ipairs(t) do
      s = s + i * v
      c = c + 1
    end
    return s, c
  end

  -- 2a. Warm up on pure arrays of various sizes (including power-of-2 boundaries where asize == #t+1)
  local pure_cases = {
    {},
    { 10 },
    { 10, 20 },
    { 10, 20, 30, 40 },
    { 1, 2, 3, 4, 5, 6, 7, 8 },
    { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16 },
  }
  for iter = 1, 300 do
    for idx = 1, #pure_cases do
      local t = pure_cases[idx]
      local s, c = sum_ipairs(t)
      assert_eq(c, #t, "pure ipairs count")
      if idx == 4 then assert_eq(s, 10 + 40 + 90 + 160, "pure ipairs sum4") end
    end
  end

  -- 2b. Adversarial: take a pure array at exact asize boundary ({10,20,30,40}),
  -- dynamically insert key 5 (and also test a mixed table with key 5 in hash part!)
  local dyn = { 10, 20, 30, 40 }
  for _ = 1, 150 do
    local s, c = sum_ipairs(dyn)
    assert_eq(c, 4, "dyn pre count")
    assert_eq(s, 300, "dyn pre sum")
  end
  -- Add a string key + integer key 5 (if 5 lands in hash or array, ipairs MUST see it!)
  dyn.tag = "mixed"
  dyn[5] = 50
  for _ = 1, 150 do
    local s, c = sum_ipairs(dyn)
    assert_eq(c, 5, "dyn post-add5 count")
    assert_eq(s, 550, "dyn post-add5 sum")
  end

  -- 2c. Explicitly force key #t+1 into the hash part (sparse keys > asize then fill gap)
  local tricky = { 1, 2, 3, 4 }
  -- Warm up ipairs on pure 4-element table
  for _ = 1, 150 do
    local s, c = sum_ipairs(tricky)
    assert_eq(c, 4, "tricky pre count")
    assert_eq(s, 30, "tricky pre sum")
  end
  -- Add non-contiguous key to allocate hash part, then add key 5 directly into hash part
  -- (asize stays 5 [0..4], key 5 goes to hash because 5/8 <= 0.5? Even if array grows, both are tested!)
  tricky[1000] = 99
  tricky[5] = 5
  local s, c = sum_ipairs(tricky)
  assert_eq(c, 5, "tricky post count")
  assert_eq(s, 55, "tricky post sum")
end

-- =========================================================================
-- 3. Up-Returned Side-Trace Loop-Cut (retdepth > 0)
-- =========================================================================
do
  -- Helper with a compiled inner loop that side-exits and up-returns (IR_RETF)
  -- into an uncompiled outer loop with substantial work.
  local function inner_helper(arr, limit, mode)
    local s = 0
    for i = 1, #arr do
      s = s + arr[i]
      if mode == 1 and i == limit then
        return s + 100
      end
    end
    return s
  end

  local arr = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10 }
  -- Warm up inner_helper with mode == 0 so its inner loop compiles as a root trace
  for _ = 1, 200 do
    assert_eq(inner_helper(arr, 5, 0), 55, "inner warmup")
  end

  -- Outer loop triggers side exit in inner_helper (mode == 1 -> IR_RETF) repeatedly
  local function outer_caller(n)
    local total = 0
    local state = { a = 1, b = 2, c = 3, d = 4 }
    for outer = 1, n do
      local v = inner_helper(arr, 4, (outer % 2 == 0) and 1 or 0)
      -- Heavy body to exceed 350 IR if unrolled into side trace
      for k = 1, 6 do
        state.a = (state.a + v + k) % 997
        state.b = (state.b + state.a * 3) % 991
        state.c = (state.c + state.b * 5) % 983
        state.d = (state.d + state.c * 7) % 977
      end
      total = total + v + state.a + state.b + state.c + state.d
    end
    return total
  end

  local o1 = outer_caller(120)
  local o2 = outer_caller(120)
  assert_eq(o1, o2, "retdepth>0 loop-cut determinism")
  assert(o1 > 0, "retdepth>0 positive result")
end

-- =========================================================================
-- 4. Small-Table pairs() Inline Unrolling at framedepth > 0 (Class.__call)
-- =========================================================================
do
  local function MakeClass(ctor, props)
    local c = {}
    c._ctor = ctor
    c.__index = function(t, k)
      local p = rawget(t, "_")[k]
      if p ~= nil then return p[1] end
      return rawget(c, k)
    end
    c.__newindex = function(t, k, v)
      local p = rawget(t, "_")[k]
      if p ~= nil then
        local old = p[1]
        p[1] = v
        p[2](t, v, old)
      else
        rawset(t, k, v)
      end
    end
    local mt = {}
    mt.__call = function(class_tbl, ...)
      local obj = {}
      obj._ = {}
      for k, v in pairs(props) do
        obj._[k] = { nil, v }
      end
      setmetatable(obj, class_tbl)
      if class_tbl._ctor then
        class_tbl._ctor(obj, ...)
      end
      return obj
    end
    setmetatable(c, mt)
    return c
  end

  local notify_count = 0
  local function on_change(self, newv, oldv)
    notify_count = notify_count + 1
  end

  -- 4a. Pre-warm mt.__call standalone so pairs(props) compiles as BC_JLOOP first!
  local props_small = {
    health = on_change,
    maxhealth = on_change,
    armor = on_change,
  }
  local CompA = MakeClass(function(self, inst, hp)
    self.inst = inst
    self.health = hp
    self.maxhealth = hp * 2
    self.armor = 5
    self.tag = "comp_a"
  end, props_small)

  for i = 1, 250 do
    local o = CompA(i, 100)
    assert_eq(o.health, 100, "prewarm health")
    assert_eq(o.maxhealth, 200, "prewarm maxhealth")
    assert_eq(o.armor, 5, "prewarm armor")
    assert_eq(o.tag, "comp_a", "prewarm tag")
  end

  -- 4b. Outer loop (framedepth > 0 inside mt.__call) hitting BC_JLOOP(ITERN) on small props!
  local function spawn_batch(cls, n)
    local sum = 0
    for i = 1, n do
      local o = cls(i, i + 10)
      sum = sum + o.health + o.maxhealth + o.armor
    end
    return sum
  end

  local expected_batch = 0
  for i = 1, 300 do
    expected_batch = expected_batch + (i + 10) + (i + 10) * 2 + 5
  end
  assert_eq(spawn_batch(CompA, 300), expected_batch, "small pairs inline unroll batch")

  -- 4c. Dynamic mutation of props AFTER trace compiled!
  -- Add 2 more props (3 -> 5)
  props_small.regen = on_change
  props_small.shield = on_change
  local o_more = CompA(999, 50)
  assert(o_more._.regen ~= nil and o_more._.shield ~= nil, "dynamic added props must appear")
  o_more.regen = 7
  assert_eq(o_more.regen, 7, "dynamic added prop value")
  assert_eq(spawn_batch(CompA, 100) > 0, true, "post-add batch ok")

  -- Delete 3 props (5 -> 2)
  props_small.regen = nil
  props_small.shield = nil
  props_small.armor = nil
  local o_less = CompA(1000, 60)
  assert(o_less._.regen == nil and o_less._.armor == nil, "dynamic removed props must vanish")
  assert_eq(o_less.health, 60, "remaining prop health")
  assert_eq(o_less.armor, 5, "removed prop becomes raw field")

  -- 4d. Empty props ({}) and large props (>12 entries -> fallback to BC_JLOOP)
  local CompEmpty = MakeClass(function(self, inst, v)
    self.inst = inst
    self.val = v
  end, {})
  local empty_sum = 0
  for i = 1, 250 do
    local o = CompEmpty(i, i * 2)
    empty_sum = empty_sum + o.val
  end
  assert_eq(empty_sum, 250 * 251, "empty props sum")

  local big_props = {}
  for k = 1, 20 do
    big_props["p" .. k] = on_change
  end
  local CompBig = MakeClass(function(self, inst)
    self.inst = inst
    self.p1 = 1
    self.p20 = 20
  end, big_props)
  local big_sum = 0
  for i = 1, 200 do
    local o = CompBig(i)
    assert(o._.p1 ~= nil and o._.p20 ~= nil, "big props populated")
    big_sum = big_sum + o.p1 + o.p20
  end
  assert_eq(big_sum, 200 * 21, "big props fallback sum")
end

-- =========================================================================
-- 5. NEWREF Alias Disambiguation (aa_table), aa_escape & O(1) IR_CALLS Caches
-- =========================================================================
do
  -- 5a. Consecutive field writes via __newindex using _G.rawget/_G.rawset on TNEW
  _G.__sj_r11_counter = 0
  local mt = {}
  mt.__newindex = function(self, k, v)
    local store = _G.rawget(self, "_")
    if store then
      _G.rawset(store, k, v)
    else
      _G.rawset(self, k, v)
    end
  end
  mt.__index = function(self, k)
    local store = _G.rawget(self, "_")
    return store and _G.rawget(store, k) or nil
  end

  local function build_obj(i)
    local obj = {}
    _G.rawset(obj, "_", {})
    setmetatable(obj, mt)
    obj.f1 = i
    obj.f2 = i + 1
    obj.f3 = i + 2
    obj.f4 = i + 3
    obj.f5 = i + 4
    obj.f6 = i + 5
    obj.f7 = i + 6
    obj.f8 = i + 7
    obj.f9 = i + 8
    obj.f10 = i + 9
    return obj.f1 + obj.f5 + obj.f10 + _G.__sj_r11_counter
  end

  local s = 0
  for i = 1, 250 do
    s = s + build_obj(i)
    if i == 150 then
      -- Adversarial: mutate _G mid-loop!
      _G.__sj_r11_counter = 100
    end
  end
  local exp = 0
  for i = 1, 250 do
    exp = exp + (3 * i + 13) + (i > 150 and 100 or 0)
  end
  assert_eq(s, exp, "aa_table _G mutation mid-loop")
  _G.__sj_r11_counter = nil

  -- 5b. Adversarial: fresh TNEW installed as metatable via setmetatable() inside trace!
  local function dynamic_fresh_mt(n)
    local acc = 0
    for i = 1, n do
      local obj = {}
      local fresh_mt = { __index = { val = i } }
      setmetatable(obj, fresh_mt)
      -- Mutate fresh_mt after setmetatable, then read through obj's metatable
      fresh_mt.extra = i * 2
      acc = acc + obj.val + getmetatable(obj).extra
    end
    return acc
  end
  assert_eq(dynamic_fresh_mt(200), 3 * (200 * 201) / 2, "fresh TNEW as metatable soundness")

  -- 5c. Adversarial: setmetatable(_G, ...) and setfenv() soundness
  local orig_g_mt = getmetatable(_G)
  local g_fallback_hits = 0
  local g_mt = {
    __index = function(_, k)
      if k == "__sj_r11_missing_global" then
        g_fallback_hits = g_fallback_hits + 1
        return 42
      end
      return nil
    end
  }
  local function read_global_loop(n)
    local acc = 0
    for i = 1, n do
      local tmp = { a = i, b = i + 1 }
      acc = acc + tmp.a + (__sj_r11_missing_global or 0)
    end
    return acc
  end
  local r_before = read_global_loop(120)
  assert_eq(r_before, (120 * 121) / 2, "before _G metatable")
  setmetatable(_G, g_mt)
  local r_after = read_global_loop(120)
  setmetatable(_G, orig_g_mt)
  assert_eq(r_after, (120 * 121) / 2 + 120 * 42, "after _G metatable")
  assert_eq(g_fallback_hits, 120, "_G metatable fallback count")

  -- setfenv test
  local env1 = { X = 10 }
  local env2 = { X = 77 }
  local function read_env_x()
    local tmp = { k = 1 }
    return X + tmp.k
  end
  setfenv(read_env_x, env1)
  local esum = 0
  for i = 1, 200 do
    if i == 101 then setfenv(read_env_x, env2) end
    esum = esum + read_env_x()
  end
  assert_eq(esum, 100 * 11 + 100 * 78, "setfenv mid-loop soundness")

  -- 5d. table.remove shift (sj_last_tab_shift_ref cache) + ALOAD/ASTORE aliasing
  local function test_remove_shift()
    local sum = 0
    for iter = 1, 200 do
      local arr = { 10, 20, 30, 40, 50 }
      local a1 = arr[2]          -- 20
      table.remove(arr, 1)       -- shifts: { 20, 30, 40, 50 }
      local a2 = arr[2]          -- MUST be 30, NOT forwarded 20!
      sum = sum + a1 + a2 + #arr
    end
    return sum
  end
  assert_eq(test_remove_shift(), 200 * (20 + 30 + 4), "table.remove shift alias barrier")

  -- 5e. Upvalue close barrier (sj_last_closeuv_ref / sj_last_uv_barrier_ref)
  local function test_uv_close()
    local fns = {}
    for i = 1, 200 do
      local x = i
      fns[i] = function() return x end
      x = x * 2
    end
    local s = 0
    for i = 1, 200 do
      s = s + fns[i]()
    end
    return s
  end
  assert_eq(test_uv_close(), 200 * 201, "upvalue close barrier")
end

-- =========================================================================
-- 6. RWX MCode Compilation & Patching Stress (Many Distinct Traces)
-- =========================================================================
do
  local sum = 0
  for k = 1, 120 do
    local fn = assert(loadstring(
      "local s = 0; for i = 1, 80 do " ..
      "if i % 3 == 0 then s = s + i * " .. k .. " else s = s + i end " ..
      "end; return s"
    ))
    sum = sum + fn()
  end
  assert(sum > 0, "rwx mcode stress sum")
end

print("CONFORMANCE_R11_VM_OPT_OK")
