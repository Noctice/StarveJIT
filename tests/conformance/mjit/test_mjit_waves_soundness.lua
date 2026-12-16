-- StarveJIT Conformance Suite: MJIT Bridge Soundness, Auto-Demotion & Wave 15 Regressions
-- Sections 44-46 (split from test_mjit.lua).

-- 44. Track 2 Items #1 & #8: BC_JFUNCF auto-demotion,
--     STUB_TAILCALL_REC fast/slow parity, inline STUB_LOOP_T2, cold-tail outlining,
--     rax_slot carry, and inline TGETS/TSETS IC across >64bc protos!
do
  local ok_u, jutil = pcall(require, "starvejit.util")
  local ok_s, sj = pcall(require, "starvejit")
  local jit_on = ok_s and sj and sj.status and sj.status()
  local mjit_on = ok_u and jutil and jutil.mjitstats and jutil.mjitstats().enabled and jit_on

  -- 44a. Loop-containing proto (PriorityNode:Visit pattern) mixing early-return
  --      warmup and alternating loop-body execution across Tier-1.5 / Tier-2.
  local function priority_visit(self, mode)
    if self.status == "READY" then
      self.status = "RUNNING"
    end
    if mode == 0 then
      return 1
    end
    local s = 0
    local ch = self.children
    for i = 1, #ch do
      local c = ch[i]
      if c.ok then s = s + c.v end
    end
    return s
  end
  local pnode = {
    status = "READY",
    children = { { ok = true, v = 3 }, { ok = false, v = 99 }, { ok = true, v = 7 }, { ok = true, v = 5 } },
  }
  -- Warm up with 250 early-return calls first, then alternate early return & loop body
  local pv_sum = 0
  local function drive_pv()
    for r = 1, 250 do
      pnode.status = "READY"
      pv_sum = pv_sum + priority_visit(pnode, 0)
    end
  end
  if jit_on and sj.off then sj.off(drive_pv) end
  drive_pv()
  assert(pv_sum == 250)
  -- Now alternate early return & loop body 600 times
  for r = 1, 600 do
    pnode.status = (r % 2 == 0) and "READY" or "RUNNING"
    pv_sum = pv_sum + priority_visit(pnode, r % 2)
  end
  assert(pv_sum == 250 + 300 * 1 + 300 * 15)

  -- 44b. Item #1b: Thrashing short BC_JFUNCF LJ_TRLINK_RETURN root trace auto-demotes
  --      back to BC_FUNCF (SJ_MJIT_F_NO_T2_FUNC) while staying inlineable by callers!
  --      Use a 20-step distinct tail-call chain on slow==1 so the side trace
  --      deterministically hits LUNROLL -> SNAPCOUNT_DONE (even with #7a soft-cuts).
  local tc_chain = {}
  tc_chain[21] = function(x) return x end
  for k = 20, 1, -1 do
    local nxt = tc_chain[k + 1]
    tc_chain[k] = function(x) return nxt(x + 1) end
  end
  local tc_entry = tc_chain[1]
  local function thrash_jfuncf(x, slow)
    if slow == 0 then
      return x + 1
    end
    return tc_entry(x)
  end
  local th_op0 = (ok_u and jutil and jutil.funcbc) and (jutil.funcbc(thrash_jfuncf, 0) % 256) or nil
  local ts = 0
  local th_op1, th_op2
  local function drive_thrash()
    -- Warm up slow==0 path so MJIT promotes thrash_jfuncf to BC_JFUNCF LJ_TRLINK_RETURN
    for i = 1, 200 do
      ts = ts + thrash_jfuncf(i, 0)
    end
    if th_op0 then th_op1 = jutil.funcbc(thrash_jfuncf, 0) % 256 end
    -- Hammer slow==1 >= 400 times: side trace hits LUNROLL -> SNAPCOUNT_DONE -> auto-demotes!
    for i = 1, 400 do
      ts = ts + thrash_jfuncf(i, 1)
    end
    if th_op0 then th_op2 = jutil.funcbc(thrash_jfuncf, 0) % 256 end
  end
  if jit_on and sj.off then sj.off(drive_thrash) end
  drive_thrash()
  if mjit_on and th_op0 then
    assert(th_op1 ~= th_op0, "expected thrash_jfuncf to promote to BC_JFUNCF")
    assert(th_op2 == th_op0,
           string.format("expected thrash_jfuncf to auto-demote to op=%d, got %d", th_op0, th_op2))
  end
  -- Verify a caller loop can STILL inline thrash_jfuncf(i, 0) after demotion!
  local inline_sum = 0
  for i = 1, 300 do
    inline_sum = inline_sum + thrash_jfuncf(i, 0)
  end
  assert(ts == (200 * 201 / 2 + 200) + (400 * 401 / 2 + 400 * 20))
  assert(inline_sum == 300 * 301 / 2 + 300)

  -- 44c. Item #8: STUB_TAILCALL_REC fast-path count++, nested push, >16 realloc,
  --      error-unwind stale-entry prune, and exact debug.getinfo tail-call parity!
  local function tc_countdown(n, acc, inspect_n)
    if n <= 0 then
      if inspect_n then
        local info1 = debug.getinfo(1, "S")
        assert(info1 and info1.what == "Lua", "level 1 must be Lua")
        for lv = 2, inspect_n + 1 do
          local ti = debug.getinfo(lv, "S")
          assert(ti and ti.what == "tail",
                 string.format("expected tail at level %d, got %s", lv, tostring(ti and ti.what)))
        end
        local caller = debug.getinfo(inspect_n + 2, "S")
        assert(caller and caller.what == "main",
               string.format("expected main at level %d, got %s", inspect_n + 2, tostring(caller and caller.what)))
      end
      return acc
    end
    return tc_countdown(n - 1, acc + 1, inspect_n)
  end
  -- Warm up MJIT and exercise same-frame count++ fast path
  for r = 1, 20 do
    assert(tc_countdown(25, 0, nil) == 25)
  end
  assert(tc_countdown(10, 0, 10) == 10)

  -- Nested tailcalls across 24 distinct stack frames (> initial sj_tc_cap=16 -> realloc slow path!)
  local tc_leaf
  tc_leaf = function(k, throw_err)
    if k <= 0 then
      if throw_err then error("TC_UNWIND_SENTINEL", 0) end
      local i1 = debug.getinfo(1, "S")
      local i2 = debug.getinfo(2, "S")
      return (i1 and i1.what == "Lua" and i2 and i2.what == "tail") and 1 or -1000
    end
    return tc_leaf(k - 1, throw_err)
  end
  local tc_nest
  tc_nest = function(depth, throw_err)
    if depth <= 0 then
      return tc_leaf(3, throw_err)
    end
    local sub = tc_nest(depth - 1, throw_err)
    return sub + tc_leaf(2, false)
  end
  -- Warm into MJIT
  for r = 1, 15 do
    assert(tc_nest(4, false) == 5)
  end
  -- 24 nested frames (forces sj_tc realloc from 16 -> 32)
  assert(tc_nest(24, false) == 25)
  -- Throw inside deep nested tailcall (leaves stale sj_tc entries above pcall frame!)
  local ok_uerr, uerr = pcall(tc_nest, 22, true)
  assert(not ok_uerr and uerr == "TC_UNWIND_SENTINEL")
  -- Immediately run a shallower tailcall (exercises STUB_TAILCALL_REC stale-prune slow path!)
  assert(tc_countdown(5, 0, 5) == 5)

  -- 44d. Item #8: rax_slot carry + cold-tail outlining across TGETS/TSETS/UNM/ARITH/CALL/CALLT/FORI
  local unm_mt = {
    __unm = function(self) return -self.v * 10 end,
    __add = function(a, b)
      local av = type(a) == "table" and a.v or a
      local bv = type(b) == "table" and b.v or b
      return av + bv + 100
    end,
    __index = function(t, k)
      if k == "virt" then return t.v * 3 end
    end,
    __newindex = function(t, k, val)
      rawset(t, "ni_" .. k, val)
    end,
  }
  local upv_sink = 0
  local function rax_callee(x) return x + 7 end
  local function rax_tail_callee(x) return x * 2 end
  local function rax_stress(o, flag, num_or_box, lim_str)
    -- KPRI -> NOT -> IST
    local b = not flag
    local r = 0
    if b then r = r + 1 end
    -- TGETS -> TGETS -> ISEQP(nil)
    local sub = o.sub
    if sub ~= nil then
      local val = sub.val
      if val ~= nil then r = r + val end
    end
    -- TGETS -> USETV
    local tmp = o.v
    upv_sink = tmp
    -- TGETS -> LEN
    r = r + #o.str
    -- TGETS -> UNM (both fast numeric and cold __unm metamethod)
    local u = -o.uval
    r = r + u
    -- Binary arith (fast numeric + cold __add metamethod)
    r = r + (num_or_box + 5)
    -- TSETS with ra == rb (self-referential slot) and cold __newindex
    o.self_ref = o
    o.fresh = 42
    -- FORI cold string-to-number coercion path
    for i = "1", lim_str, "1" do
      r = r + i
    end
    -- TGETS -> CALL -> TGETS -> CALLT
    local fn1 = o.fn1
    r = r + fn1(r)
    local fn2 = o.fn2
    return fn2(r)
  end
  for iter = 1, 30 do
    local is_box = (iter % 5 == 0)
    local box = setmetatable({ v = 4 }, unm_mt)
    local o = setmetatable({
      v = iter,
      str = "abcd",
      sub = (iter % 3 ~= 0) and { val = 10 } or nil,
      uval = is_box and box or 3,
      self_ref = false,
      fn1 = rax_callee,
      fn2 = rax_tail_callee,
    }, unm_mt)
    local got = rax_stress(o, (iter % 2 == 0), is_box and box or 2, "3")
    local exp = ((iter % 2 == 0) and 0 or 1)
              + ((iter % 3 == 0) and 0 or 10)
              + 4
              + (is_box and -40 or -3)
              + (is_box and 109 or 7)
              + 6
    exp = (exp + (exp + 7)) * 2
    assert(got == exp, string.format("rax_stress iter=%d got=%s exp=%s", iter, tostring(got), tostring(exp)))
    assert(upv_sink == iter and o.self_ref == o and o.ni_fresh == 42 and o.virt == iter * 3)
  end

  -- 44e. Item #8: Large proto (> 64 bytecodes) with inline TGETS/TSETS IC
  --      fast paths + cold-tail outlining + inner loop!
  local lines = { "return function(inst, cfg, n)" }
  for f = 1, 30 do
    lines[#lines + 1] = string.format("  inst.f%d = cfg.f%d + %d", f, f, f)
  end
  lines[#lines + 1] = "  local s = 0"
  lines[#lines + 1] = "  for i = 1, n do"
  lines[#lines + 1] = "    s = s + inst.f1 + inst.f15 + inst.f30"
  lines[#lines + 1] = "    inst.acc = s"
  lines[#lines + 1] = "  end"
  lines[#lines + 1] = "  return inst.acc + inst.f10"
  lines[#lines + 1] = "end"
  local big_ctor = assert(loadstring(table.concat(lines, "\n")))()
  local big_cfg, big_inst = {}, {}
  for f = 1, 30 do big_cfg["f" .. f] = f * 2 end
  for r = 1, 30 do
    local res = big_ctor(big_inst, big_cfg, 10)
    -- f1=3, f15=45, f30=90 -> sum=138 * 10 = 1380; f10=30 -> 1410
    assert(res == 1410, "big_ctor mismatch: " .. tostring(res))
  end

  -- 44f. Item #8: All loop forms (FORL, while/LOOP, pairs/ITERN, custom/ITERL)
  --      exercising inline hotcount countdown + Tier-2 promotion + OSR!
  local function all_loops(t, n)
    local s = 0
    for i = 1, n do s = s + i end
    local k = 0
    while k < n do k = k + 1; s = s + k end
    for _, v in pairs(t) do s = s + v end
    local idx = 0
    local function gen(_, prev)
      idx = idx + 1
      if idx <= 5 then return idx, idx * 3 end
    end
    for a, b in gen, nil, nil do s = s + a + b end
    return s
  end
  local lt = { a = 10, b = 20, c = 30 }
  for r = 1, 25 do
    assert(all_loops(lt, 40) == 820 + 820 + 60 + 60)
  end
  -- Hot promotion across >56 iters
  assert(all_loops(lt, 500) == 125250 + 125250 + 60 + 60)

  -- 44g. starvejit.profile (SIGPROF / HOOK_PROFILE) sampling visibility inside
  --      a blacklisted BC_IFORL MJIT loop (OFS_DISP_ACTIVE check in cold_not_orig)!
  do
    local ok_p, prof = pcall(require, "starvejit.profile")
    if ok_p and prof and prof.start and mjit_on and ok_u and jutil and jutil.funcbc then
      local function blk_prof_h() return 1 end
      sj.off(blk_prof_h)
      local function spin_iforl(n, blk)
        local s = 0
        for i = 1, n do
          if blk then
            s = s + blk_prof_h()
          else
            s = s + i
          end
        end
        return s
      end
      local forl_pc, op0
      for p = 1, 30 do
        local b = jutil.funcbc(spin_iforl, p)
        if b and (b % 256 == 87) then forl_pc = p; op0 = b % 256 end
      end
      for k = 1, 6 do spin_iforl(2, false) end
      spin_iforl(200000, true)
      if forl_pc then
        local op1 = jutil.funcbc(spin_iforl, forl_pc) % 256
        assert(op1 == op0 + 1, "expected spin_iforl loop to blacklist to BC_IFORL")
      end
      local cbs, in_spin = 0, 0
      prof.start("i1", function(th, samples)
        cbs = cbs + 1
        local st = prof.dumpstack(th, "f", 4)
        if st and st:find("spin_iforl", 1, true) then
          in_spin = in_spin + samples
        end
      end)
      local r = spin_iforl(10000000, false)
      prof.stop()
      assert(r == 10000000 * 10000001 / 2)
      assert(cbs >= 2 and in_spin > 0,
             string.format("expected profiler samples inside blacklisted BC_IFORL (cbs=%d in_spin=%d)", cbs, in_spin))
    end
  end

  -- Verify flush cleanly resets SJ_MJIT_F_NO_T2_FUNC without crash
  if jit_on and sj.flush then
    sj.flush()
    assert(thrash_jfuncf(10, 0) == 11)
    assert(priority_visit(pnode, 1) == 15)
  end
  local _ = mjit_on
end

-- 45. Tier-2 -> Tier-1 MJIT Bridge Soundness (True Range+ P0 regression tests):
--     45a: Bug 1 - polymorphic closures sharing GCproto* (>= PROTO_CLC_POLY)
--          must pass live closure fn_tr, never a stale kfunc constant.
--     45b: Bug 2A - bridged callee mutating caller's open upvalue.
--     45c: Bug 2B - caller mutating open upvalue read by bridged callee.
--     45d: Bug 2C - 0-upvalue bridged callee invoking callback reading caller's open upvalue.
--     45e: Combined True Range+ Unpack/Num varint loop-unroll BC_IFUNCF pattern.
do
  local sink_45

  -- 45a: Bug 1 (polymorphic closures sharing GCproto*)
  do
    local function make_adder(k)
      local function add(x)
        local _u = 0
        local function _c() _u = _u + 1; return _u end
        _u = _u + 1
        sink_45 = _c
        return x + k
      end
      return add
    end
    local fns = {}
    for i = 1, 10 do fns[i] = make_adder(i * 10) end
    local function run_single(fn)
      local s = 0
      for i = 1, 300 do s = s + fn(1) end
      return s
    end
    for i = 1, 10 do
      local got = run_single(fns[i])
      local exp = 300 * (1 + i * 10)
      assert(got == exp, string.format("45a single[%d]: got=%d exp=%d", i, got, exp))
    end
    local function run_mixed(list)
      local s = 0
      for i = 1, 300 do
        local idx = ((i - 1) % 10) + 1
        s = s + list[idx](2)
      end
      return s
    end
    -- 30 cycles * sum_{k=1..10}(2 + 10k) = 30 * (20 + 550) = 17100
    local mixed = run_mixed(fns)
    assert(mixed == 17100, "45a mixed mismatch: " .. tostring(mixed))
  end

  -- 45b: Bug 2A (single bridged closure mutating caller's open upvalue)
  do
    local x = 0
    local function bump()
      local _u = 0
      local function _c() _u = _u + 1; return _u end
      _u = _u + 1
      sink_45 = _c
      x = x + 1
      return 1
    end
    local sum = 0
    local guard = 0
    while x < 300 do
      guard = guard + 1
      assert(guard <= 500, "45b infinite loop / stale open-upvalue read: x=" .. tostring(x))
      sum = sum + bump()
    end
    assert(x == 300 and sum == 300 and guard == 300,
           string.format("45b mismatch: x=%d sum=%d guard=%d", x, sum, guard))
  end

  -- 45c: Bug 2B (caller mutating open upvalue read by bridged callee)
  do
    local y = 0
    local function read_y()
      local _u = 0
      local function _c() _u = _u + 1; return _u end
      _u = _u + 1
      sink_45 = _c
      return y
    end
    local acc = 0
    for i = 1, 300 do
      y = i
      acc = acc + read_y()
    end
    local exp = 300 * 301 / 2
    assert(acc == exp, string.format("45c mismatch: got=%d exp=%d", acc, exp))
  end

  -- 45d: Bug 2C (0-upvalue pre-warmed bridged callee invoking callback reading caller's open upvalue)
  do
    local function apply(fn)
      local _u = 0
      local function _c() _u = _u + 1; return _u end
      _u = _u + 1
      sink_45 = _c
      if fn then return fn() end
      return 0
    end
    -- Pre-warm apply() with no caller open upvalues so SJ_MJIT_F_BRIDGE_ME is armed.
    local pre = 0
    for i = 1, 200 do pre = pre + apply(nil) end
    assert(pre == 0)

    local function run_with_open_uv()
      local z = 0
      local function read_z() return z end
      local acc = 0
      for i = 1, 300 do
        z = i
        acc = acc + apply(i > 50 and read_z or nil)
      end
      return acc
    end
    local exp = 0
    for i = 51, 300 do exp = exp + i end
    local got = run_with_open_uv()
    assert(got == exp, string.format("45d mismatch: got=%d exp=%d", got, exp))

    -- Caller without open upvalues must still work cleanly (apply not globally blacklisted).
    local function ret7() return 7 end
    local s2 = 0
    for i = 1, 200 do s2 = s2 + apply(ret7) end
    assert(s2 == 1400, "45d post-check mismatch: " .. tostring(s2))
  end

  -- 45e: True Range+ Unpack/Num varint pattern (BC_IFUNCF via loop-unroll + inner open upvalue)
  do
    local function Unpack(arr)
      local pos = 1
      local function Num()
        local v = 0
        local k = 1
        while true do
          local d = arr[pos] or 0
          pos = pos + 1
          v = v + (d % 32) * k
          if d < 32 then return v end
          k = k * 32
        end
      end
      local total = 0
      local guard = 0
      while pos <= #arr do
        guard = guard + 1
        assert(guard <= 2000, "45e infinite loop: pos=" .. tostring(pos))
        total = total + Num()
      end
      return total, pos, guard
    end
    -- Each 5-byte varint {33,33,33,33,1} = 1 + 32 + 1024 + 32768 + 1048576 = 1082401
    local expected_one = 1 + 32 + 1024 + 32768 + 1048576
    for iter = 1, 25 do
      local a = {}
      for i = 1, 100 do a[i] = (i % 5 == 0) and 1 or 33 end
      local total, pos, guard = Unpack(a)
      assert(total == 20 * expected_one and pos == 101 and guard == 20,
             string.format("45e iter=%d mismatch: total=%d pos=%d guard=%d", iter, total, pos, guard))
    end
  end

  -- 45f: Runtime open-upvalue guard (outer frame has open upvalue < REF_BASE)
  do
    local outer_v = 100
    local function inc_outer() outer_v = outer_v + 1; return outer_v end
    local function bridge_leaf(x)
      local _u = 0
      local function _c() _u = _u + 1; return _u end
      _u = _u + 1
      sink_45 = _c
      return x + 1
    end
    local function inner_no_open_uv(n)
      local s = 0
      for i = 1, n do s = s + bridge_leaf(i) end
      return s
    end
    -- outer_v is an open upvalue strictly below inner_no_open_uv's REF_BASE.
    assert(inc_outer() == 101)
    assert(inner_no_open_uv(200) == 200 * 201 / 2 + 200)
    assert(inc_outer() == 102)
  end

  local _ = sink_45
end

-- ============================================================================
-- 46. Wave 15 VM P0/P1/P2 Regression Tests
-- ============================================================================
do
  -- 46a (VM P0-1): BC_ILOOP inside callee must NOT fall through to lj_ffrecord_mjitcall
  -- mid-function and double-execute code before the blacklisted loop.
  do
    local side_effects = 0
    local dummy = function() return 1 end
    local dummy_env = {}
    local function callee_with_iloop(n)
      side_effects = side_effects + 1
      local j = 0
      while j < n do
        j = j + 1
        setfenv(dummy, dummy_env) -- NYI inside BC_LOOP -> blacklists BC_LOOP to BC_ILOOP
      end
      return j
    end
    -- Blacklist the inner BC_LOOP -> BC_ILOOP first.
    assert(callee_with_iloop(4000) == 4000)
    side_effects = 0
    local sum = 0
    for i = 1, 300 do
      sum = sum + callee_with_iloop(1)
    end
    assert(sum == 300, "P0-1 sum mismatch: " .. tostring(sum))
    assert(side_effects == 300, "P0-1 BC_ILOOP double-executed callee: " .. tostring(side_effects))
  end

  -- 46b (VM P0-2): STUB_GSET on a prop-proxy function environment with dirty r8.
  do
    local setter_hits = 0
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
    local mt = { __index = pp_index, __newindex = pp_newindex }
    local env = setmetatable({
      _ = {
        tracked = { 0, function(t, v, old) setter_hits = setter_hits + (v - old) end },
      },
      rawget = rawget,
      rawset = rawset,
      getmetatable = getmetatable,
    }, mt)
    local noise = { a = 1, b = 2, c = 3 }
    local function gset_in_prop_env(i, tbl)
      local _keep_t1 = function() return i end -- stay in Tier-1 MJIT
      -- Touch table/IC paths beforehand to dirty r8 with non-zero pointer/value.
      local s = tbl.a + tbl.b + tbl.c
      plain_key = i + s
      tracked = i
      return _keep_t1() + plain_key
    end
    setfenv(gset_in_prop_env, env)
    local total = 0
    for i = 1, 200 do
      total = total + gset_in_prop_env(i, noise)
    end
    assert(env.plain_key == 206, "P0-2 plain_key mismatch: " .. tostring(env.plain_key))
    assert(env._.tracked[1] == 200, "P0-2 tracked mismatch: " .. tostring(env._.tracked[1]))
    assert(setter_hits == 200, "P0-2 setter_hits mismatch: " .. tostring(setter_hits))
    assert(total > 0)
  end

  -- 46c (VM P1-2): Tier-2 -> Tier-1 MJIT bridge xpcall inner-frame preservation
  -- AND getfenv(2)/debug.getinfo(2) exact inlined-frame parity at framedepth >= 2.
  do
    local sink_p12
    local function p12_boom(x)
      error("p12_kaboom_" .. tostring(x))
    end
    local function p12_inner(x)
      local u = 0
      local function c() u = u + 1; return u end
      u = u + 1
      sink_p12 = c
      if x == 150 then
        local r = p12_boom(x)
        return r
      end
      return x + 1
    end
    local function p12_outer()
      local s = 0
      for i = 1, 200 do
        s = s + p12_inner(i)
      end
      return s
    end
    local errh_calls = 0
    local captured_tb = ""
    local saw_boom, saw_inner, saw_outer = false, false, false
    local ok, res = xpcall(p12_outer, function(msg)
      errh_calls = errh_calls + 1
      captured_tb = debug.traceback(tostring(msg), 1)
      for lvl = 1, 32 do
        local info = debug.getinfo(lvl, "f")
        if not info then break end
        if info.func == p12_boom then saw_boom = true end
        if info.func == p12_inner then saw_inner = true end
        if info.func == p12_outer then saw_outer = true end
      end
      return "HANDLED:" .. captured_tb
    end)
    assert(not ok, "P1-2 expected xpcall failure")
    assert(errh_calls == 1, "P1-2 errfunc invoked wrong count: " .. tostring(errh_calls))
    assert(captured_tb:find("p12_kaboom_150", 1, true), "P1-2 missing error msg: " .. captured_tb)
    assert(captured_tb:find("p12_boom", 1, true) and saw_boom, "P1-2 lost p12_boom frame: " .. captured_tb)
    assert(saw_inner and saw_outer, "P1-2 lost p12_inner/p12_outer live frame: " .. captured_tb)
    assert(type(res) == "string" and res:sub(1, 8) == "HANDLED:")

    -- getfenv(2) and debug.getinfo(2) at framedepth >= 2
    local mid_env = { tag = "MID_ENV_P12" }
    local function p12_leaf(i)
      local u = 0
      local function c() u = u + 1; return u end
      u = u + 1
      sink_p12 = c
      local e = getfenv(2)
      local inf = debug.getinfo(2, "f")
      return e, inf and inf.func
    end
    local function p12_mid(i)
      local e, fn = p12_leaf(i)
      return e, fn
    end
    setfenv(p12_mid, mid_env)
    local function p12_driver()
      for i = 1, 200 do
        local e, fn = p12_mid(i)
        assert(e == mid_env, "P1-2 getfenv(2) mismatch at iter=" .. i)
        assert(fn == p12_mid, "P1-2 debug.getinfo(2) mismatch at iter=" .. i)
      end
    end
    p12_driver()
    local _ = sink_p12
  end

  -- 46g (VM R2 P1-2): Soundness at framedepth >= 2 for hoisted setfenv/getfenv,
  -- indirect helper debug.getinfo(3), error("msg", 2), and outer xpcall tracebacks.
  do
    local sink_r2p12

    -- (1) Hoisted local sf = setfenv / gf = getfenv triggered only on iter 150
    --     must target mid (NOT outer!).
    do
      local sf = setfenv
      local gf = getfenv
      local outer_env = setmetatable({ who = "OUTER" }, { __index = _G })
      local mid_env1 = setmetatable({ who = "MID1" }, { __index = _G })
      local mid_env2 = setmetatable({ who = "MID2" }, { __index = _G })
      local function r2_hoisted_leaf(i)
        local u = 0
        local function c() u = u + 1; return u end
        u = u + 1
        sink_r2p12 = c
        if i == 150 then
          local prev = gf(2)
          sf(2, mid_env2)
          return prev
        end
        return i
      end
      local function r2_mid_sf(i)
        local r = r2_hoisted_leaf(i)
        return r
      end
      local function r2_outer_sf()
        local prev
        for i = 1, 200 do
          local r = r2_mid_sf(i)
          if i == 150 then prev = r end
        end
        return prev
      end
      setfenv(r2_mid_sf, mid_env1)
      setfenv(r2_outer_sf, outer_env)
      local prev = r2_outer_sf()
      assert(prev == mid_env1, "R2 P1-2 hoisted getfenv(2) saw wrong frame")
      assert(getfenv(r2_mid_sf) == mid_env2, "R2 P1-2 hoisted setfenv(2) did not update mid")
      assert(getfenv(r2_outer_sf) == outer_env, "R2 P1-2 hoisted setfenv(2) corrupted outer env")
    end

    -- (2) Indirect helper sub() -> debug.getinfo(3, "f") triggered only on iter 150
    --     must observe mid (NOT outer!).
    do
      local gi = debug.getinfo
      local function r2_sub_inspect()
        local inf = gi(3, "f")
        return inf and inf.func
      end
      local function r2_ind_leaf(i)
        local u = 0
        local function c() u = u + 1; return u end
        u = u + 1
        sink_r2p12 = c
        if i == 150 then
          local fn = r2_sub_inspect()
          return fn
        end
        return nil
      end
      local function r2_mid_ind(i)
        local fn = r2_ind_leaf(i)
        return fn
      end
      local function r2_outer_ind()
        local seen
        for i = 1, 200 do
          local fn = r2_mid_ind(i)
          if i == 150 then seen = fn end
        end
        return seen
      end
      local seen = r2_outer_ind()
      assert(seen == r2_mid_ind, "R2 P1-2 indirect debug.getinfo(3) omitted mid frame")
    end

    -- (3) error("r2_lvl2", 2) triggered on iter 150 must report mid's exact line!
    do
      local mid_call_line
      local err_fn = error
      local function r2_err_leaf(i)
        local u = 0
        local function c() u = u + 1; return u end
        u = u + 1
        sink_r2p12 = c
        if i == 150 then
          err_fn("r2_lvl2", 2)
        end
        return i
      end
      local function r2_mid_err(i)
        mid_call_line = debug.getinfo(1, "l").currentline + 1
        local r = r2_err_leaf(i)
        return r
      end
      local function r2_outer_err()
        local s = 0
        for i = 1, 200 do
          s = s + r2_mid_err(i)
        end
        return s
      end
      local ok, msg = pcall(r2_outer_err)
      assert(not ok and type(msg) == "string" and msg:find("r2_lvl2", 1, true))
      assert(msg:find(":" .. tostring(mid_call_line) .. ":", 1, true),
             "R2 P1-2 error(msg, 2) reported wrong line (exp " .. tostring(mid_call_line) .. "): " .. msg)
    end

    -- (4) Outer xpcall(outer, errh) with outer -> mid -> inner throwing on iter 150
    --     (both direct error() AND runtime nil-index error without BC_CALL!)
    --     must preserve mid AND outer in errh's traceback & debug.getinfo!
    do
      local function r2_xp_leaf_call(i)
        local u = 0
        local function c() u = u + 1; return u end
        u = u + 1
        sink_r2p12 = c
        if i == 150 then error("r2_xp_call_boom") end
        return i + 1
      end
      local function r2_mid_xp_call(i)
        local r = r2_xp_leaf_call(i)
        return r + 1
      end
      local function r2_outer_xp_call()
        local s = 0
        for i = 1, 200 do s = s + r2_mid_xp_call(i) end
        return s
      end
      local hits, saw_mid, saw_outer = 0, false, false
      local ok1 = xpcall(r2_outer_xp_call, function(e)
        hits = hits + 1
        for lvl = 1, 32 do
          local inf = debug.getinfo(lvl, "f")
          if not inf then break end
          if inf.func == r2_mid_xp_call then saw_mid = true end
          if inf.func == r2_outer_xp_call then saw_outer = true end
        end
        return tostring(e)
      end)
      assert(not ok1 and hits == 1 and saw_mid and saw_outer,
             string.format("R2 P1-2 xpcall(call) lost frames: hits=%d mid=%s outer=%s",
                           hits, tostring(saw_mid), tostring(saw_outer)))

      -- Metamethod / nil-index runtime error inside call-free inner at framedepth >= 2
      local good_t = { x = 3 }
      local function r2_xp_leaf_idx(i)
        local u = 0
        local function c() u = u + 1; return u end
        u = u + 1
        sink_r2p12 = c
        local t = good_t
        if i == 150 then t = nil end
        return t.x
      end
      local function r2_mid_xp_idx(i)
        local r = r2_xp_leaf_idx(i)
        return r + 1
      end
      local function r2_outer_xp_idx()
        local s = 0
        for i = 1, 200 do
          s = s + r2_mid_xp_idx(i)
        end
        return s
      end
      local hits2, saw_mid2, saw_outer2 = 0, false, false
      local ok2 = xpcall(r2_outer_xp_idx, function(e)
        hits2 = hits2 + 1
        for lvl = 1, 32 do
          local inf = debug.getinfo(lvl, "f")
          if not inf then break end
          if inf.func == r2_mid_xp_idx then saw_mid2 = true end
          if inf.func == r2_outer_xp_idx then saw_outer2 = true end
        end
        return tostring(e)
      end)
      assert(not ok2 and hits2 == 1 and saw_mid2 and saw_outer2,
             string.format("R2 P1-2 xpcall(tget) lost frames: hits=%d mid=%s outer=%s",
                           hits2, tostring(saw_mid2), tostring(saw_outer2)))
    end

    local _ = sink_r2p12
  end

  -- 46d (VM P1-3): 4-level active tail-call snapshot overflow (>2 inline slots)
  do
    local function count_tail_frames()
      local n = 0
      for lvl = 1, 32 do
        local info = debug.getinfo(lvl, "S")
        if not info then break end
        if info.what == "tail" then n = n + 1 end
      end
      return n
    end
    local function l4_tail(i, mode)
      if mode == 2 then
        local n = count_tail_frames()
        return n
      elseif mode == 1 then
        return i + 2
      end
      return i + 1
    end
    local function l4(i, mode) return l4_tail(i, mode) end
    local function l3_tail(i, mode) return l4(i, mode) + 1 end
    local function l3(i, mode) return l3_tail(i, mode) end
    local function l2_tail(i, mode) return l3(i, mode) + 1 end
    local function l2(i, mode) return l2_tail(i, mode) end
    local function l1_tail(i, mode) return l2(i, mode) + 1 end
    local function l1(i, mode) return l1_tail(i, mode) end
    local acc = 0
    for i = 1, 240 do
      local mode = 0
      if i == 120 or i == 220 then
        mode = 2
      elseif i > 130 then
        mode = 1
      end
      local v = l1(i, mode)
      if mode == 2 then
        -- 4 tail calls (l1, l2, l3, l4) + 3 non-tail '+ 1' additions = 7
        assert(v == 4 + 3, "P1-3 expected 4 tail frames (+3) at i=" .. i .. ", got " .. tostring(v))
      else
        acc = acc + v
      end
    end
    assert(acc > 0)
  end

  -- 46e (VM P1-4): rec_fnew sibling closure upvalue identity under debug.setupvalue
  do
    local function make_siblings(x)
      local function f() return x end
      local function g() return x end
      return f, g
    end
    local function make_siblings_rw(x)
      local y = x + 1
      y = y + 1
      local function f() return y end
      local function g() return y end
      return f, g
    end
    local fs1, gs1, fs2, gs2 = {}, {}, {}, {}
    for i = 1, 200 do
      fs1[i], gs1[i] = make_siblings(i)
      fs2[i], gs2[i] = make_siblings_rw(i)
    end
    for i = 1, 200 do
      assert(fs1[i]() == i and gs1[i]() == i)
      debug.setupvalue(fs1[i], 1, i + 1000)
      assert(fs1[i]() == i + 1000 and gs1[i]() == i + 1000,
             "P1-4 immutable sibling diverged at i=" .. i .. ": g=" .. tostring(gs1[i]()))
      assert(fs2[i]() == i + 2 and gs2[i]() == i + 2)
      debug.setupvalue(fs2[i], 1, i + 2000)
      assert(fs2[i]() == i + 2000 and gs2[i]() == i + 2000,
             "P1-4 rw sibling diverged at i=" .. i .. ": g2=" .. tostring(gs2[i]()))
    end
  end

  -- 46f (VM P2-2): math.min / math.max NaN & -0.0 parity across all 3 tiers
  do
    local nan = 0 / 0
    local p0 = 0.0
    local m0 = -p0
    local function check_minmax_vals(tag, mn1, mn2, mx1, mx2, z1, z2, z3, z4)
      assert(mn1 == 1, tag .. " min(1,nan)=" .. tostring(mn1))
      assert(mn2 ~= mn2, tag .. " min(nan,1)=" .. tostring(mn2))
      assert(mx1 == 1, tag .. " max(1,nan)=" .. tostring(mx1))
      assert(mx2 ~= mx2, tag .. " max(nan,1)=" .. tostring(mx2))
      assert(1 / z1 == math.huge, tag .. " 1/min(+0,-0)=" .. tostring(1 / z1))
      assert(1 / z2 == -math.huge, tag .. " 1/min(-0,+0)=" .. tostring(1 / z2))
      assert(1 / z3 == math.huge, tag .. " 1/max(+0,-0)=" .. tostring(1 / z3))
      assert(1 / z4 == -math.huge, tag .. " 1/max(-0,+0)=" .. tostring(1 / z4))
    end
    -- Tier 0 (interpreter / cold)
    check_minmax_vals("T0",
      math.min(1, nan), math.min(nan, 1),
      math.max(1, nan), math.max(nan, 1),
      math.min(p0, m0), math.min(m0, p0),
      math.max(p0, m0), math.max(m0, p0))
    -- Tier 1 (MJIT function staying in Tier 1 via BC_FNEW)
    local function t1_minmax(a, b, c, d)
      local _stay = function() return a end
      local r1 = math.min(a, b)
      local r2 = math.min(b, a)
      local r3 = math.max(a, b)
      local r4 = math.max(b, a)
      local z1 = math.min(c, d)
      local z2 = math.min(d, c)
      local z3 = math.max(c, d)
      local z4 = math.max(d, c)
      return r1, r2, r3, r4, z1, z2, z3, z4, _stay
    end
    for i = 1, 150 do
      local r1, r2, r3, r4, z1, z2, z3, z4 = t1_minmax(1, nan, p0, m0)
      check_minmax_vals("T1@" .. i, r1, r2, r3, r4, z1, z2, z3, z4)
    end
    -- Tier 2 (Trace JIT, both dynamic table loads and constant-folded)
    local arr_a = { 1, 1 }
    local arr_b = { nan, nan }
    local arr_p = { p0, p0 }
    local arr_m = { m0, m0 }
    -- Compile T2k via loadstring so StarveJIT's own parser preserves -0.0 constants
    -- even when the outer test file is compiled with PUC-Rio luac5.1.
    local run_t2k = assert(loadstring([[
      return function(check)
        for i = 1, 200 do
          check("T2k@" .. i,
            math.min(1, 0 / 0), math.min(0 / 0, 1),
            math.max(1, 0 / 0), math.max(0 / 0, 1),
            math.min(0.0, -0.0), math.min(-0.0, 0.0),
            math.max(0.0, -0.0), math.max(-0.0, 0.0))
        end
      end
    ]]))()
    for i = 1, 200 do
      local idx = (i % 2) + 1
      local a, b, c, d = arr_a[idx], arr_b[idx], arr_p[idx], arr_m[idx]
      check_minmax_vals("T2dyn@" .. i,
        math.min(a, b), math.min(b, a),
        math.max(a, b), math.max(b, a),
        math.min(c, d), math.min(d, c),
        math.max(c, d), math.max(d, c))
    end
    run_t2k(check_minmax_vals)
  end
end

print("CONFORMANCE_MJIT_WAVES_SOUNDNESS_OK")
