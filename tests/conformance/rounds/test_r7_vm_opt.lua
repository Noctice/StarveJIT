-- Track 7A Conformance & Stress Suite (test_r7_vm_opt.lua)
-- Covers:
--   1. Bug Fix #1: BC_ITERN dense-array fast-path with 1-key hash tables ({ a = 1 }),
--      mixed ({ [1] = "x", a = 1 }), empty {}, dense arrays, and polymorphic transitions.
--   2. Bug Fix #2: GC atomic2 / lj_trace_gc_evict_dead safety when GC runs from JIT
--      (tvref(g->jit_base) != NULL) with dead short-lived closures/protos.
--   3. Opt #1: Closure-keyed SJTNewFB + multi-level fast hbits + 32-slot concurrent
--      SJProtoTpl on 80-class DST class.lua OOP factory (including 1-2 prop obj._).
--   4. Opt #2: Fast slab lj_tab_dup_skel & newtab, lj_tab_newkey string fast-path,
--      and lj_tab_resize direct string rehash + GC write barrier & alloc profiler parity.

local function assert_eq(a, b, msg)
  if a ~= b then
    error(string.format("%s: got %s, expected %s", msg or "assert_eq", tostring(a), tostring(b)), 2)
  end
end

-- =========================================================================
-- 1. Bug Fix #1: BC_ITERN dense-array fast-path vs 1-key hash & polymorphic
-- =========================================================================
do
  -- 1a. Standalone compiled loop over 1-key hash table { a = 1 }
  local function sum_pairs(t)
    local cnt, sum = 0, 0
    for k, v in pairs(t) do
      cnt = cnt + 1
      if type(v) == "number" then sum = sum + v end
    end
    return cnt, sum
  end

  -- First compile sum_pairs on empty {} and dense arrays {1, 2, 3} so the
  -- dense-array BC_ITERN fast-path trace is compiled FIRST!
  for i = 1, 200 do
    local c0, s0 = sum_pairs({})
    assert_eq(c0, 0, "empty table count")
    assert_eq(s0, 0, "empty table sum")
  end
  for i = 1, 200 do
    local ca, sa = sum_pairs({ 10, 20, 30 })
    assert_eq(ca, 3, "dense array count")
    assert_eq(sa, 60, "dense array sum")
  end

  -- Now feed { a = 1 } (1-key hash table) into the ALREADY-COMPILED trace!
  for i = 1, 200 do
    local t1 = { a = i }
    local c1, s1 = sum_pairs(t1)
    assert_eq(c1, 1, "1-key hash count after empty/array trace")
    assert_eq(s1, i, "1-key hash sum after empty/array trace")
  end

  -- Now feed { [1] = "x", a = 1 } (1 array + 1 hash key) into same function!
  for i = 1, 200 do
    local tm = { [1] = "x", a = i * 2 }
    local seen_1, seen_a, cnt = false, false, 0
    for k, v in pairs(tm) do
      cnt = cnt + 1
      if k == 1 and v == "x" then seen_1 = true end
      if k == "a" and v == i * 2 then seen_a = true end
    end
    assert_eq(cnt, 2, "mixed [1]+a count")
    assert(seen_1 and seen_a, "mixed [1]+a must see both keys")
    local cm, sm = sum_pairs(tm)
    assert_eq(cm, 2, "sum_pairs mixed count")
    assert_eq(sm, i * 2, "sum_pairs mixed sum")
  end

  -- 1b. Polymorphic transitions within a SINGLE hot loop across all table shapes!
  local cleared_hash = { a = 99 }
  cleared_hash.a = nil
  local cleared_arr = { 1, 2, 3 }
  cleared_arr[1], cleared_arr[2], cleared_arr[3] = nil, nil, nil
  local shapes = {
    { t = {},                     exp_c = 0, exp_s = 0  },
    { t = { 1, 2 },               exp_c = 2, exp_s = 3  },
    { t = { a = 7 },              exp_c = 1, exp_s = 7  },
    { t = { [1] = "x", a = 11 },  exp_c = 2, exp_s = 11 },
    { t = { a = 3, b = 4 },       exp_c = 2, exp_s = 7  },
    { t = cleared_hash,           exp_c = 0, exp_s = 0  },
    { t = cleared_arr,            exp_c = 0, exp_s = 0  },
    { t = { [0] = 5, 10, 20 },    exp_c = 3, exp_s = 35 },
    { t = { nil, 42 },            exp_c = 1, exp_s = 42 },
  }
  for iter = 1, 400 do
    for s = 1, #shapes do
      local entry = shapes[s]
      local c, sm = sum_pairs(entry.t)
      assert_eq(c, entry.exp_c, "poly shape " .. s .. " count")
      assert_eq(sm, entry.exp_s, "poly shape " .. s .. " sum")
    end
  end

  -- 1c. Dynamic mutation from empty/array -> 1-key hash -> back to empty in compiled loop
  local mut = {}
  for iter = 1, 300 do
    if iter % 3 == 0 then
      mut.only = iter
    elseif iter % 3 == 1 then
      mut.only = nil
      mut[1] = iter
    else
      mut[1] = nil
    end
    local c, sm = sum_pairs(mut)
    if iter % 3 == 0 then
      assert_eq(c, 1, "mut 1-key hash count")
      assert_eq(sm, iter, "mut 1-key hash sum")
    elseif iter % 3 == 1 then
      assert_eq(c, 1, "mut 1-elem array count")
      assert_eq(sm, iter, "mut 1-elem array sum")
    else
      assert_eq(c, 0, "mut empty count")
      assert_eq(sm, 0, "mut empty sum")
    end
  end
end

-- =========================================================================
-- 2. Bug Fix #2: GC during active JIT execution with dead closures/protos
-- =========================================================================
do
  -- Compile traces on ephemeral closures/protos, drop them, and trigger GC
  -- cycles from inside hot allocating JIT traces (tvref(g->jit_base) != NULL).
  local total = 0
  for round = 1, 25 do
    local fn = assert(loadstring(
      "return function(n) local s = 0; for i = 1, n do s = s + i + " .. round .. " end; return s end"
    ))()
    total = total + fn(120)
    -- Immediately allocate heavily inside a hot trace so lj_gc_step_jit runs!
    local sink = {}
    for j = 1, 1500 do
      sink[(j % 64) + 1] = { x = j, y = j + round, z = "k" .. (j % 32) }
    end
    fn = nil
  end
  assert(total > 0, "GC-during-JIT closure stress sum")
  collectgarbage("collect")
end

-- =========================================================================
-- 3. Opt #1: 80-Class DST class.lua Closure-Keyed SJTNewFB + Multi-Probe SJProtoTpl
-- =========================================================================
do
  local function Class(base, _ctor, props)
    local c = {}
    if not _ctor and type(base) == "function" then
      _ctor = base
      base = nil
    elseif type(base) == "table" then
      for i, v in pairs(base) do c[i] = v end
      c._base = base
    end
    c.__index = c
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
      if c._ctor then
        c._ctor(obj, ...)
      end
      return obj
    end
    c._ctor = _ctor
    setmetatable(c, mt)
    return c
  end

  local on_prop = function(self, v) return v end
  local Classes = {}
  local ExpectedFields = {}
  local ExpectedProps = {}

  for cid = 1, 80 do
    local nfields = 4 + (cid % 14) -- 4..17 fields
    local nprops = (cid % 5)       -- 0..4 props (tests 1-prop and 2-prop obj._ too!)
    local props = nil
    if nprops > 0 then
      props = {}
      for p = 1, nprops do
        props["p_" .. cid .. "_" .. p] = on_prop
      end
    end
    local lines = { "return function(self, inst, seed)", "  self.inst = inst" }
    for f = 1, nfields do
      lines[#lines + 1] = string.format("  self.c%d_f%d = seed + %d", cid, f, f)
    end
    lines[#lines + 1] = "end"
    Classes[cid] = Class(assert(loadstring(table.concat(lines, "\n")))(), nil, props)
    ExpectedFields[cid] = nfields
    ExpectedProps[cid] = nprops
  end

  -- 20 interleaved prefab recipes (10 components each) -> exercises 32 concurrent probes!
  local Prefabs = {}
  for p = 1, 20 do
    local list = {}
    for j = 1, 10 do
      local cid = ((p * 7 + j * 11) % 80) + 1
      list[j] = { name = "cmp_" .. cid, cid = cid, cls = Classes[cid] }
    end
    Prefabs[p] = list
  end

  local inst_ref = { tag = "entity" }
  -- Spawn interleaved across all 20 prefabs
  for i = 1, 400 do
    local recipe = Prefabs[((i - 1) % 20) + 1]
    for j = 1, #recipe do
      local r = recipe[j]
      local o = r.cls(inst_ref, i + j)
      assert_eq(o.inst, inst_ref, "class " .. r.cid .. " inst")
      assert_eq(getmetatable(o), r.cls, "class " .. r.cid .. " mt")
      local nf = ExpectedFields[r.cid]
      assert_eq(o["c" .. r.cid .. "_f1"], i + j + 1, "class " .. r.cid .. " f1")
      assert_eq(o["c" .. r.cid .. "_f" .. nf], i + j + nf, "class " .. r.cid .. " fN")
      local np = ExpectedProps[r.cid]
      if np > 0 then
        assert(type(o._) == "table", "class " .. r.cid .. " obj._")
        local pcnt = 0
        for pk, pv in pairs(o._) do
          pcnt = pcnt + 1
          assert_eq(pv[1], nil, "prop slot 1 nil")
          assert_eq(pv[2], on_prop, "prop slot 2 fn")
        end
        assert_eq(pcnt, np, "class " .. r.cid .. " prop count")
      else
        assert_eq(o._, nil, "class " .. r.cid .. " no props")
      end
    end
  end

  -- Stress >32 abandoned probes to verify LRU eviction & GC safety of SJTplProbe pool
  local Abandoned = {}
  for a = 1, 45 do
    local code = string.format(
      "return function(v) local t = {} t.ab_%d_1 = v t.ab_%d_2 = v+1 t.ab_%d_3 = v+2 return t end",
      a, a, a)
    Abandoned[a] = assert(loadstring(code))()
    -- Call 4 times: learns hbits (3 calls) + arms probe #1 (4th call), then abandon!
    for w = 1, 4 do
      local t = Abandoned[a](w)
      assert_eq(t["ab_" .. a .. "_3"], w + 2)
    end
  end
  Abandoned = nil
  collectgarbage("collect")
  collectgarbage("collect")

  -- Re-instantiate all 80 classes after GC cycles + add unexpected extra keys
  for cid = 1, 80 do
    for iter = 1, 20 do
      local o = Classes[cid](inst_ref, iter)
      o.unexpected_extra = cid * 100 + iter
      assert_eq(o.unexpected_extra, cid * 100 + iter, "extra key on cloned class " .. cid)
      assert_eq(o["c" .. cid .. "_f1"], iter + 1, "re-verify f1 after GC")
    end
  end
end

-- =========================================================================
-- 4. Opt #2: lj_tab_newkey fast-path, lj_tab_resize direct string rehash,
--            GC write barriers, and alloc profiler parity
-- =========================================================================
do
  -- 4a. Mixed key types, -0.0 canonicalization, tombstone rechaining, hash collisions
  local function test_newkey_stress()
    local t = {}
    -- Start from hmask == 0, insert string key first
    t.first = 1
    -- Canonicalize -0.0 -> +0.0
    local mz = -0.0
    t[mz] = "zero"
    assert_eq(t[0], "zero", "-0.0 key lookup via +0.0")
    t[true] = "T"
    t[false] = "F"
    local kt = {}
    t[kt] = "tabkey"
    -- Add 40 string keys to force multiple rehashes (hbits 1->2->3->4->5->6)
    for i = 1, 40 do
      t["str_key_" .. i] = i * 3
    end
    -- Delete half (creating tombstones) and re-insert colliding new strings
    for i = 1, 40, 2 do
      t["str_key_" .. i] = nil
    end
    for i = 41, 80 do
      t["str_key_" .. i] = i * 5
    end
    -- Verify all live keys
    assert_eq(t.first, 1)
    assert_eq(t[0], "zero")
    assert_eq(t[true], "T")
    assert_eq(t[false], "F")
    assert_eq(t[kt], "tabkey")
    for i = 2, 40, 2 do
      assert_eq(t["str_key_" .. i], i * 3, "surviving even key " .. i)
    end
    for i = 1, 40, 2 do
      assert_eq(t["str_key_" .. i], nil, "deleted odd key " .. i)
    end
    for i = 41, 80 do
      assert_eq(t["str_key_" .. i], i * 5, "new key " .. i)
    end
  end
  for r = 1, 50 do test_newkey_stress() end

  -- 4b. Rehash of old/black tables with incremental GC active (write barrier & array shrink)
  do
    local old_tables = {}
    for i = 1, 100 do
      local t = { 1, 2, 3, 4, 5, 6, 7, 8 }
      t.s1 = "init_" .. i
      t.s2 = "init2_" .. i
      old_tables[i] = t
    end
    -- Promote old_tables into black/old generation
    collectgarbage("collect")
    collectgarbage("collect")
    -- Now mutate old black tables: delete array entries + add fresh young string keys
    -- forcing lj_tab_resize with array shrink AND string hash reinsertion!
    for i = 1, 100 do
      local t = old_tables[i]
      for a = 2, 8 do t[a] = nil end
      for k = 1, 25 do
        local dyn_k = "young_k_" .. tostring(i) .. "_" .. tostring(k)
        local dyn_v = { idx = k, parent = i }
        t[dyn_k] = dyn_v
      end
      if i % 10 == 0 then collectgarbage("step", 2) end
    end
    collectgarbage("collect")
    for i = 1, 100 do
      local t = old_tables[i]
      assert_eq(t[1], 1, "preserved array[1]")
      assert_eq(t.s1, "init_" .. i, "preserved s1")
      assert_eq(t["young_k_" .. i .. "_25"].idx, 25, "young key survived GC after rehash")
      assert_eq(t["young_k_" .. i .. "_25"].parent, i, "young val survived GC after rehash")
    end
  end

  -- 4c. Verify alloc profiler still samples newtab & lj_tab_dup_skel accurately!
  local ok_prof, prof = pcall(require, "starvejit.profiler")
  if ok_prof and prof and prof.start and prof.stop then
    local function make_obj(i)
      local t = {}
      t.a = i; t.b = i + 1; t.c = i + 2; t.d = i + 3
      return t
    end
    -- Warm up template first
    for i = 1, 40 do make_obj(i) end
    -- Enable alloc profiler -> must take slow path and sample!
    assert(prof.start({ sample_us = 0, alloc_bytes = 4096 }) == true)
    local keep = {}
    for i = 1, 4000 do
      keep[(i % 64) + 1] = make_obj(i)
    end
    local sum = prof.stop()
    assert(sum and sum.alloc and sum.alloc.samples >= 50,
      "alloc profiler must sample dup_skel/newtab (got " .. tostring(sum and sum.alloc and sum.alloc.samples) .. ")")
    assert(sum.alloc.total_bytes >= 500000,
      "alloc profiler total_bytes too low: " .. tostring(sum.alloc.total_bytes))
  end
end

-- =========================================================================
-- 5. Track 7A-bis Fix #1: No-op t[missing_key] = nil elides NEWREF/rehash
-- =========================================================================
do
  local jit_on = (starvejit ~= nil and starvejit.status()) or (jit ~= nil and jit.status())

  -- 5a. 50,000 missing-key t[k] = nil stores in a hot JIT loop must NOT grow table_data!
  -- Pre-create 500 distinct key tables and 100 target tables (DST brain.lua:93 pattern:
  -- for k, v in pairs(tickwaiters) do v[inst] = nil end) -> 50,000 missing-key stores!
  local waiters = {}
  for w = 1, 100 do
    waiters[w] = { keep = w }
  end
  local keys = {}
  for k = 1, 500 do
    keys[k] = { id = k }
  end
  local function clear_waiters(ws, ks)
    for ki = 1, #ks do
      local inst = ks[ki]
      for wi = 1, #ws do
        ws[wi][inst] = nil
      end
    end
  end
  -- Warm up JIT trace with 1 missing key first (so loop compiles before measurement)
  local warm_k = { { id = 0 } }
  for r = 1, 80 do
    clear_waiters(waiters, warm_k)
  end
  collectgarbage("collect")
  collectgarbage("collect")
  local kb_before = collectgarbage("count")
  clear_waiters(waiters, keys)
  local kb_after = collectgarbage("count")
  if jit_on then
    assert(kb_after - kb_before < 64,
      string.format("t[missing]=nil allocated %.1f KB (expected ~0 KB)", kb_after - kb_before))
  end
  -- Verify existing keys were NOT disturbed and missing keys still read nil
  for w = 1, 100 do
    assert_eq(waiters[w].keep, w, "existing key preserved after missing-key nil stores")
    assert_eq(waiters[w][keys[1]], nil, "missing key still nil")
  end

  -- 5b. Also test empty hash part (hmask == 0) missing-key nil stores!
  local empty_tabs = {}
  for i = 1, 50 do empty_tabs[i] = {} end
  local function clear_empty(ts, ks)
    for ki = 1, #ks do
      local inst = ks[ki]
      for ti = 1, #ts do
        ts[ti][inst] = nil
      end
    end
  end
  for r = 1, 80 do clear_empty(empty_tabs, warm_k) end
  collectgarbage("collect")
  local ekb0 = collectgarbage("count")
  clear_empty(empty_tabs, keys)
  local ekb1 = collectgarbage("count")
  if jit_on then
    assert(ekb1 - ekb0 < 64,
      string.format("empty-table t[missing]=nil allocated %.1f KB", ekb1 - ekb0))
  end

  -- 5c. t[existing_key] = nil MUST still delete existing keys (both hash and array)!
  local del_t = { a = 1, b = 2, [1] = 10, [2] = 20 }
  local function del_keys(t, k)
    t[k] = nil
  end
  for i = 1, 200 do
    del_t.dyn = i
    del_keys(del_t, "dyn")
    assert_eq(del_t.dyn, nil, "existing hash key must be deleted")
    del_t[2] = i
    del_keys(del_t, 2)
    assert_eq(del_t[2], nil, "existing array key must be deleted")
  end
  del_keys(del_t, "a")
  assert_eq(del_t.a, nil, "existing key 'a' deleted")
  assert_eq(del_t.b, 2, "untouched key 'b' intact")

  -- 5d. t[0/0] = nil MUST still throw NaN error (both empty hmask==0 and non-empty hash)!
  local function set_num_nil(t, k)
    t[k] = nil
  end
  local t_nonempty = { x = 1 }
  local t_empty = {}
  -- Warm up with non-integer float key (1.5) so rec_idx_key skips narrow_index!
  for i = 1, 200 do
    set_num_nil(t_nonempty, 1.5 + i)
    set_num_nil(t_empty, 1.5 + i)
  end
  local nan = 0 / 0
  local ok_nan1, err_nan1 = pcall(set_num_nil, t_nonempty, nan)
  assert(not ok_nan1, "t[0/0] = nil on non-empty table must throw error")
  assert(tostring(err_nan1):find("NaN", 1, true), "expected NaN error, got: " .. tostring(err_nan1))
  local ok_nan2, err_nan2 = pcall(set_num_nil, t_empty, nan)
  assert(not ok_nan2, "t[0/0] = nil on empty table must throw error")
  assert(tostring(err_nan2):find("NaN", 1, true), "expected NaN error, got: " .. tostring(err_nan2))

  -- 5e. t[nil] = nil MUST still throw nil index error!
  local function set_any_nil(t, k)
    t[k] = nil
  end
  for i = 1, 200 do
    set_any_nil(t_nonempty, "missing_" .. (i % 8))
  end
  local ok_nil, err_nil = pcall(set_any_nil, t_nonempty, nil)
  assert(not ok_nil, "t[nil] = nil must throw error")
  assert(tostring(err_nil):find("nil", 1, true), "expected nil error, got: " .. tostring(err_nil))

  -- 5f. Metatable __newindex MUST still fire when t[missing_key] = nil!
  local ni_cnt = 0
  local ni_k, ni_v = nil, "sentinel"
  local mt_nil = setmetatable({ present = 1 }, {
    __newindex = function(tbl, k, v)
      ni_cnt = ni_cnt + 1
      ni_k = k
      ni_v = v
    end
  })
  local function set_mt_nil(t, k)
    t[k] = nil
  end
  for i = 1, 200 do
    set_mt_nil(mt_nil, "absent_key")
  end
  assert_eq(ni_cnt, 200, "__newindex must fire on t[missing_key] = nil")
  assert_eq(ni_k, "absent_key", "__newindex key")
  assert_eq(ni_v, nil, "__newindex val")
end

-- =========================================================================
-- 6. Track 7A-bis Fix #2: sj_poly_mm for class.lua:33 getmetatable(t)[k]
-- =========================================================================
do
  local function poly_index(t, k)
    local p = rawget(t, "_")[k]
    if p ~= nil then
      return p[1]
    end
    return getmetatable(t)[k]
  end

  local classes = {}
  local instances = {}
  for c = 1, 20 do
    local cls = {}
    for d = 1, c * 2 do
      cls["pad_" .. c .. "_" .. d] = d
    end
    cls.id = c
    cls.compute = function(self, x) return self.val + c * 10 + x end
    cls.__index = poly_index
    classes[c] = cls

    local inst = { val = c, _ = { prop = { c * 3 } } }
    setmetatable(inst, cls)
    instances[c] = inst
  end

  local total = 0
  for iter = 1, 200 do
    for c = 1, 20 do
      local o = instances[c]
      total = total + o:compute(iter) + o.id + o.prop
    end
  end
  assert_eq(total, 1032000, "polymorphic class.lua:33 getmetatable(t)[k] sum")
end

-- =========================================================================
-- 7. Track 7A-bis Fix #3: lj_opt_fwd_wasnonnil + IRCALL_lj_tab_remove_shift
-- =========================================================================
do
  local ni_calls = 0
  local ni_last_k, ni_last_v
  local mt = {
    __newindex = function(tbl, k, v)
      ni_calls = ni_calls + 1
      ni_last_k = k
      ni_last_v = v
      rawset(tbl, k, v)
    end
  }
  local t = setmetatable({ 10, 20, 30, 40 }, mt)

  local function step_arr(arr, v)
    local prev = arr[4]
    arr[4] = prev + 1
    table.remove(arr, 1)
    arr[#arr + 1] = v
    return prev
  end
  for i = 1, 200 do
    local before = ni_calls
    local p = step_arr(t, 100 + i)
    assert_eq(ni_calls, before + 1, "table.remove + t[#t+1]=v must fire __newindex on iter " .. i)
    assert_eq(ni_last_k, 4, "__newindex key must be 4")
    assert_eq(ni_last_v, 100 + i, "__newindex val")
    assert_eq(t[4], 100 + i, "t[4] written by __newindex")
    assert(p ~= nil)
  end

  local function step_const_idx(arr, v)
    local a = arr[4]
    table.remove(arr, 1)
    arr[4] = v
    return a
  end
  for i = 1, 200 do
    local before = ni_calls
    step_const_idx(t, 500 + i)
    assert_eq(ni_calls, before + 1, "table.remove + t[4]=v must fire __newindex on iter " .. i)
    assert_eq(t[4], 500 + i, "t[4] value after const idx")
  end
end

-- =========================================================================
-- 8. Track 7A-bis Fix #4: Live trace IR_KGC pins weak-table + __gc userdata
--    BEFORE gc_clearweak_presep() and GCSseparate!
-- =========================================================================
do
  local jit_on = (starvejit ~= nil and starvejit.status()) or (jit ~= nil and jit.status())
  if newproxy and io and io.tmpfile then
    local finalized = 0
    local u = newproxy(true)
    getmetatable(u).__gc = function()
      finalized = finalized + 1
    end
    local fh = assert(io.tmpfile())
    local mt = getmetatable(fh)
    local orig_idx = mt.__index
    -- Special userdata (UDTYPE_IO_FILE) treats mt.__index as immutable and embeds
    -- idx_tbl directly into the compiled trace via IR_KGC (lj_record_mm_lookup).
    local idx_tbl = setmetatable({ ud = u, tag = 7 }, { __index = orig_idx })
    local weak_v = setmetatable({ tab = idx_tbl, ud = u }, { __mode = "v" })
    mt.__index = idx_tbl

    local read_tag = assert(loadstring([[
      return function(x)
        local s = 0
        for i = 1, 200 do
          s = s + x.tag
        end
        return s
      end
    ]]))()
    assert_eq(read_tag(fh), 1400, "compile trace pinning idx_tbl + __gc userdata via IR_KGC")

    -- Restore original file metatable and drop ALL strong Lua references to idx_tbl & u!
    mt.__index = orig_idx
    fh:close()
    fh = nil
    mt = nil
    idx_tbl = nil
    u = nil

    -- Create extra dummy __gc userdata so GCSseparate definitely runs as a phase!
    local dummies = {}
    for d = 1, 40 do
      local du = newproxy(true)
      getmetatable(du).__gc = function() end
      dummies[d] = du
    end
    dummies = nil

    -- Exercise both incremental atomic1 -> GCSseparate -> atomic2 and full GC cycles.
    for step = 1, 200 do
      collectgarbage("step", 1)
    end
    collectgarbage("collect")
    collectgarbage("collect")

    -- R8 (Item 7c): dead (white) GCtab / GCudata IR_KGC constants now evict
    -- stale traces immediately in atomic1() (matching interpreter semantics)
    -- instead of pinning dead tables/userdata until the enclosing function dies.
    assert_eq(finalized, 1, "unreferenced userdata must finalize (even when enclosing function is still alive)")
    assert_eq(weak_v.tab, nil, "weak-table tab entry must be cleared")
    assert_eq(weak_v.ud, nil, "weak-table ud entry must be cleared")

    -- Verify read_tag was safely unpatched and still executes cleanly after eviction.
    local fh2 = assert(io.tmpfile())
    local mt2 = getmetatable(fh2)
    local orig2 = mt2.__index
    mt2.__index = setmetatable({ tag = 5 }, { __index = orig2 })
    assert_eq(read_tag(fh2), 1000, "read_tag must still work after dead-GCtab trace eviction")
    mt2.__index = orig2
    fh2:close()
    read_tag = nil
    collectgarbage("collect")
  end
end

print("CONFORMANCE_R7_VM_OPT_OK")
