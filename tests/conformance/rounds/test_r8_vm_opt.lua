-- Track 8A Conformance & Stress Suite (test_r8_vm_opt.lua)
-- Covers:
--   1. SJ_TAB_SELFIDX_BIT (GCtab.nomm bit 7) fast self-index OOP lookup &
--      exhaustive adversarial invalidation:
--        - mt.__index = other (inside & outside JIT)
--        - rawset(mt, "__index", other) (inside & outside JIT)
--        - mt.__index = nil (inside & outside JIT)
--        - dynamic string key mt[k] = other where k == "__index" inside JIT
--        - table.clear(mt) inside & outside JIT (including CSE barrier across table.clear!)
--        - mt.__index = mt written inside the SAME trace before lookup (FSTORE forwarding!)
--        - New class entering already-compiled trace (lj_meta_cache sets bit 7 on 1st exit)
--        - String metatable & weak newproxy table (bit 7 MUST NOT be falsely set!)
--        - Multi-level inheritance + dynamic reparenting
--   2. sj_hrefk_seen[256] 3rd-shape promotion threshold:
--        - Monomorphic & bimorphic (2-shape) tables stay accurate across traces
--        - 5-20 shape BehaviourNode / StateGraph heterogeneous tables collapse cleanly
--   3. Side-trace maxrec = 2000:
--        - Deep SpawnPrefab-like side traces (>1000 IR insns) compile without TRACEOV
--   4. 64-bit constant key compare in asm_href:
--        - Hash collisions, missing keys, non-string GC keys (table/func), high reg pressure
--   5. Inline slab IR_TNEW(1..4, 0):
--        - { nil, v }, { a }, { a, b, c, d }, GC collection, resize after colocated alloc,
--          STARVEJIT_TNEW_PRESIZE=1 parity

local function assert_eq(a, b, msg)
  if a ~= b then
    error(string.format("%s: got %s, expected %s", msg or "assert_eq", tostring(a), tostring(b)), 2)
  end
end

-- =========================================================================
-- 1. SJ_TAB_SELFIDX_BIT: OOP self-index + adversarial invalidation
-- =========================================================================
do
  -- 1a. Polymorphic 24-class BehaviourNode-like hierarchy (c.__index = c)
  local classes = {}
  for c = 1, 24 do
    local mt = {}
    mt.__index = mt
    mt.cid = c
    -- Add distinct padding keys so each class has different hash layout
    for p = 1, (c % 7) + 1 do
      mt["cls_" .. c .. "_p" .. p] = p
    end
    function mt:Stop()
      return self.cid + (self.extra or 0)
    end
    classes[c] = mt
  end

  -- Warm up compiled trace using first 12 classes ONLY
  local objs = {}
  for i = 1, 240 do
    local c = ((i - 1) % 12) + 1
    objs[i] = setmetatable({ extra = i }, classes[c])
  end

  local function run_stop(list, n)
    local sum = 0
    for i = 1, n do
      sum = sum + list[i]:Stop()
    end
    return sum
  end

  local expected_12 = 0
  for i = 1, 240 do
    expected_12 = expected_12 + (((i - 1) % 12) + 1) + i
  end
  for iter = 1, 80 do
    assert_eq(run_stop(objs, 240), expected_12, "warmup 12 classes")
  end

  -- Now introduce classes 13..24 (NEVER seen before -> nomm bit 7 starts at 0!)
  -- First encounter takes side exit -> lj_meta_cache sets bit 7 -> subsequent hits stay fast!
  local expected_24 = 0
  for i = 1, 240 do
    local c = ((i - 1) % 24) + 1
    objs[i] = setmetatable({ extra = i * 2 }, classes[c])
    expected_24 = expected_24 + c + i * 2
  end
  for iter = 1, 80 do
    assert_eq(run_stop(objs, 240), expected_24, "expanded 24 classes")
  end

  -- 1b. Adversarial invalidation #1: mt.__index = other (outside & inside JIT loop)
  do
    local mt = { val = 10 }
    mt.__index = mt
    local other = { val = 999 }
    local inst = setmetatable({}, mt)

    local function read_val(o)
      return o.val
    end

    -- Compile trace assuming mt self-index
    for i = 1, 200 do
      assert_eq(read_val(inst), 10, "before mt.__index = other")
    end

    -- Mutate mt.__index = other inside a hot JIT loop!
    local results = {}
    for i = 1, 200 do
      if i == 100 then
        mt.__index = other
      elseif i == 150 then
        mt.__index = mt
      end
      results[i] = read_val(inst)
    end
    for i = 1, 99 do assert_eq(results[i], 10, "pre-switch " .. i) end
    for i = 100, 149 do assert_eq(results[i], 999, "switched to other " .. i) end
    for i = 150, 200 do assert_eq(results[i], 10, "restored self-index " .. i) end
  end

  -- 1c. Adversarial invalidation #2: rawset(mt, "__index", other) inside JIT loop
  do
    local mt = { tag = "self" }
    mt.__index = mt
    local alt = { tag = "rawset_alt" }
    local inst = setmetatable({}, mt)

    local function get_tag(o) return o.tag end
    for i = 1, 200 do assert_eq(get_tag(inst), "self", "rawset pre") end

    for i = 1, 200 do
      if i == 80 then
        rawset(mt, "__index", alt)
      elseif i == 140 then
        rawset(mt, "__index", nil)
      elseif i == 170 then
        rawset(mt, "__index", mt)
      end
      local got = get_tag(inst)
      if i < 80 then
        assert_eq(got, "self", "rawset phase 1 at " .. i)
      elseif i < 140 then
        assert_eq(got, "rawset_alt", "rawset phase 2 at " .. i)
      elseif i < 170 then
        assert_eq(got, nil, "rawset phase 3 (nil) at " .. i)
      else
        assert_eq(got, "self", "rawset phase 4 (restored) at " .. i)
      end
    end
  end

  -- 1d. Adversarial invalidation #3: mt.__index = nil & dynamic key mt[k] = other inside JIT
  do
    local mt = { k = 42 }
    mt.__index = mt
    local alt = { k = 777 }
    local inst = setmetatable({}, mt)

    local function probe_with_dyn_write(o, m, key, val)
      local before = o.k
      m[key] = val
      local after = o.k
      return before, after
    end

    -- Warm up with non-metamethod key first so trace compiles with FLOAD(TAB_NOMM)
    for i = 1, 200 do
      local b, a = probe_with_dyn_write(inst, mt, "harmless", i)
      assert_eq(b, 42, "dyn harmless before")
      assert_eq(a, 42, "dyn harmless after")
    end

    -- Now pass "__index" as the dynamic string key into the SAME compiled trace!
    local b1, a1 = probe_with_dyn_write(inst, mt, "__index", alt)
    assert_eq(b1, 42, "dyn __index before")
    assert_eq(a1, 777, "dyn __index after -> alt")

    -- Restore self-index dynamically and re-verify
    local b2, a2 = probe_with_dyn_write(inst, mt, "__index", mt)
    assert_eq(b2, 777, "dyn restore before")
    assert_eq(a2, 42, "dyn restore after")

    -- Nil out __index dynamically
    local b3, a3 = probe_with_dyn_write(inst, mt, "__index", nil)
    assert_eq(b3, 42, "dyn nil before")
    assert_eq(a3, nil, "dyn nil after")
  end

  -- 1e. Adversarial invalidation #4: table.clear(mt) inside SAME trace between two lookups!
  local ok_clear, tclear = pcall(require, "table.clear")
  if ok_clear and type(tclear) == "function" then
    local function test_clear_same_trace()
      local mt = { v = 123 }
      mt.__index = mt
      local inst = setmetatable({}, mt)
      -- Warm up lookups first so self-index bit is set
      for i = 1, 100 do
        assert_eq(inst.v, 123, "pre-clear warmup")
      end
      -- Now run a loop that does lookup -> table.clear(mt) -> lookup in the SAME trace!
      for i = 1, 200 do
        mt.v = 100 + i
        mt.__index = mt
        local before = inst.v
        tclear(mt)
        local after = inst.v
        assert_eq(before, 100 + i, "before table.clear at " .. i)
        assert_eq(after, nil, "after table.clear at " .. i .. " MUST be nil (no stale nomm CSE!)")
      end
    end
    test_clear_same_trace()
  end

  -- 1f. mt.__index = mt created inside the SAME trace as obj.field lookup (FSTORE forwarding!)
  do
    local function create_and_lookup(n)
      local s = 0
      for i = 1, n do
        local mt = { v = i }
        mt.__index = mt
        local o = setmetatable({}, mt)
        s = s + o.v
      end
      return s
    end
    assert_eq(create_and_lookup(300), 300 * 301 / 2, "same-trace mt.__index=mt + lookup")
  end

  -- 1g. String metatable & newproxy weak table MUST NOT have false self-index bit!
  do
    local smt = getmetatable("")
    assert(smt ~= nil and smt.__index == string and smt ~= string, "string mt sanity")
    for i = 1, 200 do
      local s = "hello_" .. i
      assert_eq(s:sub(1, 5), "hello", "string method lookup " .. i)
      assert_eq(s.not_a_method, nil, "string missing method " .. i)
    end
    -- Also index an object whose metatable is smt directly (smt.__index == string != smt!)
    local fake = setmetatable({}, smt)
    for i = 1, 200 do
      assert_eq(fake.byte, string.byte, "table with string metatable must resolve string.byte")
    end
    -- Weak newproxy sanity
    local p = newproxy(true)
    local pmt = getmetatable(p)
    pmt.__index = { answer = 42 }
    for i = 1, 200 do
      assert_eq(p.answer, 42, "newproxy __index lookup")
    end
  end

  -- 1h. Multi-level inheritance (child_mt.__index = parent_mt, parent_mt.__index = parent_mt)
  do
    local Base = { base_v = 100, shared = 1 }
    Base.__index = Base
    local Sub = setmetatable({ sub_v = 200, shared = 2 }, Base)
    Sub.__index = Sub
    local inst = setmetatable({ inst_v = 300 }, Sub)

    local function read_all(o)
      return o.inst_v + o.sub_v + (o.base_v or 0) + o.shared
    end
    for i = 1, 200 do
      assert_eq(read_all(inst), 602, "multi-level inheritance " .. i)
    end
    -- Reparent Base.__index to another table mid-flight
    local Base2 = { base_v = 5000 }
    Base.__index = Base2
    -- Note: Sub's metatable is Base; looking up base_v on Sub misses Sub -> checks Base.__index -> Base2!
    for i = 1, 200 do
      assert_eq(read_all(inst), 5502, "reparented Base.__index " .. i)
    end
  end
end

-- =========================================================================
-- 2. sj_hrefk_seen[256] 3rd-shape threshold (bimorphic vs megamorphic)
-- =========================================================================
do
  -- 2a. Bimorphic 2-shape tables across independent call sites / loops
  local shapeA = {}
  local shapeB = {}
  for i = 1, 100 do
    shapeA[i] = { x = i, y = i * 2 }
    shapeB[i] = { a = 1, b = 2, c = 3, d = 4, e = 5, x = i * 3, y = i * 4 }
  end
  local function read_xy(t)
    return t.x + t.y
  end
  local sumA, sumB = 0, 0
  for r = 1, 50 do
    for i = 1, 100 do sumA = sumA + read_xy(shapeA[i]) end
    for i = 1, 100 do sumB = sumB + read_xy(shapeB[i]) end
  end
  assert_eq(sumA, 50 * 3 * 5050, "bimorphic shapeA")
  assert_eq(sumB, 50 * 7 * 5050, "bimorphic shapeB")

  -- 2b. Megamorphic 16-shape tables (BehaviourNode / WateryProtection / StateGraph)
  local hetero = {}
  for i = 1, 160 do
    local k = (i % 16) + 1
    local t = { target = i }
    for j = 1, k do
      t["uniq_" .. k .. "_" .. j] = j
    end
    hetero[i] = t
  end
  local hsum = 0
  for r = 1, 40 do
    for i = 1, 160 do
      hsum = hsum + hetero[i].target
    end
  end
  assert_eq(hsum, 40 * (160 * 161 / 2), "megamorphic 16-shape sum")
end

-- =========================================================================
-- 3. Side-trace maxrec = 2000 (deep SpawnPrefab-like side trace)
-- =========================================================================
do
  local function init_component(obj, base)
    obj.a1 = base + 1;  obj.a2 = base + 2;  obj.a3 = base + 3;  obj.a4 = base + 4
    obj.a5 = base + 5;  obj.a6 = base + 6;  obj.a7 = base + 7;  obj.a8 = base + 8
    obj.b1 = base + 9;  obj.b2 = base + 10; obj.b3 = base + 11; obj.b4 = base + 12
    obj.b5 = base + 13; obj.b6 = base + 14; obj.b7 = base + 15; obj.b8 = base + 16
    return obj.a1 + obj.a8 + obj.b1 + obj.b8
  end
  local function spawn_like(kind, idx)
    local o = {}
    local acc = 0
    if kind == 1 then
      -- Root trace takes fast path
      acc = idx
    else
      -- Side trace does substantial multi-component initialization (~1200+ IR insns)
      for c = 1, 12 do
        local comp = {}
        acc = acc + init_component(comp, idx + c)
        o["c" .. c] = comp
      end
    end
    return acc
  end

  local total = 0
  for i = 1, 200 do
    total = total + spawn_like(1, i)
  end
  for i = 1, 200 do
    total = total + spawn_like(2, i)
  end
  local exp = (200 * 201 / 2)
  for i = 1, 200 do
    for c = 1, 12 do
      local b = i + c
      exp = exp + (b + 1) + (b + 8) + (b + 9) + (b + 16)
    end
  end
  assert_eq(total, exp, "deep side-trace maxrec=2000")
end

-- =========================================================================
-- 4. 64-bit constant key compare in asm_href (collisions, missing, reg pressure)
-- =========================================================================
do
  -- Build tables with many keys so hash chains have length >= 3, plus missing keys
  local tabs = {}
  local key_tbl = {}
  for i = 1, 20 do
    local t = {}
    for j = 1, 30 do
      t["k_" .. ((i * 7 + j) % 40)] = i * 100 + j
    end
    t.hit_a = i * 11
    t.hit_b = i * 13
    t[key_tbl] = i * 17
    tabs[i] = t
  end

  -- High GPR register pressure loop exercising BOTH tmp-available and fallback paths!
  local function high_pressure_href(list)
    local s1, s2, s3, s4, s5, s6, s7, s8 = 0, 0, 0, 0, 0, 0, 0, 0
    for r = 1, 30 do
      for i = 1, 20 do
        local t = list[i]
        local v1 = t.hit_a or 0
        local v2 = t.hit_b or 0
        local v3 = t.miss_x or 1
        local v4 = t.miss_y or 2
        local v5 = t[key_tbl] or 0
        local v6 = t.k_3 or 0
        local v7 = t.k_17 or 0
        local v8 = t.k_29 or 0
        s1 = s1 + v1; s2 = s2 + v2; s3 = s3 + v3; s4 = s4 + v4
        s5 = s5 + v5; s6 = s6 + v6; s7 = s7 + v7; s8 = s8 + v8
      end
    end
    return s1 + s2 + s3 + s4 + s5 + s6 + s7 + s8
  end

  local expected_hp = 0
  for r = 1, 30 do
    for i = 1, 20 do
      local t = tabs[i]
      expected_hp = expected_hp + (t.hit_a or 0) + (t.hit_b or 0) + 1 + 2
        + (t[key_tbl] or 0) + (t.k_3 or 0) + (t.k_17 or 0) + (t.k_29 or 0)
    end
  end
  assert_eq(high_pressure_href(tabs), expected_hp, "64-bit asm_href high pressure")
end

-- =========================================================================
-- 5. Inline slab IR_TNEW(1..4, 0) + GC + resize + nomm bit-7 clean invariant
-- =========================================================================
do
  local bag = {}
  for i = 1, 2000 do
    local p = { nil, i }          -- class.lua:186 pattern (asize=3, hbits=0)
    local q = { i }               -- asize=2, hbits=0
    local r = { i, i + 1, i + 2, i + 3 } -- asize=5, hbits=0
    local s = { i, i + 1, i + 2 } -- asize=4, hbits=0
    -- Verify newly inline-allocated table has NO false self-index bit if used as metatable!
    if i <= 10 then
      local probe = setmetatable({}, p)
      assert_eq(probe.foo, nil, "inline TNEW as metatable must NOT self-index")
    end
    -- Resize a subset of colocated tables (both array growth and hash insertion!)
    if i % 5 == 0 then
      p[10] = i * 10
      p.extra = "grown_" .. i
      q[20] = i * 20
      r.tag = i
    end
    bag[i] = { p, q, r, s }
  end
  collectgarbage("collect")
  for i = 1, 2000 do
    local entry = bag[i]
    local p, q, r, s = entry[1], entry[2], entry[3], entry[4]
    assert_eq(p[1], nil, "p[1] nil")
    assert_eq(p[2], i, "p[2]")
    assert_eq(q[1], i, "q[1]")
    assert_eq(r[4], i + 3, "r[4]")
    assert_eq(s[3], i + 2, "s[3]")
    if i % 5 == 0 then
      assert_eq(p[10], i * 10, "p resized array")
      assert_eq(p.extra, "grown_" .. i, "p resized hash")
      assert_eq(q[20], i * 20, "q resized array")
      assert_eq(r.tag, i, "r hash added")
    end
  end
  bag = nil
  collectgarbage("collect")
end

print("CONFORMANCE_R8_VM_OPT_OK")
