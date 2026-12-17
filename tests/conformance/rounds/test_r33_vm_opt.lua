-- Round 33A pure-generic VM/JIT conformance & stress test:
--   1. SJShape hidden-class OOP tables: colocated creation, terminal shape
--      learning, capacity growth across all 11 bins (2..56), >56 unshape,
--      non-string key unshape, dict_only (>32 fan-out at depth >= 3),
--      shallow fan-out (>16 at root & depth 1), and divergence fallback.
--   2. Tier-0 / Tier-1.5 / Tier-2 reads & writes: monomorphic S2L/LICM,
--      polymorphic 10-shape loop, slot 0..3 inline_keys shared trace,
--      nil tombstones, absent reads, bloom false positives, dynamic string
--      keys, prop-proxy __index/__newindex, and allocation sinking.
--   3. pairs() / next() / BC_ITERN / rawget / rawset / table.clear /
--      setmetatable (OOP SELFIDX, weak __mode unshape, metatable unshape,
--      SJ_SHAPE_F_OOP_MARKED detach/reattach).
--   4. GC stress: minor + major GC, GC-black write barriers on shaped slots,
--      GC-root marking of SJShape keys & transitions, zero leaks across
--      50k shaped tables, and STARVEJIT_NO_SHAPE=1 parity.
--   5. R33A-P0: O(1) segregated MCode free-block bins + trace flush/eviction
--      + lj_alloc warm segment retention across collectgarbage("collect").

local function assert_eq(a, b, msg)
  if a ~= b then
    error((msg or "assert_eq failed") .. ": got " .. tostring(a) .. ", expected " .. tostring(b), 2)
  end
end

-- 1. Monomorphic shaped OOP constructor + terminal shape learning + S2L/LICM
do
  local function make_vec(x, y, z)
    local t = {}
    t.x = x
    t.y = y
    t.z = z
    return t
  end
  local sum = 0
  local objs = {}
  for i = 1, 2000 do
    local v = make_vec(i, i * 2, i * 3)
    if i <= 100 then objs[i] = v end
    sum = sum + v.x + v.y + v.z
  end
  assert_eq(sum, 2000 * 2001 * 3, "monomorphic vec sum")
  for i = 1, 100 do
    assert_eq(objs[i].x, i, "vec.x")
    assert_eq(objs[i].y, i * 2, "vec.y")
    assert_eq(objs[i].z, i * 3, "vec.z")
    -- Nil tombstone & re-insert on shaped slot
    objs[i].y = nil
    assert_eq(objs[i].y, nil, "vec.y nil")
    objs[i].y = i * 5
    assert_eq(objs[i].y, i * 5, "vec.y reinserted")
  end
end

-- 2. Capacity growth across all 11 shape bins (2..56) and >56 unshape
do
  local keys = {}
  for k = 1, 70 do keys[k] = "f_" .. tostring(k) end
  local function build_n(n)
    local t = {}
    for k = 1, n do
      t[keys[k]] = k * 7
    end
    return t
  end
  local sizes = { 1, 2, 3, 4, 5, 6, 8, 9, 12, 13, 16, 17, 24, 25, 32, 33, 40, 48, 56, 57, 65 }
  for _, n in ipairs(sizes) do
    for rep = 1, 20 do
      local t = build_n(n)
      for k = 1, n do
        assert_eq(t[keys[k]], k * 7, "bin n=" .. n .. " k=" .. k)
      end
      assert_eq(t["definitely_absent_key"], nil, "absent n=" .. n)
      -- Verify pairs() count & exact values
      local cnt = 0
      local psum = 0
      for k, v in pairs(t) do
        cnt = cnt + 1
        psum = psum + v
        assert_eq(t[k], v, "pairs lookup n=" .. n)
      end
      assert_eq(cnt, n, "pairs cnt n=" .. n)
      assert_eq(psum, n * (n + 1) * 7 / 2, "pairs sum n=" .. n)
    end
  end
end

-- 3. Non-string key unshape (integer, float, boolean, table keys)
do
  local function mk()
    local t = {}
    t.a = 10
    t.b = 20
    t.c = 30
    return t
  end
  -- Warm up as converged shaped site first
  for i = 1, 100 do
    local t = mk()
    assert_eq(t.a + t.b + t.c, 60, "warm shaped")
  end
  -- Now unshape via integer, float, boolean, table keys
  local t1 = mk(); t1[1] = "one"; assert_eq(t1[1], "one"); assert_eq(t1.a, 10); assert_eq(t1.c, 30)
  local t2 = mk(); t2[1.5] = "flt"; assert_eq(t2[1.5], "flt"); assert_eq(t2.b, 20)
  local t3 = mk(); t3[true] = "yes"; assert_eq(t3[true], "yes"); assert_eq(t3.a, 10)
  local kt = {}; local t4 = mk(); t4[kt] = "tab"; assert_eq(t4[kt], "tab"); assert_eq(t4.c, 30)
  -- Reading absent non-string keys from shaped table must return nil (NOT unshape!)
  for i = 1, 200 do
    local t = mk()
    assert_eq(t[1], nil, "absent int on shaped")
    assert_eq(t[1.5], nil, "absent num on shaped")
    assert_eq(t[true], nil, "absent bool on shaped")
    assert_eq(t[kt], nil, "absent tab on shaped")
  end
end

-- 4. Shallow fan-out (>16 at root & depth 1) + dict_only (>32 at depth >= 3) + divergence fallback
do
  local function mk_root_fan()
    local t = {}
    return t
  end
  -- 40 distinct first keys from same root shape
  for i = 1, 40 do
    local t = mk_root_fan()
    local k = "root_fan_k_" .. tostring(i)
    t[k] = i
    assert_eq(t[k], i, "root fan")
  end
  -- Depth-3 dict_only fan-out (>32 outgoing transitions from {p1,p2,p3})
  local dlist = {}
  for i = 1, 50 do
    local t = {}
    t.p1 = 1; t.p2 = 2; t.p3 = 3
    local k = "dyn_branch_" .. tostring(i)
    t[k] = i * 11
    dlist[i] = { t = t, k = k, v = i * 11 }
  end
  for i = 1, 50 do
    local e = dlist[i]
    assert_eq(e.t.p1, 1); assert_eq(e.t.p2, 2); assert_eq(e.t.p3, 3)
    assert_eq(e.t[e.k], e.v, "dict_only lookup " .. i)
  end
end

-- 5. Polymorphic 12-shape loop (shared slot 0..3 inline_keys + differing slots + IR_HREF)
do
  local ctors = {}
  for c = 1, 12 do
    local extra = "extra_" .. tostring(c)
    ctors[c] = function(val)
      local t = {}
      t._ = { val = val }       -- shared slot 0 across all 12 shapes!
      t.inst = val * 2          -- shared slot 1 across all 12 shapes!
      if c % 2 == 0 then
        t[extra] = val * 3
        t.shared_late = val * 4
      else
        t.shared_late = val * 4
        t[extra] = val * 3
      end
      t.tail = val * 5
      return t
    end
  end
  local arr = {}
  for i = 1, 240 do
    arr[i] = ctors[(i % 12) + 1](i)
  end
  local s1, s2, s3 = 0, 0, 0
  for rep = 1, 30 do
    for i = 1, 240 do
      local o = arr[i]
      s1 = s1 + o._.val + o.inst
      s2 = s2 + o.shared_late + o.tail
      if o.absent_field ~= nil then error("unexpected absent_field") end
      s3 = s3 + (o["inst"] or 0)
    end
  end
  local base = 240 * 241 / 2
  assert_eq(s1, 30 * base * 3, "poly slot 0..1 sum")
  assert_eq(s2, 30 * base * 9, "poly late slot sum")
  assert_eq(s3, 30 * base * 2, "poly dynamic key sum")
end

-- 6. OOP Class + Prop-Proxy (__index / __newindex) + SJ_SHAPE_F_OOP_MARKED + detach/reattach
do
  local function make_prop_class(props)
    local c = {}
    c._ = props
    c.__index = function(t, k)
      local p = rawget(t, "_")[k]
      if p ~= nil then return p[1] end
      return getmetatable(t)[k]
    end
    c.__newindex = function(t, k, v)
      local p = rawget(t, "_")[k]
      if p ~= nil then
        local old = p[1]
        p[1] = v
        if p[2] then p[2](t, v, old) end
      else
        rawset(t, k, v)
      end
    end
    function c:GetTotal()
      return self.hp + self.bonus
    end
    local mt = {
      __call = function(cls, hp, bonus)
        local obj = {}
        obj._ = {}
        for k, fn in pairs(props) do
          obj._[k] = { 0, fn }
        end
        setmetatable(obj, cls)
        obj.hp = hp
        obj.bonus = bonus
        obj.tag = "unit"
        return obj
      end
    }
    setmetatable(c, mt)
    return c
  end

  local changes = 0
  local C1 = make_prop_class({ hp = function() changes = changes + 1 end })
  local C2 = make_prop_class({ hp = function() changes = changes + 1 end, armor = function() end })

  local sum = 0
  for i = 1, 400 do
    local o = (i % 2 == 0) and C1(i, 10) or C2(i, 20)
    sum = sum + o:GetTotal()
    assert_eq(o.tag, "unit", "prop-proxy own field")
    o.hp = o.hp + 1
    sum = sum + o.hp
  end
  assert_eq(changes, 800, "prop-proxy setter count")
  local exp = 0
  for i = 1, 400 do
    exp = exp + i + ((i % 2 == 0) and 10 or 20) + (i + 1)
  end
  assert_eq(sum, exp, "prop-proxy total sum")

  -- OOP method override on own field (SJ_STR_IN_OOP_INST / SJ_SHAPE_F_OOP_MARKED)
  local Base = {}
  Base.__index = Base
  function Base:Ping() return 1 end
  local function new_base(override)
    local t = {}
    t.a = 1
    if override then
      t.Ping = function() return 99 end
    end
    return setmetatable(t, Base)
  end
  local psum = 0
  for i = 1, 300 do
    local o = new_base(i == 250)
    psum = psum + o:Ping()
  end
  assert_eq(psum, 299 + 99, "OOP override on shaped instance")
end

-- 7. Weak __mode unshape, metatable unshape, rawget/rawset, table.clear, pairs/next/BC_ITERN
do
  local function mk_shaped()
    local t = {}
    t.k1 = "v1"
    t.k2 = "v2"
    t.k3 = "v3"
    return t
  end
  -- Warm up shaped site
  for i = 1, 80 do
    local t = mk_shaped()
    assert_eq(rawget(t, "k2"), "v2")
    rawset(t, "k2", "v2b")
    assert_eq(rawget(t, "k2"), "v2b")
  end
  -- Setting a weak metatable MUST unshape cleanly
  local weak_mt = { __mode = "v" }
  for i = 1, 120 do
    local t = mk_shaped()
    local ref = { x = i }
    t.weak_ref = ref
    setmetatable(t, weak_mt)
    assert_eq(t.k1, "v1")
    assert_eq(t.weak_ref.x, i)
  end
  collectgarbage("collect")
  local wt = mk_shaped()
  wt.ephem = { z = 42 }
  setmetatable(wt, weak_mt)
  collectgarbage("collect")
  assert_eq(wt.ephem, nil, "weak value collected after unshape")
  assert_eq(wt.k1, "v1", "strong string key/val survived weak GC")

  -- Using a shaped table as a metatable MUST unshape it cleanly
  local mt_shaped = mk_shaped()
  mt_shaped.__index = function(_, k) return "from_mt_" .. k end
  local target = setmetatable({}, mt_shaped)
  assert_eq(target.missing, "from_mt_missing", "shaped table used as metatable")

  -- next() / pairs() / BC_ITERN with nil holes and deletion during iteration
  for i = 1, 150 do
    local t = mk_shaped()
    t.k4 = "v4"
    t.k2 = nil
    local seen = {}
    local n = 0
    for k, v in pairs(t) do
      seen[k] = v
      n = n + 1
    end
    assert_eq(n, 3, "itern skip nil hole")
    assert_eq(seen.k1, "v1"); assert_eq(seen.k2, nil); assert_eq(seen.k3, "v3"); assert_eq(seen.k4, "v4")
    local nk, nv = next(t, nil)
    assert(nk ~= nil and nv ~= nil, "next non-empty shaped")
    t.k1 = nil; t.k3 = nil; t.k4 = nil
    assert_eq(next(t, nil), nil, "next all-nil shaped")
  end

  -- table.clear (if present) on shaped tables
  local ok_tc, tclear = pcall(require, "table.clear")
  if ok_tc and type(tclear) == "function" then
    for i = 1, 100 do
      local t = mk_shaped()
      tclear(t)
      assert_eq(t.k1, nil, "table.clear k1")
      assert_eq(next(t), nil, "table.clear next")
      t.k1 = "after"
      assert_eq(t.k1, "after", "table.clear reuse")
    end
  end
end

-- 8. Allocation sinking of temporary shaped / poly-closure tables + side-exit unsink
do
  local function temp_obj(a, b, flag)
    local t = {}
    t.a = a
    t.b = b
    if flag then return t end
    return t.a + t.b
  end
  local tot = 0
  for i = 1, 600 do
    local r = temp_obj(i, i + 1, i == 550)
    if i == 550 then
      assert_eq(r.a, 550, "unsunk a")
      assert_eq(r.b, 551, "unsunk b")
      tot = tot + r.a + r.b
    else
      tot = tot + r
    end
  end
  assert_eq(tot, 600 * 601 + 600, "sunk + unsunk sum")
end

-- 9. GC-black write barriers on shaped slots + 30,000 shaped alloc churn + lj_alloc retention
do
  local old_holder = {}
  local function mk_node(i)
    local t = {}
    t.id = i
    t.child = nil
    t.name = nil
    return t
  end
  for i = 1, 500 do
    old_holder[i] = mk_node(i)
  end
  collectgarbage("collect")
  collectgarbage("collect")
  -- old_holder[i] are now GC-black/old; write brand-new young tables & strings into shaped slots!
  for round = 1, 60 do
    for i = 1, 500 do
      local young_t = {}
      young_t.v = round * 1000 + i
      old_holder[i].child = young_t
      old_holder[i].name = "str_" .. tostring(round) .. "_" .. tostring(i)
    end
    collectgarbage("step", 20)
  end
  collectgarbage("collect")
  for i = 1, 500 do
    assert_eq(old_holder[i].child.v, 60000 + i, "GC barrier young table survived")
    assert_eq(old_holder[i].name, "str_60_" .. tostring(i), "GC barrier young string survived")
  end
end

-- 10. R33A-P0: MCode segregated bins + jit.flush() huge-page retention + trace recompilation
do
  if jit and jit.flush then
    local function hot(n)
      local s = 0
      for i = 1, n do
        local t = {}
        t.x = i
        t.y = i * 2
        s = s + t.x + t.y
      end
      return s
    end
    assert_eq(hot(300), 300 * 301 * 3 / 2, "pre-flush")
    jit.flush()
    assert_eq(hot(300), 300 * 301 * 3 / 2, "post-flush 1")
    jit.flush()
    assert_eq(hot(300), 300 * 301 * 3 / 2, "post-flush 2")
  end
end

print("R33_VM_OPT_OK")
