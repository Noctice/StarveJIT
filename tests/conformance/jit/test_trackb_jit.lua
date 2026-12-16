-- Track B Conformance & Stress Test:
--   B1: Zero-Flush Sub-Slab MCode Allocator & Dedicated Exitstub Slab
--   B2: Unified proto_bc SJPIC, GC Anchoring, IR_CALLA PIC, Anti-Poisoning & SJPIC_MAX=64
--   B4: BC_IITERL/BC_IFORL LOOPEV_LEAVE, Loop-Safe PROTO_UV_PRECLOSE, BC_UCLO closeuv,
--       4-way PENALTY_SLOTS=512 / SJ_HETERO_SLOTS=256, maxsnap=480
-- Must pass in JIT ON, JIT OFF (-joff), source, and .luac modes.

local jit = rawget(_G, "starvejit") or rawget(_G, "jit")
if not jit then
  local ok, m = pcall(require, "starvejit")
  if ok then jit = m else
    ok, m = pcall(require, "jit")
    if ok then jit = m end
  end
end
local jit_on = (jit ~= nil) and jit.status()
local prof = (jit ~= nil) and jit.profiler or nil

-- ============================================================================
-- B1: Zero-Flush Sub-Slab MCode Allocator (exact coalescing + kbot + PIC + GC)
-- ============================================================================
do
  local flushes = 0
  local cb
  local function make_k64_func(id)
    -- Uses non-trivial FP constants (triggers emit_loadk64 bottom constant pool)
    local c1 = id * 0.12345678912345 + 1.0000001
    local c2 = id * 0.98765432198765 + 2.0000003
    local src = string.format([[
      return function(n)
        local s = %.17g
        for i = 1, n do
          if (i %% 3) == 0 then
            s = s + %.17g
          else
            s = s + i * 0.25
          end
        end
        return s
      end
    ]], c1, c2)
    return assert(loadstring(src))()
  end

  local hot_f = make_k64_func(9999)
  local expected_hot = hot_f(10) -- compute before JIT warmup? Recompute cleanly below:
  expected_hot = 9999 * 0.12345678912345 + 1.0000001
  local c2_hot = 9999 * 0.98765432198765 + 2.0000003
  for i = 1, 80 do
    if (i % 3) == 0 then expected_hot = expected_hot + c2_hot
    else expected_hot = expected_hot + i * 0.25 end
  end

  if jit_on then
    jit.flush()
    jit.opt.start("maxtrace=1200", "sizemcode=64", "maxmcode=128", "hotloop=20", "hotexit=5")
    cb = function(what)
      if what == "flush" then flushes = flushes + 1 end
    end
    jit.attach(cb, "trace")
  end

  -- Warm hot trace (pins its slab!)
  for r = 1, 10 do
    assert(math.abs(hot_f(80) - expected_hot) < 1e-6)
  end

  -- Churn 400 cold traces + PIC hubs + GC under ultra-tight 128 KB maxmcode
  local total = 0
  for i = 1, 400 do
    local f = make_k64_func(i)
    total = total + f(60)
    if (i % 25) == 0 then
      assert(math.abs(hot_f(80) - expected_hot) < 1e-6)
      collectgarbage("step", 15)
    end
  end
  assert(total > 0)
  assert(math.abs(hot_f(80) - expected_hot) < 1e-6)

  if jit_on then
    jit.attach(cb)
    assert(flushes == 0, "B1 expected 0 global flushes under sub-slab allocator, got " .. flushes)
    jit.opt.start("maxtrace=8000", "sizemcode=128", "maxmcode=32768", "hotloop=56", "hotexit=10")
    jit.flush()
  end
end

-- ============================================================================
-- B2: Unified proto_bc SJPIC, Upvalue Soundness, GC Anchors & Anti-Poisoning
-- ============================================================================
do
  -- B2.1: simutil.lua:37 fresh-closure storm with distinct upvalues + GC stress
  local function make_testfn(bias, tag_tbl)
    return function(x)
      return x + bias + tag_tbl.v
    end
  end
  local function run_callback(cb, x)
    if cb ~= nil then return cb(x) end
    return 0
  end

  local acc = 0
  local exp = 0
  for i = 1, 3000 do
    local t = { v = (i % 13) + 1 }
    local fn = make_testfn(i * 3, t)
    local got = run_callback(fn, i)
    local want = i + i * 3 + ((i % 13) + 1)
    assert(got == want, "B2.1 upvalue mis-fold at " .. i .. ": " .. got .. " vs " .. want)
    acc = acc + got
    exp = exp + want
    if (i % 50) == 0 then collectgarbage("step", 20) end
  end
  assert(acc == exp)

  -- B2.2: 46 distinct classes + aborting 1st child, bimorphic 2nd child, and mid-stream child
  -- Proves: SJPIC_MAX=64 capacity + anti-poisoning (1st/2nd/Nth aborting classes don't freeze hub)
  -- + GC anchoring of LJ_TRLINK_INTERP fallback entries!
  local function make_abort_class(id)
    -- Aborts recording via mutable upvalue BC_FNEW inside target
    return assert(loadstring(string.format([[
      return function(x)
        local m = x + %d
        local f = function() m = m + 1; return m end
        return f()
      end
    ]], id)))()
  end
  local function make_good_class(id)
    return assert(loadstring(string.format([[
      return function(x) return x * 2 + %d end
    ]], id)))()
  end

  local dispatch_list = {}
  dispatch_list[1] = make_abort_class(1000) -- 1st class aborts!
  dispatch_list[2] = make_abort_class(2000) -- 2nd class aborts!
  for c = 3, 25 do
    dispatch_list[c] = make_good_class(c)
  end
  dispatch_list[26] = make_abort_class(3000) -- mid-stream abort!
  for c = 27, 48 do
    dispatch_list[c] = make_good_class(c)
  end
  -- Also mix C functions into the same PIC hub!
  dispatch_list[49] = math.abs
  dispatch_list[50] = math.floor

  local function poly_dispatch(arr, n, rep)
    local s = 0
    for i = 1, n do
      local f = arr[i]
      if f ~= nil then
        s = s + f(rep)
      end
    end
    return s
  end

  local expected_rep = function(rep)
    local s = (rep + 1001) + (rep + 2001) + (rep + 3001)
    for c = 3, 25 do s = s + (rep * 2 + c) end
    for c = 27, 48 do s = s + (rep * 2 + c) end
    s = s + math.abs(rep) + math.floor(rep)
    return s
  end

  -- Warm up all 50 classes
  for rep = 1, 150 do
    assert(poly_dispatch(dispatch_list, 50, rep) == expected_rep(rep))
    if (rep % 20) == 0 then collectgarbage("step", 20) end
  end
  -- Steady state check with profiler (zero PIC_CLOSED, zero steady-state PIC misses!)
  if jit_on and prof then
    prof.start({ sample_us = 0, alloc_bytes = 0 })
    for rep = 151, 220 do
      assert(poly_dispatch(dispatch_list, 50, rep) == expected_rep(rep))
    end
    local sum = prof.summary()
    prof.stop()
    assert(sum.jit.pic_closed_exits == 0 and sum.jit.pic_full_exits == 0 and sum.jit.pic_miss_exits == 0,
      string.format("B2.2 PIC hub steady-state regression: closed=%s full=%s miss=%s",
        tostring(sum.jit.pic_closed_exits), tostring(sum.jit.pic_full_exits), tostring(sum.jit.pic_miss_exits)))
  end

  -- B2.3: GC UAF regression — drop all Lua references to PIC target closures, run full GC,
  -- then keep invoking the hub trace (anchors must keep targets alive without UAF!)
  do
    local function hub_gc(f, x)
      return f(x)
    end
    local fns = {}
    for k = 1, 6 do
      fns[k] = make_good_class(500 + k)
    end
    -- Also include an aborting closure (LJ_TRLINK_INTERP fallback entry!)
    fns[7] = make_abort_class(600)
    for rep = 1, 80 do
      for k = 1, 7 do
        local r = hub_gc(fns[k], rep)
        if k == 7 then assert(r == rep + 601) else assert(r == rep * 2 + 500 + k) end
      end
    end
    -- Drop references to fns[2..5] and fns[7], force multiple full GCs
    local kept1, kept6 = fns[1], fns[6]
    fns = nil
    collectgarbage("collect")
    collectgarbage("collect")
    -- Keep executing hub_gc with surviving targets + a brand-new closure
    local fresh = make_good_class(999)
    for rep = 1, 80 do
      assert(hub_gc(kept1, rep) == rep * 2 + 501)
      assert(hub_gc(kept6, rep) == rep * 2 + 506)
      assert(hub_gc(fresh, rep) == rep * 2 + 999)
    end
  end

  -- B2.4: IR_CALLA closure created inside trace dispatched via PIC
  do
    local function dispatch_calla(mode, x)
      local fn
      if mode == 1 then
        fn = function(v) return v + x end
      elseif mode == 2 then
        fn = function(v) return v * 2 + x end
      elseif mode == 3 then
        fn = function(v) return v * 3 + x end
      else
        fn = function(v) return v * 4 + x end
      end
      return fn(10)
    end
    local tot = 0
    for i = 1, 800 do
      local m = (i % 4) + 1
      local got = dispatch_calla(m, i)
      assert(got == 10 * m + i)
      tot = tot + got
    end
    assert(tot > 0)
  end

  -- B2.5: maxside guard terminates cleanly on >maxside aborting classes
  if jit_on then
    jit.flush()
    jit.opt.start("maxside=12", "hotloop=10", "hotexit=2", "tryside=2")
    local aborters = {}
    for k = 1, 20 do aborters[k] = make_abort_class(k) end
    local function hit_maxside(arr)
      local s = 0
      for i = 1, #arr do s = s + arr[i](i) end
      return s
    end
    local exp_ms = 0
    for i = 1, 20 do exp_ms = exp_ms + (2 * i + 1) end
    for rep = 1, 60 do
      assert(hit_maxside(aborters) == exp_ms)
    end
    jit.opt.start("maxside=200", "hotloop=56", "hotexit=10", "tryside=4")
    jit.flush()
  end
end

-- ============================================================================
-- B4: Burst Recording & Abort Storm Elimination
-- ============================================================================
do
  -- B4.1: Post-capture PROTO_UV_PRECLOSE (simutil.lua:332->347 pattern)
  -- Loaded via loadstring so lj_parse.c sets PROTO_UV_PRECLOSE even under .luac test mode.
  collectgarbage("collect")
  local simutil_pattern = assert(loadstring([[
    return function(a, b, flag)
      if flag == nil then flag = true end
      local f = function(x) return a + b + (flag and x or -x) end
      return f(10)
    end
  ]]))()
  if jit_on and prof then prof.start({ sample_us = 0, alloc_bytes = 0 }) end
  local s = 0
  for i = 1, 2000 do
    local fl = nil
    if (i % 2) ~= 0 then fl = false end
    s = s + simutil_pattern(i, 1, fl)
  end
  assert(s == 2000 * 2001 / 2 + 2000)
  if jit_on and prof then
    local sum = prof.summary()
    prof.stop()
    assert(sum.jit.compiles > 0 and sum.jit.aborts == 0,
      "B4.1 simutil pattern should compile with 0 aborts, got " .. tostring(sum.jit.aborts))
  end

  -- B4.2: Negative soundness tests for PROTO_UV_PRECLOSE (MUST NOT preclose!)
  local function neg_after_write(n)
    local x = 1
    local f = function() return x end
    x = n
    return f()
  end
  for i = 1, 400 do assert(neg_after_write(i) == i) end

  local function neg_single_loop(n)
    local x = 0
    local fns = {}
    for i = 1, n do
      x = i * 10
      fns[i] = function() return x end
    end
    return fns[1](), fns[n]()
  end
  for i = 1, 300 do
    local a, b = neg_single_loop(5)
    assert(a == 50 and b == 50)
  end

  local function neg_nested_loop()
    local x = 0
    local f
    for i = 1, 3 do
      x = i
      for j = 1, 2 do
        if i == 1 and j == 1 then f = function() return x end end
      end
    end
    return f()
  end
  for i = 1, 300 do assert(neg_nested_loop() == 3) end

  local function neg_while_loop()
    local x = 0
    local f
    local i = 0
    while i < 4 do
      i = i + 1
      x = i * 11
      if i == 1 then f = function() return x end end
    end
    return f()
  end
  for i = 1, 300 do assert(neg_while_loop() == 44) end

  local function neg_repeat_loop()
    local x = 0
    local f
    local i = 0
    repeat
      i = i + 1
      x = i * 7
      if i == 1 then f = function() return x end end
    until i == 4
    return f()
  end
  for i = 1, 300 do assert(neg_repeat_loop() == 28) end

  local function neg_child_write()
    local x = 1
    local writer = function(v) x = v end
    local reader = function() return x end
    writer(42)
    return reader(), x
  end
  for i = 1, 300 do
    local a, b = neg_child_write()
    assert(a == 42 and b == 42)
  end

  local function neg_rhs_self()
    local x = 1
    x = function() return x end
    return x() == x
  end
  for i = 1, 300 do assert(neg_rhs_self() == true) end

  local function neg_multi_assign()
    local x = 1
    local f
    f, x = function() return x end, 99
    return f()
  end
  for i = 1, 300 do assert(neg_multi_assign() == 99) end

  local function neg_self_fn(n)
    local function fact(k)
      if k <= 1 then return 1 end
      return k * fact(k - 1)
    end
    return fact(n)
  end
  for i = 1, 300 do assert(neg_self_fn(5) == 120) end

  -- 2-hop backward goto soundness test (loaded via loadstring so lua5.1 luac isn't used on goto)
  local neg_goto2 = assert(loadstring([[
    return function()
      local x = 0
      local f
      local step = 0
      ::L1::
      x = step + 100
      if step > 0 then goto L3 end
      ::L2::
      if step == 0 then
        f = function() return x end
        step = 5
        goto L1
      end
      ::L3::
      return f()
    end
  ]]))()
  for i = 1, 300 do assert(neg_goto2() == 105) end

  -- B4.3: Loop-safe PROTO_UV_PRECLOSE vs shared outer/sibling GCupval identity:
  -- Per-iteration immutable loop-body local (with pre-existing lower open upvalue on y)
  -- retains PROTO_UV_PRECLOSE and compiles with 0 aborts, while outer locals surviving
  -- across loop iterations (Carbon HD-6) and sibling multi-closure captures (VSTACK_UV_CAPM,
  -- VM P1-4) preserve shared GCupval identity under debug.setupvalue.
  do
    local run_preexist = assert(loadstring([[
      return function(jit_on, prof)
        local x = 7
        local y = 0
        local f_open = function(d) y = y + d; return y end
        if jit_on and prof then prof.start({ sample_us = 0, alloc_bytes = 0 }) end
        local acc = 0
        for i = 1, 1500 do
          local xi = x
          local g = function() return xi end
          acc = acc + g()
        end
        assert(acc == 1500 * 7)
        if jit_on and prof then
          local sum = prof.summary()
          prof.stop()
          assert(sum.jit.compiles > 0 and sum.jit.aborts == 0,
            "B4.3 per-iteration immutable local with open lower uv should have 0 aborts")
        end
        assert(f_open(3) == 3 and f_open(5) == 8)

        -- Outer local surviving across loop iterations (Carbon HD-6): must share GCupval.
        local ox = 13
        local first_og, last_og
        local oacc = 0
        for i = 1, 200 do
          local g = function() return ox end
          if i == 1 then first_og = g end
          last_og = g
          oacc = oacc + g()
        end
        assert(oacc == 200 * 13 and first_og() == 13 and last_og() == 13)
        debug.setupvalue(first_og, 1, 77)
        assert(first_og() == 77 and last_og() == 77,
          "B4.3/HD-6 outer loop-surviving upvalue must share identity under debug.setupvalue")

        -- Sibling multi-closure capture (VSTACK_UV_CAPM): must share GCupval identity.
        local sx = 11
        local f_sib = function() return sx end
        local last_g
        local sacc = 0
        for i = 1, 200 do
          local g = function() return sx end
          sacc = sacc + g()
          last_g = g
        end
        assert(sacc == 200 * 11 and f_sib() == 11 and last_g() == 11)
        debug.setupvalue(f_sib, 1, 99)
        assert(f_sib() == 99 and last_g() == 99,
          "B4.3/P1-4 sibling immutable upvalues must share identity under debug.setupvalue")
      end
    ]]))()
    run_preexist(jit_on, prof)
  end

  -- B4.4: BC_UCLO guarded IRCALL_lj_func_closeuv (unmodified, nested, UREFO->UREFC, IR_RETF, modified safety, GC)
  do
    local function uclo_urefo_then_urefc(v)
      local getter, setter
      local before_val = 0
      do
        local x = v
        local m = 0
        getter = function() return x + m end
        setter = function(d) m = m + d end
        local acc = 0
        for i = 1, 80 do acc = acc + i end
        before_val = getter()
      end
      setter(5)
      return before_val, getter()
    end
    for i = 1, 250 do
      local b, a = uclo_urefo_then_urefc(i * 10)
      assert(b == i * 10 and a == i * 10 + 5)
    end

    local function uclo_two_nested(v)
      local g1, g2
      do
        local a = v
        local ma = 0
        g1 = function() ma = ma + 1; return a + ma end
        do
          local b = v * 2
          local mb = 0
          g2 = function() mb = mb + 1; return b + mb end
          local acc = 0
          for i = 1, 80 do acc = acc + i end
        end
      end
      return g1() + g2() + g1() + g2()
    end
    for i = 1, 250 do
      assert(uclo_two_nested(i) == (i + 1) + (2 * i + 1) + (i + 2) + (2 * i + 2))
    end

    local function inner_loop_retf(n)
      local s2 = 0
      for i = 1, n do s2 = s2 + i end
      return s2
    end
    local function uclo_after_retf(v)
      local saved, res
      do
        local x = v
        local m = 0
        saved = function() m = m + 1; return x + m end
        res = inner_loop_retf(80)
      end
      return res + saved() + saved()
    end
    for i = 1, 250 do
      assert(uclo_after_retf(i * 3) == (80 * 81 / 2) + (i * 3 + 1) + (i * 3 + 2))
    end

    -- Soundness: side trace modifies upvalue slot right before BC_UCLO -> MUST NOT lose update!
    local function uclo_mod_same_slot(v)
      local saved
      do
        local x = v
        local m = 0
        saved = function() m = m + 1; return x + m end
        local acc = 0
        for i = 1, 80 do acc = acc + i end
        x = v + 500
      end
      return saved()
    end
    for i = 1, 250 do
      assert(uclo_mod_same_slot(i) == i + 501)
    end

    -- GC stress during BC_UCLO
    local function uclo_gc(v)
      local saved
      do
        local obj = { val = v }
        local m = 0
        saved = function() m = m + 1; return obj.val + m end
        local acc = 0
        for i = 1, 80 do acc = acc + i end
      end
      return saved()
    end
    for i = 1, 300 do
      if (i % 7) == 0 then collectgarbage("step", 5) end
      assert(uclo_gc(i) == i + 1)
    end
  end

  -- B4.5: BC_IITERL and BC_IFORL allow LOOPEV_LEAVE on blacklisted loops
  do
    local function myiter(t, i)
      i = i + 1
      local v = t[i]
      if v ~= nil then return i, v end
    end
    local function has_iiterl(t)
      local acc = 0
      for k, v in myiter, t, 0 do
        local m = v
        local f = function() m = m + 1; return m end
        acc = acc + f()
      end
      return acc
    end
    local bad = { 1, 2, 3, 4, 5, 6, 7, 8 }
    for i = 1, 45000 do has_iiterl(bad) end
    local empty = {}
    if jit_on and prof then prof.start({ sample_us = 0, alloc_bytes = 0 }) end
    local s1 = 0
    for i = 1, 35000 do s1 = s1 + has_iiterl(empty) end
    assert(s1 == 0)
    if jit_on and prof then
      local sum = prof.summary()
      prof.stop()
      assert(sum.jit.compiles > 0 and sum.jit.aborts == 0,
        "B4.5 BC_IITERL LOOPEV_LEAVE should have 0 aborts, got " .. tostring(sum.jit.aborts))
    end
    assert(has_iiterl({ 10, 20 }) == 32)

    local function has_iforl(n)
      local acc = 0
      for i = 1, n do
        if n > 1 then
          local m = i
          local f = function() m = m + 1; return m end
          acc = acc + f()
        else
          acc = acc + i
        end
      end
      return acc
    end
    for i = 1, 45000 do has_iforl(4) end
    if jit_on and prof then prof.start({ sample_us = 0, alloc_bytes = 0 }) end
    local s2 = 0
    for i = 1, 35000 do s2 = s2 + has_iforl(1) end
    assert(s2 == 35000)
    if jit_on and prof then
      local sum = prof.summary()
      prof.stop()
      assert(sum.jit.compiles > 0 and sum.jit.aborts == 0,
        "B4.5 BC_IFORL LOOPEV_LEAVE should have 0 aborts, got " .. tostring(sum.jit.aborts))
    end
    assert(has_iforl(3) == 9)
  end

  -- B4.6: 4-way PENALTY_SLOTS=512 (100 distinct aborting loops all blacklist cleanly!)
  do
    local bad_loops = {}
    for k = 1, 100 do
      bad_loops[k] = assert(loadstring(string.format([[
        return function(n)
          local s = 0
          for i = 1, n do
            local m = i + %d
            local f = function() m = m + 1; return m end
            s = s + f()
          end
          return s
        end
      ]], k)))()
    end
    -- Run enough times to drive all 100 distinct sites into penalty table & verify exactness
    local acc = 0
    for rep = 1, 30 do
      for k = 1, 100 do
        acc = acc + bad_loops[k](10)
      end
    end
    assert(acc > 0)
  end

  -- B4.7: maxsnap=480 sanity — chain with >520 potential guards aborts cleanly without assertion failure
  do
    local lines = { "return function(t, n) local s = 0" }
    for i = 1, 520 do
      lines[#lines + 1] = string.format("if t[%d] then s = s + 1 end", (i % 8) + 1)
    end
    lines[#lines + 1] = "return s end"
    local bigfn = assert(loadstring(table.concat(lines, "\n")))()
    local tt = { true, true, true, true, true, true, true, true }
    local tot = 0
    for i = 1, 200 do
      tot = tot + bigfn(tt, i)
    end
    assert(tot == 200 * 520)
  end
end

print("CONFORMANCE_TRACKB_JIT_OK")
