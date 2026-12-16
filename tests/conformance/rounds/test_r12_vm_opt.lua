-- Round 12A VM/JIT breakthroughs conformance & stress tests:
--   1. O(1) sj_khash constant interning (>300 distinct constants + rollback)
--   2. SJPIC up-return continuation capping & monomorphic sj_can_unroll_small_itern
--   3. 8-slot IR_RENAME reserve under high register pressure + side exits
--   4. Fused HLOAD(IRT_NIL, HREF) bloom bypass, tombstones, false positives, exits
--   5. Slab-stub modset preservation (XMMs + GPRs across TNEW/TDUP/NEWREF in loops)
--   6. NEWREF key-disjoint HLOAD/HSTORE forwarding (aliasing, rehash, clear, dyn key)
--   7. Polymorphic per-closure TNEW (GCfuncHeader cache + lj_tab_new_fb_jit)
--   8. Empty pairs/ipairs sinking + caller-frame dead-local stripping (lj_snap_shrink)

-- ============================================================================
-- 1. O(1) sj_khash constant interning (>300 distinct constants + rollback)
-- ============================================================================
do
  -- Build a function with 320+ distinct int, float, and string constants
  -- to exceed SJ_KHASH_SIZE (256) and exercise both 4-probe hits and chain fallback.
  local parts = { "local function big_consts(t, base)\n  local s = 0\n" }
  for i = 1, 140 do
    parts[#parts + 1] = string.format(
      "  s = s + (base + %d) + %.5f + (t['k_%03d'] or 0)\n",
      i * 7 + 3, i * 0.125 + 0.00013, i)
  end
  -- Re-use earlier constants to hit both sj_khash and linear fallback promotion.
  for i = 1, 60 do
    parts[#parts + 1] = string.format(
      "  s = s + %d + %.5f + (t['k_%03d'] or 0)\n",
      i * 7 + 3, i * 0.125 + 0.00013, i)
  end
  parts[#parts + 1] = "  return s\nend\nreturn big_consts"
  local big_consts = assert(loadstring(table.concat(parts)))()

  local t = {}
  for i = 1, 140 do
    t[string.format("k_%03d", i)] = (i % 5)
  end

  local expected = big_consts(t, 1)
  local acc = 0
  for iter = 1, 200 do
    local r = big_consts(t, iter == 150 and 2 or 1)
    if iter ~= 150 then
      assert(math.abs(r - expected) < 1e-6, "big_consts mismatch at iter " .. iter)
    end
    acc = acc + r
  end
  assert(acc > 0)

  -- Trigger IR rollback during recording (metamethod guard/abort mid-trace)
  -- with lots of interned constants to verify sj_khash stays valid across rollback.
  local mt = {
    __add = function(a, b) return a.v + b end
  }
  local function rollback_test(x)
    local s = 0
    for i = 1, 30 do
      local k = (i % 2 == 0) and 11111 or 22222
      s = s + k + 33333 + 44444
    end
    if type(x) == "table" then
      return x + s
    end
    return x + s
  end
  local r1 = rollback_test(5)
  for i = 1, 200 do
    if i == 80 then
      local obj = setmetatable({ v = 10 }, mt)
      assert(rollback_test(obj) == r1 + 5)
    else
      assert(rollback_test(5) == r1)
    end
  end
end

-- ============================================================================
-- 2. SJPIC up-return capping & polymorphic Class constructor (pairs(props))
-- ============================================================================
do
  -- Mimics DST class.lua: polymorphic Class constructor with varying props count
  -- and 70 distinct _ctor implementations called via AddComponent-like wrapper.
  local function MakeClass(ctor, props)
    local c = {}
    c._ctor = ctor
    c.__index = c
    local mt = {}
    mt.__call = function(cls, ...)
      local obj = {}
      local p = {}
      obj._ = p
      setmetatable(obj, c)
      if props then
        for k, v in pairs(props) do
          p[k] = v
        end
      end
      if c._ctor then
        c._ctor(obj, ...)
      end
      return obj
    end
    setmetatable(c, mt)
    return c
  end

  local classes = {}
  for idx = 1, 70 do
    local nprops = idx % 11  -- 0..10 properties (polymorphic table sizes!)
    local props = {}
    for j = 1, nprops do
      props["prop_" .. j] = idx * 100 + j
    end
    -- Distinct closure + prototype via loadstring so each _ctor has a unique proto_bc!
    local ctor_src = string.format(
      "return function(self, inst, tag) self.inst = inst; self.id = %d; self.tag = tag; self.extra_%d = %d end",
      idx, idx % 17, idx * 3)
    local ctor = assert(loadstring(ctor_src))()
    classes[idx] = MakeClass(ctor, props)
  end

  local function AddComponent(ent, idx)
    local cls = classes[idx]
    local cmp = cls(ent, "t" .. idx)
    ent.components[idx] = cmp
    ent.count = ent.count + 1
    return cmp
  end

  for round = 1, 30 do
    local ent = { components = {}, count = 0 }
    for idx = 1, 70 do
      local cmp = AddComponent(ent, idx)
      assert(cmp.inst == ent)
      assert(cmp.id == idx)
      assert(cmp.tag == "t" .. idx)
      assert(cmp["extra_" .. (idx % 17)] == idx * 3)
      local nprops = idx % 11
      for j = 1, nprops do
        assert(cmp._["prop_" .. j] == idx * 100 + j)
      end
    end
    assert(ent.count == 70)
  end
end

-- ============================================================================
-- 3. 8-slot IR_RENAME reserve under high register pressure + side exits
-- ============================================================================
do
  local function high_pressure_loop(n, exit_at)
    local a, b, c, d, e, f, g, h = 1, 2, 3, 4, 5, 6, 7, 8
    local x1, x2, x3, x4, x5, x6 = 0.5, 1.5, 2.5, 3.5, 4.5, 5.5
    local t = { k = 0 }
    for i = 1, n do
      local na = b + 1
      local nb = c + 1
      local nc = d + 1
      local nd = e + 1
      local ne = f + 1
      local nf = g + 1
      local ng = h + 1
      local nh = a + 1
      a, b, c, d, e, f, g, h = na, nb, nc, nd, ne, nf, ng, nh

      local nx1 = x2 + 0.25
      local nx2 = x3 - 0.125
      local nx3 = x4 + 0.5
      local nx4 = x5 - 0.25
      local nx5 = x6 + 0.125
      local nx6 = x1 + 0.5
      x1, x2, x3, x4, x5, x6 = nx1, nx2, nx3, nx4, nx5, nx6

      if i == exit_at then
        t.k = a + b + c + d + e + f + g + h
      end
    end
    return a + b + c + d + e + f + g + h + x1 + x2 + x3 + x4 + x5 + x6 + t.k
  end

  local ref_no_exit = high_pressure_loop(200, -1)
  local ref_exit = high_pressure_loop(200, 150)
  for iter = 1, 100 do
    assert(high_pressure_loop(200, -1) == ref_no_exit)
    assert(high_pressure_loop(200, 150) == ref_exit)
    assert(high_pressure_loop(200, 1) ~= ref_no_exit)
  end
end

-- ============================================================================
-- 4. Fused HLOAD(IRT_NIL, HREF) bloom bypass, tombstones, collisions, exits
-- ============================================================================
do
  local function check_nil_keys(t)
    local miss = 0
    if t.alpha == nil then miss = miss + 1 end
    if t.beta == nil then miss = miss + 2 end
    if t.gamma == nil then miss = miss + 4 end
    if t.delta == nil then miss = miss + 8 end
    return miss
  end

  -- 4a. Pure bloom miss (empty & disjoint tables)
  local t_empty = {}
  local t_other = { foo = 1, bar = 2, baz = 3 }
  for i = 1, 300 do
    assert(check_nil_keys(t_empty) == 15)
    assert(check_nil_keys(t_other) == 15)
  end

  -- 4b. Tombstone case: key exists in hash chain with val == nil!
  local t_tomb = { alpha = 10, beta = 20, gamma = 30, delta = 40, keep = 99 }
  t_tomb.alpha = nil
  t_tomb.gamma = nil
  for i = 1, 300 do
    assert(check_nil_keys(t_tomb) == 1 + 4)
  end

  -- 4c. Guard exit when previously-nil key becomes non-nil!
  local t_mut = { foo = 1 }
  for i = 1, 400 do
    if i == 250 then
      t_mut.beta = "present"
    elseif i == 300 then
      t_mut.beta = nil  -- back to tombstone!
    elseif i == 350 then
      t_mut.delta = false  -- falsy but NON-NIL!
    end
    local r = check_nil_keys(t_mut)
    if i < 250 then
      assert(r == 15)
    elseif i < 300 then
      assert(r == 13)
    elseif i < 350 then
      assert(r == 15)
    else
      assert(r == 7)
    end
  end

  -- 4d. Bloom false-positive saturation (many keys to set all 32 bloom bits)
  local t_dense = {}
  for i = 1, 100 do
    t_dense["noise_key_" .. i] = i
  end
  for i = 1, 300 do
    assert(check_nil_keys(t_dense) == 15)
  end
  t_dense.gamma = 123
  assert(check_nil_keys(t_dense) == 11)

  -- 4e. Non-constant key HLOAD(nil, HREF) + intervening NEWREF noconflict
  local function dyn_nil_check(t, k, insert)
    local a = (t[k] == nil) and 1 or 0
    if insert then
      t.injected_key = 42
    end
    local b = (t[k] == nil) and 2 or 0
    return a + b
  end
  local td = {}
  for i = 1, 300 do
    local k = (i % 2 == 0) and "missing_a" or "missing_b"
    assert(dyn_nil_check(td, k, i == 200) == 3)
  end
  td.missing_a = 1
  assert(dyn_nil_check(td, "missing_a", false) == 0)
  assert(dyn_nil_check(td, "missing_b", false) == 3)
end

-- ============================================================================
-- 5. Slab-stub modset preservation (XMMs + GPRs across TNEW/TDUP/NEWREF)
-- ============================================================================
do
  local function slab_modset_stress(n)
    -- Keep 10 floating-point values + 6 integer values live across
    -- TNEW(arr), TNEW(hash), TDUP(arr), TDUP(hash), and NEWREF(const_str)!
    local f1, f2, f3, f4, f5 = 1.25, 2.5, 3.75, 4.125, 5.625
    local f6, f7, f8, f9, f10 = 6.25, 7.5, 8.75, 9.125, 10.625
    local g1, g2, g3, g4, g5, g6 = 11, 22, 33, 44, 55, 66
    local sum = 0

    for i = 1, n do
      -- TNEW empty + NEWREF string keys (triggers slab newref_str_fast AND slow rehash)
      local t1 = {}
      t1.k1 = i
      t1.k2 = i + 1
      t1.k3 = i + 2
      t1.k4 = i + 3
      t1.k5 = i + 4
      t1.k6 = i + 5
      t1.k7 = i + 6
      t1.k8 = i + 7

      -- TDUP hash template
      local t2 = { a = f1, b = f2, c = f3, d = f4 }

      -- TDUP array template
      local t3 = { g1, g2, g3, g4 }

      -- Update all live floats & ints using values that had to survive ALL stubs!
      f1 = f1 + 0.5
      f2 = f2 - 0.25
      f3 = f3 + 0.125
      f4 = f4 - 0.0625
      f5 = f5 + 0.25
      f6 = f6 - 0.125
      f7 = f7 + 0.0625
      f8 = f8 - 0.5
      f9 = f9 + 0.125
      f10 = f10 - 0.25

      g1 = g1 + 1
      g2 = g2 + 2
      g3 = g3 + 3
      g4 = g4 + 4
      g5 = g5 + 5
      g6 = g6 + 6

      sum = sum + t1.k1 + t1.k8 + t2.a + t2.d + t3[1] + t3[4]
                + f5 + f6 + f7 + f8 + f9 + f10 + g5 + g6
    end
    return sum, f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, g1, g2, g3, g4, g5, g6
  end

  -- Compare JIT result against deterministic mathematical reference!
  local r_small = { slab_modset_stress(1) }
  local r_big = { slab_modset_stress(500) }
  -- Verify exact closed-form final register values after 500 iterations:
  assert(r_big[2] == 1.25 + 500 * 0.5, "f1 corrupted")
  assert(r_big[3] == 2.5 - 500 * 0.25, "f2 corrupted")
  assert(r_big[4] == 3.75 + 500 * 0.125, "f3 corrupted")
  assert(r_big[5] == 4.125 - 500 * 0.0625, "f4 corrupted")
  assert(r_big[6] == 5.625 + 500 * 0.25, "f5 corrupted")
  assert(r_big[7] == 6.25 - 500 * 0.125, "f6 corrupted")
  assert(r_big[8] == 7.5 + 500 * 0.0625, "f7 corrupted")
  assert(r_big[9] == 8.75 - 500 * 0.5, "f8 corrupted")
  assert(r_big[10] == 9.125 + 500 * 0.125, "f9 corrupted")
  assert(r_big[11] == 10.625 - 500 * 0.25, "f10 corrupted")
  assert(r_big[12] == 11 + 500 * 1, "g1 corrupted")
  assert(r_big[13] == 22 + 500 * 2, "g2 corrupted")
  assert(r_big[14] == 33 + 500 * 3, "g3 corrupted")
  assert(r_big[15] == 44 + 500 * 4, "g4 corrupted")
  assert(r_big[16] == 55 + 500 * 5, "g5 corrupted")
  assert(r_big[17] == 66 + 500 * 6, "g6 corrupted")
  assert(r_small[1] > 0 and r_big[1] > r_small[1])
end

-- ============================================================================
-- 6. NEWREF key-disjoint HLOAD/HSTORE forwarding (rehash, aliasing, clear, dyn)
-- ============================================================================
do
  -- 6a. HLOAD forwarding across multiple NEWREF rehashes on an existing table
  local function populate_and_read(t, i)
    local a0 = t.anchor
    t.f1 = i
    t.f2 = i + 1
    t.f3 = i + 2
    t.f4 = i + 3
    t.f5 = i + 4
    t.f6 = i + 5
    t.f7 = i + 6
    t.f8 = i + 7
    t.f9 = i + 8
    t.f10 = i + 9
    -- Re-read t.anchor after 10 NEWREFs (which force rehash on fresh tables!)
    local a1 = t.anchor
    -- Also test HSTORE -> NEWREF -> HLOAD forwarding on t.f1
    local f1_check = t.f1
    return a0, a1, f1_check
  end

  for i = 1, 300 do
    local t = { anchor = i * 10 }
    local a0, a1, f1 = populate_and_read(t, i)
    assert(a0 == i * 10 and a1 == i * 10 and f1 == i)
  end

  -- 6b. Aliasing soundness: t1 and t2 MAY alias!
  local function alias_check(t1, t2, i)
    t1.x = i
    t1.disjoint_a = i + 1
    t2.x = i + 100
    t1.disjoint_b = i + 2
    return t1.x, t2.x
  end
  for i = 1, 300 do
    local a = {}
    local b = (i % 3 == 0) and a or {}
    local x1, x2 = alias_check(a, b, i)
    if a == b then
      assert(x1 == i + 100 and x2 == i + 100, "aliasing missed!")
    else
      assert(x1 == i and x2 == i + 100, "non-aliasing broken!")
    end
  end

  -- 6c. Dynamic string key soundness: t[dyn] MAY equal "x"!
  local function dyn_key_check(t, dyn_k, i)
    t.x = i
    t.other1 = i + 1
    t[dyn_k] = i + 500
    t.other2 = i + 2
    return t.x
  end
  for i = 1, 300 do
    local t = {}
    local k = (i % 4 == 0) and "x" or "y"
    local r = dyn_key_check(t, k, i)
    if k == "x" then
      assert(r == i + 500, "dynamic key overwrite missed!")
    else
      assert(r == i, "disjoint dynamic key broken!")
    end
  end

  -- 6d. Type-change soundness across HSTORE + NEWREF + HLOAD
  local function type_change_check(t, flag)
    t.val = 42
    t.extra1 = 1
    if flag then
      t.val = "changed"
    end
    t.extra2 = 2
    return t.val
  end
  for i = 1, 300 do
    local t = {}
    local r = type_change_check(t, i % 5 == 0)
    if i % 5 == 0 then
      assert(r == "changed")
    else
      assert(r == 42)
    end
  end

  -- 6e. table.clear barrier soundness (if table.clear is available)
  local ok_clr, tclear = pcall(require, "table.clear")
  if ok_clr and type(tclear) == "function" then
    local function clear_barrier_check(t, do_clear)
      t.keep = 777
      t.k1 = 1
      if do_clear then
        tclear(t)
      end
      t.k2 = 2
      return t.keep
    end
    for i = 1, 300 do
      local t = {}
      local r = clear_barrier_check(t, i % 3 == 0)
      if i % 3 == 0 then
        assert(r == nil, "table.clear barrier violated!")
      else
        assert(r == 777)
      end
    end
  end

  -- 6f. Boolean & table constant keys (non-numeric) across NEWREF
  local KT = {}
  local function nonstr_const_key(t, i)
    t[true] = i * 2
    t[KT] = i * 3
    t.pad1 = 1; t.pad2 = 2; t.pad3 = 3; t.pad4 = 4; t.pad5 = 5
    return t[true], t[KT]
  end
  for i = 1, 300 do
    local t = {}
    local a, b = nonstr_const_key(t, i)
    assert(a == i * 2 and b == i * 3)
  end
end

-- ============================================================================
-- 7. Polymorphic per-closure TNEW (GCfuncHeader cache + lj_tab_new_fb_jit)
-- ============================================================================
do
  -- Create 24 closures sharing one prototype (PROTO_CLC_POLY), each building
  -- tables with DIFFERENT shapes (empty, small hash, large hash, array, mixed).
  local function make_builder(kind, nkeys)
    local keys = {}
    for j = 1, nkeys do
      keys[j] = string.format("c%d_k%d", kind, j)
    end
    return function(v)
      local obj = {}
      local aux = {}
      if kind % 4 == 0 then
        -- Array-shaped
        for j = 1, nkeys do obj[j] = v + j end
      else
        -- Hash-shaped with distinct keys per closure
        for j = 1, nkeys do obj[keys[j]] = v + j end
      end
      aux.owner = kind
      obj._aux = aux
      return obj
    end
  end

  local builders = {}
  for c = 1, 24 do
    builders[c] = make_builder(c, (c % 10) + 1)
  end

  -- Warm up and run across GC cycles
  for round = 1, 60 do
    for c = 1, 24 do
      local nkeys = (c % 10) + 1
      local obj = builders[c](round * 10)
      assert(obj._aux.owner == c)
      if c % 4 == 0 then
        for j = 1, nkeys do
          assert(obj[j] == round * 10 + j)
        end
      else
        for j = 1, nkeys do
          assert(obj[string.format("c%d_k%d", c, j)] == round * 10 + j)
        end
      end
    end
    if round % 20 == 0 then
      collectgarbage("step", 50)
    end
  end
end

-- ============================================================================
-- 8. Empty pairs/ipairs sinking + caller-frame dead-local stripping
-- ============================================================================
do
  -- 8a. Empty pairs() on freshly allocated table + transition to non-empty
  local function sum_pairs(t)
    local s = 0
    for k, v in pairs(t) do
      s = s + v
    end
    return s
  end

  local function empty_pairs_loop(n, trigger_i)
    local acc = 0
    for i = 1, n do
      local t = {}
      if i == trigger_i then
        t.a = 10
        t.b = 20
      end
      acc = acc + sum_pairs(t)
      local t2 = {}
      for k, v in pairs(t2) do
        acc = acc + v
      end
      local t3 = {}
      for idx, v in ipairs(t3) do
        acc = acc + v
      end
    end
    return acc
  end

  assert(empty_pairs_loop(500, -1) == 0)
  assert(empty_pairs_loop(500, 350) == 30)
  assert(empty_pairs_loop(500, 1) == 30)

  -- 8b. Empty pairs() on existing table that later gains entries (guard exit!)
  local shared_t = {}
  local function check_shared(n)
    local acc = 0
    for i = 1, n do
      if i == 250 then shared_t.x = 77 end
      for k, v in pairs(shared_t) do
        acc = acc + v
      end
    end
    return acc
  end
  assert(check_shared(300) == 51 * 77)

  -- 8c. Caller-frame dead-local stripping (lj_snap_shrink) + side exit safety
  --     AND open upvalue preservation!
  local function inner_exit(x, trig)
    if x == trig then
      return x * 100
    end
    return x + 1
  end

  local function outer_dead_and_live(x, trig)
    local dead_tab = {}
    for k, v in pairs(dead_tab) do
      x = x + v
    end
    local live_val = x * 3 + 7
    local res = inner_exit(x, trig)
    -- dead_tab is completely dead after inner_exit; live_val MUST survive!
    return res + live_val
  end

  for i = 1, 400 do
    local r = outer_dead_and_live(i, 300)
    local exp = (i == 300 and (i * 100) or (i + 1)) + (i * 3 + 7)
    assert(r == exp, "outer_dead_and_live mismatch at " .. i)
  end

  -- 8d. Caller frame with open upvalue: upvalue-captured local MUST NOT be stripped!
  local function outer_with_upval(x, trig)
    local captured = x + 5
    local function getter() return captured end
    local res = inner_exit(x, trig)
    return res + getter()
  end

  for i = 1, 400 do
    local r = outer_with_upval(i, 320)
    local exp = (i == 320 and (i * 100) or (i + 1)) + (i + 5)
    assert(r == exp, "outer_with_upval mismatch at " .. i)
  end
end

print("CONFORMANCE_R12_VM_OPT_OK")
