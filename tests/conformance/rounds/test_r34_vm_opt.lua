-- Round 34A Conformance Suite:
-- 1. SJShape v2: LCP prefix freezing, non-exiting shaped IR_NEWREF, empty-table promotion,
--    inline_keys[8] boundary (slots 0..15), record literals BC_TNEW(0, 1..4),
--    GC/int unshaping, sticky SJ_TAB_NO_WEAK_MT + late __mode = "v"/"k" invalidation,
--    Tier-1.5 shaped prop-proxy + rawget/rawset.
-- 2. Track 2B: Register-preserving vm_fnew_imm_fast (nuv=0,1,2,3 + GC stress) &
--    safe single-closure mutable-UV preclose (with all adversarial aliasing checks).
-- 3. Track 3: Adaptive hotexit (12/24/48) & slab reserve stress.

local function check(cond, msg)
  if not cond then error("R34_FAIL: " .. tostring(msg), 2) end
end

-- =========================================================================
-- 1. LCP shaping + key-order divergence + inline_keys[8] (>8 keys)
-- =========================================================================
do
  local function make_lcp(kind, v)
    local t = {}
    t.a = v
    t.b = v + 1
    t.c = v + 2
    t.d = v + 3
    if kind == 0 then
      t.e = v + 4; t.f = v + 5; t.g = v + 6; t.h = v + 7
      t.k9 = v + 8; t.k10 = v + 9
    elseif kind == 1 then
      t.f = v + 5; t.e = v + 4; t.x = v + 6; t.y = v + 7
      t.k11 = v + 11
    else
      t.z = v + 99
    end
    return t
  end

  local acc = 0
  for i = 1, 300 do
    local t = make_lcp(i % 3, i)
    acc = acc + t.a + t.b + t.c + t.d
    if i % 3 == 0 then
      check(t.h == i + 7 and t.k9 == i + 8 and t.k10 == i + 9, "lcp kind 0")
      t.b = nil
      check(t.b == nil, "lcp tombstone")
      t.b = i + 100
      check(t.b == i + 100, "lcp tombstone refill")
    elseif i % 3 == 1 then
      check(t.e == i + 4 and t.f == i + 5 and t.k11 == i + 11, "lcp kind 1")
    else
      check(t.z == i + 99 and t.e == nil, "lcp kind 2")
    end
  end
  check(acc > 0, "lcp acc")
end

-- =========================================================================
-- 2. Record literals BC_TNEW(0, 1..4) + non-string GC/int unshape in JIT
-- =========================================================================
do
  local ktab = {}
  local kfn = function() return 1 end
  local function make_rec(i)
    local r = { x = i, y = i * 2, z = i * 3, name = "ent" }
    if i % 10 == 0 then
      r[1] = i
    elseif i % 10 == 5 then
      r[ktab] = i + 1
      r[kfn] = i + 2
    end
    return r
  end
  local sum = 0
  for i = 1, 300 do
    local r = make_rec(i)
    sum = sum + r.x + r.y + r.z
    check(r.name == "ent", "rec name")
    if i % 10 == 0 then
      check(r[1] == i, "rec int unshape")
    elseif i % 10 == 5 then
      check(r[ktab] == i + 1 and r[kfn] == i + 2, "rec gc unshape")
    end
  end
  check(sum == 300 * 301 * 3, "rec sum")
end

-- =========================================================================
-- 3. Sticky SJ_TAB_NO_WEAK_MT + late __mode = "v" invalidation
-- =========================================================================
do
  local mt = {}
  mt.__index = mt
  for m = 1, 16 do
    mt["method_" .. m] = function(self) return self.v + m end
  end

  local function make_obj(i)
    local o = {}
    o.v = i
    o.tag = "ok"
    return setmetatable(o, mt)
  end

  local tot = 0
  for i = 1, 250 do
    local o = make_obj(i)
    tot = tot + o:method_1() + o:method_16()
  end
  check(tot > 0, "sticky mt tot")

  -- Now dynamically make mt a weak-value metatable AFTER methods were added!
  mt.__mode = "v"
  local weak_holder = make_obj(777)
  do
    local ephemeral = { payload = 42 }
    weak_holder.ref = ephemeral
    check(weak_holder.ref.payload == 42, "weak alive before gc")
  end
  collectgarbage("collect")
  collectgarbage("collect")
  check(weak_holder.ref == nil, "weak value MUST be collected after late __mode='v'")
  check(weak_holder.v == 777 and weak_holder.tag == "ok", "non-gc fields preserved")
end

-- =========================================================================
-- 4. Shaped prop-proxy (__index/__newindex via self._) + rawget/rawset
-- =========================================================================
do
  local function make_prop_class()
    local cls = {}
    cls.__index = function(t, k)
      local p = rawget(t, "_")
      if p then
        local getter = p[k]
        if getter then return getter[1] end
      end
      return rawget(cls, k)
    end
    cls.__newindex = function(t, k, v)
      local p = rawget(t, "_")
      if p then
        local prop = p[k]
        if prop then
          local old = prop[1]
          prop[1] = v
          if prop[2] then prop[2](t, v, old) end
          return
        end
      end
      rawset(t, k, v)
    end
    return cls
  end

  local C = make_prop_class()
  local cb_sum = 0
  local function new_comp(i)
    local self = setmetatable({}, C)
    self._ = {
      hp = { 100, function(t, nv, ov) cb_sum = cb_sum + (nv - ov) end },
    }
    self.a = i
    self.b = i + 1
    self.c = i + 2
    self.d = i + 3
    self.e = i + 4
    self.f = i + 5
    self.g = i + 6
    self.h = i + 7
    self.i9 = i + 8
    self.hp = 100 + i
    return self
  end

  for i = 1, 250 do
    local c = new_comp(i)
    check(c.hp == 100 + i, "prop hp")
    check(rawget(c, "a") == i and rawget(c, "i9") == i + 8, "rawget shaped")
    check(rawget(c, "missing_key") == nil, "rawget shaped miss")
    rawset(c, "b", i + 10)
    check(c.b == i + 10, "rawset shaped existing")
    rawset(c, "b", nil)
    check(rawget(c, "b") == nil, "rawset shaped tombstone")
    rawset(c, "b", i + 20)
    check(c.b == i + 20, "rawset shaped refill")
    rawset(c, "extra_dyn", i + 30)
    check(c.extra_dyn == i + 30, "rawset shaped new key")
  end
  check(cb_sum == 250 * 251 / 2, "prop callback sum")
end

-- =========================================================================
-- 5. Track 2B: vm_fnew_imm_fast (nuv=0,1,2,3 + GC) & mutable-UV soundness
-- =========================================================================
do
  -- 5a: nuv = 0, 1, 2, 3 in hot JIT loop with live XMM/GPR values across FNEW
  local function mk0()
    return function(x) return x + 1 end
  end
  local function mk1(a)
    return function(x) return x + a end
  end
  local function mk2(a, b)
    return function(x) return x + a * b end
  end
  local function mk3(a, b, c)
    return function(x) return x + a + b + c end
  end

  local acc = 0.5
  local keep = {}
  for i = 1, 600 do
    local d1 = i * 1.25
    local d2 = i * 0.75
    local f0 = mk0()
    local f1 = mk1(i)
    local f2 = mk2(i, 3)
    local f3 = mk3(i, 2, 5)
    acc = acc + d1 + d2 + f0(1) + f1(2) + f2(3) + f3(4)
    if i % 50 == 0 then
      keep[#keep + 1] = f2
      collectgarbage("step", 5)
    end
  end
  check(acc > 0, "fnew_imm acc")
  for idx = 1, #keep do
    check(keep[idx](0) == idx * 50 * 3, "fnew_imm gc survivor")
  end

  -- 5b: Single-closure mutable upvalue (SAFE to preclose!)
  local function make_counter(start)
    local n = start
    return function(step)
      n = n + (step or 1)
      return n
    end
  end
  local c1, c2
  for i = 1, 200 do
    c1 = make_counter(i)
    c2 = make_counter(i * 10)
    check(c1(1) == i + 1 and c1(2) == i + 3, "counter c1")
    check(c2(5) == i * 10 + 5 and c1(0) == i + 3, "counter independence")
  end

  -- 5c: Two closures sharing mutable upvalue (MUST NOT preclose!)
  local function make_pair(init)
    local v = init
    local function get() return v end
    local function set(nv) v = nv end
    return get, set
  end
  for i = 1, 200 do
    local g, s = make_pair(i)
    check(g() == i, "pair init")
    s(i + 50)
    check(g() == i + 50, "pair shared mutation")
  end

  -- 5d: Loop-created closures capturing outer mutable local (MUST NOT preclose!)
  local function make_loop_shared()
    local x = 0
    local fns = {}
    for k = 1, 5 do
      fns[k] = function()
        x = x + 1
        return x
      end
    end
    return fns
  end
  for i = 1, 150 do
    local fns = make_loop_shared()
    check(fns[1]() == 1 and fns[2]() == 2 and fns[5]() == 3 and fns[1]() == 4,
          "loop-shared mutable upvalue")
  end

  -- 5e: Parent reads local AFTER closure creation & execution (MUST NOT preclose!)
  local function parent_reads_after(init)
    local x = init
    local f = function() x = x + 7 end
    f()
    return x
  end
  for i = 1, 200 do
    check(parent_reads_after(i) == i + 7, "parent reads after closure")
  end

  -- 5f: Deferred VLOCAL expression `x + (function() x = 99; return 1 end)()`
  local function deferred_vlocal(init)
    local x = init
    local y = x + (function() x = 99; return 1 end)()
    return y, x
  end
  for i = 1, 200 do
    local y, x = deferred_vlocal(i)
    check(x == 99 and y == 100, "deferred VLOCAL must see mutated x")
  end
end

-- =========================================================================
-- 6. Adaptive hotexit (12/24/48) polymorphic branch stress
-- =========================================================================
do
  local function poly_branch(k, x)
    local m = k % 16
    if m == 0 then return x + 1
    elseif m == 1 then return x + 2
    elseif m == 2 then return x + 3
    elseif m == 3 then return x + 4
    elseif m == 4 then return x + 5
    elseif m == 5 then return x + 6
    elseif m == 6 then return x + 7
    elseif m == 7 then return x + 8
    elseif m == 8 then return x + 9
    elseif m == 9 then return x + 10
    elseif m == 10 then return x + 11
    elseif m == 11 then return x + 12
    elseif m == 12 then return x + 13
    elseif m == 13 then return x + 14
    elseif m == 14 then return x + 15
    else return x + 16 end
  end
  local s = 0
  for i = 0, 1599 do
    s = s + poly_branch(i, i)
  end
  -- sum_{i=0}^{1599} i + 100 * (1+2+...+16) = 1599*800 + 100*136 = 1279200 + 13600 = 1292800
  check(s == 1292800, "poly_branch sum: " .. tostring(s))
end

print("CONFORMANCE_R34_VM_OPT_OK")
