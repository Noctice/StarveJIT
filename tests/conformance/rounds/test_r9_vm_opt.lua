-- Round 9 Track 9A VM/JIT Conformance & Regression Tests:
--   1. Shared DynASM slab TNEW stubs (hbits=0 asize=0..16, hbits=1..6 asize=0, XMM preservation, GC, profiler)
--   2. Shared DynASM slab TDUP stubs ({nil, v}, hash templates w/ sentinels & collisions, XMM preservation, GC)
--   3. Shared DynASM IR_NEWREF const-str fast/slow path (empty, collision, rehash, black-table barrier, nomm)
--   4. Negative tab.nomm guard in lj_record_mm_lookup (dynamic __index/__newindex addition/removal)
--   5. hmask == 0 heterogeneous IR_HREF (alternating empty & populated tables, const/dynamic/num/bool/nil keys)
--   6. string.find / string.match "[^X]*$" & "[^X]+$" SWAR fast-path (all alignments, NUL, init, plain, magic)
--   7. string.lower / string.upper zero-alloc SWAR fast-path (already-case, mixed, NUL, 0x80..0xff, number)

local function assert_eq(a, b, msg)
  if a ~= b then
    error((msg or "assert_eq failed") .. ": got " .. tostring(a) .. ", expected " .. tostring(b), 2)
  end
end

-- =========================================================================
-- 1. Shared DynASM Slab TNEW (hbits=0..6, asize=0..32, XMM, GC, Profiler)
-- =========================================================================
do
  -- 1a. Array-only TNEW across sizes 0..32 (covers slab 0..16 and fallback >16)
  local function make_arr_tnews(n)
    local acc = 0
    local x1, x2, x3, x4, x5, x6, x7, x8 = 1.25, 2.5, 3.75, 4.125, 5.5, 6.25, 7.75, 8.5
    local keep = {}
    for i = 1, n do
      local t0 = {}
      local t2 = { i, i + 1 }
      local t4 = { i, i + 1, i + 2, i + 3 }
      local t8 = { i, 2, 3, 4, 5, 6, 7, 8 }
      local t16 = { i, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16 }
      local t20 = { i, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20 }
      x1 = x1 + 0.001
      x2 = x2 + 0.002
      x3 = x3 + 0.003
      x4 = x4 + 0.004
      x5 = x5 + 0.005
      x6 = x6 + 0.006
      x7 = x7 + 0.007
      x8 = x8 + 0.008
      local idx = (i % 32) + 1
      keep[idx] = t4
      acc = acc + (t0[1] == nil and 1 or 0) + t2[1] + t4[4] + t8[8] + t16[16] + t20[20]
    end
    return acc, x1 + x2 + x3 + x4 + x5 + x6 + x7 + x8, #keep
  end

  local a1, fp1, k1 = make_arr_tnews(400)
  local a2, fp2, k2 = make_arr_tnews(400)
  assert_eq(a1, a2, "TNEW arr deterministic acc")
  assert(math.abs(fp1 - fp2) < 1e-9, "TNEW arr XMM preservation")
  assert_eq(k1, 32, "TNEW arr keep len")
  assert_eq(k2, 32, "TNEW arr keep len 2")

  -- 1b. Hash-only TNEW (dynamic keys force BC_TNEW(0, hbits) for hbits = 1..5!)
  local keys = {}
  for i = 1, 32 do keys[i] = "hk_" .. i end
  local function make_hash_tnews(n)
    local acc = 0
    local f1, f2, f3, f4, f5, f6 = 10.5, 20.25, 30.125, 40.5, 50.75, 60.25
    local k1, k2, k3, k4, k5, k6, k7, k8 = keys[1], keys[2], keys[3], keys[4], keys[5], keys[6], keys[7], keys[8]
    local k9, k10, k11, k12 = keys[9], keys[10], keys[11], keys[12]
    local ring = {}
    for i = 1, n do
      local h1 = { [k1] = i }                                         -- hbits=1 (2 nodes)
      local h2 = { [k1] = i, [k2] = i + 1, [k3] = i + 2 }            -- hbits=2 (4 nodes)
      local h3 = { [k1] = i, [k2] = 2, [k3] = 3, [k4] = 4, [k5] = 5 } -- hbits=3 (8 nodes)
      local h4 = { [k1] = i, [k2] = 2, [k3] = 3, [k4] = 4, [k5] = 5,
                   [k6] = 6, [k7] = 7, [k8] = 8, [k9] = 9, [k10] = 10,
                   [k11] = 11, [k12] = 12 }                           -- hbits=4 (16 nodes)
      f1 = f1 + 0.125; f2 = f2 + 0.25; f3 = f3 + 0.5
      f4 = f4 + 0.125; f5 = f5 + 0.25; f6 = f6 + 0.5
      ring[(i % 16) + 1] = h3
      acc = acc + h1[k1] + h2[k3] + h3[k5] + h4[k12]
    end
    return acc, f1 + f2 + f3 + f4 + f5 + f6
  end

  local ha1, hfp1 = make_hash_tnews(500)
  local ha2, hfp2 = make_hash_tnews(500)
  assert_eq(ha1, ha2, "TNEW hash deterministic acc")
  assert(math.abs(hfp1 - hfp2) < 1e-9, "TNEW hash XMM preservation")

  -- 1c. GC accounting & inline profiler countdown sampling for both arr + hash TNEW
  collectgarbage("collect")
  collectgarbage("collect")
  local base_kb = collectgarbage("count")
  local hold = {}
  local ka, kb, kc = "pk_a", "pk_b", "pk_c"
  for i = 1, 1500 do
    hold[i] = { [ka] = i, [kb] = i + 1, [kc] = i + 2 } -- 64B + 4*24B = 160B each
  end
  local delta_bytes = (collectgarbage("count") - base_kb) * 1024
  assert(delta_bytes >= 200000 and delta_bytes < 400000,
    "expected ~240KB for 1500 hbits=2 tables, got " .. tostring(delta_bytes))
  hold = nil
  collectgarbage("collect")
  collectgarbage("collect")
  assert(collectgarbage("count") < base_kb + 64, "GC must reclaim hash TNEW tables")

  local ok_prof, prof = pcall(require, "starvejit.profiler")
  if ok_prof and prof and prof.start and prof.stop then
    local function burst_tnew(n)
      local acc = 0
      local ring = {}
      for i = 1, n do
        local a = { nil, i * 1.5 }
        local h = { [ka] = i, [kb] = i * 2, [kc] = i * 3 }
        ring[(i % 32) + 1] = a
        ring[((i + 1) % 32) + 1] = h
        acc = acc + a[2] + h[ka]
      end
      return acc
    end
    assert(burst_tnew(300) > 0) -- compile traces with profiler OFF
    assert(prof.start({ sample_us = 0, alloc_bytes = 4096 }) == true)
    assert(burst_tnew(5000) > 0) -- run compiled traces with inline countdown sampling!
    local sum = prof.stop()
    assert(sum and sum.alloc and sum.alloc.samples >= 200,
      "expected >=200 alloc samples from inline countdown, got " .. tostring(sum and sum.alloc and sum.alloc.samples))
    assert(sum.alloc.total_bytes >= 1100000,
      "expected >=1.1MB sampled bytes, got " .. tostring(sum.alloc.total_bytes))
    -- Toggle OFF and verify zero samples on same traces
    assert(prof.start({ sample_us = 0, alloc_bytes = 0 }) == true)
    assert(burst_tnew(1000) > 0)
    local zsum = prof.stop()
    assert_eq(zsum.alloc.samples, 0, "alloc_bytes=0 must yield 0 samples")
  end
end

-- =========================================================================
-- 2. Shared DynASM Slab TDUP ({nil, v}, hash templates, collisions, sentinels)
-- =========================================================================
do
  -- 2a. Array-only TDUP ({ nil, v } from class.lua:186, plus constant arrays)
  local function dup_arr_loop(n)
    local acc = 0
    local x1, x2, x3, x4, x5, x6 = 1.1, 2.2, 3.3, 4.4, 5.5, 6.6
    local last
    for i = 1, n do
      local t1 = { nil, i }
      local t2 = { 10, 20, 30, 40 }
      local t3 = { true, false, "hello", 3.5 }
      t2[1] = i
      x1 = x1 + 0.5; x2 = x2 + 0.25; x3 = x3 + 0.125
      x4 = x4 + 0.5; x5 = x5 + 0.25; x6 = x6 + 0.125
      acc = acc + (t1[1] == nil and 1 or 0) + t1[2] + t2[1] + t2[4] + (t3[1] and 1 or 0) + t3[4]
      last = t1
    end
    return acc, x1 + x2 + x3 + x4 + x5 + x6, last
  end

  local da1, df1, dl1 = dup_arr_loop(500)
  local da2, df2, dl2 = dup_arr_loop(500)
  assert_eq(da1, da2, "TDUP arr acc")
  assert(math.abs(df1 - df2) < 1e-9, "TDUP arr XMM preservation")
  assert(dl1 ~= dl2 and dl1[2] == 500 and dl2[2] == 500, "TDUP arr distinct tables")
  dl1[2] = 999
  assert_eq(dl2[2], 500, "TDUP arr mutation isolation")

  -- 2b. Hash-only TDUP with BOTH constant values and runtime values (tvistab nil sentinels!)
  --     AND 12+ keys to guarantee hash collision chains (next pointer relocation!).
  local function dup_hash_loop(n)
    local acc = 0
    local clones = {}
    local fp = 1.5
    for i = 1, n do
      -- Small template (hmask=3, runtime values -> tvistab sentinels replaced by nil!)
      local small = { x = i, y = i * 2, tag = "pt" }
      -- Collision-heavy template (16 keys -> hmask=15 or 31, guaranteed next chains!)
      local big = {
        k01 = 1, k02 = 2, k03 = 3, k04 = 4,
        k05 = 5, k06 = 6, k07 = 7, k08 = 8,
        k09 = 9, k10 = 10, k11 = 11, k12 = 12,
        k13 = i, k14 = i + 1, k15 = "str", k16 = true,
      }
      -- Mixed array + hash template (falls back cleanly to lj_tab_dup)
      local mixed = { 100, 200, a = i, b = 300 }
      fp = fp + 0.25
      if i <= 20 then
        clones[i] = big
      end
      acc = acc + small.x + small.y + big.k01 + big.k07 + big.k13 + big.k14 + mixed[1] + mixed.a + mixed.b
    end
    -- Verify clone isolation and collision-chain integrity across all 20 saved clones!
    clones[1].k01 = -999
    clones[1].k13 = -888
    for j = 2, 20 do
      assert_eq(clones[j].k01, 1, "TDUP hash clone isolation k01")
      assert_eq(clones[j].k05, 5, "TDUP hash clone integrity k05")
      assert_eq(clones[j].k12, 12, "TDUP hash clone integrity k12")
      assert_eq(clones[j].k13, j, "TDUP hash clone integrity k13")
      assert_eq(clones[j].k14, j + 1, "TDUP hash clone integrity k14")
      assert_eq(clones[j].k15, "str", "TDUP hash clone integrity k15")
      assert_eq(clones[j].k16, true, "TDUP hash clone integrity k16")
      assert_eq(clones[j].nonexistent, nil, "TDUP hash missing key is nil")
    end
    -- Verify template with nil-sentinel key NOT overwritten stays nil!
    local check_nil
    for i = 1, 100 do
      local cond = (i % 2 == 0)
      local t = { a = 1, b = cond and 2 or nil }
      if not cond then
        assert_eq(t.b, nil, "TDUP tvistab sentinel must become nil!")
      else
        assert_eq(t.b, 2, "TDUP non-nil runtime value")
      end
      check_nil = t
    end
    return acc, fp, check_nil.a
  end

  local ha1, hf1, hc1 = dup_hash_loop(400)
  local ha2, hf2, hc2 = dup_hash_loop(400)
  assert_eq(ha1, ha2, "TDUP hash acc")
  assert(math.abs(hf1 - hf2) < 1e-9, "TDUP hash XMM preservation")
  assert_eq(hc1, 1); assert_eq(hc2, 1)

  -- GC stress on TDUP
  collectgarbage("collect")
  collectgarbage("collect")
  local ok_prof, prof = pcall(require, "starvejit.profiler")
  if ok_prof and prof and prof.start and prof.stop then
    assert(prof.start({ sample_us = 0, alloc_bytes = 4096 }) == true)
    assert(dup_arr_loop(3000) > 0)
    assert(dup_hash_loop(1000) > 0)
    local sum = prof.stop()
    assert(sum and sum.alloc and sum.alloc.samples >= 100,
      "TDUP slab profiler sampling expected >=100 samples, got " .. tostring(sum and sum.alloc and sum.alloc.samples))
  end
end

-- =========================================================================
-- 3. Shared DynASM IR_NEWREF Const-String Fast/Slow Path
-- =========================================================================
do
  -- 3a. Fresh tables: hmask==0 -> slab rehash -> fast empty slots -> collisions -> >64 rehash
  local function populate_many_keys(t, i)
    t.a01 = i;     t.a02 = i + 1; t.a03 = i + 2; t.a04 = i + 3
    t.a05 = i + 4; t.a06 = i + 5; t.a07 = i + 6; t.a08 = i + 7
    t.a09 = i + 8; t.a10 = i + 9; t.a11 = i + 10; t.a12 = i + 11
    return t.a01 + t.a06 + t.a12
  end

  local sum = 0
  local f1, f2, f3, f4 = 1.5, 2.5, 3.5, 4.5
  for i = 1, 500 do
    local t = {}
    f1 = f1 + 0.1; f2 = f2 + 0.2; f3 = f3 + 0.3; f4 = f4 + 0.4
    sum = sum + populate_many_keys(t, i)
  end
  assert(sum > 0, "NEWREF populate sum")
  assert(f1 > 50 and f4 > 200, "NEWREF XMM preservation")

  -- 3b. Grow a single table past >64 hash nodes using const string keys (tests >64 side-exit fallback)
  local big_src = { "return function(t, v)\n" }
  for k = 1, 80 do
    big_src[#big_src + 1] = string.format("  t.bigkey_%03d = v + %d\n", k, k)
  end
  big_src[#big_src + 1] = "  return t.bigkey_001 + t.bigkey_040 + t.bigkey_080\nend\n"
  local fill_big = assert(loadstring(table.concat(big_src)))()
  for i = 1, 120 do
    local t = {}
    local r = fill_big(t, i)
    assert_eq(r, (i + 1) + (i + 40) + (i + 80), "NEWREF >64 keys growth")
    assert_eq(t.bigkey_065, i + 65, "NEWREF key 65")
    assert_eq(t.bigkey_080, i + 80, "NEWREF key 80")
  end

  -- 3c. Black-table write barrier test!
  --     Allocate tables, age them via full GC so they are OLD/BLACK, then insert
  --     freshly allocated young strings as keys/values via JIT IR_NEWREF!
  local old_tabs = {}
  for i = 1, 200 do
    old_tabs[i] = { seed = i }
  end
  collectgarbage("collect")
  collectgarbage("collect")
  -- Now old_tabs[i] are old/black! Insert new keys in JIT loop, then force GC!
  for i = 1, 200 do
    local t = old_tabs[i]
    local val = "young_val_" .. tostring(i * 17)
    t.brand_new_key_alpha = val
    t.brand_new_key_beta = { i, val }
  end
  collectgarbage("collect")
  collectgarbage("collect")
  for i = 1, 200 do
    local t = old_tabs[i]
    local expected = "young_val_" .. tostring(i * 17)
    assert_eq(t.brand_new_key_alpha, expected, "black-table NEWREF string value survived GC")
    assert_eq(t.brand_new_key_beta[1], i, "black-table NEWREF table[1] survived GC")
    assert_eq(t.brand_new_key_beta[2], expected, "black-table NEWREF table[2] survived GC")
  end

  -- 3d. nomm invalidation when inserting "__index" via JIT IR_NEWREF!
  local mts = {}
  local objs = {}
  for i = 1, 200 do
    mts[i] = {}
    objs[i] = setmetatable({}, mts[i])
  end
  -- Warm up lookup missing key (caches nomm bit on mts[i])
  local nil_cnt = 0
  for i = 1, 200 do
    if objs[i].magic == nil then nil_cnt = nil_cnt + 1 end
  end
  assert_eq(nil_cnt, 200, "initial missing key")
  -- Insert __index via JIT IR_NEWREF on mts[i]
  local fallback = { magic = 777 }
  for i = 1, 200 do
    mts[i].__index = fallback
  end
  -- Verify __index takes effect immediately!
  local found_sum = 0
  for i = 1, 200 do
    found_sum = found_sum + objs[i].magic
  end
  assert_eq(found_sum, 200 * 777, "NEWREF __index must invalidate nomm cache")
end

-- =========================================================================
-- 4. Negative tab.nomm Guard in lj_record_mm_lookup
-- =========================================================================
do
  -- 4a. Polymorphic metatables with NO __index -> dynamically add __index!
  local classes = {}
  local instances = {}
  for c = 1, 8 do
    local mt = { cname = "C" .. c }
    classes[c] = mt
  end
  for i = 1, 400 do
    local c = ((i - 1) % 8) + 1
    instances[i] = setmetatable({ val = i }, classes[c])
  end

  local function read_missing(arr)
    local s = 0
    for i = 1, #arr do
      local v = arr[i].extra
      if v then s = s + v else s = s + 1 end
    end
    return s
  end

  -- Compile JIT trace with negative tab.nomm guard (no __index on any class)
  assert_eq(read_missing(instances), 400, "nomm guard: no __index pass 1")
  assert_eq(read_missing(instances), 400, "nomm guard: no __index pass 2")

  -- Now dynamically add __index to class #3 ONLY!
  classes[3].__index = { extra = 100 }
  -- 50 instances belong to class #3 (50 * 100 + 350 * 1 = 5350)
  assert_eq(read_missing(instances), 50 * 100 + 350, "nomm guard MUST invalidate when __index added!")

  -- Add function __index to class #5 via rawset!
  rawset(classes[5], "__index", function(t, k) return k == "extra" and 200 or nil end)
  assert_eq(read_missing(instances), 50 * 100 + 50 * 200 + 300,
    "nomm guard MUST invalidate when __index added via rawset!")

  -- Remove __index from class #3 again
  classes[3].__index = nil
  assert_eq(read_missing(instances), 50 * 200 + 350,
    "nomm guard works after removing __index")

  -- 4b. Negative __newindex guard: class with __index = mt, NO __newindex -> dynamically add __newindex!
  local wclasses = {}
  local winsts = {}
  for c = 1, 6 do
    local mt = {}
    mt.__index = mt
    wclasses[c] = mt
  end
  for i = 1, 300 do
    winsts[i] = setmetatable({}, wclasses[((i - 1) % 6) + 1])
  end

  local function write_field(arr, v)
    for i = 1, #arr do
      arr[i].dyn_f = v
    end
  end

  write_field(winsts, 11)
  write_field(winsts, 22)
  assert_eq(winsts[1].dyn_f, 22)
  assert_eq(winsts[2].dyn_f, 22)

  -- Clear dyn_f on class #2 instances and add __newindex trap to wclasses[2]!
  local trapped = 0
  for i = 1, 300 do
    if ((i - 1) % 6) + 1 == 2 then
      rawset(winsts[i], "dyn_f", nil)
    end
  end
  wclasses[2].__newindex = function(t, k, v)
    trapped = trapped + 1
    rawset(t, k, v * 10)
  end
  write_field(winsts, 33)
  assert_eq(trapped, 50, "negative __newindex guard MUST fire when __newindex added dynamically!")
  assert_eq(winsts[2].dyn_f, 330, "__newindex wrote transformed value")
  assert_eq(winsts[1].dyn_f, 33, "other classes unaffected")
end

-- =========================================================================
-- 5. hmask == 0 Heterogeneous IR_HREF (Empty <-> Populated Alternation)
-- =========================================================================
do
  local tabs = {}
  for i = 1, 400 do
    if i % 2 == 1 then
      tabs[i] = {} -- hmask == 0!
    elseif i % 4 == 0 then
      tabs[i] = { ev = i, other = 1 } -- hmask == 1
    else
      tabs[i] = { a = 1, b = 2, c = 3, ev = i * 2 } -- hmask == 3
    end
  end

  -- 5a. Constant string key, empty-first alternation
  local function lookup_const(arr)
    local s = 0
    for i = 1, #arr do
      local v = arr[i].ev
      if v then s = s + v end
    end
    return s
  end
  local expected_const = 0
  for i = 1, 400 do
    if i % 4 == 0 then expected_const = expected_const + i
    elseif i % 2 == 0 then expected_const = expected_const + i * 2 end
  end
  for r = 1, 5 do
    assert_eq(lookup_const(tabs), expected_const, "hetero hmask==0 const key iter " .. r)
  end

  -- 5b. Dynamic string key (stategraph.lua self.events[ev] / self.tags[tag] pattern!)
  local dyn_keys = { "ev", "missing", "a", "other" }
  local function lookup_dyn(arr, ks)
    local s = 0
    for i = 1, #arr do
      local k = ks[((i - 1) % 4) + 1]
      local v = arr[i][k]
      if v then s = s + v end
    end
    return s
  end
  local exp_dyn = 0
  for i = 1, 400 do
    local k = dyn_keys[((i - 1) % 4) + 1]
    local v = rawget(tabs[i], k)
    if v then exp_dyn = exp_dyn + v end
  end
  for r = 1, 5 do
    assert_eq(lookup_dyn(tabs, dyn_keys), exp_dyn, "hetero hmask==0 dyn key iter " .. r)
  end

  -- 5c. Non-string keys (float, bool, nil) on alternating hmask==0 / hmask>0 tables
  local mix_tabs = {}
  for i = 1, 200 do
    if i % 2 == 1 then
      mix_tabs[i] = {}
    else
      mix_tabs[i] = { [1.5] = i, [true] = i + 1, [false] = i + 2 }
    end
  end
  local function lookup_mixed(arr, nk)
    local s = 0
    for i = 1, #arr do
      local t = arr[i]
      local a = t[1.5]
      local b = t[true]
      local c = t[false]
      local d = t[nk]
      if a then s = s + a end
      if b then s = s + b end
      if c then s = s + c end
      if d then s = s + 1000000 end
    end
    return s
  end
  local exp_mix = 0
  for i = 2, 200, 2 do exp_mix = exp_mix + i + (i + 1) + (i + 2) end
  for r = 1, 5 do
    assert_eq(lookup_mixed(mix_tabs, nil), exp_mix, "hetero hmask==0 num/bool/nil key iter " .. r)
  end
end

-- =========================================================================
-- 6. string.find / string.match "[^X]*$" & "[^X]+$" Fast-Path (SWAR + JIT)
-- =========================================================================
do
  local cases = {
    "",
    "wilson",
    "/",
    "//",
    "/wilson",
    "wilson/",
    "a/b/c",
    "scripts/prefabs/wilson.lua",
    "01234567/abcdef",
    "012345678/abcdef",
    "0123456789/abcdef",
    "0123456789abcdef/0123456789abcdef/tail_xyz",
    string.rep("a", 31) .. "/" .. string.rep("b", 17),
    string.rep("x", 64),
    "a\0/b\0c",
    "a/\0b",
    "\0/\0",
    "\0\0\0\0\0\0\0\0/\0\0\0",
    "pre\128\255/post\200\001",
    "/leading_only_long_tail_0123456789abcdef",
    "trailing_slash_long_0123456789abcdef/",
  }

  -- Reference pure-Lua oracle for "[^X]*$" and "[^X]+$"
  local function ref_find_notchar_end(s, ch, is_plus, init)
    local len = #s
    local st = init or 1
    if st < 0 then st = len + st + 1 end
    if st < 1 then st = 1 end
    if st > len + 1 then st = len + 1 end
    local last = nil
    for i = len, st, -1 do
      if string.byte(s, i) == ch then
        last = i
        break
      end
    end
    local pos = last and (last + 1) or st
    if is_plus and pos > len then
      return nil, nil
    end
    return pos, len
  end

  local ch = string.byte("/")
  -- Run enough iterations to JIT-compile every loop!
  for iter = 1, 100 do
    for _, s in ipairs(cases) do
      -- 2-arg "[^/]*$"
      local a, b = string.find(s, "[^/]*$")
      local ra, rb = ref_find_notchar_end(s, ch, false, 1)
      assert_eq(a, ra, "find [^/]*$ start on " .. string.format("%q", s))
      assert_eq(b, rb, "find [^/]*$ end on " .. string.format("%q", s))
      assert_eq(string.sub(s, a, b), string.match(s, "[^/]*$"), "match [^/]*$ on " .. string.format("%q", s))

      -- 2-arg "[^/]+$"
      local pa, pb = string.find(s, "[^/]+$")
      local rpa, rpb = ref_find_notchar_end(s, ch, true, 1)
      assert_eq(pa, rpa, "find [^/]+$ start on " .. string.format("%q", s))
      assert_eq(pb, rpb, "find [^/]+$ end on " .. string.format("%q", s))
      local pm = string.match(s, "[^/]+$")
      assert_eq(pm, rpa and string.sub(s, rpa, rpb) or nil, "match [^/]+$")

      -- 3-arg init (positive, negative, 0, > len)
      for _, init in ipairs({ -100, -5, -1, 0, 1, 2, 5, #s, #s + 1, #s + 10 }) do
        local ia, ib = string.find(s, "[^/]*$", init)
        local ria, rib = ref_find_notchar_end(s, ch, false, init)
        assert_eq(ia, ria, "find init=" .. init .. " on len=" .. #s)
        assert_eq(ib, rib, "find end init=" .. init .. " on len=" .. #s)

        local pia, pib = string.find(s, "[^/]+$", init)
        local rpia, rpib = ref_find_notchar_end(s, ch, true, init)
        assert_eq(pia, rpia, "find+ init=" .. init .. " on len=" .. #s)
        assert_eq(pib, rpib, "find+ end init=" .. init .. " on len=" .. #s)
      end
    end
  end

  -- Test EVERY possible slash position in a 24-byte string (exercises every byte lane of SWAR!)
  for pos = 1, 24 do
    local s = string.rep("a", pos - 1) .. "/" .. string.rep("b", 24 - pos)
    for iter = 1, 80 do
      local a, b = string.find(s, "[^/]*$")
      assert_eq(a, pos + 1, "SWAR lane pos=" .. pos)
      assert_eq(b, 24, "SWAR lane end pos=" .. pos)
    end
  end

  -- Test borrow-hazard bytes right next to separator ('/' = 47, adjacent byte = 46 '.' or 48 '0'!)
  local hazard_s = "\046\046\046\046\046\046\046\046/\046\048\046\048\046\048\046\048"
  for iter = 1, 80 do
    local a, b = string.find(hazard_s, "[^/]*$")
    assert_eq(a, 10, "SWAR borrow hazard start")
    assert_eq(b, 17, "SWAR borrow hazard end")
  end

  -- Plain=true MUST NOT match as pattern!
  for iter = 1, 80 do
    assert_eq(string.find("a/b/c", "[^/]*$", 1, true), nil, "plain=true must not pattern match")
    local pa, pb = string.find("xx[^/]*$yy", "[^/]*$", 1, true)
    assert_eq(pa, 3, "plain=true literal match start")
    assert_eq(pb, 8, "plain=true literal match end")
  end

  -- Magic/special patterns MUST fall back to standard matcher accurately!
  for iter = 1, 80 do
    local a, b = string.find("abc123", "[^%a]*$")
    assert_eq(a, 4); assert_eq(b, 6)
    local c, d = string.find("abc123", "[^a-z]*$")
    assert_eq(c, 4); assert_eq(d, 6)
    local e, f = string.find("a]bc", "[^]]*$")
    assert_eq(e, 3); assert_eq(f, 4)
    local g, h, cap = string.find("a/b/cd", "([^/]*)$")
    assert_eq(g, 5); assert_eq(h, 6); assert_eq(cap, "cd")
    local m1, m2 = string.find("a-b-c", "[^-]*$")
    assert_eq(m1, 5); assert_eq(m2, 5)
  end
end

-- =========================================================================
-- 7. string.lower / string.upper Zero-Alloc SWAR Fast-Path
-- =========================================================================
do
  local function ref_lower(s)
    local out = {}
    for i = 1, #s do
      local c = string.byte(s, i)
      if c >= 65 and c <= 90 then c = c + 32 end
      out[i] = string.char(c)
    end
    return table.concat(out)
  end
  local function ref_upper(s)
    local out = {}
    for i = 1, #s do
      local c = string.byte(s, i)
      if c >= 97 and c <= 122 then c = c - 32 end
      out[i] = string.char(c)
    end
    return table.concat(out)
  end

  local strs = {
    "",
    "a",
    "A",
    "locomotor",
    "LOCOMOTOR",
    "LoCoMoToR",
    "scripts/components/locomotor.lua",
    "scripts/components/LocoMotor.lua",
    "01234567A",
    "0123456A",
    "0123456789abcdef_all_lower_long_string_test_0123456789",
    "0123456789abcdef_has_One_upper_at_end_0123456789Z",
    "@AZ[`az{\0\1\127\128\193\218\225\250\255", -- boundary bytes around 'A'-1, 'Z'+1, 'a'-1, 'z'+1, high bytes!
    "low\0er\0case\128\255",
    "UPP\0ER\0CASE\128\255",
    string.rep("abcdef0123456789", 12),        -- 192B > 128B stack buf, already lower
    string.rep("abcdef0123456789", 12) .. "Q", -- 193B > 128B stack buf, upper at very end
  }

  for iter = 1, 100 do
    for _, s in ipairs(strs) do
      assert_eq(string.lower(s), ref_lower(s), "string.lower on len=" .. #s)
      assert_eq(string.upper(s), ref_upper(s), "string.upper on len=" .. #s)
    end
    -- Number coercion
    assert_eq(string.lower(12345), "12345", "string.lower number coercion")
    assert_eq(string.upper(67890), "67890", "string.upper number coercion")
  end

  -- Zero-allocation verification: calling string.lower on already-lowercase strings
  -- 20,000 times must allocate 0 bytes on GC heap!
  local low_s = "locomotor_component_prefab_name"
  local function lower_zero_alloc(s, n)
    local res
    for i = 1, n do
      res = string.lower(s)
    end
    return res
  end
  assert_eq(lower_zero_alloc(low_s, 300), low_s)
  collectgarbage("collect")
  collectgarbage("collect")
  local kb0 = collectgarbage("count")
  assert_eq(lower_zero_alloc(low_s, 20000), low_s)
  local kb1 = collectgarbage("count")
  assert(kb1 - kb0 < 4, "already-lowercase string.lower must allocate ~0 bytes, delta=" .. tostring((kb1 - kb0) * 1024))
end

print("CONFORMANCE_R9_VM_OPT_OK")
