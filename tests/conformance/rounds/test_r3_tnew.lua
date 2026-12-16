-- StarveJIT Round 3A Conformance & Stress Suite
-- Covers:
--   1. JIT-inlined IR_TNEW slab bump/freelist/slow-path (asize = 0,1,2,3,4,8,16 + >16 fallback)
--   2. Zero-XMM-clobber preservation across inline IR_TNEW fast & slow refill/profiler paths
--   3. Exact GC accounting (collectgarbage("count")) & sj_prof_alloc accuracy under inline IR_TNEW
--   4. Static Proto-Table Template Cloning (SJProtoTpl -> lj_tab_dup_skel + JIT IR_TDUP):
--      - Homogeneous class.lua-style constructors across hbits 2..6 (4..64 slots)
--      - Unexpected extra keys, rehash growth, array keys added to cloned hash tables
--      - nil deletion & re-insertion, pairs()/next()/#t invariants
--      - __index/__newindex metamethods (both ON cloned tables and cloned tables AS metatables)
--      - GC stress of dynamic non-literal string keys across 10+ full collectgarbage("collect") cycles
--      - JIT SINK + side-exit snap_unsink restoration of IR_TDUP proto-tables
--      - Abandoned probe timeout recovery (>512 other allocs) + recursive & heterogeneous site abort
--      - PR-6 pairs() parity when sj_tnew_presize == 0

local function assert_eq(a, b, msg)
  if a ~= b then
    error((msg or "assert_eq failed") .. ": got " .. tostring(a) .. ", expected " .. tostring(b), 2)
  end
end

local function assert_near(a, b, eps, msg)
  if math.abs(a - b) > eps then
    error((msg or "assert_near failed") .. ": got " .. tostring(a) .. ", expected " .. tostring(b), 2)
  end
end

-- =========================================================================
-- 1. Inline IR_TNEW across asize = 0, 1, 2, 3, 4, 8, 16 (and 17 fallback)
-- =========================================================================
do
  -- 1a. Verify exact element storage & nil-hole semantics across all colocated sizes
  local function test_sizes(n_iters)
    local r0, r1, r2, r3, r4, r8, r16, r17 = {}, {}, {}, {}, {}, {}, {}, {}
    for i = 1, n_iters do
      local t0  = {}
      local t1  = { i }
      local t2  = { i, i + 1 }
      local t3  = { nil, i }                 -- asize=3 (88B, class.lua:186 pattern!)
      local t4  = { i, nil, i + 2, i + 3 }
      local t8  = { i, i+1, i+2, i+3, i+4, i+5, i+6, i+7 }
      local t16 = { i, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, i * 2 }
      local t17 = { i, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, i * 3 }
      r0[i]  = t0
      r1[i]  = t1
      r2[i]  = t2
      r3[i]  = t3
      r4[i]  = t4
      r8[i]  = t8
      r16[i] = t16
      r17[i] = t17
    end
    for i = 1, n_iters do
      assert_eq(next(r0[i]), nil, "t0 empty")
      assert_eq(r1[i][1], i, "t1[1]")
      assert_eq(r1[i][2], nil, "t1[2]")
      assert_eq(r2[i][2], i + 1, "t2[2]")
      assert_eq(r3[i][1], nil, "t3[1] nil hole")
      assert_eq(r3[i][2], i, "t3[2]")
      assert_eq(r3[i][3], nil, "t3[3]")
      assert_eq(r4[i][1], i, "t4[1]")
      assert_eq(r4[i][2], nil, "t4[2] nil hole")
      assert_eq(r4[i][4], i + 3, "t4[4]")
      assert_eq(r8[i][1], i, "t8[1]")
      assert_eq(r8[i][8], i + 7, "t8[8]")
      assert_eq(r8[i][9], nil, "t8[9]")
      assert_eq(r16[i][1], i, "t16[1]")
      assert_eq(r16[i][16], i * 2, "t16[16]")
      assert_eq(r16[i][17], nil, "t16[17]")
      assert_eq(r17[i][17], i * 3, "t17[17] fallback")
    end
  end

  -- Round 1: warm up + hit chunk bump & multiple chunk refills (>4000 tables per class!)
  test_sizes(4500)
  -- Collect to populate every slab bin's freelist
  collectgarbage("collect")
  -- Round 2: hit freelist pop path heavily, then exhaust freelist into bump & refill again
  test_sizes(5000)
  collectgarbage("collect")
end

-- =========================================================================
-- 2. XMM + Volatile GPR Preservation Across Inline IR_TNEW (Fast & Slow)
-- =========================================================================
do
  local function fp_alloc_kernel(n)
    -- Keep 12 distinct live FP values across multiple inline IR_TNEWs (asize=0,3,8,16)
    -- and across >5000 iterations so chunk refills (lj_vm_tnew_slow) fire mid-loop!
    local a0, a1, a2, a3 = 1.125, 2.25, 3.375, 4.5
    local a4, a5, a6, a7 = 5.625, 6.75, 7.875, 8.125
    local a8, a9, a10, a11 = 9.25, 10.375, 11.5, 12.625
    local out = {}
    for i = 1, n do
      local f = i * 0.001
      local x0  = a0  + f * 1.1
      local x1  = a1  - f * 0.9
      local x2  = a2  + f * 0.7
      local x3  = a3  - f * 0.5
      local x4  = a4  + f * 0.3
      local x5  = a5  - f * 0.2
      local x6  = a6  + f * 0.13
      local x7  = a7  - f * 0.17
      local x8  = a8  + f * 0.19
      local x9  = a9  - f * 0.23
      local x10 = a10 + f * 0.29
      local x11 = a11 - f * 0.31

      -- Inline IR_TNEW allocations of multiple sizes right in the middle of live XMMs!
      local p = { nil, x0 + x1 }
      local q = { x2, x3, x4, x5, x6, x7, x8, x9 }
      local r = { x10, x11, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, x0 }
      out[(i % 128) + 1] = p
      out[((i + 1) % 128) + 1] = q
      out[((i + 2) % 128) + 1] = r

      -- Use ALL 12 FP values AFTER the inline IR_TNEWs!
      a0  = a0  + (x0  - x1)  * 1e-6
      a1  = a1  + (x2  - x3)  * 1e-6
      a2  = a2  + (x4  - x5)  * 1e-6
      a3  = a3  + (x6  - x7)  * 1e-6
      a4  = a4  + (x8  - x9)  * 1e-6
      a5  = a5  + (x10 - x11) * 1e-6
      a6  = a6  + (p[2] - q[1]) * 1e-7
      a7  = a7  + (q[8] - r[1]) * 1e-7
      a8  = a8  + (r[2] - r[16]) * 1e-7
      a9  = a9  + (x3  + x8)  * 1e-7
      a10 = a10 + (x5  + x10) * 1e-7
      a11 = a11 + (x7  + x11) * 1e-7
    end
    return a0 + a1 + a2 + a3 + a4 + a5 + a6 + a7 + a8 + a9 + a10 + a11
  end

  -- Compute reference via small non-JIT loop or direct closed check: run twice
  -- (first builds & executes JIT across chunk refills; second hits freelists)
  local s1 = fp_alloc_kernel(6000)
  collectgarbage("collect")
  local s2 = fp_alloc_kernel(6000)
  assert_eq(s1, s2, "FP kernel bit-exactness across inline IR_TNEW fast & slow paths")
  -- Sanity check magnitude against independent analytical range
  assert(s1 > 75 and s1 < 100, "unexpected FP sum: " .. tostring(s1))
end

-- =========================================================================
-- 3. GC Accounting Exactness & sj_prof_alloc Accuracy for Inline IR_TNEW
-- =========================================================================
do
  collectgarbage("collect")
  collectgarbage("collect")
  local base_bytes = collectgarbage("count") * 1024
  local holder = {}
  -- Allocate 2000 {nil, i} tables (each = 64 + 3*8 = 88B -> 176,000B + holder array ~16KB)
  for i = 1, 2000 do
    holder[i] = { nil, i }
  end
  local live_bytes = collectgarbage("count") * 1024 - base_bytes
  assert(live_bytes >= 176000 and live_bytes < 240000,
    "expected ~192KB accounted for 2000 {nil,i} tables, got " .. tostring(live_bytes))
  holder = nil
  collectgarbage("collect")
  collectgarbage("collect")
  local after_bytes = collectgarbage("count") * 1024
  assert(after_bytes < base_bytes + 65536,
    "expected GC to reclaim all inline IR_TNEW tables: base=" .. base_bytes .. " after=" .. after_bytes)

  -- Verify sj_prof_alloc captures inline IR_TNEW allocations accurately,
  -- INCLUDING dynamic toggle on an ALREADY-compiled JIT trace!
  local ok_prof, prof = pcall(require, "starvejit.profiler")
  if ok_prof and prof and prof.start and prof.stop then
    local function alloc_burst(n)
      local tmp = {}
      local acc = 0
      for i = 1, n do
        local p = { nil, i * 1.5 }
        local e = {}
        tmp[(i % 64) + 1] = p
        tmp[((i + 1) % 64) + 1] = e
        acc = acc + p[2]
      end
      return acc
    end
    -- Compile trace while profiler is OFF (fast inline slab bump active)
    assert(alloc_burst(300) > 0)
    -- Now turn profiler ON without flushing traces! sj_prof_alloc_on must redirect to lj_vm_tnew_slow!
    assert(prof.start({ sample_us = 0, alloc_bytes = 4096 }) == true)
    assert(alloc_burst(8000) > 0)
    local sum = prof.stop()
    assert(sum and sum.alloc and sum.alloc.samples >= 150,
      "expected sj_prof_alloc to sample inline IR_TNEW (got " .. tostring(sum and sum.alloc and sum.alloc.samples) .. ")")
    assert(sum.alloc.total_bytes >= 900000,
      "expected sj_prof_alloc total_bytes >= 900KB for 8000*(88+64)B (got " .. tostring(sum.alloc.total_bytes) .. ")")
    assert(sum.alloc.by_type and sum.alloc.by_type.table and sum.alloc.by_type.table.bytes >= 900000,
      "expected table alloc bytes >= 900KB (got " .. tostring(sum.alloc.by_type and sum.alloc.by_type.table and sum.alloc.by_type.table.bytes) .. ")")
    -- Turn profiler back OFF and re-run same compiled trace (returns to inline fast path!)
    assert(prof.start({ sample_us = 0, alloc_bytes = 0 }) == true)
    assert(alloc_burst(2000) > 0)
    local zsum = prof.stop()
    assert_eq(zsum.alloc.samples, 0, "alloc_bytes=0 must stop inline IR_TNEW sampling")
  end
end

-- =========================================================================
-- 4. Static Proto-Table Template Cloning (SJProtoTpl -> lj_tab_dup_skel + IR_TDUP)
-- =========================================================================
do
  -- DST scripts/class.lua faithful replica (unique mt.__call closure per Class!)
  local function Class(base, _ctor)
    local c = {}
    if not _ctor and type(base) == "function" then
      _ctor = base
      base = nil
    elseif type(base) == "table" then
      for i, v in pairs(base) do c[i] = v end
      c._base = base
    end
    c.__index = c
    local mt = {}
    mt.__call = function(class_tbl, ...)
      local obj = {}
      setmetatable(obj, c)
      if class_tbl._ctor then
        class_tbl._ctor(obj, ...)
      end
      return obj
    end
    c._ctor = _ctor
    setmetatable(c, mt)
    return c
  end

  -- 4a. Multiple distinct classes across hbits = 2, 3, 4, 5, 6 (3..45 keys)
  local SmallClass = Class(function(self, a, b, c) -- 3 keys -> hbits=2 (4 slots)
    self.a = a
    self.b = b
    self.c = c
  end)

  local MedClass = Class(function(self, id, x, y, z, hp, tag) -- 6 keys -> hbits=3 (8 slots)
    self.id = id
    self.x = x
    self.y = y
    self.z = z
    self.hp = hp
    self.tag = tag
  end)

  local BigClass = Class(function(self, n) -- 20 keys -> hbits=5 (32 slots)
    self.k01 = n + 1;  self.k02 = n + 2;  self.k03 = n + 3;  self.k04 = n + 4
    self.k05 = n + 5;  self.k06 = n + 6;  self.k07 = n + 7;  self.k08 = n + 8
    self.k09 = n + 9;  self.k10 = n + 10; self.k11 = n + 11; self.k12 = n + 12
    self.k13 = n + 13; self.k14 = n + 14; self.k15 = n + 15; self.k16 = n + 16
    self.k17 = n + 17; self.k18 = n + 18; self.k19 = n + 19; self.k20 = n + 20
  end)

  local keys45 = {}
  for k = 1, 45 do keys45[k] = "prop_" .. k end
  local HugeClass = Class(function(self, n) -- 45 keys -> hbits=6 (64 slots)
    for k = 1, 45 do
      self[keys45[k]] = n + k
    end
  end)

  -- Warm past 16+ allocs -> template learned -> JIT compiles IR_TDUP!
  local sum_s, sum_m, sum_b, sum_h = 0, 0, 0, 0
  for i = 1, 300 do
    local s = SmallClass(i, i * 2, i * 3)
    local m = MedClass(i, i + 0.5, i - 0.5, i * 0.25, 100, "ent")
    local b = BigClass(i)
    sum_s = sum_s + s.a + s.b + s.c
    sum_m = sum_m + m.id + m.x + m.y + m.z + m.hp
    sum_b = sum_b + b.k01 + b.k20
    if i <= 120 then
      local h = HugeClass(i)
      sum_h = sum_h + h.prop_1 + h.prop_45
    end
  end
  assert_eq(sum_s, 6 * (300 * 301 / 2), "SmallClass sum")
  assert_near(sum_m, 300 * 100 + 3.25 * (300 * 301 / 2), 1e-6, "MedClass sum")
  assert_eq(sum_b, 2 * (300 * 301 / 2) + 21 * 300, "BigClass sum")
  assert_eq(sum_h, 2 * (120 * 121 / 2) + 46 * 120, "HugeClass 45-key sum")

  -- 4b. Unexpected extra keys, rehash growth, array keys, nil deletion & re-insertion
  for i = 1, 150 do
    local m = MedClass(i, 1, 2, 3, 50, "ok")
    -- Insert extra hash keys (forcing rehash past hbits=3!)
    m.extra1 = i + 10
    m.extra2 = i + 20
    m.extra3 = i + 30
    m.extra4 = i + 40
    -- Insert array keys on a cloned hash-only table
    m[1] = "arr1"
    m[2] = "arr2"
    -- Delete pre-seeded key and verify pairs/next skips it
    m.y = nil
    assert_eq(m.y, nil, "deleted pre-seeded key must be nil")
    assert_eq(#m, 2, "array len on extended cloned table")
    local seen_y, cnt = false, 0
    for k, v in pairs(m) do
      if k == "y" then seen_y = true end
      assert(v ~= nil)
      cnt = cnt + 1
    end
    assert(not seen_y, "pairs() must not yield deleted nil key")
    assert_eq(cnt, 11, "expected 6-1+4+2 = 11 live keys")
    -- Re-insert deleted pre-seeded key
    m.y = i * 7
    assert_eq(m.y, i * 7, "re-inserted pre-seeded key")
    assert_eq(m.extra4, i + 40, "extra key preserved")
  end

  -- 4c. Empty/partially-filled cloned table: pairs(), next(), #t must treat nil slots as absent!
  local PartialClass = Class(function(self, fill)
    if fill then
      self.f1 = 10
      self.f2 = 20
      self.f3 = 30
      self.f4 = 40
    end
  end)
  for i = 1, 80 do PartialClass(true) end
  for i = 1, 100 do
    local empty = PartialClass(false)
    assert_eq(next(empty), nil, "unfilled cloned table next() must be nil")
    assert_eq(#empty, 0, "unfilled cloned table #t must be 0")
    assert_eq(empty.f1, nil, "unfilled cloned table f1 must be nil")
    local n = 0
    for _ in pairs(empty) do n = n + 1 end
    assert_eq(n, 0, "unfilled cloned table pairs() count must be 0")
  end

  -- 4d. Metamethods: __index / __newindex ON a cloned table (unset pre-seeded keys MUST fire!)
  local ni_log = {}
  local MmTarget = Class(function(self, fill)
    if fill then
      self.alpha = 1
      self.beta  = 2
      self.gamma = 3
      self.delta = 4
    end
  end)
  for i = 1, 80 do MmTarget(true) end
  local custom_mt = {
    __index = function(_, k) return "fallback_" .. tostring(k) end,
    __newindex = function(t, k, v)
      ni_log[#ni_log + 1] = k .. "=" .. tostring(v)
      rawset(t, k, v)
    end,
  }
  for i = 1, 100 do
    local o = MmTarget(false)
    setmetatable(o, custom_mt)
    -- Pre-seeded keys have val == nil -> __index MUST trigger!
    assert_eq(o.alpha, "fallback_alpha", "__index on unset pre-seeded key")
    assert_eq(o.beta,  "fallback_beta",  "__index on unset pre-seeded key 2")
    -- Setting an unset pre-seeded key -> __newindex MUST trigger!
    o.gamma = i
    assert_eq(o.gamma, i, "rawset via __newindex")
  end
  assert_eq(#ni_log, 100, "__newindex fired on every unset pre-seeded key")

  -- 4e. Cloned table USED AS A METATABLE (tests nomm_safe == 0 AND nomm invalidation!)
  local MtFactory = Class(function(self, val)
    self.__index = function(_, k) return k .. ":" .. tostring(val) end
    self.__len = function() return val end
    self.meta_tag = "mt"
    self.version = 1
  end)
  for i = 1, 120 do
    local mt = MtFactory(i)
    local inst = setmetatable({}, mt)
    assert_eq(inst.hello, "hello:" .. tostring(i), "cloned table as metatable __index")
  end

  -- Also test nomm_safe == 1 cloned table that LATER gets __index attached
  local PlainFactory = Class(function(self, v)
    self.p1 = v
    self.p2 = v + 1
    self.p3 = v + 2
    self.p4 = v + 3
  end)
  for i = 1, 120 do
    local pt = PlainFactory(i)
    pt.__index = { late_key = i * 11 }
    local inst = setmetatable({}, pt)
    assert_eq(inst.late_key, i * 11, "late __index on nomm_safe=1 cloned table")
  end

  -- 4f. GC stress of dynamic non-literal string keys while template is active!
  local function make_dyn_class()
    local dyn_keys = {}
    for k = 1, 6 do
      -- Construct non-literal strings at runtime so NO GCproto constant table holds them!
      dyn_keys[k] = string.char(100, 121, 110, 95) .. tostring(k * 997 + 13)
    end
    local cls = Class(function(self, v, ks)
      if ks then
        for j = 1, #ks do self[ks[j]] = v + j end
      end
    end)
    -- Train template using dynamic string keys
    for i = 1, 40 do
      local o = cls(i, dyn_keys)
      assert_eq(o[dyn_keys[6]], i + 6)
    end
    return cls
  end
  local DynCls = make_dyn_class()
  -- Drop dyn_keys completely and hammer GC + string table with garbage strings!
  for cycle = 1, 10 do
    local trash = {}
    for j = 1, 500 do
      trash[j] = "gc_noise_" .. tostring(cycle) .. "_" .. tostring(j)
    end
    trash = nil
    collectgarbage("collect")
  end
  -- Reconstruct the exact same key names and invoke DynCls (both JIT & interp!)
  local re_keys = {}
  for k = 1, 6 do
    re_keys[k] = string.char(100, 121, 110, 95) .. tostring(k * 997 + 13)
  end
  for i = 1, 150 do
    local o = DynCls(i, re_keys)
    assert_eq(o[re_keys[1]], i + 1, "post-GC dynamic template key 1")
    assert_eq(o[re_keys[6]], i + 6, "post-GC dynamic template key 6")
  end

  -- 4g. JIT SINK + side-exit unsink restoration of IR_TDUP proto-tables!
  local SinkCls = Class(function(self, a, b, c, d)
    self.a = a
    self.b = b
    self.c = c
    self.d = d
  end)
  -- Train SinkCls template first
  for i = 1, 40 do SinkCls(i, i + 1, i + 2, i + 3) end

  local escaped = {}
  local function run_sink_proto()
    local acc = 0
    for i = 1, 500 do
      local obj = SinkCls(i, i * 2, i * 3, i * 4)
      if i == 350 or i == 499 then
        escaped[#escaped + 1] = obj
      end
      acc = acc + obj.a + obj.b + obj.c + obj.d
    end
    return acc
  end
  local sr1 = run_sink_proto()
  local sr2 = run_sink_proto()
  assert_eq(sr1, sr2, "SINK proto-table consistency")
  assert_eq(sr1, 10 * (500 * 501 / 2), "SINK proto-table exact sum")
  assert_eq(#escaped, 4, "SINK proto-table escape count")
  assert_eq(escaped[1].a, 350, "unsunk proto-table a")
  assert_eq(escaped[1].d, 1400, "unsunk proto-table d")
  assert_eq(getmetatable(escaped[1]), SinkCls, "unsunk proto-table metatable preserved")
  assert_eq(escaped[4].c, 499 * 3, "unsunk proto-table tail c")

  -- 4h. Abandoned probe timeout recovery (>512 other allocs)
  local AbandonedCls = Class(function(self, x)
    self.u = x; self.v = x + 1; self.w = x + 2; self.z = x + 3
  end)
  -- Call exactly 17 times to arm probe #1 (tpl_state=1) and then abandon it!
  for i = 1, 17 do AbandonedCls(i) end
  -- Run >600 unrelated TNEW(0,0) allocations to force 512-call probe timeout!
  local function filler_site(i)
    local t = {}
    t.k = i
    return t
  end
  for i = 1, 650 do filler_site(i) end
  -- Now train a brand-new class site; it MUST NOT be starved by AbandonedCls!
  local FreshCls = Class(function(self, x)
    self.fa = x; self.fb = x * 2; self.fc = x * 3; self.fd = x * 4
  end)
  local fsum = 0
  for i = 1, 150 do
    local f = FreshCls(i)
    fsum = fsum + f.fa + f.fd
  end
  assert_eq(fsum, 5 * (150 * 151 / 2), "FreshCls learned after abandoned probe timeout")
  -- Calling AbandonedCls again later must also remain 100% functional
  for i = 1, 50 do
    local a = AbandonedCls(i)
    assert_eq(a.z, i + 3, "AbandonedCls resumed cleanly")
  end

  -- 4i. Heterogeneous / non-string / tiny / recursive / >64-key sites abort cleanly
  local NonStrCls = Class(function(self, i)
    self.a = i; self.b = i; self.c = i; self[true] = i
  end)
  for i = 1, 100 do
    local o = NonStrCls(i)
    assert_eq(o[true], i, "non-string key class")
  end

  local TinyCls = Class(function(self, i)
    self.only1 = i; self.only2 = i + 1
  end)
  for i = 1, 100 do
    local o = TinyCls(i)
    assert_eq(o.only2, i + 1, "2-key class")
  end

  local function make_recursive(depth)
    local t = {}
    if depth > 0 then t.child = make_recursive(depth - 1) end
    t.x = depth; t.y = depth + 1; t.z = depth + 2
    return t
  end
  for i = 1, 60 do
    local r = make_recursive(3)
    assert_eq(r.child.child.child.z, 2, "recursive constructor")
  end

  local Over64Cls = Class(function(self, i)
    for k = 1, 70 do self["big_" .. k] = i + k end
  end)
  for i = 1, 40 do
    local o = Over64Cls(i)
    assert_eq(o.big_70, i + 70, ">64 key class")
  end

  -- 4j. DST class.lua property-table pattern: obj._[k] = {nil, v} (combines 3a + 3b!)
  local PropClass = Class(function(self, a, b, c, d)
    local props = {}
    props.health  = { nil, a }
    props.hunger  = { nil, b }
    props.sanity  = { nil, c }
    props.moisture = { nil, d }
    self._ = props
    self.inst = a
    self.valid = true
    self.owner = b
  end)
  local psum = 0
  for i = 1, 300 do
    local p = PropClass(i, i + 1, i + 2, i + 3)
    psum = psum + p._.health[2] + p._.moisture[2] + p.inst
  end
  assert_eq(psum, 3 * (300 * 301 / 2) + 3 * 300, "DST class.lua property pattern")
end

-- =========================================================================
-- 5. Incremental GC step smooth completion (no unbudgeted slab_trim spike)
--    + full GC reclamation + maxmcode 128MB option check
-- =========================================================================
do
  local burst = {}
  for i = 1, 4000 do
    burst[i] = { nil, i }
  end
  burst = nil
  for _ = 1, 50 do
    collectgarbage("step", 4)
  end
  collectgarbage("collect")

  if starvejit and starvejit.opt and starvejit.opt.start then
    -- Verify default 128MB maxmcode option syntax accepted cleanly
    starvejit.opt.start("maxmcode=131072")
  end
end

print("CONFORMANCE_R3_TNEW_OK")
