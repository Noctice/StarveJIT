-- StarveJIT Conformance Suite: Tier-1/1.5/2 MJIT Tables, Inline Caches, OOP & Property-Proxy
-- Sections 8, 16-17, 19-22, 24, 27-31, 33-35, 37-39 (split from test_mjit.lua).

-- 8. Tables, Inline Caches, OOP self-indexing, Metamethods, GC & IC Epoch Invalidation!
do
  -- Self-indexing OOP class (DST Class() pattern)
  local function make_class(name, bonus)
    local C = {}
    C.__index = C
    function C:compute(x)
      return self.base + x + bonus
    end
    C.name = name
    return C
  end

  local classes = {}
  for i = 1, 20 do
    classes[i] = make_class("Cls" .. i, i)
  end

  local function poly_dispatch(obj, x)
    return obj:compute(x) + obj.base
  end

  -- Run polymorphic dispatch across 20 classes (tests both IC hit and IC miss/update!)
  for iter = 1, 50 do
    for i = 1, 20 do
      local o = setmetatable({ base = i * 10 }, classes[i])
      assert(poly_dispatch(o, 5) == i * 10 + 5 + i + i * 10)
    end
  end

  -- GC & IC Epoch Invalidation Stress:
  -- Populate IC with a metatable, drop all references to the metatable, collectgarbage(),
  -- allocate fresh metatables (reusing freed memory!), and verify ZERO stale IC hits / UAF!
  local function read_magic(o)
    return o.magic
  end
  for round = 1, 30 do
    local mt = {}
    mt.__index = mt
    mt.magic = round * 100 + 7
    local obj = setmetatable({}, mt)
    for k = 1, 10 do
      assert(read_magic(obj) == round * 100 + 7)
    end
    -- Drop mt & obj and force full GC so mt is freed (bumping sj_mjit_gc_epoch!)
    mt = nil
    obj = nil
    collectgarbage("collect")
    -- Also mutate a live self-indexing metatable to verify SJ_TAB_SELFIDX_BIT invalidation!
    local mt2 = {}
    mt2.__index = mt2
    mt2.magic = 42
    local obj2 = setmetatable({}, mt2)
    assert(read_magic(obj2) == 42)
    mt2.__index = { magic = 99 }   -- Clears SJ_TAB_SELFIDX_BIT!
    assert(read_magic(obj2) == 99)
  end

  -- TGETB/TSETB/TGETV/TSETV including key 0 (StarveJIT Lua 5.1 hash-part parity!)
  local function arr_ops(t, idx, v)
    t[0] = v + 100
    t[1] = v
    t[2] = v + 1
    t[idx] = v + 2
    return t[0] + t[1] + t[2] + t[idx]
  end
  for i = 1, 20 do
    local t = { 1, 2, 3, 4 }
    assert(arr_ops(t, 3, i) == (i + 100) + i + (i + 1) + (i + 2))
  end

  -- __add, __sub, __eq, __lt, __le, __concat, __call, __newindex, __len
  local box_mt
  box_mt = {
    __add = function(a, b) return setmetatable({ v = a.v + b.v }, box_mt) end,
    __eq = function(a, b) return a.v == b.v end,
    __lt = function(a, b) return a.v < b.v end,
    __le = function(a, b) return a.v <= b.v end,
    __concat = function(a, b) return tostring(a.v) .. "-" .. tostring(b.v) end,
    __call = function(a, k) return a.v * k end,
    __newindex = function(a, k, val) rawset(a, "mm_" .. k, val) end,
  }
  local function mm_exercise(a, b)
    local c = a + b
    local eq = (a == setmetatable({ v = a.v }, box_mt))
    local lt = (a < b)
    local le = (a <= b)
    local cat = a .. b
    local callv = a(3)
    a.extra = 77
    return c.v, eq, lt, le, cat, callv, a.mm_extra
  end
  for i = 1, 20 do
    local a = setmetatable({ v = 10 }, box_mt)
    local b = setmetatable({ v = 25 }, box_mt)
    local cv, eq, lt, le, cat, callv, mmex = mm_exercise(a, b)
    assert(cv == 35 and eq == true and lt == true and le == true and
           cat == "10-25" and callv == 30 and mmex == 77)
  end
end

-- 16. V2 Dynamic String-Key STUB_TGETV / STUB_TSETV Fast Paths (hits, misses, MT, tombstones, GC)
do
  local function dyn_str_ops(t, k1, k2, k_miss, v)
    t[k1] = v
    local a = t[k1]
    local b = t[k_miss]
    t[k2] = { a = a, b = b }
    return a, b, t[k2].a
  end
  local plain = { alpha = 1, beta = 2 }
  for i = 1, 30 do
    local a, b, c = dyn_str_ops(plain, "alpha", "beta", "nonexistent_" .. i, i * 10)
    assert(a == i * 10 and b == nil and c == i * 10)
  end
  -- Table with __index & __newindex + tombstone test (setting nil then setting via TSETV must trigger __newindex!)
  local ni_log = {}
  local mt_tbl = setmetatable({ exist = 10 }, {
    __index = function(_, k) return "idx:" .. k end,
    __newindex = function(self, k, v) ni_log[#ni_log + 1] = k; rawset(self, k, v) end,
  })
  local function dyn_mm_ops(t, k_ex, k_new, v)
    local r1 = t[k_ex]
    local r2 = t[k_new]
    t[k_ex] = nil      -- tombstone!
    t[k_ex] = v        -- must fire __newindex because slot is tombstone!
    return r1, r2, t[k_ex]
  end
  for i = 1, 15 do
    ni_log = {}
    local r1, r2, r3 = dyn_mm_ops(mt_tbl, "exist", "missing", i + 100)
    assert(r2 == "idx:missing" and r3 == i + 100 and #ni_log == 1 and ni_log[1] == "exist")
    assert(r1 == (i == 1 and 10 or (i + 99)))
  end
end

-- 17. V3 Generic Property-Proxy Metatable Fast-Path (SJ_TAB_PROP_PROXY) Exhaustive Parity!
do
  local function pp_index(t, k)
    local p = rawget(t, "_")[k]
    if p ~= nil then
      return p[1]
    end
    return getmetatable(t)[k]
  end
  local function pp_newindex(t, k, v)
    local p = rawget(t, "_")[k]
    if p == nil then
      rawset(t, k, v)
    else
      local old = p[1]
      p[1] = v
      p[2](t, v, old)
    end
  end
  local function pp_onreadonly(t, v, old)
    assert(v == old, "Cannot change read only property")
  end

  local setter_log = {}
  local cls = { __index = pp_index, __newindex = pp_newindex }
  function cls:Sum()
    return self.a + self.b + self.temp
  end

  local function exercise_pp(i)
    local o = { _ = {
      temp = { 0, function(self, v, old) setter_log[#setter_log + 1] = old .. "->" .. v end },
      ro   = { 42, pp_onreadonly },
    } }
    setmetatable(o, cls)
    o.a = i
    o.b = i * 2
    o.temp = i + 5
    assert(o.a == i and o.b == i * 2 and o.temp == i + 5 and o.ro == 42)
    assert(o:Sum() == i + i * 2 + (i + 5))
    -- Read-only setter must still throw via exact Lua __newindex!
    o.ro = 42
    local ok_ro, err_ro = pcall(function() o.ro = 99 end)
    assert(not ok_ro and tostring(err_ro):find("Cannot change read only property", 1, true))
    -- Runtime addsetter / removesetter mutation on t._ (Insight-style dynamic props!)
    local dyn_hit = 0
    o._.dyn = { 10, function(_, v) dyn_hit = v end }
    o.dyn = 77
    assert(o.dyn == 77 and dyn_hit == 77)
    rawset(o, "dyn", o._.dyn[1])
    o._.dyn = nil
    o.dyn = 88
    assert(o.dyn == 88 and dyn_hit == 77)
    return o
  end

  -- Test across Interpreter, Tier-1, Tier-2, AND GC write barriers (old/black object + white fields)
  local keep = {}
  for i = 1, 80 do
    setter_log = {}
    local o = exercise_pp(i)
    assert(#setter_log == 1 and setter_log[1] == ("0->" .. tostring(i + 5)))
    if i == 10 then
      keep[1] = o
      collectgarbage("collect")  -- promote keep[1] to black/old
    end
  end
  -- Write young/white string key & table value onto old/black prop-proxy object -> verify GC barrier!
  local wkey = "white_key_" .. tostring(12345)
  local wval = { payload = "alive_after_gc" }
  keep[1][wkey] = wval
  wval = nil
  collectgarbage("collect")
  collectgarbage("collect")
  assert(keep[1][wkey].payload == "alive_after_gc")

  -- Monkey-patching _G.rawset must immediately bypass fast-path and invoke custom rawset!
  local custom_rawset_hits = 0
  local orig_rawset = rawset
  _G.rawset = function(t, k, v)
    custom_rawset_hits = custom_rawset_hits + 1
    return orig_rawset(t, k, v)
  end
  local o_mp = setmetatable({ _ = {} }, cls)
  o_mp.mp_field = 555
  _G.rawset = orig_rawset
  assert(custom_rawset_hits >= 1 and o_mp.mp_field == 555)

  -- Debug call hook must still observe __index / __newindex calls!
  local hook_calls = 0
  local o_hk = setmetatable({ _ = {} }, cls)
  debug.sethook(function() hook_calls = hook_calls + 1 end, "c")
  o_hk.hk_x = 12
  local hk_m = o_hk.Sum
  debug.sethook()
  assert(hook_calls >= 2 and hk_m == cls.Sum and o_hk.hk_x == 12)

  -- Custom __index / __newindex that looks similar MUST NOT falsely match!
  local custom_hits = 0
  local custom_cls = {
    __index = function(t, k) custom_hits = custom_hits + 1; return "custom:" .. k end,
    __newindex = function(t, k, v) custom_hits = custom_hits + 1; rawset(t, k, v + 1) end,
  }
  local o_c = setmetatable({ _ = {} }, custom_cls)
  o_c.z = 10
  assert(o_c.z == 11 and o_c.miss == "custom:miss" and custom_hits == 2)
end

-- 19. Track 17A: Per-closure TNEW(0,0) feedback (1-site, 2-site, template, presized, array) + TNEW(asize>0,0)
do
  -- Single-site template-eligible closure (same fixed string keys -> tpl_state == 3)
  local function make_fixed_obj(x)
    local o = {}
    o.a = x
    o.b = x + 1
    o.c = x + 2
    o.d = x + 3
    o.e = x + 4
    o.f = x + 5
    return o
  end
  -- Single-site polymorphic non-template closure (varying keys -> tpl_state == 4, hbits > 0)
  local function make_poly_obj(i)
    local o = {}
    o["k" .. (i % 7)] = i
    o["m" .. (i % 11)] = i * 2
    o["n" .. (i % 13)] = i * 3
    o["p" .. (i % 17)] = i * 4
    o["q" .. (i % 19)] = i * 5
    return o
  end
  -- Two-site closure (must NOT confuse site 1 and site 2 via fn->l.sj_tnew_pcoffs!)
  local function make_two_sites(i)
    local a = {}
    a.x = i; a.y = i + 1; a.z = i + 2
    local b = {}
    b[1] = i; b[2] = i + 1; b[3] = i + 2; b[4] = i + 3
    local c = { nil, i }  -- BC_TNEW(asize=3, hbits=0) -> STUB_TNEW_ARR
    return a, b, c
  end
  local s = 0
  for i = 1, 300 do
    local o1 = make_fixed_obj(i)
    local o2 = make_poly_obj(i)
    local a, b, c = make_two_sites(i)
    s = s + o1.a + o1.f + o2["k" .. (i % 7)] + a.z + b[4] + c[2]
  end
  assert(s > 0)
  -- Verify GC safety after many slab/skel allocations
  collectgarbage("collect")
end

-- 20. Track 17A: Tier-2 Property-Proxy Metatable Fast-Path + Live Invalidation + Coroutine Yield Safety
do
  local function pp_index(t, k)
    local p = rawget(t, "_")[k]
    if p ~= nil then return p[1] end
    return getmetatable(t)[k]
  end
  local function pp_newindex(t, k, v)
    local p = rawget(t, "_")[k]
    if p == nil then
      rawset(t, k, v)
    else
      local old = p[1]
      p[1] = v
      p[2](t, v, old)
    end
  end
  local base_cls = { base_val = 777 }
  base_cls.__index = base_cls
  local cls = setmetatable({ __index = pp_index, __newindex = pp_newindex }, base_cls)
  function cls:GetVal() return self.x + self.prop + self.base_val end

  -- Hot Tier-2 loop doing __newindex rawset + __index method + __index prop[1] + inheritance!
  local objs = {}
  for i = 1, 120 do
    local o = setmetatable({ _ = { prop = { i * 10, function() end } } }, cls)
    objs[i] = o
  end
  local acc = 0
  for round = 1, 4 do
    for i = 1, 120 do
      local o = objs[i]
      o.x = i + round          -- __newindex (first round: missing key -> rawset; later: direct hit)
      o.y = nil                -- missing key nil write (no-op)
      acc = acc + o:GetVal()   -- __index method + __index prop[1] + __index inherited base_val!
    end
  end
  assert(acc > 0)

  -- Live invalidation after Tier-2 traces AND Tier-1 prop-proxy paths are hot!
  local live_setter_calls = 0
  local hot_obj = objs[1]
  hot_obj._.fresh = { 5, function(self, v, old) live_setter_calls = live_setter_calls + (v - old) end }
  local function write_fresh(o, v) o.fresh = v; return o.fresh end
  for i = 1, 100 do
    assert(write_fresh(hot_obj, 5 + i) == 5 + i)
  end
  assert(live_setter_calls == 100)

  -- Coroutine yield inside a property setter MUST NOT corrupt `old` (cframe_canyield check)!
  local co_old_seen, co_v_seen = nil, nil
  local co_obj = setmetatable({ _ = {
    yp = { 100, function(self, v, old)
      co_old_seen = old
      co_v_seen = v
      coroutine.yield("YIELDED")
    end }
  } }, cls)
  local function set_in_co(o, v) o.yp = v; return o.yp end
  -- Warm up set_in_co into Tier-1 first!
  for i = 1, 40 do
    local dummy = setmetatable({ _ = { yp = { i, function() end } } }, cls)
    assert(set_in_co(dummy, i + 1) == i + 1)
  end
  local co = coroutine.create(function() return set_in_co(co_obj, 250) end)
  local ok1, yv = coroutine.resume(co)
  assert(ok1 and yv == "YIELDED" and co_old_seen == 100 and co_v_seen == 250)
  local ok2, rv = coroutine.resume(co)
  assert(ok2 and rv == 250 and co_obj.yp == 250)

  -- Live _G.getmetatable / _G.rawget / mt.__metatable mutation after hot Tier-1/Tier-2!
  local orig_getmt = getmetatable
  local custom_mt_tbl = { GetVal = function() return 99999 end }
  _G.getmetatable = function() return custom_mt_tbl end
  assert(objs[2]:GetVal() == 99999)
  _G.getmetatable = orig_getmt
  assert(objs[2]:GetVal() ~= 99999)

  -- Adding __metatable on cls must immediately disable prop-proxy __index bypass!
  cls.__metatable = { GetVal = function() return 88888 end }
  assert(objs[3]:GetVal() == 88888)
  cls.__metatable = nil
end

-- 21. Track 17A: Tier-1.5 BC_GGET IC Invalidation (_G rehash, nil + __index, setfenv, jit.flush)
do
  _G.__sj_gget_ic_val = 42
  local function read_g()
    return __sj_gget_ic_val
  end
  for i = 1, 60 do assert(read_g() == 42) end
  -- Force _G rehash by inserting 250 fresh globals
  for i = 1, 250 do _G["__sj_rehash_g_" .. i] = i end
  _G.__sj_gget_ic_val = 99
  for i = 1, 30 do assert(read_g() == 99) end
  -- Swap function environment via setfenv!
  local env2 = { __sj_gget_ic_val = 777 }
  setfenv(read_g, env2)
  for i = 1, 30 do assert(read_g() == 777) end
  -- Environment with __index when key becomes nil
  setmetatable(env2, { __index = function() return 1234 end })
  env2.__sj_gget_ic_val = nil
  for i = 1, 30 do assert(read_g() == 1234) end
  -- Clean up _G
  _G.__sj_gget_ic_val = nil
  for i = 1, 250 do _G["__sj_rehash_g_" .. i] = nil end
  if jit and jit.flush then
    jit.flush()
    assert(read_g() == 1234)
  end
end

-- 22. Track 17A: Tier-1.5 Inline TSETS/TSETV Empty-Slot + Collision + Tombstone + GC Barrier
do
  local function fill_and_mutate(t, prefix)
    t.f1 = 1; t.f2 = 2; t.f3 = 3; t.f4 = 4
    t.f5 = 5; t.f6 = 6; t.f7 = 7; t.f8 = 8
    t.f3 = nil          -- create tombstone
    t.f3 = 33           -- tombstone reuse!
    t.missing_nil = nil -- nil to missing key = no-op
    t[prefix .. "a"] = { v = 10 }
    t[prefix .. "b"] = { v = 20 }
    t[prefix .. "a"] = nil
    t[prefix .. "a"] = { v = 100 }
    return t.f1 + t.f3 + t.f8 + t[prefix .. "a"].v + t[prefix .. "b"].v
  end
  local old_t = {}
  old_t.seed = 1
  collectgarbage("collect")  -- promote old_t to black/old
  for i = 1, 80 do
    local fresh = {}
    assert(fill_and_mutate(fresh, "p" .. i .. "_") == 1 + 33 + 8 + 100 + 20)
    if i % 10 == 0 then
      assert(fill_and_mutate(old_t, "old_" .. i .. "_") == 1 + 33 + 8 + 100 + 20)
      collectgarbage("step", 5)
    end
  end
  collectgarbage("collect")
  assert(old_t.old_80_a.v == 100 and old_t.old_80_b.v == 20)
end

-- 24. Track 17A: lj_tab_isempty / next(t) / table.remove (Draining Hash, [false] key, Edge Cases!)
do
  -- 24a. Drain a 1024-entry hash table one-by-one checking BOTH `next(t) == nil` and `not next(t)`!
  local function drain_test(use_bool_cmp)
    local h = {}
    local keys = {}
    for i = 1, 600 do
      local k = "ent_" .. i
      h[k] = i
      keys[i] = k
    end
    local non_empty_cnt, empty_cnt = 0, 0
    for i = 1, 600 do
      h[keys[i]] = nil
      if use_bool_cmp then
        if not next(h) then empty_cnt = empty_cnt + 1 else non_empty_cnt = non_empty_cnt + 1 end
      else
        if next(h) == nil then empty_cnt = empty_cnt + 1 else non_empty_cnt = non_empty_cnt + 1 end
      end
    end
    assert(non_empty_cnt == 599 and empty_cnt == 1)
  end
  for r = 1, 4 do
    drain_test(false)
    drain_test(true)
  end

  -- 24b. CRITICAL semantic edge case: table with ONLY `[false] = 1`!
  -- `next(t) == nil` MUST be false, while `if next(t) then` MUST be false (because key `false` is falsy)!
  local tf = { [false] = 123 }
  local function check_false_key(t)
    local is_nil = (next(t) == nil)
    local is_truthy = false
    if next(t) then is_truthy = true end
    return is_nil, is_truthy
  end
  for i = 1, 200 do
    local is_nil, is_truthy = check_false_key(tf)
    assert(is_nil == false and is_truthy == false)
  end
  -- Now switch from normal table to [false] table inside a hot Tier-2 loop!
  local normal_t = { a = 1 }
  for i = 1, 200 do
    local cur = (i == 180) and tf or normal_t
    local is_nil, is_truthy = check_false_key(cur)
    if i == 180 then
      assert(is_nil == false and is_truthy == false)
    else
      assert(is_nil == false and is_truthy == true)
    end
  end

  -- 24c. table.remove fast path in Tier-1 (pop, shift, empty, out-of-range, nil pos)
  local function test_tremove()
    local a = { 10, 20, 30, 40, 50 }
    assert(table.remove(a) == 50 and #a == 4)
    assert(table.remove(a, 1) == 10 and #a == 3 and a[1] == 20 and a[3] == 40)
    assert(table.remove(a, nil) == 40 and #a == 2)
    assert(table.remove(a, 0) == nil and #a == 2)
    assert(table.remove(a, 99) == nil and #a == 2)
    assert(select("#", table.remove(a, 99)) == 0)
    local empty = {}
    assert(select("#", table.remove(empty)) == 0)
    return a[1] + a[2]
  end
  for i = 1, 60 do
    assert(test_tremove() == 50)
  end
end

-- 27. Track 18A: 1-Byte g->sj_prop_builtins_ok Live Invalidation (All 4 Tiers) + Polymorphic hmask IR_HREF
do
  local function pp_idx(t, k)
    local p = rawget(t, "_")[k]
    if p ~= nil then return p[1] end
    return getmetatable(t)[k]
  end
  local function pp_newidx(t, k, v)
    local p = rawget(t, "_")[k]
    if p == nil then
      rawset(t, k, v)
    else
      local old = p[1]
      p[1] = v
      p[2](t, v, old)
    end
  end
  local cls = { __index = pp_idx, __newindex = pp_newidx }
  function cls:Read() return self.val end

  -- Create objects with 4 different hmask sizes (polymorphic hmask test for IR_HREF(t, pkey)!)
  local poly_objs = {}
  local sizes = { 1, 4, 16, 40 }
  for i = 1, 160 do
    local o = { _ = { val = { i, function() end } } }
    local nf = sizes[((i - 1) % 4) + 1]
    for f = 1, nf do o["pad_" .. f] = f end
    setmetatable(o, cls)
    poly_objs[i] = o
  end

  local s = 0
  for r = 1, 3 do
    for i = 1, 160 do
      local o = poly_objs[i]
      o.dyn_w = i + r
      s = s + o:Read() + o.dyn_w
    end
  end
  assert(s > 0)

  -- Live invalidation of g->sj_prop_builtins_ok INSIDE an already-compiled hot Tier-2 trace!
  local orig_rawget = rawget
  local orig_rawset = rawset
  local orig_getmt = getmetatable
  local rg_hits, rs_hits, gm_hits = 0, 0, 0
  local patch_rg = function(t, k) rg_hits = rg_hits + 1; return orig_rawget(t, k) end
  local patch_rs = function(t, k, v) rs_hits = rs_hits + 1; return orig_rawset(t, k, v) end
  local patch_gm = function(t) gm_hits = gm_hits + 1; return orig_getmt(t) end

  -- 27a. Mutate _G.rawset via direct Tier-2 GSET mid-loop!
  for i = 1, 160 do
    local o = setmetatable({ _ = {} }, cls)
    if i == 120 then _G.rawset = patch_rs end
    o.k_live = i
  end
  _G.rawset = orig_rawset
  assert(rs_hits >= 41)

  -- 27b. Mutate _G["rawget"] via dynamic TSETV mid-loop!
  local k_rg = "rawget"
  for i = 1, 160 do
    local o = poly_objs[i]
    if i == 120 then _G[k_rg] = patch_rg end
    local v = o.val
    assert(v == i)
  end
  _G.rawget = orig_rawget
  assert(rg_hits >= 41)

  -- 27c. Mutate _G.getmetatable via C rawset(_G, ...) mid-loop!
  for i = 1, 160 do
    local o = poly_objs[i]
    if i == 120 then orig_rawset(_G, "getmetatable", patch_gm) end
    local m = o.Read
    assert(m == cls.Read)
  end
  _G.getmetatable = orig_getmt
  assert(gm_hits >= 41)
end

-- 28. Track 18A: Dual-Site TNEW(0,0) Feedback in Same Closure (class.lua `obj = {}` + `obj._ = {}`)
do
  local function make_dual_obj(i)
    local obj = {}
    obj.a = i; obj.b = i + 1; obj.c = i + 2; obj.d = i + 3
    obj.e = i + 4; obj.f = i + 5; obj.g = i + 6; obj.h = i + 7
    obj._ = {}
    obj._.p1 = { i, 1 }
    obj._.p2 = { i + 1, 2 }
    local arr = {}
    arr[1] = i; arr[2] = i * 2; arr[3] = i * 3; arr[4] = i * 4
    return obj, arr
  end
  local tot = 0
  for i = 1, 400 do
    local o, a = make_dual_obj(i)
    tot = tot + o.a + o.h + o._.p1[1] + o._.p2[1] + a[4]
  end
  assert(tot == 400 * 401 / 2 * 8 + 400 * (7 + 1))
  collectgarbage("collect")
end

-- 29. Track 19A: Multi-Hop OOP Inheritance in Tier-1.5 STUB_TGETS & STUB_TGETV + Cycle Detection!
do
  -- 5-level self-indexing OOP hierarchy (Base -> L2 -> L3 -> L4 -> L5)
  local Base = { base_m = 100, shared = 1 }; Base.__index = Base
  local L2 = setmetatable({ l2_m = 200 }, Base); L2.__index = L2
  local L3 = setmetatable({ l3_m = 300 }, L2); L3.__index = L3
  local L4 = setmetatable({ l4_m = 400 }, L3); L4.__index = L4
  local L5 = setmetatable({ l5_m = 500, shared = 5 }, L4); L5.__index = L5

  -- Forced Tier-1.5 via BC_FNEW so STUB_TGETS & STUB_TGETV execute directly!
  local function lookup_chain(obj, k1, k2, k_miss)
    local f = function() return 0 end
    local a = obj.base_m + obj.l2_m + obj.l3_m + obj.l4_m + obj.l5_m + obj.shared
    local b = (obj.OnStop == nil) and 1 or 0
    local c = obj[k1] + obj[k2] + ((obj[k_miss] == nil) and 1 or 0)
    return a + b + c + f()
  end

  local inst = setmetatable({ own = 7 }, L5)
  for i = 1, 80 do
    assert(lookup_chain(inst, "base_m", "l3_m", "no_such_prop") == (100+200+300+400+500+5) + 1 + (100+300+1))
  end

  -- Prop-proxy subclass inheriting from multi-hop self-indexing base class!
  local function pp_idx(t, k)
    local p = rawget(t, "_")[k]
    if p ~= nil then return p[1] end
    return getmetatable(t)[k]
  end
  local PPSub = setmetatable({ __index = pp_idx, sub_v = 77 }, L3)
  local pp_inst = setmetatable({ _ = { hp = { 50, function() end } } }, PPSub)
  local function pp_chain(o)
    local f = function() return 0 end
    return o.base_m + o.l2_m + o.l3_m + o.sub_v + o.hp + ((o.missing_x == nil) and 1 or 0) + f()
  end
  for i = 1, 60 do
    assert(pp_chain(pp_inst) == 100 + 200 + 300 + 77 + 50 + 1)
  end

  -- Cyclic __index chain (>8 hops) MUST still raise "loop in gettable" cleanly!
  local cyc1, cyc2 = {}, {}
  cyc1.__index = cyc1; cyc2.__index = cyc2
  setmetatable(cyc1, cyc2); setmetatable(cyc2, cyc1)
  local cyc_obj = setmetatable({}, cyc1)
  local function read_cyc(o) local f = function() return 0 end; return o.nope, f() end
  local ok_c, err_c = pcall(read_cyc, cyc_obj)
  assert(not ok_c and tostring(err_c):find("loop in gettable", 1, true))
end

-- 30. Track 19A: Tier-2 Dynamic String IR_NEWREF + GC-Object (TAB/FUNC) IR_NEWREF + Black->White GC Barrier!
do
  -- 30a. Dynamic string keys (empty mainpos, collisions, rehash, black table + white/old strings)
  local keys = {}
  for i = 1, 80 do keys[i] = "dyn_k_" .. tostring(i) end

  local function fill_dyn_str(t, n, val_base)
    for i = 1, n do
      t[keys[i]] = val_base + i
    end
  end
  for r = 1, 10 do
    local fresh = {}
    fill_dyn_str(fresh, 60, r * 1000)
    assert(fresh[keys[1]] == r * 1000 + 1 and fresh[keys[60]] == r * 1000 + 60)
  end

  -- Old/black table receiving newly-allocated WHITE dynamic string keys -> GC write barrier test!
  local old_str_tab = { seed = 1 }
  collectgarbage("collect")  -- promote old_str_tab to black/old
  local white_keys = {}
  for i = 1, 120 do
    local wk = "wk_" .. tostring(i) .. "_" .. tostring(i * 17)
    white_keys[i] = wk
    old_str_tab[wk] = i * 3
  end
  collectgarbage("collect")
  collectgarbage("collect")
  for i = 1, 120 do
    assert(old_str_tab[white_keys[i]] == i * 3)
  end

  -- 30b. GCtab* and GCfunc* keys in Tier-2 IR_NEWREF (including t[t] = v, collisions, rehash, GC barrier!)
  local tab_keys = {}
  local fn_keys = {}
  for i = 1, 80 do
    tab_keys[i] = { id = i }
    fn_keys[i] = function() return i end
  end

  local old_gc_tab = { seed = 1 }
  collectgarbage("collect")  -- promote old_gc_tab to black/old

  for r = 1, 8 do
    local m = {}
    for i = 1, 60 do
      m[tab_keys[i]] = i * 10
      m[fn_keys[i]] = i * 20
    end
    m[m] = 9999  -- self-key edge case (ir->op1 == ir->op2)!
    assert(m[tab_keys[1]] == 10 and m[tab_keys[60]] == 600)
    assert(m[fn_keys[1]] == 20 and m[fn_keys[60]] == 1200)
    assert(m[m] == 9999)
  end

  -- Insert brand-new WHITE table/closure keys into OLD/BLACK table inside hot Tier-2 loop!
  local saved_white_tabs = {}
  for i = 1, 100 do
    local wt = { tag = i }
    saved_white_tabs[i] = wt
    old_gc_tab[wt] = i * 7
  end
  collectgarbage("collect")
  collectgarbage("collect")
  for i = 1, 100 do
    assert(old_gc_tab[saved_white_tabs[i]] == i * 7)
  end
end

-- 31. Track 19A: Tier-2 Register-Preserving Polymorphic TNEW(0,0) Fast Stub (lj_vm_tnew_fb_fast)
do
  -- Mimics DST Class() factory: 12 distinct closures sharing ONE proto (PROTO_CLC_POLY!)
  -- covering: empty {}, array {}, small hash (hcolo), large hash (hbits=4/5), and template!
  local function make_factory(kind)
    return function(i)
      local t = {}
      if kind == "empty" then
        -- stays empty {} (tpl_state == 0, hbits == 0, asize_idx == 0)
      elseif kind == "arr" then
        t[1] = i; t[2] = i + 1; t[3] = i + 2; t[4] = i + 3
      elseif kind == "small_skel" then
        t.a = i; t.b = i + 1; t.c = i + 2
      elseif kind == "big_skel" then
        t.f1 = i; t.f2 = i; t.f3 = i; t.f4 = i; t.f5 = i; t.f6 = i
        t.f7 = i; t.f8 = i; t.f9 = i; t.f10 = i; t.f11 = i; t.f12 = i
      else
        -- polymorphic keys -> tpl_state == 4 (non-template presized hash)
        t["p" .. (i % 7)] = i
        t["q" .. (i % 11)] = i + 1
        t["r" .. (i % 13)] = i + 2
        t["s" .. (i % 17)] = i + 3
      end
      return t
    end
  end

  local factories = {
    make_factory("empty"),
    make_factory("arr"),
    make_factory("small_skel"),
    make_factory("big_skel"),
    make_factory("poly"),
    make_factory("small_skel"),
    make_factory("big_skel"),
    make_factory("empty"),
  }
  -- Warm up all closures and verify exact results & preserved FP XMM registers across TNEW_FB!
  local fp_acc = 0.25
  for i = 1, 300 do
    local f = factories[((i - 1) % #factories) + 1]
    local x1, x2, x3 = i * 1.5, i * 0.25, i * 0.125
    local t = f(i)
    fp_acc = fp_acc + x1 + x2 + x3
    local k = ((i - 1) % #factories) + 1
    if k == 2 then assert(t[4] == i + 3)
    elseif k == 3 or k == 6 then assert(t.a == i and t.c == i + 2)
    elseif k == 4 or k == 7 then assert(t.f1 == i and t.f12 == i)
    elseif k == 5 then assert(t["p" .. (i % 7)] == i)
    end
  end
  assert(fp_acc > 1000.0)
  collectgarbage("collect")
end

-- 33. Track 20A-1: Register-Preserving IR_ALEN (len / len_hint) & lj_tab_remove_shift_fast
do
  -- 33a. Diverse array sizes (0, 1, 2, 7, 16, 65) + hash-part integer keys + XMM preservation
  local htab = {}
  htab[1] = 10; htab[2] = 20; htab[3] = 30; htab.extra = true
  local arrays = {
    {},
    {1},
    {1, 2},
    {1, 2, 3, 4, 5, 6, 7},
    {1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16},
    htab,
  }
  local big = {}
  for i = 1, 65 do big[i] = i end
  arrays[7] = big
  local expected = { 0, 1, 2, 7, 16, 3, 65 }

  local function sum_lens(list, x, y, z)
    local tot = 0
    for i = 1, #list do
      local t = list[i]
      tot = tot + #t
    end
    return tot + x + y + z
  end
  for iter = 1, 200 do
    local res = sum_lens(arrays, 0.25, 0.5, 0.75)
    assert(res == (0 + 1 + 2 + 7 + 16 + 3 + 65) + 1.5)
  end

  -- 33b. RemoveByValue (first, middle, last, duplicates, empty) with live FP XMM values!
  local function remove_by_value(t, value)
    if t ~= nil then
      for i = #t, 1, -1 do
        if t[i] == value then
          table.remove(t, i)
        end
      end
    end
  end
  local f1, f2, f3 = function() end, function() end, function() end
  local fp_sum = 0.0
  for iter = 1, 200 do
    local a, b, c = iter * 0.5, iter * 0.25, iter * 0.125
    local t1 = { f1, f2, f1, f3, f1 }
    remove_by_value(t1, f1)
    assert(#t1 == 2 and t1[1] == f2 and t1[2] == f3)
    remove_by_value(t1, f3)
    assert(#t1 == 1 and t1[1] == f2)
    remove_by_value(t1, f2)
    assert(#t1 == 0)
    remove_by_value(t1, f1)
    assert(#t1 == 0)
    fp_sum = fp_sum + a + b + c
  end
  assert(fp_sum == 200 * 201 / 2 * 0.875)
end

-- 34. Track 20A-2: Skeleton Cloner + Dynamic-Str HREF Bloom + GC-Key NEWREF Collisions + Poly TNEW Fold
do
  -- 34a. High-collision GCtab*/GCfunc* IR_NEWREF (64 distinct table & func keys -> chains!)
  local gkeys = {}
  for i = 1, 64 do
    gkeys[i] = (i % 2 == 0) and { id = i } or (function() return i end)
  end
  local function fill_gc_keys(t, ks)
    for i = 1, #ks do
      t[ks[i]] = i
    end
  end
  for iter = 1, 150 do
    local w = {}
    fill_gc_keys(w, gkeys)
    local cnt = 0
    for i = 1, 64 do
      assert(w[gkeys[i]] == i)
      cnt = cnt + 1
    end
    assert(cnt == 64)
  end

  -- 34b. Dynamic string IR_HREF bloom bypass (both negative misses and positive hits + mid-loop add!)
  local dyn_t = { alpha = 11, beta = 22, gamma = 33 }
  local dkeys = { "alpha", "nope1", "beta", "nope2", "gamma", "nope3", "delta" }
  local function probe_dyn(t, ks)
    local s = 0
    for i = 1, #ks do
      local v = t[ks[i]]
      if v then s = s + v end
    end
    return s
  end
  for iter = 1, 200 do
    if iter == 150 then dyn_t.delta = 44 end
    local expected_sum = (iter >= 150) and 110 or 66
    assert(probe_dyn(dyn_t, dkeys) == expected_sum)
  end

  -- 34c. Polymorphic CALLA(lj_tab_new_fb_jit) TBAR/alias folding & GC safety across collectgarbage("step")
  local function make_poly_ctor(mode)
    return function(v1, v2)
      local o = {}
      if mode == 1 then
        o.a = v1; o.b = v2; o.c = v1 + v2
      elseif mode == 2 then
        o.k1 = v1; o.k2 = v2; o.k3 = 3; o.k4 = 4; o.k5 = 5; o.k6 = 6; o.k7 = 7; o.k8 = 8; o.k9 = 9
      else
        o[1] = v1; o[2] = v2
      end
      return o
    end
  end
  local p1, p2, p3 = make_poly_ctor(1), make_poly_ctor(2), make_poly_ctor(3)
  local retained = {}
  for iter = 1, 250 do
    local o1 = p1(iter, iter * 2)
    local o2 = p2(iter, iter * 3)
    local o3 = p3(iter, iter * 4)
    assert(o1.a == iter and o1.b == iter * 2 and o1.c == iter * 3)
    assert(o2.k1 == iter and o2.k2 == iter * 3 and o2.k9 == 9)
    assert(o3[1] == iter and o3[2] == iter * 4)
    if iter % 25 == 0 then
      retained[#retained + 1] = { o1 = o1, o2 = o2, o3 = o3 }
      collectgarbage("step", 2)
    end
  end
  collectgarbage("collect")
  assert(retained[#retained].o1.a == 250 and retained[#retained].o2.k2 == 750 and retained[#retained].o3[2] == 1000)
end

-- 35. Track 20A-3: Tier-1.5 STUB_TGETS_IC / STUB_TSETS_IC Adversarial Invalidation + FF_assert
do
  local BaseA = {}; BaseA.__index = BaseA
  function BaseA:tag() return "A" end
  local BaseB = {}; BaseB.__index = BaseB
  function BaseB:tag() return "B" end
  local Sub = setmetatable({}, BaseA); Sub.__index = Sub

  local function read_tag(o)
    local r = assert(o:tag(), "missing tag")
    assert(r ~= nil)
    return r
  end
  local function rw_field(o, v)
    o.val = v
    return o.val
  end

  local inst = setmetatable({ val = 0 }, Sub)
  -- Warm Tier-1.5 and populate 2-hop OOP IC (Sub -> BaseA) and own-field IC!
  for i = 1, 60 do
    assert(read_tag(inst) == "A")
    assert(rw_field(inst, i) == i)
  end

  -- 35a. Mid-flight subclass override MUST immediately override cached 2-hop BaseA:tag()!
  function Sub:tag() return "SUB_OVERRIDE" end
  for i = 1, 40 do
    assert(read_tag(inst) == "SUB_OVERRIDE")
  end

  -- 35b. Removing subclass override MUST fall back to BaseA:tag() again!
  Sub.tag = nil
  for i = 1, 40 do
    assert(read_tag(inst) == "A")
  end

  -- 35c. Reparenting Sub -> BaseB via setmetatable MUST immediately see BaseB:tag()!
  setmetatable(Sub, BaseB)
  for i = 1, 40 do
    assert(read_tag(inst) == "B")
  end

  -- 35d. Own-field IC across table resize (hmask change) + black GC barrier!
  for i = 1, 40 do
    inst["extra_" .. i] = i
    assert(rw_field(inst, 1000 + i) == 1000 + i)
  end
  collectgarbage("collect")
  assert(rw_field(inst, { nested = 99 }).nested == 99)

  -- 35e. FF_assert error throwing on false/nil in Tier-1.5!
  local function check_assert_fail(x)
    assert(x, "EXPECTED_ASSERT_ERR")
    return 1
  end
  for i = 1, 40 do assert(check_assert_fail(true) == 1) end
  local ok1, err1 = pcall(check_assert_fail, false)
  local ok2, err2 = pcall(check_assert_fail, nil)
  assert(not ok1 and tostring(err1):find("EXPECTED_ASSERT_ERR", 1, true))
  assert(not ok2 and tostring(err2):find("EXPECTED_ASSERT_ERR", 1, true))
end

-- 37. Track 20A Regression: STUB_TGETS_IC SJMjitIC.mt GC & slab-reuse (ABA) safety
do
  local function call_m(o)
    return o:m()
  end
  for round = 1, 30 do
    local Base = { m = function() return round * 100 end }
    Base.__index = Base
    local Sub = setmetatable({}, Base)
    Sub.__index = Sub
    local obj = setmetatable({}, Sub)
    for j = 1, 20 do
      assert(call_m(obj) == round * 100)
    end
    -- Drop metatables and force GC + slab reuse with new metatables of different shapes!
    Base, Sub, obj = nil, nil, nil
    collectgarbage("collect")
    local noise = {}
    for k = 1, 16 do
      local t = { a = k, b = k + 1, c = k + 2, d = k + 3 }
      t.__index = t
      noise[k] = t
    end
    local Alt = { m = function() return -round end, x = 1, y = 2 }
    Alt.__index = Alt
    local alt_obj = setmetatable({}, Alt)
    assert(call_m(alt_obj) == -round)
  end
end

-- 38. Track 21A-1: Tier-2 Register-Preserving lj_vm_tab_isempty_fast (next(t) == nil)
do
  local drained = { a = 1, b = 2, c = 3, d = 4 }
  drained.a = nil; drained.b = nil; drained.c = nil; drained.d = nil
  local arr0 = {}; arr0[0] = "zero"
  local sparse = { nil, nil, nil, nil, nil, nil, nil, 99 }
  local big_empty = {}
  for i = 1, 40 do big_empty[i] = i end
  for i = 1, 40 do big_empty[i] = nil end
  local big_last = {}
  for i = 1, 40 do big_last[i] = nil end
  big_last[40] = 777
  local fkey = { [false] = 1 }

  local cases = {
    { {}, true },
    { drained, true },
    { big_empty, true },
    { arr0, false },
    { { 42 }, false },
    { sparse, false },
    { big_last, false },
    { { k = "v" }, false },
    { fkey, false },
  }

  local function check_all_isempty(list, a, b, c, d)
    local empties = 0
    local s = a + b
    for i = 1, #list do
      local entry = list[i]
      local t = entry[1]
      local exp = entry[2]
      local is_e = (next(t) == nil)
      assert(is_e == exp)
      if is_e then
        empties = empties + 1
        s = s + c
      else
        s = s + d
      end
      -- Also test `if next(t) then` with [false]=1 edge case!
      if t == fkey then
        assert(next(t) == false)
      end
    end
    return empties, s
  end

  for iter = 1, 150 do
    local e, s = check_all_isempty(cases, 1.25, 2.5, 0.5, 0.25)
    assert(e == 3)
    assert(s == 1.25 + 2.5 + 3 * 0.5 + 6 * 0.25)
  end
end

-- 39. Track 21A-2: Tier-1.5 STUB_TSETB / STUB_TSETV nil-slot writes, MT parity & GC barrier
do
  local ok_jit, jmod = pcall(require, "jit")
  if not ok_jit and type(starvejit) == "table" then ok_jit, jmod = true, starvejit end
  local function make_prop_pairs(props)
    local out = {}
    for k, v in pairs(props) do
      out[k] = { nil, v }
    end
    return out
  end
  if ok_jit and jmod.off then jmod.off(make_prop_pairs) end

  local props = { hp = 100, mp = 50, spd = 6, dmg = 34 }
  for i = 1, 50 do
    local p = make_prop_pairs(props)
    assert(p.hp[1] == nil and p.hp[2] == 100)
    assert(p.spd[1] == nil and p.spd[2] == 6)
    assert(p.dmg[1] == nil and p.dmg[2] == 34)
  end

  -- Metatable __newindex & __index MUST still fire on nil array slots and dynamic string keys!
  local ni_log = {}
  local mt_ni = {
    __newindex = function(t, k, v) ni_log[#ni_log + 1] = tostring(k) .. "=" .. tostring(v) end,
    __index = function(t, k) return "idx:" .. tostring(k) end,
  }
  local mt_plain = { foo = 1 } -- no __newindex, no __index

  local function tset_tget_mix(t, k_int, k_str, v)
    t[2] = v
    t[k_int] = v
    t[k_str] = v
    return t[2], t[5]
  end
  if ok_jit and jmod.off then jmod.off(tset_tget_mix) end

  local obj_plain = setmetatable({ 1, nil, 3 }, mt_plain)
  local obj_ni = setmetatable({ 1, nil, 3 }, mt_ni)
  for i = 1, 30 do
    -- Warm up with plain table first (nomm has no __newindex/__index)
    local a, b = tset_tget_mix(obj_plain, 3, "dyn_" .. (i % 4), i)
    assert(a == i and b == nil)
    assert(obj_plain[3] == i and obj_plain["dyn_" .. (i % 4)] == i)
  end
  -- Now pass table WITH __newindex and __index -> MUST invoke metamethods!
  ni_log = {}
  local r1, r2 = tset_tget_mix(obj_ni, 4, "hello", 99)
  assert(r1 == "idx:2" and r2 == "idx:5")
  assert(#ni_log == 3 and ni_log[1] == "2=99" and ni_log[2] == "4=99" and ni_log[3] == "hello=99")

  -- GC-black old table receiving brand-new WHITE table via STUB_TSETB nil-slot write!
  local old_arr = { 1, nil, 3, nil }
  collectgarbage("collect")
  local function set_slot2(t, val)
    t[2] = val
    t[4] = val
  end
  if ok_jit and jmod.off then jmod.off(set_slot2) end
  for i = 1, 30 do
    set_slot2(old_arr, { magic = i * 11 })
  end
  collectgarbage("collect")
  collectgarbage("collect")
  assert(old_arr[2].magic == 330 and old_arr[4].magic == 330)
end


print("CONFORMANCE_MJIT_TABLES_IC_OK")
