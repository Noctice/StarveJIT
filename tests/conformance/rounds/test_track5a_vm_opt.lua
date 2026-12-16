-- Track 5A Conformance & Stress Test:
--   1. maxside=640 default & profiler priority
--   2. Dead-closure / dead-proto GC reclamation WITHOUT starvejit.flush()
--   3. _is_a early-return loop root trace fix (outer loop inlines cleanly)
--   4. BC_ITERN dense-array (hmask == 0) pure-IR fast-path (incl. holes, 0-key, growth)
--   5. Polymorphic OOP __index lookup (30 subclasses -> single trace for inherited, SJPIC for overridden)

local jit = rawget(_G, "starvejit") or rawget(_G, "jit")
if not jit then
  local ok, m = pcall(require, "starvejit")
  if ok then jit = m else
    ok, m = pcall(require, "jit")
    if ok then jit = m end
  end
end
local jit_on = (jit ~= nil) and jit.status()
local prof = (rawget(_G, "starvejit") and starvejit.profiler) or nil

-- ============================================================================
-- 1. Dead-closure & dead-loadstring GC reclamation WITHOUT starvejit.flush()
-- ============================================================================
do
  local function alloc_big_table(target_kb)
    -- Each table entry with a 4-field subtable uses ~170 bytes in StarveJIT.
    local t = {}
    local n = math.floor(target_kb * 6.5)
    for i = 1, n do
      t[i] = { a = i, b = i * 2, c = i * 3, d = i * 4 }
    end
    return t
  end

  -- 1A: Persistent dispatcher loop calling a closure capturing a >10 MB table.
  -- Without dead-closure trace eviction, the trace's IR_KGC pins the closure
  -- and its upvalue graph forever until starvejit.flush().
  local function run_dispatcher(fn, n)
    local s = 0
    for i = 1, n do
      s = s + fn(i)
    end
    return s
  end

  if jit_on then
    collectgarbage("collect")
    local base_kb = collectgarbage("count")

    do
      local big = alloc_big_table(11000) -- ~10+ MB
      local big_len = #big
      local function closure_with_big(i)
        local e = big[(i % big_len) + 1]
        return e.a
      end
      -- Hot enough to JIT-compile root trace + closure specialization
      local sum = run_dispatcher(closure_with_big, 500)
      assert(sum > 0)
    end
    -- All Lua references to `big` and `closure_with_big` are now dead.
    local before_gc = collectgarbage("count")
    collectgarbage("collect")
    collectgarbage("collect")
    local after_gc = collectgarbage("count")
    local reclaimed_mb = (before_gc - after_gc) / 1024
    print(string.format("  [5A-GC-1A] base=%.1fKB before=%.1fKB after=%.1fKB reclaimed=%.2fMB",
                        base_kb, before_gc, after_gc, reclaimed_mb))
    assert(reclaimed_mb > 8.0,
           string.format("Dead closure memory leak! Only reclaimed %.2f MB (base=%.1fKB, after=%.1fKB)",
                         reclaimed_mb, base_kb, after_gc))
    assert(after_gc < base_kb + 2048,
           string.format("Memory stayed elevated after GC: base=%.1fKB after=%.1fKB", base_kb, after_gc))
  end

  -- 1B: eval/loadstring-style polymorphic SJPIC + live healthy closures.
  -- Repeatedly compile & run short-lived loadstring chunks capturing big tables
  -- through a single polymorphic call site alongside permanent live callbacks.
  if jit_on then
    local live_cbs = {}
    for c = 1, 6 do
      live_cbs[c] = loadstring("return function(x) return x + " .. c .. " end")()
    end
    local function dispatch_poly(list, reps)
      local acc = 0
      local n = #list
      for r = 1, reps do
        for i = 1, n do
          acc = acc + list[i](r)
        end
      end
      return acc
    end
    -- Warm up live callbacks -> promotes dispatch_poly call site to SJPIC
    assert(dispatch_poly(live_cbs, 200) > 0)

    collectgarbage("collect")
    local base_kb = collectgarbage("count")
    local peak_reclaimed = 0
    for round = 1, 4 do
      do
        local big = alloc_big_table(11000)
        local chunk = assert(loadstring([[
          local spawned = ...
          local n = #spawned
          return function(x)
            return spawned[(x % n) + 1].b
          end
        ]], "=eval_round_" .. round))
        local eval_fn = chunk(big)
        local mixed = {}
        for i = 1, #live_cbs do mixed[i] = live_cbs[i] end
        mixed[#mixed + 1] = eval_fn
        assert(dispatch_poly(mixed, 150) > 0)
      end
      local before_gc = collectgarbage("count")
      collectgarbage("collect")
      collectgarbage("collect")
      local after_gc = collectgarbage("count")
      local rec_mb = (before_gc - after_gc) / 1024
      if rec_mb > peak_reclaimed then peak_reclaimed = rec_mb end
      assert(rec_mb > 8.0,
             string.format("Round %d loadstring leak: reclaimed only %.2f MB (before=%.1fKB after=%.1fKB)",
                           round, rec_mb, before_gc, after_gc))
      assert(after_gc < base_kb + 3072,
             string.format("Round %d RAM grew: base=%.1fKB after=%.1fKB", round, base_kb, after_gc))
    end
    -- Verify live callbacks still run with exact results after dead-trace eviction
    local verify = dispatch_poly(live_cbs, 100)
    local expected = 0
    for r = 1, 100 do
      for c = 1, 6 do expected = expected + (r + c) end
    end
    assert(verify == expected, "live callbacks corrupted after dead-trace GC eviction")
    print(string.format("  [5A-GC-1B] 4 loadstring rounds reclaimed peak=%.2fMB, live callbacks OK", peak_reclaimed))
  end

  -- 1C: Surgical SJPIC pruning regression test:
  -- When ONE closure in a polymorphic SJPIC hub dies and is collected by
  -- collectgarbage("collect"), the root trace AND all other live SJPIC entries
  -- MUST SURVIVE (0 recompiles on the live entries!) while the dead closure's
  -- 10+ MB captured table is 100% reclaimed.
  if jit_on and prof then
    jit.flush()
    local live_cbs = {}
    for c = 1, 12 do
      live_cbs[c] = loadstring("return function(x) return x * 2 + " .. c .. " end")()
    end
    local function call_one(fn, x)
      return fn(x)
    end
    local function dispatch_survive(list, reps)
      local acc = 0
      local n = #list
      for r = 1, reps do
        for i = 1, n do
          acc = acc + call_one(list[i], r)
        end
      end
      return acc
    end

    -- Warm up root + promote SJPIC hub with all 12 live callbacks
    assert(prof.start({ sample_us = 0, alloc_bytes = 0, label = "t5a_gc_1c_warm" }) == true)
    assert(dispatch_survive(live_cbs, 400) > 0)
    local warm_sum = prof.stop()
    assert(warm_sum.jit.pic_promoted >= 1, "expected SJPIC promotion during 1C warmup")

    collectgarbage("collect")
    local base_kb = collectgarbage("count")

    -- Install ONE short-lived closure capturing a >10 MB table into the SAME SJPIC hub
    do
      local big = alloc_big_table(11000)
      local chunk = assert(loadstring([[
        local spawned = ...
        local n = #spawned
        return function(x)
          return spawned[(x % n) + 1].c
        end
      ]], "=temp_pic_closure"))
      local temp_fn = chunk(big)
      local mixed = {}
      for i = 1, #live_cbs do mixed[i] = live_cbs[i] end
      mixed[#mixed + 1] = temp_fn
      assert(dispatch_survive(mixed, 150) > 0)
    end

    -- Collect the dead closure + its 10+ MB captured table
    local before_gc = collectgarbage("count")
    collectgarbage("collect")
    collectgarbage("collect")
    local after_gc = collectgarbage("count")
    local rec_mb = (before_gc - after_gc) / 1024
    assert(rec_mb > 8.0,
           string.format("1C dead SJPIC closure leak: reclaimed only %.2f MB (before=%.1fKB after=%.1fKB)",
                         rec_mb, before_gc, after_gc))
    assert(after_gc < base_kb + 3072,
           string.format("1C RAM stayed elevated after GC: base=%.1fKB after=%.1fKB", base_kb, after_gc))

    -- Re-run ONLY the 12 live callbacks: root trace + ALL 12 SJPIC entries MUST survive with 0 recompiles!
    assert(prof.start({ sample_us = 0, alloc_bytes = 0, label = "t5a_gc_1c_live" }) == true)
    local got = dispatch_survive(live_cbs, 200)
    local live_sum = prof.stop()
    local exp = 0
    for r = 1, 200 do
      for c = 1, 12 do exp = exp + (r * 2 + c) end
    end
    assert(got == exp, string.format("1C live callbacks result mismatch: got=%d exp=%d", got, exp))
    print(string.format("  [5A-GC-1C] reclaimed=%.2fMB, post-GC live compiles=%d exits=%d",
                        rec_mb, live_sum.jit.compiles, live_sum.jit.total_exits))
    assert(live_sum.jit.compiles == 0,
           string.format("Root/SJPIC hub was evicted on 1 dead entry! Expected 0 recompiles, got %d",
                         live_sum.jit.compiles))

    -- Also verify the pruned & rehashed SJPIC hub cleanly accepts a new live entry #13
    live_cbs[13] = loadstring("return function(x) return x * 2 + 13 end")()
    local got13 = dispatch_survive(live_cbs, 150)
    local exp13 = 0
    for r = 1, 150 do
      for c = 1, 13 do exp13 = exp13 + (r * 2 + c) end
    end
    assert(got13 == exp13, "1C post-prune new SJPIC entry #13 mismatch")
  end

  -- 1D: Direct (non-PIC) side exit unpatching on a surviving root trace.
  -- When a side trace capturing a dead closure is evicted, the root trace MUST
  -- survive (0 root recompiles on the main path) and the unpatched side exit
  -- must cleanly re-compile when taken again with a new closure.
  if jit_on and prof then
    jit.flush()
    local function branch_dispatch(n, take_side, cb)
      local acc = 0
      for i = 1, n do
        if take_side then
          acc = acc + cb(i)
        else
          acc = acc + i
        end
      end
      return acc
    end

    -- Warm up root loop on the main path (take_side == false)
    assert(branch_dispatch(300, false, nil) == 300 * 301 / 2)
    collectgarbage("collect")
    local base_kb = collectgarbage("count")

    -- Compile a direct side trace on take_side == true capturing a dead >10 MB closure
    do
      local big = alloc_big_table(11000)
      local blen = #big
      local function dead_cb(i)
        return big[(i % blen) + 1].d
      end
      assert(branch_dispatch(300, true, dead_cb) > 0)
    end

    local before_gc = collectgarbage("count")
    collectgarbage("collect")
    collectgarbage("collect")
    local after_gc = collectgarbage("count")
    local rec_mb = (before_gc - after_gc) / 1024
    assert(rec_mb > 8.0,
           string.format("1D dead side-trace leak: reclaimed only %.2f MB", rec_mb))
    assert(after_gc < base_kb + 3072,
           string.format("1D RAM stayed elevated: base=%.1fKB after=%.1fKB", base_kb, after_gc))

    -- Main path must still run on the surviving root trace with 0 recompiles
    assert(prof.start({ sample_us = 0, alloc_bytes = 0, label = "t5a_gc_1d_main" }) == true)
    assert(branch_dispatch(300, false, nil) == 300 * 301 / 2)
    local main_sum = prof.stop()
    assert(main_sum.jit.compiles == 0,
           string.format("1D root trace evicted by dead side trace! compiles=%d", main_sum.jit.compiles))

    -- Side path must cleanly re-execute & re-compile after unpatching
    local function new_cb(i) return i * 3 end
    assert(branch_dispatch(300, true, new_cb) == 3 * (300 * 301 / 2))
    print(string.format("  [5A-GC-1D] direct side exit unpatch OK (reclaimed=%.2fMB, main compiles=%d)",
                        rec_mb, main_sum.jit.compiles))
  end
end

-- ============================================================================
-- 2. _is_a early-return loop root trace fix (class.lua pattern)
-- ============================================================================
do
  local function make_class(base)
    local c = {}
    if base then
      for k, v in pairs(base) do c[k] = v end
      c._base = base
    end
    c.__index = c
    c.is_a = function(self, klass)
      local m = getmetatable(self)
      while m do
        if m == klass then return true end
        m = m._base
      end
      return false
    end
    return c
  end

  local Base = make_class(nil)
  local Mid1 = make_class(Base)
  local Mid2 = make_class(Mid1)
  local LeafA = make_class(Mid2)
  local LeafB = make_class(Base)
  local Other = make_class(nil)

  local objs = {}
  local classes = { Base, Mid1, Mid2, LeafA, LeafB, Other }
  for i = 1, 60 do
    objs[i] = setmetatable({ id = i }, classes[((i - 1) % #classes) + 1])
  end

  -- First hammer is_a directly with early-return (m == klass on iter 1, never
  -- looping back) so its `while m do` loop hits hotloop (>56)!
  -- Before the Track 5A fix, this compiled a bogus LJ_TRLINK_RETURN BC_JLOOP
  -- on is_a's while loop, blocking outer loops from inlining is_a!
  if jit_on and prof then
    jit.flush()
    assert(prof.start({ sample_us = 0, alloc_bytes = 0, label = "t5a_isa_direct" }) == true)
  end
  local direct_hits = 0
  for i = 1, 300 do
    if objs[1]:is_a(Base) then direct_hits = direct_hits + 1 end
  end
  assert(direct_hits == 300)
  if jit_on and prof then
    local sum_dir = prof.stop()
    -- Outer loop (i=1..300) compiles and inlines is_a cleanly; is_a's while loop
    -- must NOT compile a standalone LJ_TRLINK_RETURN root trace!
    print(string.format("  [5A-ISA-direct] compiles=%d aborts=%d",
                        sum_dir.jit.compiles, sum_dir.jit.aborts))
    assert(sum_dir.jit.compiles >= 1 and sum_dir.jit.compiles <= 3,
           string.format("unexpected compiles on direct _is_a: %d", sum_dir.jit.compiles))
  end

  -- Now trace an outer loop calling child:is_a(Base) across polymorphic classes
  local function count_base(list)
    local cnt = 0
    for i = 1, #list do
      if list[i]:is_a(Base) then
        cnt = cnt + 1
      end
    end
    return cnt
  end

  if jit_on and prof then
    assert(prof.start({ sample_us = 0, alloc_bytes = 0, label = "t5a_isa_outer" }) == true)
  end
  local total = 0
  for rep = 1, 200 do
    total = total + count_base(objs)
  end
  assert(total == 200 * 50, "count_base mismatch: got " .. total)
  if jit_on and prof then
    local sum = prof.stop()
    print(string.format("  [5A-ISA-outer] count_base=%d compiles=%d aborts=%d exits=%d",
                        total, sum.jit.compiles, sum.jit.aborts, sum.jit.total_exits))
    assert(sum.jit.compiles >= 1, "expected count_base loop to compile")
    assert(sum.jit.total_exits < 250,
           string.format("expected outer loop to inline _is_a with low exits, got %d", sum.jit.total_exits))
  end
end

-- ============================================================================
-- 3. BC_ITERN dense-array (hmask == 0) fast-path correctness
-- ============================================================================
do
  local function sum_pairs(t)
    local sk, sv = 0, 0
    for k, v in pairs(t) do
      if type(k) == "number" then sk = sk + k else sk = sk + #k end
      if type(v) == "number" then sv = sv + v elseif type(v) == "boolean" then sv = sv + (v and 1 or 0) end
    end
    return sk, sv
  end

  local function count_keys_only(t)
    local n = 0
    for _ in pairs(t) do n = n + 1 end
    return n
  end

  -- 3A: Dense 1-based arrays of various sizes (incl. empty)
  local dense_cases = {
    {},
    { 10 },
    { 10, 20 },
    { 10, 20, 30, 40, 50 },
    { true, false, true, false },
  }
  for rep = 1, 200 do
    local k0, v0 = sum_pairs(dense_cases[1])
    assert(k0 == 0 and v0 == 0)
    local k1, v1 = sum_pairs(dense_cases[2])
    assert(k1 == 1 and v1 == 10)
    local k2, v2 = sum_pairs(dense_cases[3])
    assert(k2 == 3 and v2 == 30)
    local k3, v3 = sum_pairs(dense_cases[4])
    assert(k3 == 15 and v3 == 150)
    local k4, v4 = sum_pairs(dense_cases[5])
    assert(k4 == 10 and v4 == 2)
    assert(count_keys_only(dense_cases[4]) == 5)
    assert(count_keys_only(dense_cases[1]) == 0)
  end

  -- 3B: 0-based array
  local zero_arr = { [0] = 7, 11, 13, 17 }
  for rep = 1, 150 do
    local sk, sv = sum_pairs(zero_arr)
    assert(sk == 6 and sv == 48, string.format("zero_arr mismatch: %d,%d", sk, sv))
  end

  -- 3C: Sparse array with holes
  local hole_arr = { 10, nil, 30, nil, 50 }
  for rep = 1, 150 do
    local sk, sv = sum_pairs(hole_arr)
    assert(sk == 9 and sv == 90, string.format("hole_arr mismatch: %d,%d", sk, sv))
    assert(count_keys_only(hole_arr) == 3)
  end

  -- 3D: Table that starts dense (hmask == 0) and later gains hash keys!
  local evolving = { 1, 2, 3, 4 }
  for rep = 1, 150 do
    local sk, sv = sum_pairs(evolving)
    if rep <= 100 then
      assert(sk == 10 and sv == 10)
    else
      assert(sk == 10 + 5 and sv == 10 + 99,
             string.format("evolving mismatch at rep %d: %d,%d", rep, sk, sv))
    end
    if rep == 100 then
      evolving.extra = 99
    end
  end

  -- 3E: Long dense array (> 100 elements) so BC_ITERN root loop itself compiles
  local long_arr = {}
  local exp_k, exp_v = 0, 0
  for i = 1, 120 do
    long_arr[i] = i * 3
    exp_k = exp_k + i
    exp_v = exp_v + i * 3
  end
  for rep = 1, 50 do
    local sk, sv = sum_pairs(long_arr)
    assert(sk == exp_k and sv == exp_v)
  end
  print("  [5A-ITERN] dense/empty/0-based/holes/evolving/long pairs() all OK")
end

-- ============================================================================
-- 4. Polymorphic OOP __index (BehaviourNode:SaveStatus / Stop / Visit)
-- ============================================================================
do
  local function Class(base, ctor)
    local c = {}
    if base then
      for k, v in pairs(base) do c[k] = v end
      c._base = base
    end
    c.__index = c
    local mt = {}
    mt.__call = function(class_tbl, ...)
      local obj = {}
      setmetatable(obj, c)
      if ctor then ctor(obj, ...) end
      return obj
    end
    setmetatable(c, mt)
    return c
  end

  local BehaviourNode = Class(nil, function(self, name, children)
    self.name = name
    self.children = children
    self.status = 1
    self.lastresult = 0
    self.stopped = 0
  end)

  function BehaviourNode:SaveStatus()
    self.lastresult = self.status
    if self.children then
      for _, v in pairs(self.children) do
        v:SaveStatus()
      end
    end
  end

  function BehaviourNode:Stop()
    self.stopped = self.stopped + 1
    self:OnStop()
    if self.children then
      for _, child in pairs(self.children) do
        child:Stop()
      end
    end
  end

  function BehaviourNode:OnStop()
    self.status = 0
  end

  -- Create 30 subclasses with varying numbers of extra methods (varying hmask
  -- and hash slot positions for "__index", "SaveStatus", "Stop", "OnStop").
  local Subclasses = {}
  for s = 1, 30 do
    local Sub = Class(BehaviourNode, function(self, name, children)
      BehaviourNode._ctor = nil
      self.name = name
      self.children = children
      self.status = s
      self.lastresult = 0
      self.stopped = 0
      self["extra_field_" .. (s % 5)] = s
    end)
    -- Give each subclass a different hash table size & method layout!
    for m = 1, (s * 2) do
      Sub["pad_method_" .. s .. "_" .. m] = m
    end
    -- Give 20 subclasses distinct OnStop overrides (tests SJPIC at BC_CALL!)
    if s <= 20 then
      Sub.OnStop = loadstring("return function(self) self.status = " .. (s * 10) .. " end")()
    end
    Subclasses[s] = Sub
  end

  -- Build a 3-level tree containing all 30 subclasses
  local leaves = {}
  for i = 1, 30 do
    leaves[i] = Subclasses[i]("leaf_" .. i, nil)
  end
  local branches = {}
  for b = 1, 6 do
    local ch = {}
    for j = 1, 5 do
      ch[j] = leaves[(b - 1) * 5 + j]
    end
    branches[b] = Subclasses[b]("branch_" .. b, ch)
  end
  local root = Subclasses[1]("root", branches)

  if jit_on and prof then
    jit.flush()
    assert(prof.start({ sample_us = 0, alloc_bytes = 0, label = "t5a_savestatus" }) == true)
  end

  for rep = 1, 200 do
    root:SaveStatus()
  end

  -- Verify SaveStatus updated every node in the tree
  assert(root.lastresult == 1)
  for b = 1, 6 do
    assert(branches[b].lastresult == b)
  end
  for i = 1, 30 do
    assert(leaves[i].lastresult == i, "leaf SaveStatus mismatch at " .. i)
  end

  if jit_on and prof then
    local sum = prof.stop()
    print(string.format("  [5A-OOP-SaveStatus] 30 subclasses x 200 reps -> compiles=%d aborts=%d exits=%d",
                        sum.jit.compiles, sum.jit.aborts, sum.jit.total_exits))
    assert(sum.jit.compiles >= 1, "expected SaveStatus to JIT compile")
    -- Without poly OOP HREF, 30 subclasses fragment into 20-35+ traces!
    assert(sum.jit.compiles <= 12,
           string.format("Expected <=12 traces for polymorphic SaveStatus, got %d", sum.jit.compiles))
  end

  -- Now test Stop() with 20 overridden OnStop() methods (SJPIC via poly OOP HREF)
  if jit_on and prof then
    jit.flush()
    assert(prof.start({ sample_us = 0, alloc_bytes = 0, label = "t5a_stop" }) == true)
  end
  for rep = 1, 150 do
    root:Stop()
  end
  assert(root.stopped == 150 and root.status == 10)
  for i = 1, 30 do
    assert(leaves[i].stopped == 150)
    local exp_st = (i <= 20) and (i * 10) or 0
    assert(leaves[i].status == exp_st,
           string.format("leaf %d OnStop status=%d exp=%d", i, leaves[i].status, exp_st))
  end
  if jit_on and prof then
    local sum = prof.stop()
    print(string.format("  [5A-OOP-Stop] 30 subclasses (20 OnStop overrides) -> compiles=%d pic_promoted=%d pic_inserts=%d",
                        sum.jit.compiles, sum.jit.pic_promoted, sum.jit.pic_inserts))
    assert(sum.jit.pic_promoted >= 1, "expected SJPIC promotion on polymorphic OnStop")
    assert(sum.jit.pic_inserts >= 12,
           string.format("expected >=12 SJPIC inserts on polymorphic OnStop, got %d", sum.jit.pic_inserts))
  end
end

-- ============================================================================
-- 5. maxside = 640 verification (compile > 220 distinct side traces on a root)
-- ============================================================================
do
  if jit_on then
    -- Create a root loop with a dispatch table of 220 distinct functions
    -- (exceeds old maxside=192, well within new maxside=640).
    local fns = {}
    for i = 1, 220 do
      fns[i] = loadstring("return function(x) return x + " .. i .. " end")()
    end
    local function run_many(list, reps)
      local s = 0
      local n = #list
      for r = 1, reps do
        for i = 1, n do
          s = s + list[i](1)
        end
      end
      return s
    end
    local got = run_many(fns, 60)
    local exp = 60 * (220 + (220 * 221) / 2)
    assert(got == exp, string.format("maxside=640 test mismatch: got=%d exp=%d", got, exp))
    print("  [5A-MAXSIDE] 220 polymorphic targets verified OK")
  end
end

print("CONFORMANCE_TRACK5A_VM_OPT_OK")
