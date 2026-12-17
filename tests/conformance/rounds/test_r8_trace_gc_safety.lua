-- R8 Conformance & Stress Test: Trace-GC / MCode / SJPIC Safety & Bloat Fixes
-- Covers:
--   1. Stitched trace generational GC barrier across minor GC cycles (Bug 1)
--   2. Polymorphic SJPIC hubs + closure/table eviction + MCode reuse & reopen (Bug 2 & 6)
--   3. Flushed root + recompiled root at same PC + detached root GC eviction (Bug 3 & 7c)
--   4. Dead GCtab IR_KGC trace eviction via weak-value verification (Item 7c)
--   5. emit_loadk64 + loop realign + cold eviction nextroot splice in gen mode (Bug 4 & 5)
-- Must pass in JIT ON, JIT OFF (-joff), Release, and -DLUA_USE_ASSERT builds.

local jit = rawget(_G, "starvejit") or rawget(_G, "jit")
if not jit then
  local ok, m = pcall(require, "starvejit")
  if ok then jit = m else
    ok, m = pcall(require, "jit")
    if ok then jit = m end
  end
end
local jit_on = (jit ~= nil) and jit.status()

local function reset_jit_defaults()
  if jit_on then
    jit.opt.start("maxtrace=6000", "maxside=256", "sizemcode=128",
                  "maxmcode=24576", "hotloop=56", "hotexit=24")
    jit.flush()
  end
end

-- ============================================================================
-- 1. Rapid stitched-trace creation + minor GC + execution (Bug 1)
-- ============================================================================
do
  if jit_on then
    jit.flush()
    jit.opt.start("hotloop=10", "hotexit=4")
  end

  -- Enter generational mode cleanly with a major GC baseline.
  collectgarbage("collect")

  local function make_stitched_runner(id)
    local src = string.format([[
      local gsub = string.gsub
      return function(n)
        local acc = 0
        for i = 1, n do
          -- string.gsub is a C call that triggers trace stitching (LJ_TRLINK_STITCH)
          local s, cnt = gsub("ababa", "a", "x")
          acc = acc + cnt + #s + %d
        end
        return acc
      end
    ]], id)
    return assert(loadstring(src))()
  end

  local runners = {}
  local garbage = {}
  for k = 1, 40 do
    local fn = make_stitched_runner(k)
    runners[k] = fn
    -- Execute enough to compile root + stitched continuation trace while in gen mode
    local r1 = fn(30)
    assert(r1 == 30 * (3 + 5 + k), "stitched runner initial mismatch")

    -- Allocate young objects to trigger minor GCs without triggering full major GC
    for g = 1, 200 do
      garbage[g] = { g, k, tostring(g) }
    end
    for g = 1, 200 do
      garbage[g] = nil
    end
    collectgarbage("step", 1)

    -- Re-execute previously stitched traces right after minor GC
    local prev = runners[math.max(1, k - 3)]
    local prev_id = math.max(1, k - 3)
    local r2 = prev(25)
    assert(r2 == 25 * (3 + 5 + prev_id), "stitched runner post-minor-GC mismatch")
  end

  -- Final verification across all stitched runners
  for k = 1, 40 do
    local r = runners[k](20)
    assert(r == 20 * (3 + 5 + k), "stitched runner final mismatch")
  end
  collectgarbage("collect")
end

-- ============================================================================
-- 2. Polymorphic SJPIC hubs + closure/table eviction + MCode reuse (Bug 2 & 6)
-- ============================================================================
do
  if jit_on then
    jit.flush()
    jit.opt.start("maxtrace=400", "maxside=48", "sizemcode=64",
                  "maxmcode=384", "hotloop=10", "hotexit=3")
  end

  local function make_class(id)
    local src = string.format([[
      return function(self, x)
        return self.base + x + %d
      end
    ]], id)
    return { base = id * 2, step = assert(loadstring(src))() }
  end

  -- Closure factory sharing ONE prototype with upvalues -> exercises sj_pic_closure_capped
  local function make_capped_closure(bias)
    local extra = { v = bias }
    return {
      base = bias,
      step = function(self, x)
        return self.base + x + extra.v
      end
    }
  end

  -- Permanent dispatch hub
  local function dispatch_hub(objs, rounds)
    local total = 0
    for r = 1, rounds do
      for i = 1, #objs do
        total = total + objs[i]:step(r)
      end
    end
    return total
  end

  local perm1 = make_class(1)
  local perm2 = make_class(2)

  for cycle = 1, 20 do
    local objs = { perm1, perm2 }
    local expected_per_round = (perm1.base + 1) + (perm2.base + 2)

    -- 20 distinct temporary classes per cycle -> promotes & populates SJPIC
    for c = 1, 20 do
      local id = cycle * 100 + c
      local obj = make_class(id)
      objs[#objs + 1] = obj
      expected_per_round = expected_per_round + obj.base + id
    end

    -- 8 closure-factory objects sharing one proto -> exercises closure cap + pic_discard
    for c = 1, 8 do
      local bias = cycle * 10 + c
      local obj = make_capped_closure(bias)
      objs[#objs + 1] = obj
      expected_per_round = expected_per_round + obj.base + bias
    end

    local rounds = 15
    local got = dispatch_hub(objs, rounds)
    local exp = expected_per_round * rounds + (#objs * rounds * (rounds + 1) / 2)
    assert(got == exp,
      string.format("SJPIC cycle %d mismatch: got=%s exp=%s", cycle, tostring(got), tostring(exp)))

    -- Drop all temporary classes & closures, force major GC to prune SJPIC,
    -- reopen snap->count, and free/poison (0xCC under assert) dead MCode spans.
    objs = nil
    collectgarbage("collect")
    collectgarbage("collect")

    -- Immediately exercise hub with surviving permanent classes only
    local got_perm = dispatch_hub({ perm1, perm2 }, 20)
    local exp_perm = ((perm1.base + 1) + (perm2.base + 2)) * 20 + (2 * 20 * 21 / 2)
    assert(got_perm == exp_perm,
      string.format("SJPIC post-GC perm mismatch cycle %d: got=%s exp=%s",
        cycle, tostring(got_perm), tostring(exp_perm)))
  end
end

-- ============================================================================
-- 3. Flushed root + recompiled root at same PC + detached root eviction (Bug 3)
-- ============================================================================
do
  reset_jit_defaults()
  if jit_on then
    jit.opt.start("hotloop=10", "hotexit=4")
  end

  local function hot_forl(n)
    local s = 0
    for i = 1, n do
      s = s + i
    end
    return s
  end

  local function hot_while(n)
    local s, i = 0, 1
    while i <= n do
      s = s + i * 2
      i = i + 1
    end
    return s
  end

  local function hot_iter(t)
    local s = 0
    for k, v in ipairs(t) do
      s = s + k + v
    end
    return s
  end

  local arr = {}
  for i = 1, 40 do arr[i] = i * 3 end

  local recorded_traces = {}
  local cb
  if jit_on then
    cb = function(what, tr)
      if what == "stop" then
        recorded_traces[#recorded_traces + 1] = tr
      end
    end
    jit.attach(cb, "trace")
  end

  for round = 1, 6 do
    recorded_traces = {}
    assert(hot_forl(50) == 1275)
    assert(hot_while(50) == 2550)
    assert(hot_iter(arr) == 40 * 41 * 2)

    -- Flush ONLY the newly recorded root traces (detaching them from pt->trace)
    if jit_on then
      for i = 1, #recorded_traces do
        jit.flush(recorded_traces[i])
      end
    end

    -- Recompile fresh root traces at the exact same PCs
    assert(hot_forl(50) == 1275)
    assert(hot_while(50) == 2550)
    assert(hot_iter(arr) == 40 * 41 * 2)

    -- Run major GC: evicts the detached old roots; trace_unpatch MUST NOT
    -- clobber the newly compiled live root traces at the same PCs!
    collectgarbage("collect")
    collectgarbage("collect")

    -- Re-run to verify live root traces still work cleanly
    assert(hot_forl(60) == 1830)
    assert(hot_while(60) == 3660)
    assert(hot_iter(arr) == 40 * 41 * 2)
  end

  if jit_on and cb then
    jit.attach(cb)
  end
end

-- ============================================================================
-- 4. Dead GCtab IR_KGC trace eviction (Item 7c)
-- ============================================================================
do
  reset_jit_defaults()
  if jit_on then
    jit.opt.start("hotloop=10", "hotexit=4")
  end

  local weak_tabs = setmetatable({}, { __mode = "v" })

  -- Permanent function that specializes on a table's metatable (__index table)
  -- so both `mt` and `idx_tab` become IR_KGC ~LJ_TTAB constants in traces.
  local function read_val(obj, n)
    local s = 0
    for i = 1, n do
      s = s + obj.val
    end
    return s
  end

  for k = 1, 20 do
    local idx_tab = { val = k * 7 }
    local mt = { __index = idx_tab }
    local obj = setmetatable({}, mt)
    weak_tabs[k] = idx_tab
    weak_tabs[100 + k] = mt
    assert(read_val(obj, 40) == 40 * k * 7)
  end

  -- All temp tables are now unreachable from Lua; major GC must evict traces
  -- pinning those white GCtabs in IR_KGC and clear weak_tabs completely.
  collectgarbage("collect")
  collectgarbage("collect")

  local survivors = 0
  for _, _ in pairs(weak_tabs) do
    survivors = survivors + 1
  end
  assert(survivors == 0,
    "Expected 0 dead GCtab survivors pinned by traces, got " .. tostring(survivors))

  -- Verify read_val still works cleanly after its old traces were evicted
  local fresh = setmetatable({}, { __index = { val = 99 } })
  assert(read_val(fresh, 50) == 4950)
end

-- ============================================================================
-- 5. emit_loadk64 + loop realign + cold eviction nextroot splice (Bug 4 & 5)
-- ============================================================================
do
  if jit_on then
    jit.flush()
    jit.opt.start("maxtrace=120", "sizemcode=64", "maxmcode=256",
                  "hotloop=10", "hotexit=4")
  end

  -- Multi-loop function (multiple root traces on ONE GCproto -> nextroot chain)
  -- using large 64-bit FP constants to exercise emit_loadk64 + loop realignment.
  local function multi_loop_k64(n)
    local a = 0.0
    local c1 = 1.2345678901234567e100
    local c2 = 9.8765432109876543e-50
    for i = 1, n do
      a = a + c1 * 1e-100 + c2 * 1e50
    end
    local b = 0.0
    local c3 = 3.1415926535897932e80
    for i = 1, n do
      b = b + c3 * 1e-80
    end
    local c = 0.0
    local c4 = 2.7182818284590452e120
    for i = 1, n do
      c = c + c4 * 1e-120
    end
    return a, b, c
  end

  local ref_a, ref_b, ref_c = multi_loop_k64(50)
  collectgarbage("collect")  -- Enter generational mode

  -- Generate cold traces to trigger lj_trace_evict_cold while in gen mode
  local cold_funcs = {}
  for k = 1, 160 do
    local src = string.format([[
      return function(n)
        local s = 0.0
        local k64 = %d.12345678901234e40
        for i = 1, n do
          s = s + k64 * 1e-40 + i
        end
        return s
      end
    ]], k)
    local f = assert(loadstring(src))()
    cold_funcs[k] = f
    assert(f(30) > 0)
    if (k % 10) == 0 then
      -- Keep multi_loop_k64 hot and check exact k64 results across evictions
      local a, b, c = multi_loop_k64(50)
      assert(math.abs(a - ref_a) < 1e-9, "k64 loop a mismatch")
      assert(math.abs(b - ref_b) < 1e-9, "k64 loop b mismatch")
      assert(math.abs(c - ref_c) < 1e-9, "k64 loop c mismatch")
    end
  end

  -- Trigger minor & major GCs after cold eviction in gen mode
  collectgarbage("step", 1)
  collectgarbage("collect")
  local a, b, c = multi_loop_k64(50)
  assert(math.abs(a - ref_a) < 1e-9, "k64 loop a post-GC mismatch")
  assert(math.abs(b - ref_b) < 1e-9, "k64 loop b post-GC mismatch")
  assert(math.abs(c - ref_c) < 1e-9, "k64 loop c post-GC mismatch")

  reset_jit_defaults()
end

print("CONFORMANCE_R8_TRACE_GC_SAFETY_OK")
