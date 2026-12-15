-- Conformance & regression tests for Trace/C-API optimizations (#7c) & iterators:
--   1. Heavy side-trace branch correctness
--   2. Small ipairs (BC_ITERL & BC_JITERL) + pairs correctness
--   3. #7c: Ephemeral closure & upvalue sinking (zero-alloc, unsink, replay,
--           mutable upvalues, setfenv, escapes, nested closures, GC OBAR)

-- =========================================================================
-- 1. #7a: Long side-trace branch that would otherwise hit TRACEOV / SNAPOV
-- =========================================================================
do
  local function heavy_branch(x, t)
    local a = x
    for k = 1, 6 do
      a = a + (t[1] or 1) + (t[2] or 2) + (t[3] or 3) + (t[4] or 4)
      if (a % 2) == 0 then a = a + 3 else a = a + 5 end
      if (a % 3) == 0 then a = a + 7 else a = a + 11 end
      if (a % 5) == 0 then a = a + 13 else a = a + 17 end
      if (a % 7) == 0 then a = a + 19 else a = a + 23 end
      if (a % 11) == 0 then a = a + 29 else a = a + 31 end
      if (a % 13) == 0 then a = a + 37 else a = a + 41 end
    end
    return a
  end

  local t = { 2, 4, 6, 8 }
  local function ref_run(n)
    local s = 0
    for i = 1, n do
      if i % 17 == 0 then
        s = s + heavy_branch(i, t)
      else
        s = s + i
      end
    end
    return s
  end

  -- Compute expected via small loop (before JIT or identical deterministic math)
  local expected = 0
  for i = 1, 2000 do
    if i % 17 == 0 then
      local a = i
      for k = 1, 6 do
        a = a + 20
        if (a % 2) == 0 then a = a + 3 else a = a + 5 end
        if (a % 3) == 0 then a = a + 7 else a = a + 11 end
        if (a % 5) == 0 then a = a + 13 else a = a + 17 end
        if (a % 7) == 0 then a = a + 19 else a = a + 23 end
        if (a % 11) == 0 then a = a + 29 else a = a + 31 end
        if (a % 13) == 0 then a = a + 37 else a = a + 41 end
      end
      expected = expected + a
    else
      expected = expected + i
    end
  end

  local got = ref_run(2000)
  assert(got == expected, "7a mismatch: got=" .. tostring(got) .. " exp=" .. tostring(expected))
end

-- =========================================================================
-- 2. #7b: Small ipairs unrolling (BC_ITERL & pre-compiled BC_JITERL) + pairs
-- =========================================================================
do
  local function sum_ipairs(arr)
    local s = 0
    for i, v in ipairs(arr) do
      s = s + i * v
    end
    return s
  end

  -- Pre-heat sum_ipairs on a large array so its inner ipairs compiles to BC_JITERL
  local big = {}
  for i = 1, 100 do big[i] = i end
  local big_sum = 0
  for i = 1, 400 do big_sum = big_sum + sum_ipairs(big) end
  assert(big_sum == 400 * 338350)

  -- Now exercise small arrays (0, 1, 2, 3, 4, 5, hole) inside an outer hot loop
  -- hitting both BC_JITERL (sum_ipairs) and fresh BC_ITERL (sum_ipairs2).
  local function sum_ipairs2(arr)
    local s = 0
    for i, v in ipairs(arr) do
      s = s + i * v
    end
    return s
  end

  local cases = {
    { arr = {},                     exp = 0 },
    { arr = { 7 },                  exp = 7 },
    { arr = { 3, 5 },               exp = 13 },
    { arr = { 2, 4, 6 },            exp = 28 },
    { arr = { 1, 2, 3, 4 },         exp = 30 },
    { arr = { 1, 2, 3, 4, 5 },      exp = 55 },
    { arr = { 10, 20, nil, 40 },    exp = 50 },
  }
  for _, c in ipairs(cases) do
    local s1, s2 = 0, 0
    for iter = 1, 500 do
      s1 = s1 + sum_ipairs(c.arr)
      s2 = s2 + sum_ipairs2(c.arr)
    end
    assert(s1 == 500 * c.exp, "7b JITERL mismatch: " .. tostring(s1) .. " vs " .. tostring(500 * c.exp))
    assert(s2 == 500 * c.exp, "7b ITERL mismatch: " .. tostring(s2) .. " vs " .. tostring(500 * c.exp))
  end

  -- Self-mutating ipairs table inside hot loop
  local function mut_ipairs(t)
    local s = 0
    for i, v in ipairs(t) do
      s = s + v
      if i == 2 then t[3] = nil end
    end
    return s
  end
  local ms = 0
  for iter = 1, 400 do
    local t = { 10, 20, 30 }
    ms = ms + mut_ipairs(t)
  end
  assert(ms == 400 * 30, "7b mut_ipairs mismatch: " .. tostring(ms))

  -- Widened pairs small-array unroll (asize <= 12: 5, 8, 11 elements)
  local function sum_pairs(arr)
    local s = 0
    for k, v in pairs(arr) do
      s = s + k * v
    end
    return s
  end
  local a5  = { 1, 2, 3, 4, 5 }
  local a8  = { 1, 2, 3, 4, 5, 6, 7, 8 }
  local a11 = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11 }
  local sp5, sp8, sp11 = 0, 0, 0
  for iter = 1, 400 do
    sp5  = sp5  + sum_pairs(a5)
    sp8  = sp8  + sum_pairs(a8)
    sp11 = sp11 + sum_pairs(a11)
  end
  assert(sp5  == 400 * 55)
  assert(sp8  == 400 * 204)
  assert(sp11 == 400 * 506)
end

-- =========================================================================
-- 3. #7c: Ephemeral closure & upvalue sinking
-- =========================================================================
do
  local outer_bias = 100
  local outer_tbl = { bonus = 7 }

  local function apply4(fn, base)
    return fn(base + 1) + fn(base + 2) + fn(base + 3) + fn(base + 4)
  end

  -- 3a. 9-upvalue (7 local + 2 non-local) FindWalkableOffset-style closure:
  --     zero allocation in steady-state JIT loop!
  local function run_sink_loop(n)
    local total = 0
    for i = 1, n do
      local u1 = i
      local u2 = i + 1
      local u3 = i + 2
      local u4 = i * 2
      local u5 = i + 5
      local u6 = i + 6
      local u7 = outer_tbl.bonus
      local fn = function(k)
        return u1 + u2 + u3 + u4 + u5 + u6 + u7 + outer_bias + outer_tbl.bonus + k
      end
      total = total + apply4(fn, i)
    end
    return total
  end

  -- Warm up JIT
  local warm = run_sink_loop(500)
  -- Expected: per i, fn(k) = (7*i + 14 + 7 + 100 + 7) + k = 7*i + 128 + k;
  -- apply4 = 4*(7*i + 128) + (4*i + 10) = 32*i + 522
  local function exp_sink(n)
    return 32 * (n * (n + 1) / 2) + 522 * n
  end
  assert(warm == exp_sink(500), "7c warm mismatch: " .. tostring(warm))

  collectgarbage("collect")
  collectgarbage("stop")
  local m0 = collectgarbage("count")
  local got = run_sink_loop(20000)
  local m1 = collectgarbage("count")
  collectgarbage("restart")
  assert(got == exp_sink(20000), "7c 20k mismatch: " .. tostring(got))
  if jit and jit.status and jit.status() then
    local delta_kb = m1 - m0
    assert(delta_kb < 4.0,
           string.format("7c closure sinking allocated %.2f KiB over 20k iters", delta_kb))
  end

  -- 3b. Mid-closure side exit + debug.getupvalue + side-trace replay
  local inspected_ok = 0
  local tag_str = "walkable"
  local function run_unsink_and_replay(n)
    local sum = 0
    for i = 1, n do
      local trigger = (i > 120)
      local a = i * 3
      local b = tag_str
      local c = outer_tbl
      local d = (i % 2 == 0)
      local fn = function(k)
        if trigger then
          -- Side exit on i=121, then compiles a side trace replaying sunk closure!
          if i == 121 and k == 1 then
            local f = debug.getinfo(1, "f").func
            local uvs = {}
            for u = 1, 16 do
              local nm, val = debug.getupvalue(f, u)
              if not nm then break end
              uvs[nm] = val
            end
            assert(uvs.trigger == true, "uv trigger")
            assert(uvs.i == 121, "uv i")
            assert(uvs.a == 363, "uv a")
            assert(uvs.b == "walkable", "uv b")
            assert(uvs.c == outer_tbl, "uv c")
            assert(uvs.d == false, "uv d")
            assert(uvs.outer_bias == 100, "uv outer_bias")
            inspected_ok = inspected_ok + 1
          end
          return a + #b + c.bonus + (d and 1 or 0) + outer_bias + k + 10
        end
        return a + #b + c.bonus + (d and 1 or 0) + outer_bias + k
      end
      sum = sum + fn(1) + fn(2)
    end
    return sum
  end

  local ugot = run_unsink_and_replay(400)
  assert(inspected_ok == 1, "7c debug.getupvalue check did not run: " .. tostring(inspected_ok))
  local uexp = 0
  for i = 1, 400 do
    local base = i * 3 + 8 + 7 + ((i % 2 == 0) and 1 or 0) + 100 + (i > 120 and 10 or 0)
    uexp = uexp + (base + 1) + (base + 2)
  end
  assert(ugot == uexp, "7c unsink/replay mismatch: " .. tostring(ugot) .. " vs " .. tostring(uexp))

  -- 3c. Mutable preclosed upvalue + side exit inside mutation
  local function run_mutable_uv(n)
    local sum = 0
    for i = 1, n do
      local cnt = i
      local inc = function(k)
        cnt = cnt + k
        if i == 250 and k == 7 then
          local f = debug.getinfo(1, "f").func
          local _, cur_cnt = debug.getupvalue(f, 1)
          assert(cur_cnt == 260, "mutable uv unsink expected 260, got " .. tostring(cur_cnt))
        end
        return cnt
      end
      local r1 = inc(3)
      local r2 = inc(7)
      sum = sum + r1 + r2 + cnt
    end
    return sum
  end
  local mgot = run_mutable_uv(400)
  local mexp = 0
  for i = 1, 400 do
    mexp = mexp + (i + 3) + (i + 10) + (i + 10)
  end
  assert(mgot == mexp, "7c mutable uv mismatch: " .. tostring(mgot) .. " vs " .. tostring(mexp))

  -- 3d. Dynamic setfenv on parent must be respected by sunk closures
  local function make_env_runner()
    local function runner(n)
      local s = 0
      for i = 1, n do
        local x = i
        local fn = function()
          return GVAL + x
        end
        s = s + fn()
      end
      return s
    end
    return runner
  end
  local er = make_env_runner()
  local env1 = { GVAL = 10 }
  local env2 = { GVAL = 1000 }
  setfenv(er, env1)
  local e1 = er(300)
  assert(e1 == 300 * 10 + 300 * 301 / 2)
  setfenv(er, env2)
  local e2 = er(300)
  assert(e2 == 300 * 1000 + 300 * 301 / 2, "7c setfenv mismatch: " .. tostring(e2))

  -- 3e. Escaped closures MUST NOT sink (distinct instances & captured values)
  local saved = {}
  for i = 1, 300 do
    local v = i * 10
    saved[i] = function() return v end
  end
  for i = 1, 300 do
    assert(saved[i]() == i * 10, "7c escaped closure value mismatch at " .. i)
    if i > 1 then
      assert(saved[i] ~= saved[i - 1], "7c escaped closures aliased at " .. i)
    end
  end

  -- 3f. Nested closures (mid + inner) with side exit
  local function run_nested(n)
    local total = 0
    for i = 1, n do
      local x = i
      local mid = function(y)
        local z = x + y
        local inner = function(w)
          if i == 180 and w == 2 then
            local f = debug.getinfo(1, "f").func
            local uvs = {}
            for u = 1, 8 do
              local nm, val = debug.getupvalue(f, u)
              if not nm then break end
              uvs[nm] = val
            end
            assert(uvs.i == 180 and uvs.x == 180 and uvs.z == 185, "nested uv mismatch")
          end
          return z + x + w
        end
        return inner(1) + inner(2)
      end
      total = total + mid(5)
    end
    return total
  end
  local ngot = run_nested(350)
  local nexp = 0
  for i = 1, 350 do
    local z = i + 5
    nexp = nexp + (z + i + 1) + (z + i + 2)
  end
  assert(ngot == nexp, "7c nested closure mismatch: " .. tostring(ngot) .. " vs " .. tostring(nexp))

  -- 3g. Nested closure writing fresh white table into old-gen grandparent upvalue
  --     (exact #318 CRITICAL #1a GC UAF repro: IR_OBAR must NOT be dropped on
  --     inherited non-local upvalues!)
  do
    local function make_gp()
      local shared = { tag = "init", id = 0 }
      local function gp(n)
        for i = 1, n do
          local outer = function()
            local inner = function(v) shared = v end
            inner({ tag = "live", id = i })
          end
          outer()
        end
      end
      return gp, function() return shared end
    end

    local gp, get_shared = make_gp()
    gp(200)
    collectgarbage("collect")
    collectgarbage("collect")
    for round = 1, 20 do
      collectgarbage("stop")
      collectgarbage("step", 5)
      gp(150)
      collectgarbage("restart")
      collectgarbage("collect")
      local poison = {}
      for p = 1, 256 do
        poison[p] = { tag = "POISON", id = 999999 }
      end
      local s = get_shared()
      assert(type(s) == "table", "7c 3g shared type corrupted: " .. type(s))
      assert(s.tag == "live" and s.id == 150,
             "7c 3g UAF/poison detected: tag=" .. tostring(s.tag) .. " id=" .. tostring(s.id))
    end
  end

  -- 3h. 3-level deep nested closure + intervening lj_func_closeuv barrier
  --     before non-local upvalue write (#318 CRITICAL #1a/#1b regression)
  do
    local function make_deep_and_barrier()
      local shared_deep = { tag = "init_deep", id = 0 }
      local shared_bar = { tag = "init_bar", id = 0 }
      local escaped_open = nil
      local function run(n)
        for i = 1, n do
          local l1 = function()
            local l2 = function()
              local l3 = function(v) shared_deep = v end
              l3({ tag = "deep", id = i })
            end
            l2()
          end
          l1()

          -- Single closure + intervening block scope that closes an open upvalue
          -- (bumps J->sj_last_uv_barrier_ref >= tref_ref(writer)).
          local writer = function(v) shared_bar = v end
          do
            local tmp_open = i
            if i == -1 then
              escaped_open = function() tmp_open = tmp_open + 1; return tmp_open end
            end
          end
          writer({ tag = "bar", id = i })
        end
      end
      return run, function() return shared_deep, shared_bar, escaped_open end
    end

    local run, get_both = make_deep_and_barrier()
    run(200)
    collectgarbage("collect")
    collectgarbage("collect")
    for round = 1, 15 do
      collectgarbage("stop")
      collectgarbage("step", 5)
      run(120)
      collectgarbage("restart")
      collectgarbage("collect")
      local poison = {}
      for p = 1, 256 do
        poison[p] = { tag = "POISON", id = 888888 }
      end
      local sd, sb = get_both()
      assert(type(sd) == "table" and sd.tag == "deep" and sd.id == 120,
             "7c 3h deep UAF: " .. tostring(sd and sd.tag) .. "/" .. tostring(sd and sd.id))
      assert(type(sb) == "table" and sb.tag == "bar" and sb.id == 120,
             "7c 3h barrier UAF: " .. tostring(sb and sb.tag) .. "/" .. tostring(sb and sb.id))
    end
  end
end

print("TRACE_CAPI_OPT_OK")
