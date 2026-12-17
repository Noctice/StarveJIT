-- Round 27A VM/JIT Pure-Generic Conformance & Edge-Case Tests
-- Covers P1 (fused hset_str/hset_gc + guardless nil), P2 (SJ_STR_IN_MT + SJ_TAB_EVER_MT),
-- P4 (IR_NE disjoint-table LICM + self-aliasing guard), P6 (grandchild P3a + tnew_empty/fb_hashed).

local sj = rawget(_G, "starvejit")

-- =========================================================================
-- 1. P1: Fused single-probe dynamic t[str]=v & t[gcobj]=v + guardless nil
-- =========================================================================
do
  -- 1a. Dynamic string keys: insert, overwrite, nil-delete, re-insert, rehash, GC barrier
  local keys = {}
  for i = 1, 80 do keys[i] = "p1_dyn_key_" .. i end
  local function fill_and_flip(t, n, round)
    for i = 1, n do
      local k = keys[i]
      t[k] = i + round
      assert(t[k] == i + round)
    end
    for i = 1, n, 2 do
      t[keys[i]] = nil
    end
    for i = 1, n, 2 do
      local k = keys[i]
      t[k] = i * 10 + round
    end
  end
  local t = {}
  for r = 1, 40 do
    if r % 5 == 0 then collectgarbage("step", 2) end
    fill_and_flip(t, 80, r)
    -- Fresh white strings into potentially black table!
    local fresh = "p1_fresh_" .. tostring(r) .. "_" .. tostring(r * 17)
    t[fresh] = r
    assert(t[fresh] == r)
    t[fresh] = nil
    assert(t[fresh] == nil)
  end
  for i = 1, 80 do
    local expected = (i % 2 == 1) and (i * 10 + 40) or (i + 40)
    assert(t[keys[i]] == expected)
  end

  -- 1b. Dynamic GC-object (table + function) keys: insert, overwrite, collision, rehash, GC
  local objs = {}
  local fns = {}
  for i = 1, 70 do
    objs[i] = { id = i }
    fns[i] = function() return i end
  end
  local function set_gc_keys(dst, arr, round)
    for i = 1, #arr do
      dst[arr[i]] = i + round
      assert(dst[arr[i]] == i + round)
    end
    for i = 1, #arr, 3 do
      dst[arr[i]] = nil
    end
    for i = 1, #arr, 3 do
      dst[arr[i]] = i * 100 + round
    end
  end
  local m = {}
  for r = 1, 30 do
    if r % 4 == 0 then collectgarbage("step", 2) end
    set_gc_keys(m, objs, r)
    set_gc_keys(m, fns, r)
    -- Fresh white table key into black map!
    local tmp = { fresh = r }
    m[tmp] = r
    assert(m[tmp] == r)
    m[tmp] = nil
  end
  collectgarbage("collect")
  for i = 1, 70 do
    local exp = (i % 3 == 1) and (i * 100 + 30) or (i + 30)
    assert(m[objs[i]] == exp and m[fns[i]] == exp)
  end

  -- 1c. Dynamic metatable __newindex attachment must bail out of fused store!
  local log = {}
  local function dyn_set(tab, k, v) tab[k] = v end
  local plain = {}
  for i = 1, 60 do dyn_set(plain, keys[(i % 10) + 1], i) end
  local proxy = setmetatable({}, {
    __newindex = function(self, k, v) log[k] = v end
  })
  for i = 1, 10 do dyn_set(proxy, keys[i], i * 7) end
  for i = 1, 10 do assert(log[keys[i]] == i * 7 and rawget(proxy, keys[i]) == nil) end
end

-- =========================================================================
-- 2. P2: Zero-byte GCstr SJ_STR_IN_MT + SJ_TAB_EVER_MT soundness
-- =========================================================================
do
  -- 2a. 1-hop and 2-hop class inheritance absent lookup + late metatable mutation
  local Base = { base_m = function(self) return self.v + 1 end }
  Base.__index = Base
  local BaseMeta = {}
  setmetatable(Base, BaseMeta)

  local Sub = { sub_m = function(self) return self.v + 2 end }
  Sub.__index = Sub
  setmetatable(Sub, { __index = Base })

  local objs = {}
  for i = 1, 20 do
    objs[i] = setmetatable({ v = i }, (i % 2 == 0) and Sub or Base)
  end

  local function read_absent_const(arr)
    local c = 0
    for i = 1, #arr do
      if arr[i].r27_never_in_any_mt_1 ~= nil then c = c + 1 end
      if arr[i].r27_never_in_any_mt_2 ~= nil then c = c + 10 end
    end
    return c
  end
  for _ = 1, 80 do assert(read_absent_const(objs) == 0) end

  -- Now insert r27_never_in_any_mt_1 into Base (via Lua TSETS) -> MUST become visible!
  Base.r27_never_in_any_mt_1 = 42
  assert(read_absent_const(objs) == 20)

  -- Insert r27_never_in_any_mt_2 into Sub via rawset (Tier-1.5 / C) -> MUST become visible!
  local function do_rawset_t15(t, k, v)
    local _ = getfenv(1)
    rawset(t, k, v)
  end
  for _ = 1, 30 do do_rawset_t15(Sub, "r27_never_in_any_mt_2", 99) end
  assert(read_absent_const(objs) == 20 + 10 * 10)

  -- 2b. Late dynamic insert into metatable via fused dynamic t[k] = v (P1 + P2 interaction!)
  local DynMT = {}; DynMT.__index = DynMT
  local dinst = setmetatable({}, DynMT)
  local function read_dyn_late(o) return o.r27_late_dyn_key end
  for _ = 1, 80 do assert(read_dyn_late(dinst) == nil) end
  local function write_dyn(t, k, v) t[k] = v end
  local dummy = {}
  for i = 1, 80 do write_dyn(dummy, "r27_dummy_" .. (i % 8), i) end
  write_dyn(DynMT, "r27_late_dyn_key", 777)
  assert(read_dyn_late(dinst) == 777)

  -- 2c. Brand-new pre-populated table installed as metatable via setmetatable (Tier-2 + Tier-1.5)
  local PreMT = { r27_prepop_secret = 555 }
  PreMT.__index = PreMT
  local pinst = {}
  local function read_prepop(o) return o.r27_prepop_secret end
  for _ = 1, 80 do assert(read_prepop(pinst) == nil) end
  local function attach_mt(o, mt) return setmetatable(o, mt) end
  for i = 1, 60 do attach_mt({}, Base) end
  attach_mt(pinst, PreMT)
  assert(read_prepop(pinst) == 555)

  -- 2d. Dynamic string key lookup on metatable + string interning resize preserves SJ_STR_IN_MT!
  local big = {}
  for i = 1, 4000 do big[i] = "r27_str_resize_" .. i end
  assert(read_prepop(pinst) == 555)
  assert(read_dyn_late(dinst) == 777)
  big = nil
  collectgarbage("collect")
  assert(read_prepop(pinst) == 555)
end

-- =========================================================================
-- 3. P4: Guarded disjoint-table LICM (obj._[k] = {nil, v}) + self-alias trap!
-- =========================================================================
do
  local props = {}
  for i = 1, 16 do props["p4_prop_" .. i] = function() return i end end

  local function init_props(obj)
    for k, v in pairs(props) do
      obj._[k] = { nil, v }
    end
    return obj._
  end

  for iter = 1, 80 do
    local o = { _ = {} }
    local p = init_props(o)
    assert(p.p4_prop_1[2]() == 1 and p.p4_prop_16[2]() == 16)
  end

  -- Adversarial self-aliasing: obj._ == obj! Trace MUST exit guard & NOT miscompile!
  local self_alias = {}
  self_alias._ = self_alias
  props._ = function() return 999 end
  -- When obj._ == obj and k == "_", writing obj._["_"] overwrites obj._ itself!
  -- Test a safe self-alias key (not "_") first:
  props._ = nil
  init_props(self_alias)
  assert(self_alias.p4_prop_1[2]() == 1 and self_alias._ == self_alias)
end

-- =========================================================================
-- 4. P6: Grandchild P3a + vm_tnew_empty_fast + vm_tnew_fb_hashed_fast
-- =========================================================================
do
  -- Polymorphic empty {} and constant-fn TNEW(0,0) under GC stress
  local function mk_empty(n)
    local last
    for i = 1, n do
      local t = {}
      if i == n then last = t end
    end
    return last
  end
  for r = 1, 60 do
    local e = mk_empty(50)
    assert(type(e) == "table" and next(e) == nil)
    if r % 10 == 0 then collectgarbage("step", 2) end
  end

  -- Deep 5-level heterogeneous recursive tree called via pcall (grandchild side traces!)
  local NodeBase = {}; NodeBase.__index = NodeBase
  function NodeBase:Stop()
    if self.OnStop then self:OnStop() end
    if self.children then
      for _, c in ipairs(self.children) do c:Stop() end
    end
  end
  local Classes = {}
  for c = 1, 8 do
    Classes[c] = setmetatable({}, NodeBase); Classes[c].__index = Classes[c]
    if c % 3 == 0 then
      Classes[c].OnStop = function(self) self.stopped = (self.stopped or 0) + 1 end
    end
  end
  local function mk_tree(d, s)
    local ch
    if d > 0 then ch = { mk_tree(d - 1, s + 1), mk_tree(d - 1, s + 2) } end
    return setmetatable({ children = ch, s = s }, Classes[(s % 8) + 1])
  end
  local root = mk_tree(4, 1)
  for _ = 1, 60 do assert(pcall(NodeBase.Stop, root)) end
  for _ = 1, 60 do root:Stop() end
  local function chk(n)
    local mt = getmetatable(n)
    for c = 3, 8, 3 do if mt == Classes[c] then assert(n.stopped == 120) end end
    if n.children then for _, ch in ipairs(n.children) do chk(ch) end end
  end
  chk(root)
end

-- 6. P2 Regression: Dead & live string tombstones in a table promoted to metatable
do
  -- 6a. Dead young string tombstones collected & slab-reused BEFORE setmetatable()
  local proto = {}
  for i = 1, 128 do
    local k = "r27_dead_tomb_" .. i .. "_" .. string.rep("x", (i % 16) + 20)
    proto[k] = i
    proto[k] = nil
  end
  collectgarbage("collect")
  collectgarbage("collect")
  -- Churn traces & tables so freed string slots are reused by live GC objects
  local churn = {}
  for i = 1, 200 do churn[i] = { a = i, b = i + 1 } end
  proto.__index = proto
  local inst = setmetatable({}, proto)
  assert(inst.r27_never_present == nil)
  proto.r27_after_dead = 777
  for i = 1, 80 do assert(inst.r27_after_dead == 777) end

  -- 6b. Live string tombstone present BEFORE setmetatable(), revived LATER via HSTORE
  local revive_key = "r27_live_tombstone_revive_unique"
  local mt_tomb = {}
  mt_tomb[revive_key] = 1
  mt_tomb[revive_key] = nil   -- live string key, val == nil tombstone!
  mt_tomb.__index = mt_tomb
  local o = setmetatable({}, mt_tomb)
  local function rd(x) return x[revive_key] end
  for i = 1, 120 do assert(rd(o) == nil) end
  -- Revive the tombstone key via compiled HSTORE (no NEWREF!)
  local function wr(t, v) t[revive_key] = v end
  for i = 1, 120 do wr(mt_tomb, i) end
  for i = 1, 120 do assert(rd(o) == 120) end
end

print("R27_VM_OPT_OK")
