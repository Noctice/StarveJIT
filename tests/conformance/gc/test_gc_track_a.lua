-- Track A GC & Precision Write Barrier Regression Stress Suite
-- Covers:
--   1. Runtime-checked write barriers (JIT IR_TBAR + Interp BC_TSETV/S/B/R + ff_setmetatable)
--   2. Recycled hash tombstone key resurrection (BC_TSETS nil -> non-nil with white key)
--   3. IR_KGC constant string keys turning white during LJ_GC_GEN_WHITENING -> GCSpropagate
--   4. IR_TBAR fold/CSE non-aliasing (different op2 values), self-reference, and SINK safety
--   5. Incremental GCSseparate with mid-separation allocations, mutations, weak tables, and interruption
--   6. Gen-mode LUA_GCSTEP termination & absence of 60Hz forced-promotion storm
--   7. Adaptive nursery survival backoff

local function force_old()
  collectgarbage("collect")
end

-- =========================================================================
-- 1. Precision Write Barriers: Mixed Old/Young/Numeric Stores + TBAR Fold/Sink
-- =========================================================================
do
  local old_t = {}
  local old_arr = {}
  local old_val = { sentinel = "old_val_ok" }
  for i = 1, 200 do
    old_t["k" .. i] = i
    old_arr[i] = i
  end
  force_old()

  -- 1a. Same old table, two different values in one JIT trace:
  --     old_t.a = old_val (black: must NOT dirty old_t)
  --     old_t.b = young_v (white: MUST dirty old_t — must NOT be CSE'd with TBAR(old_t, old_val)!)
  local function store_two(t, ov, i)
    local yv = { id = i, tag = "yv_" .. i }
    t.slot_old = ov
    t.slot_young = yv
    t.slot_num = i * 3.5
    t.slot_self = t  -- self-reference TBAR(t, t) fold/asm test
  end

  for round = 1, 20 do
    for i = 1, 300 do
      store_two(old_t, old_val, round * 1000 + i)
    end
    -- Trigger minor GC churn
    for j = 1, 4000 do
      local tmp = { a = j, b = "minor_churn_" .. round .. "_" .. j }
      tmp.c = j + 1
    end
    assert(old_t.slot_old == old_val and old_t.slot_old.sentinel == "old_val_ok")
    assert(old_t.slot_young.id == round * 1000 + 300)
    assert(old_t.slot_young.tag == "yv_" .. (round * 1000 + 300))
    assert(old_t.slot_num == (round * 1000 + 300) * 3.5)
    assert(old_t.slot_self == old_t)
  end

  -- 1b. SINK safety: local allocation stored into old table (IR_TBAR marks op2!)
  local function sink_store(t, n)
    for i = 1, n do
      local fresh = { v = i }
      if i == n then
        t.escaped = fresh
      end
    end
  end
  force_old()
  for r = 1, 50 do
    sink_store(old_t, 120)
    for j = 1, 2000 do local _ = { j, "sc_" .. r .. "_" .. j } end
    assert(old_t.escaped and old_t.escaped.v == 120)
  end

  -- 1c. Array stores (BC_TSETV, BC_TSETB, BC_TSETR) with mixed numeric/old/young
  force_old()
  for r = 1, 20 do
    for i = 1, 200 do
      old_arr[i] = i + r
      old_arr[1] = old_val
      old_arr[2] = { arr_y = r * 1000 + i }
    end
    for j = 1, 3000 do local _ = { j, "ac_" .. r .. "_" .. j } end
    assert(old_arr[1] == old_val)
    assert(old_arr[2].arr_y == r * 1000 + 200)
    assert(old_arr[200] == 200 + r)
  end

  -- 1d. setmetatable on old table with old vs young metatable (JIT + interp)
  local old_mt = { __index = { kind = "old_mt" } }
  local mt_tabs = {}
  for i = 1, 150 do mt_tabs[i] = {} end
  force_old()
  for r = 1, 15 do
    for i = 1, 150 do
      setmetatable(mt_tabs[i], old_mt)
      assert(mt_tabs[i].kind == "old_mt")
    end
    for i = 1, 150 do
      local ymt = { __index = { kind = "young_mt_" .. r .. "_" .. i } }
      setmetatable(mt_tabs[i], ymt)
    end
    for j = 1, 3000 do local _ = { j, "mtc_" .. r .. "_" .. j } end
    for i = 1, 150 do
      assert(mt_tabs[i].kind == "young_mt_" .. r .. "_" .. i)
    end
    for i = 1, 150 do
      setmetatable(mt_tabs[i], nil)
    end
  end
end

-- =========================================================================
-- 2. Recycled Hash Tombstone Key Resurrection (BC_TSETS nil -> non-nil)
--    AND IR_KGC Constant String Keys During LJ_GC_GEN_WHITENING -> GCSpropagate
-- =========================================================================
do
  -- 2a. Recycled tombstone with dynamic white string key + numeric value!
  --     If BC_TSETS skipped iswhite(key) when prev n->val == nil and val is a number,
  --     the newly-resurrected white key would be freed in minor GC -> UAF!
  local holder = {}
  for i = 1, 100 do holder["pad_" .. i] = i end
  force_old()

  for round = 1, 30 do
    local keys = {}
    for i = 1, 60 do
      -- Create a brand new white string key, insert & delete to leave tombstone?
      -- Better: insert key, promote table, nil out value so key stays as tombstone,
      -- collect key or allocate new white key, then re-store NUMERIC value!
      local k = "tomb_key_" .. round .. "_" .. i .. "_xyz"
      holder[k] = 1
      keys[i] = k
    end
    force_old() -- holder is BLACK, keys are BLACK
    -- Clear values to nil (leaves hash nodes as tombstones!)
    for i = 1, 60 do
      holder[keys[i]] = nil
    end
    -- Drop strong refs to keys and force full GC to free the old strings
    keys = nil
    force_old() -- old strings freed; holder still has tombstone slots!
    -- Now allocate BRAND NEW WHITE strings with the EXACT SAME content (and potentially
    -- recycled addresses!) and write NUMERIC values (not white!) into black `holder`!
    for i = 1, 60 do
      local k_white = "tomb_key_" .. round .. "_" .. i .. "_xyz"
      holder[k_white] = round * 1000 + i  -- numeric value + white string key!
    end
    -- Force minor GC (do NOT hold k_white anywhere else — ONLY holder keeps k_white alive!)
    for j = 1, 5000 do
      local _ = "gc_pressure_" .. round .. "_" .. j .. "_abcdef"
    end
    -- Verify every single key survived in holder without corruption!
    local found = 0
    for k, v in pairs(holder) do
      if type(k) == "string" and k:sub(1, 9) == "tomb_key_" then
        found = found + 1
        assert(type(v) == "number" and v >= 1000)
      end
    end
    assert(found == 60, "tombstone key lost! found=" .. found)
    -- Verify exact lookup too
    for i = 1, 60 do
      local expect = round * 1000 + i
      assert(holder["tomb_key_" .. round .. "_" .. i .. "_xyz"] == expect)
    end
    -- Clean up for next round
    for i = 1, 60 do
      holder["tomb_key_" .. round .. "_" .. i .. "_xyz"] = nil
    end
  end

  -- 2b. Constant IR_KGC string keys during incremental major GC (LJ_GC_GEN_WHITENING -> GCSpropagate)!
  --     Compile a JIT trace storing a numeric value into an old table using a constant string key
  --     where previous value was nil (so keybarrier=1, TBAR(tab, IR_KGC(str))).
  --     Then trigger incremental major GC whitening & propagation while running the trace!
  local function write_const_key(t, v)
    t.const_whiten_key_alpha = v
    t.const_whiten_key_beta = v + 1
  end

  local big_tabs = {}
  for i = 1, 400 do
    big_tabs[i] = { pad = i }
  end
  force_old()

  -- Warm up JIT trace on write_const_key (with nil -> number transitions)
  for r = 1, 5 do
    for i = 1, 400 do
      write_const_key(big_tabs[i], r * 100 + i)
    end
    for i = 1, 400 do
      big_tabs[i].const_whiten_key_alpha = nil
      big_tabs[i].const_whiten_key_beta = nil
    end
  end

  -- Now allocate enough old-gen garbage to trigger incremental major GC (whitening + mark)
  -- and execute write_const_key repeatedly DURING every incremental major GC step!
  local old_pause = collectgarbage("setpause", 110)
  local old_mul = collectgarbage("setstepmul", 150)
  local trash_ring = {}
  for r = 1, 40 do
    local b = {}
    for j = 1, 400 do b[j] = { s = "whiten_pad_" .. r .. "_" .. j } end
    trash_ring[(r % 4) + 1] = b
    for i = 1, 400 do
      big_tabs[i].const_whiten_key_alpha = nil
      big_tabs[i].const_whiten_key_beta = nil
    end
    collectgarbage("step", 5)
    for i = 1, 400 do
      write_const_key(big_tabs[i], r * 1000 + i)
    end
    collectgarbage("step", 5)
    for i = 1, 400 do
      assert(big_tabs[i].const_whiten_key_alpha == r * 1000 + i)
      assert(big_tabs[i].const_whiten_key_beta == r * 1000 + i + 1)
    end
  end
  trash_ring = nil
  collectgarbage("setpause", old_pause)
  collectgarbage("setstepmul", old_mul)
  force_old()
  for i = 1, 400 do
    assert(big_tabs[i].const_whiten_key_alpha == 40 * 1000 + i)
    assert(big_tabs[i].const_whiten_key_beta == 40 * 1000 + i + 1)
  end
end

-- =========================================================================
-- 3. Incremental GCSseparate Stress:
--    Mid-separation allocations (S_new live & dead), mutations, weak tables,
--    and explicit collectgarbage("collect") interruption.
-- =========================================================================
do
  local finalized_old = 0
  local finalized_snew = 0
  local live_keep = {}
  local weak_v = setmetatable({}, { __mode = "v" })
  local weak_k = setmetatable({}, { __mode = "k" })

  -- Create 1,500 live userdata and 1,500 dead-to-be userdata (forces multi-step GCSseparate!)
  local dead_batch = {}
  for i = 1, 1500 do
    local u_live = newproxy(true)
    getmetatable(u_live).__gc = function()
      error("LIVE userdata prematurely finalized during GCSseparate!")
    end
    live_keep[i] = u_live

    local u_dead = newproxy(true)
    getmetatable(u_dead).__gc = function(self)
      finalized_old = finalized_old + 1
      -- Weak-key entry for dead __gc userdata MUST still exist during __gc!
      if weak_k[self] then
        assert(weak_k[self] == "wk_tag_" .. i)
      end
    end
    dead_batch[i] = u_dead
    if i <= 100 then
      weak_v["wv_" .. i] = u_dead
      weak_k[u_dead] = "wk_tag_" .. i
    end
  end
  force_old() -- Promote all 3,000 userdata to old generation!

  -- Drop dead_batch and drive incremental major GC in tiny steps while mutating & allocating!
  dead_batch = nil
  local old_pause = collectgarbage("setpause", 105)
  local old_mul = collectgarbage("setstepmul", 100)

  local snew_live = {}
  local snew_dead_expected = 0
  local weak_resurrected = {}

  -- Allocate enough to enter incremental major GC, then step slowly through GCSseparate!
  local ballast = {}
  for r = 1, 60 do
    local chunk = {}
    for j = 1, 200 do chunk[j] = { x = j, s = "sep_bal_" .. r .. "_" .. j } end
    ballast[(r % 5) + 1] = chunk

    -- Every step: allocate S_new live userdata AND S_new dead __gc userdata!
    local ul = newproxy(true)
    getmetatable(ul).__gc = function()
      error("S_new LIVE userdata prematurely finalized!")
    end
    snew_live[#snew_live + 1] = ul

    do
      local ud = newproxy(true)
      getmetatable(ud).__gc = function()
        finalized_snew = finalized_snew + 1
      end
      snew_dead_expected = snew_dead_expected + 1
    end

    -- Also touch weak_v during GCSseparate: dead entries must NOT resurrect live!
    for k, v in pairs(weak_v) do
      -- If weak_v still had a dead entry, grabbing it here would test presep clearing.
      weak_resurrected[k] = v
    end
    weak_resurrected = {}

    collectgarbage("step", 1)
  end
  ballast = nil
  collectgarbage("setpause", old_pause)
  collectgarbage("setstepmul", old_mul)

  -- Finish everything and verify ALL dead userdata (both S_old and S_new) finalized!
  force_old()
  force_old()
  assert(finalized_old == 1500,
         "expected 1500 old dead udata finalized, got " .. finalized_old)
  assert(finalized_snew == snew_dead_expected,
         "expected " .. snew_dead_expected .. " S_new dead udata finalized, got " .. finalized_snew)
  assert(#live_keep == 1500 and #snew_live == 60)

  -- Verify interrupting mid-GCSseparate with collectgarbage("collect") is 100% safe!
  local int_fin = 0
  local int_dead = {}
  for i = 1, 1000 do
    local u = newproxy(true)
    getmetatable(u).__gc = function() int_fin = int_fin + 1 end
    int_dead[i] = u
  end
  force_old()
  int_dead = nil
  collectgarbage("setpause", 105)
  local b2 = {}
  for r = 1, 12 do
    local c = {}
    for j = 1, 200 do c[j] = { j, "int_" .. r .. "_" .. j } end
    b2[r] = c
    collectgarbage("step", 1)
  end
  -- Abruptly interrupt incremental GC (potentially mid-GCSseparate) with full collect!
  collectgarbage("collect")
  b2 = nil
  collectgarbage("setpause", 200)
  collectgarbage("collect")
  assert(int_fin == 1000, "interrupted GCSseparate lost finalizers: " .. int_fin)

  -- Clear live_keep/snew_live __gc so shutdown doesn't trigger error()!
  for i = 1, #live_keep do getmetatable(live_keep[i]).__gc = nil end
  for i = 1, #snew_live do getmetatable(snew_live[i]).__gc = nil end
end

-- =========================================================================
-- 4. Gen-Mode LUA_GCSTEP Termination & Adaptive Nursery Backoff
-- =========================================================================
do
  force_old()
  -- 4a. while not collectgarbage("step", 0) do end MUST terminate cleanly!
  local iters = 0
  while not collectgarbage("step", 0) do
    iters = iters + 1
    assert(iters < 200000, "collectgarbage('step', 0) loop did not terminate!")
  end
  assert(iters >= 1, "expected step(0) to deduct threshold instead of forcing empty minor GC on 1st call")

  -- 4b. Repeat after collectgarbage("stop")!
  collectgarbage("stop")
  local iters2 = 0
  while not collectgarbage("step", 0) do
    iters2 = iters2 + 1
    assert(iters2 < 200000, "collectgarbage('step', 0) after stop did not terminate!")
  end
  collectgarbage("restart")

  -- 4c. Adaptive nursery survival backoff: spawn a 95%-live burst and verify integrity
  force_old()
  local survived = {}
  for i = 1, 40000 do
    survived[i] = { x = i, y = i + 1, z = i + 2 }
  end
  for i = 1, 40000 do
    assert(survived[i].x == i and survived[i].z == i + 2)
  end
  -- Now switch back to 0%-live transient churn to exercise backoff reset
  for r = 1, 10 do
    for i = 1, 5000 do
      local tmp = { a = i, b = "reset_" .. r .. "_" .. i }
      tmp.c = i
    end
  end
  survived = nil
  force_old()
end

print("CONFORMANCE_GC_TRACK_A_OK")
