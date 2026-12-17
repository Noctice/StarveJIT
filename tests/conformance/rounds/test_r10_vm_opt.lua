-- Round 10 Track 10A VM/JIT Conformance & Regression Tests:
--   1. Side-trace soft-cut (~850 IR) + zero retries on deterministic TRACEOV
--   2. Colocated GCtab + Node[1..3] (colo | 0x40, 112/160/256B) + mixed TNEW(asize, hbits)
--   3. Proto-template hbits growth (32 -> 64 after template freeze)
--   4. vm_newref_str_fast non-evicting hash-collision chain insert + Brent + deadkey + barrier
--   5. Non-exiting t[k] = nil delete (absent/present alternation, __newindex, nomm, NaN)
--   6. Non-exiting next(t) == nil (lj_tab_isempty) + dense-array recff_next + adversarial key checks
--   7. asm_href lea [DISPATCH+nilnode] & unified HLOAD(IRT_NIL) on absent + present-nil keys

local function assert_eq(a, b, msg)
  if a ~= b then
    error((msg or "assert_eq failed") .. ": got " .. tostring(a) .. ", expected " .. tostring(b), 2)
  end
end

-- =========================================================================
-- 1. Side-Trace Soft-Cut (~850 IR) + Zero Retries on Deterministic TRACEOV
-- =========================================================================
do
  -- 1a. Deep multi-call side branch exceeding 850 IR across call/return/loop boundaries
  local function heavy_leaf(t, x)
    local a = (t.a or 1) + x
    local b = (t.b or 2) + a * 0.5
    local c = (t.c or 3) + b * 0.25
    local d = (t.d or 4) + c * 0.125
    t.a = (a % 97) + 1
    t.b = (b % 89) + 1
    t.c = (c % 83) + 1
    t.d = (d % 79) + 1
    return a + b + c + d
  end

  local function mid_chain(t, x)
    local s = 0
    s = s + heavy_leaf(t, x + 1)
    s = s + heavy_leaf(t, x + 2)
    s = s + heavy_leaf(t, x + 3)
    s = s + heavy_leaf(t, x + 4)
    s = s + heavy_leaf(t, x + 5)
    s = s + heavy_leaf(t, x + 6)
    s = s + heavy_leaf(t, x + 7)
    s = s + heavy_leaf(t, x + 8)
    s = s + heavy_leaf(t, x + 9)
    s = s + heavy_leaf(t, x + 10)
    return s
  end

  local function outer_chain(t, x)
    local s = mid_chain(t, x)
    s = s + mid_chain(t, x + 11)
    s = s + mid_chain(t, x + 22)
    s = s + mid_chain(t, x + 33)
    s = s + mid_chain(t, x + 44)
    local acc = 0
    for k = 1, 4 do
      acc = acc + k * 0.5
    end
    return s + acc
  end

  local function run_softcut(n)
    local t = { a = 1, b = 2, c = 3, d = 4 }
    local total = 0
    for i = 1, n do
      if i % 7 == 0 then
        -- Side exit into >850 IR call/return/loop chain
        total = total + outer_chain(t, i)
      else
        total = total + i * 0.5
      end
    end
    return total
  end

  local r1 = run_softcut(300)
  local r2 = run_softcut(300)
  assert(math.abs(r1 - r2) < 1e-6, "soft-cut side trace must be deterministic")
  assert(r1 > 0, "soft-cut sum positive")

  -- 1b. Single-block straight-line side exit >2000 IR (deterministic TRACEOV, 0 retries)
  local lines = {
    "return function(n)",
    "  local s = 0",
    "  local t = {1,2,3,4,5,6,7,8}",
    "  for i = 1, n do",
    "    if i % 5 == 0 then",
    "      local x = i",
  }
  for k = 1, 700 do
    lines[#lines + 1] = string.format("      x = (x + t[%d]) * 1.0001 - %d", (k % 8) + 1, k % 7)
  end
  lines[#lines + 1] = "      s = s + x"
  lines[#lines + 1] = "    else"
  lines[#lines + 1] = "      s = s + i"
  lines[#lines + 1] = "    end"
  lines[#lines + 1] = "  end"
  lines[#lines + 1] = "  return s"
  lines[#lines + 1] = "end"
  local ov_fn = assert(loadstring(table.concat(lines, "\n")))()
  local ok_prof, prof = pcall(require, "starvejit.profiler")
  if ok_prof and prof and prof.start and prof.stop then
    prof.start({ sample_us = 0 })
  end
  local ov1 = ov_fn(200)
  local ov2 = ov_fn(200)
  if ok_prof and prof and prof.start and prof.stop then
    local sum = prof.stop()
    -- JIT ON: exactly 1 deterministic TRACEOV abort (zero retries); -joff: 0 aborts
    assert(sum and sum.jit and sum.jit.aborts <= 1,
      "deterministic TRACEOV must not retry (got aborts=" .. tostring(sum and sum.jit and sum.jit.aborts) .. ")")
  end
  assert(math.abs(ov1 - ov2) < 1e-6, "deterministic TRACEOV side exit result parity")
end

-- =========================================================================
-- 2. Colocated GCtab + Node[1..3] (colo | 0x40) & Mixed TNEW(asize, hbits)
-- =========================================================================
do
  -- 2a. Hash-colocated TNEW (hbits=1..3), non-colocated (hbits=4..6), and mixed (asize+hbits)
  local k = {}
  for i = 1, 70 do k[i] = "ck_" .. i end

  local function test_colo_alloc_and_xmm(n)
    local acc = 0
    local x1, x2, x3, x4, x5, x6 = 1.25, 2.5, 3.75, 4.125, 5.5, 6.25
    local k1, k2, k3, k4, k5, k6, k7, k8 = k[1], k[2], k[3], k[4], k[5], k[6], k[7], k[8]
    local ring = {}
    for i = 1, n do
      -- hbits=1 (112B), hbits=2 (160B), hbits=3 (256B) colocated TNEW
      local h1 = { [k1] = i }
      local h2 = { [k1] = i, [k2] = i + 1, [k3] = i + 2 }
      local h3 = { [k1] = i, [k2] = 2, [k3] = 3, [k4] = 4, [k5] = 5, [k6] = 6 }
      -- hbits=1,2,3 colocated TDUP (constant string keys with sentinel values)
      local d1 = { a = i }
      local d2 = { a = i, b = i + 1, c = "hi" }
      local d3 = { a = i, b = 2, c = 3, d = 4, e = 5, f = 6, g = 7 }
      -- Mixed TNEW (asize > 0 AND hbits > 0)
      local m1 = { i, i + 1, [k1] = i * 2 }
      local m2 = { i, 2, 3, 4, [k1] = 10, [k2] = 20, [k3] = 30 }
      x1 = x1 + 0.01; x2 = x2 + 0.02; x3 = x3 + 0.03
      x4 = x4 + 0.04; x5 = x5 + 0.05; x6 = x6 + 0.06
      ring[(i % 16) + 1] = h2
      ring[((i + 1) % 16) + 1] = d3
      ring[((i + 2) % 16) + 1] = m2
      acc = acc + h1[k1] + h2[k3] + h3[k6] + d1.a + d2.b + d3.g + m1[2] + m1[k1] + m2[4] + m2[k3]
    end
    return acc, x1 + x2 + x3 + x4 + x5 + x6
  end

  local a1, f1 = test_colo_alloc_and_xmm(600)
  local a2, f2 = test_colo_alloc_and_xmm(600)
  assert_eq(a1, a2, "colo hash + mixed TNEW acc parity")
  assert(math.abs(f1 - f2) < 1e-9, "colo hash + mixed TNEW XMM preservation")

  -- 2b. Full resize lifecycle of hash-colocated tables (hbits 1 -> 2 -> 3 -> 4 -> 5 -> 6 -> 7)
  local function test_colo_resize_lifecycle()
    for start_h = 1, 3 do
      local t
      if start_h == 1 then
        t = { [k[1]] = 1 }
      elseif start_h == 2 then
        t = { [k[1]] = 1, [k[2]] = 2, [k[3]] = 3 }
      else
        t = { [k[1]] = 1, [k[2]] = 2, [k[3]] = 3, [k[4]] = 4, [k[5]] = 5 }
      end
      -- Grow hash across 2 -> 4 -> 8 -> 16 -> 32 -> 64 -> 128
      for i = 1, 70 do
        t[k[i]] = i * 10
      end
      for i = 1, 70 do
        assert_eq(t[k[i]], i * 10, "colo hash grow verify h=" .. start_h .. " i=" .. i)
      end
      -- Add array elements to separated hash-colocated table
      for i = 1, 20 do t[i] = i + 100 end
      assert_eq(#t, 20, "colo separated array len")
      assert_eq(table.remove(t, 5), 105, "colo separated table.remove")
      assert_eq(#t, 19, "colo separated len after remove")
    end

    -- Hash-colocated table that grows array FIRST (while hash is STILL colocated!),
    -- then shrinks array, then grows hash, then gets GC'd!
    for iter = 1, 100 do
      local t = { a = iter, b = iter + 1 } -- hbits=1 colocated
      -- Add array part while hash stays colocated (asize 0 -> 2 -> 4 -> 8 -> 16 -> 32)
      for i = 1, 25 do t[i] = i end
      assert_eq(t.a, iter, "colo hash + array grow .a")
      assert_eq(t.b, iter + 1, "colo hash + array grow .b")
      assert_eq(#t, 25, "colo hash + array grow #t")
      -- Delete array elements and trigger rehash to shrink array part
      for i = 1, 25 do t[i] = nil end
      t.c = 3; t.d = 4; t.e = 5; t.f = 6 -- triggers hash separation + array shrink!
      assert_eq(t.a, iter, "post-shrink .a")
      assert_eq(t.f, 6, "post-shrink .f")
      assert_eq(t[1], nil, "post-shrink t[1]")
      -- Verify pairs() & next() traversal
      local cnt = 0
      for kk, vv in pairs(t) do
        assert(type(kk) == "string" and type(vv) == "number")
        cnt = cnt + 1
      end
      assert_eq(cnt, 6, "post-shrink pairs count")
    end
  end

  test_colo_resize_lifecycle()

  -- 2c. Exact GC memory accounting parity for colocated hbits=1..3 tables
  collectgarbage("collect")
  collectgarbage("collect")
  local base_kb = collectgarbage("count")
  local hold = {}
  local ka, kb, kc, kd, ke = "ga", "gb", "gc", "gd", "ge"
  for i = 1, 1000 do
    hold[i * 3 - 2] = { [ka] = i }                                         -- 112B
    hold[i * 3 - 1] = { [ka] = i, [kb] = i, [kc] = i }                     -- 160B
    hold[i * 3]     = { [ka] = i, [kb] = i, [kc] = i, [kd] = i, [ke] = i } -- 256B
  end
  -- 1000 * (112 + 160 + 256) = 528,000B + hold array (~32KB)
  local delta = (collectgarbage("count") - base_kb) * 1024
  assert(delta >= 450000 and delta <= 750000,
    "expected ~560KB for 3000 colocated hash tables, got " .. tostring(delta))
  -- Now separate half of them by growing hash from 1/2/3 -> 4 (16 nodes)
  for i = 1, 500 do
    local t = hold[i * 3 - 2]
    for j = 1, 12 do t[k[j]] = j end
  end
  hold = nil
  collectgarbage("collect")
  collectgarbage("collect")
  assert(collectgarbage("count") < base_kb + 64,
    "GC must reclaim all colocated & separated hash tables cleanly")
end

-- =========================================================================
-- 3. Proto-Template hbits Growth (32 -> 64 after template freeze!)
-- =========================================================================
do
  local fields = {}
  for i = 1, 50 do fields[i] = "ent_field_" .. i end

  local function make_entity(nfields, seed)
    local t = {} -- Single TNEW(0,0) site!
    for i = 1, nfields do
      t[fields[i]] = seed + i
    end
    return t
  end

  -- Phase 1: Warm up with 20 fields -> learns hbits=5 (32 slots) & freezes SJProtoTpl
  local keep = {}
  for i = 1, 25 do
    local e = make_entity(20, i)
    assert_eq(e[fields[1]], i + 1)
    assert_eq(e[fields[20]], i + 20)
    keep[i] = e
  end
  collectgarbage("step")

  -- Phase 2: Same site now adds 42 fields (exceeds 32 -> triggers hbits=6 upgrade!)
  for i = 1, 40 do
    local e = make_entity(42, i * 100)
    assert_eq(e[fields[1]], i * 100 + 1, "grown tpl field 1")
    assert_eq(e[fields[32]], i * 100 + 32, "grown tpl field 32")
    assert_eq(e[fields[42]], i * 100 + 42, "grown tpl field 42")
    keep[#keep + 1] = e
  end

  -- Phase 3: Post-upgrade hot JIT loop creating 42-field entities
  local sum = 0
  for i = 1, 300 do
    local e = make_entity(42, i)
    sum = sum + e[fields[1]] + e[fields[42]]
  end
  assert_eq(sum, 300 * 301 + 300 * 43, "post-upgrade JIT sum")

  -- Phase 4: Template site that transitions to mixed array + hash
  local function make_hybrid(add_arr, seed)
    local t = {}
    t.x = seed; t.y = seed + 1; t.z = seed + 2
    if add_arr then
      for i = 1, 8 do t[i] = seed + i end
    end
    return t
  end
  for i = 1, 20 do
    local t = make_hybrid(false, i)
    assert_eq(t.z, i + 2)
  end
  for i = 1, 30 do
    local t = make_hybrid(true, i)
    assert_eq(t.z, i + 2)
    assert_eq(t[8], i + 8)
  end
  keep = nil
  collectgarbage("collect")
end

-- =========================================================================
-- 4. vm_newref_str_fast Non-Evicting Collision + Brent + Deadkey + Barrier
-- =========================================================================
do
  -- Constant string keys into small hash table (forces heavy mainpos collisions & Brent moves!)
  local function fill_colliding_const_keys(n)
    local acc = 0
    local x1, x2, x3, x4 = 1.5, 2.5, 3.5, 4.5
    for i = 1, n do
      local t = {}
      t.alpha = i
      t.beta = i + 1
      t.gamma = i + 2
      t.delta = i + 3
      t.epsilon = i + 4
      t.zeta = i + 5
      t.eta = i + 6
      t.theta = i + 7
      t.iota = i + 8
      t.kappa = i + 9
      t.lambda = i + 10
      t.mu = i + 11
      t.nu = i + 12
      t.xi = i + 13
      t.omicron = i + 14
      t.pi = i + 15
      t.rho = i + 16
      t.sigma = i + 17
      t.tau = i + 18
      t.upsilon = i + 19
      -- Delete a subset (creating deadkey slots) and re-insert / insert new colliding keys!
      t.beta = nil
      t.eta = nil
      t.mu = nil
      t.phi = i + 20
      t.chi = i + 21
      t.psi = i + 22
      t.omega = i + 23
      t.beta = i + 100
      x1 = x1 + 0.125; x2 = x2 + 0.25; x3 = x3 + 0.5; x4 = x4 + 0.75
      acc = acc + t.alpha + t.beta + t.omega + (t.eta == nil and 1 or 0) + t.tau
    end
    return acc, x1 + x2 + x3 + x4
  end

  local c1, cf1 = fill_colliding_const_keys(500)
  local c2, cf2 = fill_colliding_const_keys(500)
  assert_eq(c1, c2, "newref collision acc parity")
  assert(math.abs(cf1 - cf2) < 1e-9, "newref collision XMM preservation")

  -- Black-table GC write barrier under collisions: promote table to old/black, then insert new keys
  local old_tabs = {}
  for i = 1, 200 do old_tabs[i] = { seed = i } end
  collectgarbage("collect")
  collectgarbage("collect") -- old_tabs[i] are now black/old!
  for i = 1, 200 do
    local t = old_tabs[i]
    t.k_one = "v1_" .. i
    t.k_two = "v2_" .. i
    t.k_three = "v3_" .. i
    t.k_four = "v4_" .. i
    t.k_five = "v5_" .. i
    t.k_six = "v6_" .. i
    t.k_seven = "v7_" .. i
    t.k_eight = "v8_" .. i
  end
  collectgarbage("collect")
  for i = 1, 200 do
    local t = old_tabs[i]
    assert_eq(t.k_one, "v1_" .. i, "black barrier k_one")
    assert_eq(t.k_eight, "v8_" .. i, "black barrier k_eight")
  end
end

-- =========================================================================
-- 5. Non-Exiting t[k] = nil Delete (absent/present, forwarding, __newindex, nomm, NaN)
-- =========================================================================
do
  -- 5a. Alternating absent / present t[k] = nil delete with table & string keys
  local objs = {}
  for i = 1, 16 do objs[i] = { id = i } end
  local listeners = {}
  local function toggle_delete(n)
    local present_after = 0
    for i = 1, n do
      local o = objs[(i % 16) + 1]
      if i % 3 == 0 then
        listeners[o] = i
      end
      -- Delete whether present OR absent (must not exit on presence flip!)
      listeners[o] = nil
      if listeners[o] ~= nil then
        present_after = present_after + 1
      end
    end
    return present_after
  end
  assert_eq(toggle_delete(5000), 0, "alternating table-key nil delete")
  assert_eq(next(listeners), nil, "listeners must be empty")

  -- 5b. Store-to-load forwarding & re-insertion after non-exiting t[k] = nil
  local function del_read_reinsert(n)
    local t = { keep = 7 }
    local keys = { "a", "b", "c", "d" }
    local sum = 0
    for i = 1, n do
      local k = keys[(i % 4) + 1]
      if i % 2 == 0 then t[k] = i end
      t[k] = nil
      assert(t[k] == nil, "read after nil delete must be nil")
      if i % 5 == 0 then
        t[k] = i + 10
        sum = sum + t[k]
      end
      sum = sum + t.keep
    end
    return sum
  end
  local dr1 = del_read_reinsert(1000)
  local dr2 = del_read_reinsert(1000)
  assert_eq(dr1, dr2, "del_read_reinsert deterministic")

  -- 5c. __newindex metamethod MUST still fire when key is absent, and NOT fire when present!
  local ni_calls = 0
  local mt_ni = {
    __newindex = function(tbl, k, v)
      ni_calls = ni_calls + 1
    end
  }
  local t_ni = setmetatable({ exist = 1 }, mt_ni)
  for i = 1, 300 do
    if i % 2 == 0 then
      rawset(t_ni, "dyn", i)
    end
    t_ni["dyn"] = nil -- invokes __newindex ONLY when absent (odd i: 150 times!)
  end
  assert_eq(ni_calls, 150, "__newindex on nil delete exact count")

  -- 5d. t["__index"] = nil on a metatable MUST invalidate nomm cache!
  local mt_idx = { __index = function(_, k) return "from_mm_" .. k end }
  local inst = setmetatable({}, mt_idx)
  local saw_mm, saw_nil = 0, 0
  for i = 1, 300 do
    if i == 150 then
      mt_idx["__index"] = nil
    end
    local v = inst.missing
    if v == "from_mm_missing" then saw_mm = saw_mm + 1
    elseif v == nil then saw_nil = saw_nil + 1
    else error("unexpected value: " .. tostring(v))
    end
  end
  assert_eq(saw_mm, 149, "saw __index before nil delete")
  assert_eq(saw_nil, 151, "saw nil after mt.__index = nil")

  -- 5e. t[NaN] = nil MUST still throw error!
  local nan = 0 / 0
  local t_nan = { a = 1 }
  local function set_nan_nil(tbl, k)
    tbl[k] = nil
  end
  for i = 1, 200 do set_nan_nil(t_nan, (i % 5) + 0.5) end -- compile with numeric key
  local ok_nan = pcall(set_nan_nil, t_nan, nan)
  assert_eq(ok_nan, false, "t[NaN] = nil must error")
end

-- =========================================================================
-- 6. Non-Exiting next(t) == nil (lj_tab_isempty) + Dense-Array recff_next
-- =========================================================================
do
  local fk = function() end
  local tk = {}
  local tables = {
    {},                             -- empty
    { 10 },                         -- dense array
    { nil, nil, 30 },               -- sparse array
    { a = 1 },                      -- string hash
    { [tk] = 2 },                   -- table key hash
    { [fk] = 3 },                   -- function key hash
    { [false] = 4 },                -- FALSE key! (non-empty!)
    { [0] = 5 },                    -- zero key! (non-empty!)
    { a = 1, b = nil },             -- mixed live + dead
    (function() local t = { a = 1, [1] = 2 }; t.a = nil; t[1] = nil; return t end)(), -- emptied
  }
  local expect_empty = { true, false, false, false, false, false, false, false, false, true }

  local function count_empty(n)
    local empties, nonempties = 0, 0
    for i = 1, n do
      local idx = ((i - 1) % #tables) + 1
      local t = tables[idx]
      local is_e = (next(t) == nil)
      assert_eq(is_e, expect_empty[idx], "next(t) == nil mismatch at idx=" .. idx)
      if next(t) == nil then
        empties = empties + 1
      else
        nonempties = nonempties + 1
      end
      if next(t) ~= nil then
        assert(not expect_empty[idx], "next(t) ~= nil must be false for empty")
      end
    end
    return empties, nonempties
  end

  local e1, ne1 = count_empty(1000)
  assert_eq(e1, 200, "empty count")
  assert_eq(ne1, 800, "non-empty count")

  -- CRITICAL adversarial test: `local k = next(t); if k ~= nil then return k end`
  -- MUST return the EXACT key, NEVER `true`!
  local function get_first_key(t)
    local k = next(t)
    if k ~= nil then
      return k
    end
    return "EMPTY"
  end
  for i = 1, 400 do
    assert_eq(get_first_key(tables[1]), "EMPTY", "live k empty")
    assert_eq(get_first_key(tables[2]), 1, "live k array")
    assert_eq(get_first_key(tables[4]), "a", "live k str")
    assert_eq(get_first_key(tables[5]), tk, "live k tab")
    assert_eq(get_first_key(tables[6]), fk, "live k func")
    assert_eq(get_first_key(tables[7]), false, "live k false!")
    assert_eq(get_first_key(tables[8]), 0, "live k zero!")
  end

  -- CRITICAL Lua 5.1 semantic test: `if next(t) then` vs `if next(t) ~= nil then` on {[false]=4}!
  local t_false = { [false] = 4 }
  local truthy_cnt, nonnil_cnt = 0, 0
  for i = 1, 300 do
    if next(t_false) then truthy_cnt = truthy_cnt + 1 end
    if next(t_false) ~= nil then nonnil_cnt = nonnil_cnt + 1 end
  end
  assert_eq(truthy_cnt, 0, "if next({[false]=4}) must be falsy!")
  assert_eq(nonnil_cnt, 300, "if next({[false]=4}) ~= nil must be true!")

  -- Dense-array recff_next traversal + invalid key error checks
  local arr = { 10, 20, 30, 40 }
  local function sum_via_next(t)
    local s = 0
    local k, v = next(t)
    while k ~= nil do
      s = s + k * v
      k, v = next(t, k)
    end
    return s
  end
  for i = 1, 400 do
    assert_eq(sum_via_next(arr), 10 + 40 + 90 + 160, "dense array next() sum")
    assert_eq(sum_via_next({}), 0, "empty table next() sum")
  end
  -- Invalid keys MUST still throw in JIT!
  local function bad_next(t, k) return next(t, k) end
  for i = 1, 200 do assert_eq(bad_next(arr, 4), nil) end
  assert_eq(pcall(bad_next, arr, "nonexistent"), false, "next(arr, bad_str) must error")
  assert_eq(pcall(bad_next, arr, 0), false, "next(arr, 0) must error in Lua 5.1")
  assert_eq(pcall(bad_next, {}, "nonexistent"), false, "next({}, bad_str) must error")
end

-- =========================================================================
-- 7. asm_href lea [DISPATCH+nilnode] & Unified HLOAD(IRT_NIL) (absent + present-nil)
-- =========================================================================
do
  -- Alternating absent keys, present-nil (deleted) keys, and present-true keys
  local t_tags = { busy = true, moving = true, dead_tag = true }
  t_tags.dead_tag = nil -- key exists in hash table with val = LJ_TNIL!
  local query_tags = { "absent_1", "dead_tag", "absent_2", "busy", "absent_3", "dead_tag", "moving" }

  local function has_state_tag(tags, tag)
    return tags[tag] == true
  end

  local hits, misses = 0, 0
  for i = 1, 1400 do
    local tag = query_tags[((i - 1) % #query_tags) + 1]
    if has_state_tag(t_tags, tag) then
      hits = hits + 1
    else
      misses = misses + 1
    end
  end
  assert_eq(hits, 400, "HasStateTag true hits")
  assert_eq(misses, 1000, "HasStateTag absent+present-nil misses")

  -- With __index metamethod: BOTH absent and present-nil MUST invoke __index!
  local mm_hits = 0
  local t_mm = setmetatable({ a = true, b = true }, {
    __index = function(_, k)
      mm_hits = mm_hits + 1
      return "fb_" .. k
    end
  })
  t_mm.b = nil -- present-nil!
  local q2 = { "c", "b", "d", "b" }
  for i = 1, 400 do
    local k = q2[((i - 1) % 4) + 1]
    assert_eq(t_mm[k], "fb_" .. k, "__index on absent + present-nil")
  end
  assert_eq(mm_hits, 400, "__index must fire for both absent and present-nil")
end

print("CONFORMANCE_R10_VM_OPT_OK")
