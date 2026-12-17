-- Round 31A Pure-Generic VM/JIT Conformance & Adversarial Stress Suite
-- Covers:
--   P1a: Recursive loop-bearing proto loop-root priority (no premature BRIDGE_ME)
--   P2:  Retired proto-table skeleton upgrade chain (upgrade_id / upgrade_hbits)
--        + sound fload_tab_tdup_hmask / fwd_hrefk preservation
--   P3a: Cold-boot LJ_TRLINK_STITCH BC_FUNCF root one-time replacement
--   P3c: STUB_FNEW fresh local-UV slab alloc (1 & 2 UVs) + STUB_CLOSEUV inline close
--   P3d: STUB_TSETS prop-proxy bloom-FP inline probe + pkey IC + Brent/rehash insert
--   P4a: Inline next(t)==nil fast-IR (hmask==0 asize<=2, asize==0 hmask==1)
--   P4b: vm_tab_isempty_fast (hmask=1,3,7,15,31,63,127,255 every single slot!)
--   P4c: Inline 1-shift table.remove (pos + 1 == len, with & without result)
--   P5a: aa_table dominating IR_NE non-alias + adversarial self-aliasing (t._ = t)
--   P5b: _G stdlib epoch (sj_g_std_epoch) + monkey-patch invalidation (Tier-0/1.5/2/C)
--   P6b: Fast-fail repeat LJ_TRERR_LUNROLL side exits

-- ---------------------------------------------------------------------------
-- 1. R31A-P1a: Recursive loop-bearing functions (BehaviourNode:Stop/Reset/Save)
-- ---------------------------------------------------------------------------
do
  local READY, RUNNING = "READY", "RUNNING"
  local Node = {}
  Node.__index = Node
  function Node:SaveStatus()
    self.last = self.status
    if self.children then
      for k, v in pairs(self.children) do v:SaveStatus() end
    end
  end
  function Node:Reset()
    if self.status ~= READY then
      self.status = READY
      if self.children then
        for i, v in ipairs(self.children) do v:Reset() end
      end
    end
  end
  function Node:Stop()
    if self.OnStop then self:OnStop() end
    if self.children then
      for i, v in ipairs(self.children) do v:Stop() end
    end
  end

  local Classes = {}
  for c = 1, 8 do
    Classes[c] = setmetatable({}, Node)
    Classes[c].__index = Classes[c]
    if c == 2 or c == 5 then
      Classes[c].OnStop = function(self) self.stops = (self.stops or 0) + 1 end
    end
  end

  local total_nodes, expected_stop_nodes = 0, 0
  local function build(depth, id)
    total_nodes = total_nodes + 1
    local cls_idx = (id % 8) + 1
    if cls_idx == 2 or cls_idx == 5 then
      expected_stop_nodes = expected_stop_nodes + 1
    end
    local ch
    if depth > 0 then
      ch = {}
      for i = 1, 3 do ch[i] = build(depth - 1, id * 3 + i) end
    end
    return setmetatable({ status = RUNNING, children = ch }, Classes[cls_idx])
  end

  local roots = {}
  for i = 1, 40 do roots[i] = build(3, i) end

  for r = 1, 20 do
    for i = 1, #roots do
      roots[i]:SaveStatus()
      roots[i]:Stop()
      roots[i]:Reset()
      roots[i].status = RUNNING
    end
  end

  local sum_stops = 0
  local function count_stops(n)
    if n.stops then sum_stops = sum_stops + n.stops end
    if n.children then
      for i = 1, #n.children do count_stops(n.children[i]) end
    end
  end
  for i = 1, #roots do count_stops(roots[i]) end
  assert(sum_stops == expected_stop_nodes * 20,
         "P1a stop count mismatch: " .. tostring(sum_stops) .. " vs " .. tostring(expected_stop_nodes * 20))
end

-- ---------------------------------------------------------------------------
-- 2. R31A-P2: Retired proto-table skeleton upgrade chain + HREFK soundness
-- ---------------------------------------------------------------------------
do
  local function make_obj(nkeys)
    local t = {}
    t.a = 10
    t.b = 20
    if nkeys > 2 then
      for k = 3, nkeys do
        t["k" .. k] = k
      end
    end
    return t
  end

  -- Phase 1: Train small hbits=1/2 skeleton and compile IR_TDUP into a Tier-2 loop.
  local sum = 0
  for i = 1, 150 do
    local o = make_obj(2)
    sum = sum + o.a + o.b
  end
  assert(sum == 150 * 30, "P2 phase1 mismatch")

  -- Phase 2: Grow tables from same site to hbits=5 (20 keys) -> retires old skeleton!
  for i = 1, 80 do
    local o = make_obj(20)
    assert(o.a == 10 and o.b == 20 and o.k3 == 3 and o.k20 == 20, "P2 phase2 mismatch")
  end

  -- Phase 3: Grow further to hbits=6 (40 keys) -> multi-hop upgrade chain!
  for i = 1, 80 do
    local o = make_obj(40)
    assert(o.a == 10 and o.b == 20 and o.k20 == 20 and o.k40 == 40, "P2 phase3 mismatch")
  end

  -- Phase 4: Re-run phase 1 hot loop (uses original IR_TDUP trace -> upgraded skeleton!)
  local sum2 = 0
  for i = 1, 150 do
    local o = make_obj(2)
    assert(o.a == 10 and o.b == 20, "P2 phase4 field corruption")
    sum2 = sum2 + o.a + o.b
  end
  assert(sum2 == 150 * 30, "P2 phase4 sum mismatch")
end

-- ---------------------------------------------------------------------------
-- 3. R31A-P3a: Cold-boot STITCH root one-time replacement
-- ---------------------------------------------------------------------------
do
  local cache = {}
  local function load_mod(name)
    local v = cache[name]
    if v ~= nil then
      return v
    end
    -- Cold path triggers C/pcall stitch
    local ok, res = pcall(function() return name .. "_val" end)
    assert(ok)
    cache[name] = res
    return res
  end

  -- Cold-boot stitch on distinct keys
  for i = 1, 90 do
    assert(load_mod("cold_" .. i) == "cold_" .. i .. "_val")
  end
  -- Warm cached RETURN path called from a hot loop
  local hits = 0
  for i = 1, 400 do
    local r = load_mod("cold_1")
    if r == "cold_1_val" then hits = hits + 1 end
  end
  assert(hits == 400, "P3a warm hits mismatch")
  -- Interleaved new miss still works cleanly
  assert(load_mod("cold_new") == "cold_new_val")
  assert(load_mod("cold_new") == "cold_new_val")
end

-- ---------------------------------------------------------------------------
-- 4. R31A-P3c: STUB_FNEW fresh local-UV slab alloc + STUB_CLOSEUV inline close
-- ---------------------------------------------------------------------------
do
  local function make1(x)
    local a = x + 1
    return function(d)
      a = a + d
      return a
    end
  end

  local function make2(x, y)
    local a = x
    local b = y
    local f1 = function(d)
      a = a + d
      return a + b
    end
    local f2 = function(d)
      b = b + d
      return a * 10 + b
    end
    return f1, f2
  end

  -- Descending open-upvalue insertion (capture higher slot first, then lower slot)
  local function make_desc(x, y)
    local lo = x
    local hi = y
    local f_hi = function() return hi end
    local f_lo = function() return lo end
    lo = lo + 10
    hi = hi + 20
    return f_hi, f_lo
  end

  -- Tailcall & multi-return UV close paths (BC_CALLT / BC_RETM)
  local function id2(a, b) return a, b end
  local function tail_close(x)
    local v = x * 2
    local fn = function() return v end
    v = v + 1
    return id2(fn, v)
  end

  local fns1, fns2 = {}, {}
  for i = 1, 300 do
    if i % 37 == 0 then collectgarbage("step", 2) end
    local f = make1(i)
    assert(f(5) == i + 6)
    assert(f(4) == i + 10)
    fns1[i] = f

    local g1, g2 = make2(i, i * 2)
    assert(g1(1) == i + 1 + i * 2)
    assert(g2(3) == (i + 1) * 10 + (i * 2 + 3))
    fns2[i] = g1

    local fh, fl = make_desc(i, i + 100)
    assert(fh() == i + 120 and fl() == i + 10, "P3c descending openuv mismatch")

    local tf, tv = tail_close(i)
    assert(tf() == i * 2 + 1 and tv == i * 2 + 1, "P3c tail_close mismatch")
  end

  collectgarbage("collect")
  for i = 1, 300 do
    assert(fns1[i](0) == i + 10, "P3c post-GC uv1 mismatch")
    assert(fns2[i](0) == (i + 1) + (i * 2 + 3), "P3c post-GC uv2 mismatch")
  end
end

-- ---------------------------------------------------------------------------
-- 5. R31A-P3d: STUB_TSETS prop-proxy bloom-FP + pkey IC + Brent/rehash
-- ---------------------------------------------------------------------------
do
  local setter_calls = 0
  local props_mt = {
    __index = function(t, k)
      local p = rawget(t, "_")
      local prop = p and p[k]
      if prop then return prop[1] end
      local mt = getmetatable(t)
      return rawget(mt, k)
    end,
    __newindex = function(t, k, v)
      local p = rawget(t, "_")
      local prop = p and p[k]
      if prop then
        local old = prop[1]
        prop[1] = v
        if prop[2] then prop[2](t, v, old) end
        return
      end
      rawset(t, k, v)
    end,
  }

  local function make_proxy()
    local p = {}
    -- Populate many property keys in "_" to create bloom false positives on regular fields!
    for j = 1, 14 do
      p["prop_" .. j] = { j, function(self, nv, ov)
        setter_calls = setter_calls + 1
        self.last_prop_val = nv
      end }
    end
    local obj = setmetatable({ _ = p }, props_mt)
    return obj
  end

  local function init_fields(o, idx)
    -- Mix of raw non-property fields (many will hit bloom FP!) + real property writes + rehash
    o.f1 = idx
    o.f2 = idx + 1
    o.f3 = idx + 2
    o.f4 = idx + 3
    o.f5 = idx + 4
    o.f6 = idx + 5
    o.f7 = idx + 6
    o.f8 = idx + 7
    o.f9 = idx + 8
    o.f10 = idx + 9
    o.prop_1 = idx * 10
    o.prop_14 = idx * 20
  end

  for i = 1, 200 do
    local o = make_proxy()
    init_fields(o, i)
    assert(o.f1 == i and o.f10 == i + 9, "P3d raw field write mismatch")
    assert(o.prop_1 == i * 10 and o.prop_14 == i * 20, "P3d prop setter read mismatch")
    assert(o.last_prop_val == i * 20, "P3d prop setter side-effect missing")
  end
  assert(setter_calls == 400, "P3d setter_calls mismatch: " .. tostring(setter_calls))
end

-- ---------------------------------------------------------------------------
-- 6. R31A-P4a + P4b + P4c: next(t)==nil inline IR, vm_tab_isempty_fast, 1-shift table.remove
-- ---------------------------------------------------------------------------
do
  -- P4a: hmask==0, asize<=2
  local function is_empty(t) return next(t) == nil end

  for i = 1, 150 do
    local a = {}
    assert(is_empty(a) == true)
    a[1] = i
    assert(is_empty(a) == false)
    local removed = table.remove(a, 1)
    assert(removed == i and is_empty(a) == true)
  end

  -- P4a: asize==0, hmask==1 (both slots empty, slot0 live, slot1 live, clear both, re-add)
  for i = 1, 150 do
    local h = { x = 1, y = 2 }
    assert(is_empty(h) == false)
    h.x = nil
    assert(is_empty(h) == false)
    h.y = nil
    assert(is_empty(h) == true)
    h.x = 42
    assert(is_empty(h) == false)
    h.x = nil
    assert(is_empty(h) == true)
  end

  -- P4b: vm_tab_isempty_fast across hmask = 1, 3, 7, 15, 31, 63, 127, 255
  -- Ensure EVERY single key position is detected as non-empty, and empty once cleared!
  for _, n in ipairs({ 2, 4, 8, 16, 32, 64, 128, 256 }) do
    local t = {}
    local keys = {}
    for k = 1, n do
      local ks = "slot_" .. n .. "_" .. k
      keys[k] = ks
      t[ks] = k
    end
    -- Drain all keys
    for k = 1, n do t[keys[k]] = nil end
    -- Verify empty in a hot loop
    for r = 1, 40 do assert(is_empty(t) == true, "P4b false non-empty n=" .. n) end
    -- Verify EACH individual slot is detected as non-empty!
    for k = 1, n do
      t[keys[k]] = k
      assert(is_empty(t) == false, "P4b missed single key k=" .. k .. " n=" .. n)
      t[keys[k]] = nil
      assert(is_empty(t) == true, "P4b failed after clear k=" .. k .. " n=" .. n)
    end
  end

  -- P4c: Inline 1-shift table.remove (pos + 1 == len), with & without result
  local function rem_ret(t, p) return table.remove(t, p) end
  local function rem_noret(t, p) table.remove(t, p) end

  for i = 1, 150 do
    local t = { "a", "b" }
    local r = rem_ret(t, 1)
    assert(r == "a" and #t == 1 and t[1] == "b" and t[2] == nil, "P4c ret len=2 mismatch")

    local t2 = { 10, 20, 30 }
    local r2 = rem_ret(t2, 2)
    assert(r2 == 20 and #t2 == 2 and t2[1] == 10 and t2[2] == 30 and t2[3] == nil, "P4c ret len=3 mismatch")

    local t3 = { true, false }
    rem_noret(t3, 1)
    assert(#t3 == 1 and t3[1] == false and t3[2] == nil, "P4c noret bool mismatch")

    -- Shift > 1 still falls back cleanly to C helper
    local t4 = { 1, 2, 3, 4 }
    local r4 = rem_ret(t4, 1)
    assert(r4 == 1 and #t4 == 3 and t4[1] == 2 and t4[2] == 3 and t4[3] == 4, "P4c multi-shift mismatch")
  end
end

-- ---------------------------------------------------------------------------
-- 7. R31A-P5a: aa_table dominating IR_NE + adversarial self-aliasing (t._ = t)
-- ---------------------------------------------------------------------------
do
  local src = {}
  for i = 1, 20 do src["k" .. i] = i end

  local function copy_into_backing(obj, keys_tbl)
    for k, v in pairs(keys_tbl) do
      obj._[k] = { nil, v }
    end
  end

  -- Normal non-aliasing case (obj._ ~= obj): triggers IR_NE(obj, obj._) + LICM!
  local objs = {}
  for i = 1, 100 do
    local o = { _ = {} }
    copy_into_backing(o, src)
    assert(o._.k1[2] == 1 and o._.k20[2] == 20, "P5a normal copy mismatch")
    objs[i] = o
  end

  -- Adversarial self-aliasing case: obj._ == obj!
  -- Mid-loop switch MUST exit IR_NE guard cleanly and NOT corrupt!
  local self_alias = {}
  self_alias._ = self_alias
  local alias_keys = { a = 11, b = 22, c = 33 }
  copy_into_backing(self_alias, alias_keys)
  assert(self_alias._ == self_alias, "P5a self_alias._ corrupted")
  assert(self_alias.a[2] == 11 and self_alias.b[2] == 22 and self_alias.c[2] == 33,
         "P5a self_alias write mismatch")

  -- Adversarial key literally named "_" on self_alias: overwrites obj._ mid-loop!
  local overwrite_alias = {}
  overwrite_alias._ = overwrite_alias
  local new_backing = {}
  local tricky = { _ = new_backing }
  copy_into_backing(overwrite_alias, tricky)
  assert(type(overwrite_alias._) == "table" and overwrite_alias._[2] == new_backing,
         "P5a overwrite _ on self_alias mismatch")

  -- Recording from scratch when obj._ == obj on EVERY iteration (must NOT GFAIL!)
  local function copy_self_only(o, ks)
    for k, v in pairs(ks) do
      o._[k] = v
    end
  end
  for i = 1, 100 do
    local sa = {}
    sa._ = sa
    copy_self_only(sa, { x = i, y = i + 1 })
    assert(sa.x == i and sa.y == i + 1 and sa._ == sa, "P5a record-self mismatch")
  end
end

-- ---------------------------------------------------------------------------
-- 8. R31A-P5b: _G stdlib epoch (sj_g_std_epoch) + monkey-patch invalidation
-- ---------------------------------------------------------------------------
do
  local function use_std(t)
    local s = 0
    for i = 1, 80 do
      assert(type(t) == "table")
      if next(t) ~= nil then
        s = s + math.floor(tonumber("3") + select("#", 1, 2))
      end
      s = s + #tostring(i)
    end
    return s
  end

  local sample = { a = 1 }
  local expected = use_std(sample)
  for r = 1, 40 do
    assert(use_std(sample) == expected, "P5b stdlib fold mismatch")
  end

  -- Ensure storing `.type` / `.next` on a normal table does NOT corrupt _G or fail
  local norm = {}
  for i = 1, 100 do
    norm.type = "pig"
    norm.next = i
    assert(type(norm) == "table" and norm.type == "pig" and norm.next == i)
  end

  -- Adversarial monkey-patch of _G.type via Tier-2 / Tier-1.5 / Tier-0 / rawset!
  local orig_type = _G.type
  local orig_next = _G.next
  local patch_hits = 0

  local function check_type(x) return type(x) end
  for i = 1, 120 do assert(check_type(sample) == "table") end

  -- Patch via global assignment
  _G.type = function(x)
    patch_hits = patch_hits + 1
    return "patched_" .. orig_type(x)
  end
  for i = 1, 100 do
    assert(check_type(sample) == "patched_table", "P5b monkey-patch type not observed!")
  end
  assert(patch_hits == 100, "P5b patch_hits mismatch: " .. tostring(patch_hits))

  -- Patch via rawset(_G, "next", ...)
  local next_hits = 0
  local function check_next(t) return next(t) end
  for i = 1, 100 do assert(check_next(sample) == "a") end
  rawset(_G, "next", function(t)
    next_hits = next_hits + 1
    return "custom_key"
  end)
  for i = 1, 50 do
    assert(check_next(sample) == "custom_key", "P5b rawset(_G,'next') not observed!")
  end
  assert(next_hits == 50, "P5b next_hits mismatch")

  -- Restore globals cleanly
  _G.type = orig_type
  _G.next = orig_next
  assert(check_type(sample) == "table" and check_next(sample) == "a")

  -- Custom setfenv must NEVER mistakenly fold _G's stdlib
  local custom_env = { type = function() return "env_custom" end }
  local function env_fn(x) return type(x) end
  setfenv(env_fn, custom_env)
  for i = 1, 120 do
    assert(env_fn(sample) == "env_custom", "P5b setfenv isolation broken!")
  end
end

-- ---------------------------------------------------------------------------
-- 9. R31A-P6b: Repeat LUNROLL side-exit fast-fail correctness
-- ---------------------------------------------------------------------------
do
  local function inner_var(n)
    local s = 0
    for i = 1, n do s = s + i end
    return s
  end
  local tot = 0
  for i = 1, 200 do
    if i % 5 == 0 then
      tot = tot + inner_var((i % 25) + 1)
    else
      tot = tot + 1
    end
  end
  local exp = 0
  for i = 1, 200 do
    if i % 5 == 0 then
      local n = (i % 25) + 1
      exp = exp + (n * (n + 1)) / 2
    else
      exp = exp + 1
    end
  end
  assert(tot == exp, "P6b checksum mismatch")
end

print("R31_VM_OPT_OK")
