-- Round 25A VM/JIT Generic Optimization & Crash-Fix Regression Tests
-- Covers:
--  1. Coordinator live-crash fix: Tier-2 -> Tier-1 Lua sj_jit_ccall after frame
--     return (jit_base < saved_base) + debug.traceback / debug.getinfo / error()
--  2. Colocated hbits=4,5 (448B, 832B) hash tables: creation, skeleton cloning,
--     grow past hbits=5, pairs()/next() fidelity, and GC sweep/freelist reuse
--  3. Tier-2 dead ASTORE nil elision ({nil, v}), guaranteed-white TBAR GC safety,
--     and PROTO_CLC_POLY heterogeneous constructor HREF
--  4. Tier-1.5 STUB_TGETS_IC OOP absent-field + mt2 __index mutation invalidation
--  5. Tier-1.5 STUB_TSETS_IC skeleton tombstone fill with mt (nomm vs __newindex)
--  6. Tier-1.5 FF_string_lower (already-lower, upper, empty, non-ASCII, number)
--  7. Tier-1.5 FF_table_remove (NOBARRIER on black tables, 1-arg, 2-arg, sparse)
--  8. Tier-1.5 STUB_TGETV / STUB_TSETV GC-object keys (insert, overwrite, nil,
--     black-table barrier, metatable fallback, hash collisions)
--  9. Tier-1.5 STUB_LOOP_T2 PROTO_NOJIT guard + dynamic jit.on re-enable

local sj = starvejit

-- =========================================================================
-- 1. sj_jit_ccall Tier-2 -> Tier-1 Lua after return-to-outer-frame + debug
-- =========================================================================
do
  local function t1_inspector(x, do_err)
    local tb = debug.traceback("probe", 1)
    assert(type(tb) == "string" and #tb > 0)
    local info = debug.getinfo(2, "nSl")
    assert(info ~= nil)
    if do_err then
      error("intentional_t1_err_" .. tostring(x))
    end
    return x + 1
  end
  if sj then sj.off(t1_inspector) end

  local function inner_ret(i)
    local a, b, c, d = i + 1, i + 2, i + 3, i + 4
    return a + b + c + d
  end

  -- Trace starts inside inner_ret (or outer), returns to outer frame where
  -- jit_base < saved_base, then calls Tier-1 Lua t1_inspector (fixed-arg).
  local function outer_fixed(n, do_err_at)
    local acc = 0
    for i = 1, n do
      local v = inner_ret(i)
      acc = acc + t1_inspector(v, i == do_err_at)
    end
    return acc
  end

  local function t1_vararg(...)
    local tb = debug.traceback("vprobe", 1)
    assert(type(tb) == "string" and #tb > 0)
    local a, b = ...
    if b then error("intentional_vararg_err") end
    return a * 2
  end
  if sj then sj.off(t1_vararg) end

  local function outer_vararg(n, do_err_at)
    local acc = 0
    for i = 1, n do
      local v = inner_ret(i)
      acc = acc + t1_vararg(v, i == do_err_at)
    end
    return acc
  end

  -- Warm up Tier-1.5 for callees first
  for i = 1, 30 do
    t1_inspector(i, false)
    t1_vararg(i, false)
  end

  -- Trigger Tier-2 traces calling Tier-1 fixed-arg & vararg with debug.traceback
  local r1 = outer_fixed(200, -1)
  assert(r1 == 200 * (2 * 201 + 10) + 200)
  local ok1, err1 = pcall(outer_fixed, 200, 150)
  assert(not ok1 and tostring(err1):find("intentional_t1_err_", 1, true))

  local r2 = outer_vararg(200, -1)
  assert(r2 == 2 * (200 * (2 * 201 + 10)))
  local ok2, err2 = pcall(outer_vararg, 200, 150)
  assert(not ok2 and tostring(err2):find("intentional_vararg_err", 1, true))

  -- Also test stack growth inside Tier-1 callee called from Tier-2 trace
  local function deep_t1(depth)
    if depth <= 0 then
      return #debug.traceback("deep", 1)
    end
    local a, b, c, d = depth, depth + 1, depth + 2, depth + 3
    return deep_t1(depth - 1) + (a + b + c + d) * 0
  end
  if sj then sj.off(deep_t1) end
  for i = 1, 30 do deep_t1(2) end
  local function outer_grow()
    local s = 0
    for i = 1, 120 do
      local d = (i == 100) and 60 or 2
      s = s + (deep_t1(d) > 0 and 1 or 0)
    end
    return s
  end
  assert(outer_grow() == 120)
end

-- =========================================================================
-- 2. Colocated hbits=4,5 (448B, 832B) tables + skeleton + grow + GC sweep
-- =========================================================================
do
  local function make_h4(i)
    local t = {}
    t.k01 = i;     t.k02 = i + 1; t.k03 = i + 2; t.k04 = i + 3
    t.k05 = i + 4; t.k06 = i + 5; t.k07 = i + 6; t.k08 = i + 7
    t.k09 = i + 8; t.k10 = i + 9; t.k11 = i + 10; t.k12 = i + 11
    t.k13 = i + 12; t.k14 = i + 13
    return t
  end

  local function make_h5(i)
    local t = {}
    t.f01 = i;      t.f02 = i + 1;  t.f03 = i + 2;  t.f04 = i + 3
    t.f05 = i + 4;  t.f06 = i + 5;  t.f07 = i + 6;  t.f08 = i + 7
    t.f09 = i + 8;  t.f10 = i + 9;  t.f11 = i + 10; t.f12 = i + 11
    t.f13 = i + 12; t.f14 = i + 13; t.f15 = i + 14; t.f16 = i + 15
    t.f17 = i + 16; t.f18 = i + 17; t.f19 = i + 18; t.f20 = i + 19
    t.f21 = i + 20; t.f22 = i + 21; t.f23 = i + 22; t.f24 = i + 23
    return t
  end

  local live = {}
  for i = 1, 600 do
    local t4 = make_h4(i)
    local t5 = make_h5(i)
    -- Verify pairs count & values
    if i == 1 or i == 100 or i == 600 then
      local c4, s4 = 0, 0
      for _, v in pairs(t4) do c4 = c4 + 1; s4 = s4 + v end
      assert(c4 == 14 and s4 == 14 * i + 91)
      local c5, s5 = 0, 0
      for _, v in pairs(t5) do c5 = c5 + 1; s5 = s5 + v end
      assert(c5 == 24 and s5 == 24 * i + 276)
    end
    -- Grow colocated hbits=4 -> hbits=5 -> hbits=6 (separated) + array part!
    if i % 50 == 0 then
      for j = 1, 45 do t4["extra_" .. j] = j end
      for j = 1, 10 do t4[j] = j * 10 end
      assert(t4.k01 == i and t4.k14 == i + 13 and t4.extra_45 == 45 and t4[10] == 100)
      for j = 1, 45 do t5["more_" .. j] = j end
      assert(t5.f01 == i and t5.f24 == i + 23 and t5.more_45 == 45)
    end
    live[(i % 64) + 1] = (i % 2 == 0) and t4 or t5
  end
  collectgarbage("collect")
  -- Reuse freed 448B / 832B slab slots across multiple GC cycles
  for cyc = 1, 3 do
    for i = 1, 400 do
      local t4 = make_h4(i)
      local t5 = make_h5(i)
      assert(t4.k14 == i + 13 and t5.f24 == i + 23)
    end
    collectgarbage("collect")
  end
end

-- =========================================================================
-- 3. Tier-2 dead ASTORE nil ({nil, v}), guaranteed-white TBAR, poly Class
-- =========================================================================
do
  local function mk_class(ctor, props)
    local c = {}
    c.__index = c
    c._ctor = ctor
    local mt = {}
    mt.__call = function(class_tbl, ...)
      local obj = {}
      if props ~= nil then
        obj._ = {}
        for k, v in pairs(props) do
          obj._[k] = { nil, v }
        end
      end
      setmetatable(obj, c)
      if c._ctor then c._ctor(obj, ...) end
      return obj
    end
    setmetatable(c, mt)
    return c
  end

  local classes = {}
  for ci = 1, 8 do
    local props = (ci % 2 == 0) and {
      a = function() return ci end,
      b = function() return ci + 1 end,
      c = function() return ci + 2 end,
    } or nil
    classes[ci] = mk_class(function(self, x)
      self.x = x
      for f = 1, ci * 2 do self["f" .. f] = x + f end
    end, props)
  end

  -- Make a long-lived OLD/BLACK container table to stress guaranteed-white TBAR!
  local black_holder = {}
  collectgarbage("collect")
  collectgarbage("collect")

  for i = 1, 600 do
    local ci = (i % 8) + 1
    local obj = classes[ci](i)
    assert(obj.x == i)
    if ci % 2 == 0 then
      assert(obj._.a[1] == nil and obj._.a[2]() == ci)
      assert(obj._.b[1] == nil and obj._.b[2]() == ci + 1)
      assert(obj._.c[1] == nil and obj._.c[2]() == ci + 2)
    end
    -- Store fresh white table into old/black holder repeatedly during incremental GC!
    local k = "slot_" .. (i % 32)
    black_holder[k] = { nil, obj }
    if i % 25 == 0 then collectgarbage("step", 20) end
  end
  collectgarbage("collect")
  for s = 0, 31 do
    local entry = black_holder["slot_" .. s]
    assert(type(entry) == "table" and entry[1] == nil and type(entry[2]) == "table")
    assert(type(entry[2].x) == "number")
  end
end

-- =========================================================================
-- 4. Tier-1.5 STUB_TGETS_IC OOP absent-field + mt2 __index invalidation
-- =========================================================================
do
  local Base = {}; Base.__index = Base
  local Sub = setmetatable({}, Base); Sub.__index = Sub
  local objs = {}
  for i = 1, 8 do objs[i] = setmetatable({ val = i }, Sub) end

  local function probe_absent(list)
    local cnt = 0
    for i = 1, #list do
      local o = list[i]
      if o.OnStop then cnt = cnt + o.OnStop end
      if o.missing then cnt = cnt + 1 end
    end
    return cnt
  end
  if sj then sj.off(probe_absent) end
  for w = 1, 50 do assert(probe_absent(objs) == 0) end

  -- Now dynamically install an __index metatable on Base (invalidates sj_mt2_index_epoch!)
  local Root = { OnStop = 7 }
  Root.__index = Root
  setmetatable(Base, Root)
  assert(probe_absent(objs) == 8 * 7)
  -- Also test setting OnStop directly on Base
  Base.OnStop = 11
  assert(probe_absent(objs) == 8 * 11)
end

-- =========================================================================
-- 5. Tier-1.5 STUB_TSETS_IC skeleton tombstone fill (nomm vs __newindex)
-- =========================================================================
do
  local NoNI = {}; NoNI.__index = NoNI
  local ni_hits = 0
  local WithNI = {}
  WithNI.__index = WithNI
  WithNI.__newindex = function(t, k, v)
    ni_hits = ni_hits + 1
    rawset(t, k, v * 10)
  end

  local function fill_fields(mt, n)
    local acc = 0
    for i = 1, n do
      local t = setmetatable({}, mt)
      t.a = i; t.b = i + 1; t.c = i + 2; t.d = i + 3
      acc = acc + t.a + t.d
    end
    return acc
  end
  if sj then sj.off(fill_fields) end
  for w = 1, 30 do
    assert(fill_fields(NoNI, 10) == 140)
  end
  ni_hits = 0
  assert(fill_fields(WithNI, 10) == 1400)
  assert(ni_hits == 40)
end

-- =========================================================================
-- 6. Tier-1.5 FF_string_lower (lower, upper, empty, non-ASCII, numeric arg)
-- =========================================================================
do
  local slower = string.lower
  local function test_slower(inputs)
    local out = {}
    for i = 1, #inputs do
      out[i] = slower(inputs[i])
    end
    return out
  end
  if sj then sj.off(test_slower) end
  local sample = { "health", "Combat", "UPPER_123", "", "a_b_c_09", "\195\169ABC", 42 }
  for w = 1, 40 do
    local res = test_slower(sample)
    assert(res[1] == "health")
    assert(res[2] == "combat")
    assert(res[3] == "upper_123")
    assert(res[4] == "")
    assert(res[5] == "a_b_c_09")
    assert(res[6] == "\195\169abc")
    assert(res[7] == "42")
  end
end

-- =========================================================================
-- 7. Tier-1.5 FF_table_remove (black table NOBARRIER, 1-arg, 2-arg, sparse)
-- =========================================================================
do
  local tremove = table.remove
  local black_arr = { "a", "b", "c", "d" }
  collectgarbage("collect")
  collectgarbage("collect") -- promote black_arr to OLD/BLACK

  local function test_trem(arr)
    arr[1] = "w"; arr[2] = "x"; arr[3] = "y"; arr[4] = "z"
    local r1 = tremove(arr, 2) -- shift middle: "x"
    local r2 = tremove(arr)    -- pop end: "z"
    local r3 = tremove(arr, 1) -- shift front: "w"
    local r4 = tremove(arr)    -- pop last: "y"
    local r5 = tremove(arr)    -- empty: nil
    return r1, r2, r3, r4, r5
  end
  if sj then sj.off(test_trem) end
  for w = 1, 50 do
    local r1, r2, r3, r4, r5 = test_trem(black_arr)
    assert(r1 == "x" and r2 == "z" and r3 == "w" and r4 == "y" and r5 == nil)
    assert(#black_arr == 0 and next(black_arr) == nil)
  end
  -- Verify GC integrity of shifted white objects inside black_arr
  local function test_trem_gc(arr)
    arr[1] = { id = 1 }; arr[2] = { id = 2 }; arr[3] = { id = 3 }
    local popped = tremove(arr, 1)
    return popped.id
  end
  if sj then sj.off(test_trem_gc) end
  for w = 1, 40 do assert(test_trem_gc(black_arr) == 1) end
  collectgarbage("collect")
  assert(black_arr[1].id == 2 and black_arr[2].id == 3 and black_arr[3] == nil)

  -- Sparse / hash-part fallback
  local function test_trem_sparse()
    local sp = { [1] = 10, [2] = 20, [100] = 999 }
    local v = tremove(sp, 1)
    return v, sp[1], sp[2], sp[100]
  end
  if sj then sj.off(test_trem_sparse) end
  for w = 1, 35 do
    local v, s1, s2, s100 = test_trem_sparse()
    assert(v == 10 and s1 == 20 and s2 == nil and s100 == 999)
  end
end

-- =========================================================================
-- 8. Tier-1.5 STUB_TGETV / STUB_TSETV GC-object keys (barriers, MT, nil)
-- =========================================================================
do
  local keys = {}
  for i = 1, 32 do keys[i] = { id = i } end
  local black_map = {}
  for i = 1, 32 do black_map[keys[i]] = { v = i } end
  collectgarbage("collect")
  collectgarbage("collect")

  local function test_gckey_ops(m, ks)
    local sum = 0
    for i = 1, #ks do
      local k = ks[i]
      local cur = m[k]
      sum = sum + cur.v
      -- Overwrite with fresh white table into OLD/BLACK map (tests write barrier!)
      m[k] = { v = cur.v + 1 }
    end
    return sum
  end
  if sj then sj.off(test_gckey_ops) end
  for w = 1, 40 do
    local s = test_gckey_ops(black_map, keys)
    assert(s == 32 * 33 / 2 + (w - 1) * 32)
  end
  collectgarbage("collect")
  for i = 1, 32 do
    assert(black_map[keys[i]].v == i + 40)
  end

  -- Delete & re-insert GC keys + __index / __newindex metatable fallback
  local mt_gets, mt_sets = 0, 0
  local mtab = setmetatable({}, {
    __index = function(_, k) mt_gets = mt_gets + 1; return k.id * 100 end,
    __newindex = function(t, k, v) mt_sets = mt_sets + 1; rawset(t, k, v) end,
  })
  local function test_gckey_mt(t, k)
    local a = t[k]
    t[k] = a + 5
    local b = t[k]
    t[k] = nil
    local c = t[k]
    return a, b, c
  end
  if sj then sj.off(test_gckey_mt) end
  for w = 1, 35 do
    local a, b, c = test_gckey_mt(mtab, keys[1])
    assert(a == 100 and b == 105 and c == 100)
  end
  assert(mt_gets == 70 and mt_sets == 35)
end

-- =========================================================================
-- 9. Tier-1.5 STUB_LOOP_T2 PROTO_NOJIT guard + dynamic starvejit.on(fn)
-- =========================================================================
do
  local function loop_fn(n)
    local s = 0
    for i = 1, n do s = s + i end
    return s
  end
  if sj then sj.off(loop_fn) end
  for w = 1, 30 do assert(loop_fn(200) == 20100) end
  if sj then sj.on(loop_fn) end
  for w = 1, 200 do assert(loop_fn(200) == 20100) end
end

print("R25_VM_OPT_OK")
