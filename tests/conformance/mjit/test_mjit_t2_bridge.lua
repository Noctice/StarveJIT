-- StarveJIT Conformance Suite: Tier-2 <-> Tier-1 Native Call Bridge, Re-entry & Dispatch
-- Sections 18, 23, 25-26, 32, 36, 41-43 (split from test_mjit.lua).

-- 18. V3 Tier-2 -> Tier-1 Native Call Bridge (BC_FNEW / PROTO_NOJIT / Recursive Callees!)
do
  -- 18a. floater._ctor pattern: mutable captured upvalue BC_FNEW called from hot Tier-2 loop
  local function floater_ctor(obj, x)
    local acc = x
    obj.inc = function(d) acc = acc + d; return acc end
    acc = acc + 10
    return acc, acc * 2
  end
  local sum1, sum2 = 0, 0
  for i = 1, 500 do
    local o = {}
    local a, b = floater_ctor(o, i)
    sum1 = sum1 + a + o.inc(3)
    sum2 = sum2 + b
  end
  local e1, e2 = 0, 0
  for i = 1, 500 do
    e1 = e1 + (i + 10) + (i + 13)
    e2 = e2 + (i + 10) * 2
  end
  assert(sum1 == e1 and sum2 == e2)

  -- 18b. Error thrown inside bridged BC_FNEW callee unwinds cleanly through Tier-2 trace!
  local function fnew_maybe_err(x)
    local c = x
    local f = function() c = c + 1; return c end
    if x == 250 then error("BRIDGE_BOOM") end
    c = c + 5
    return f()
  end
  local ok_b, err_b = pcall(function()
    local s = 0
    for i = 1, 400 do
      s = s + fnew_maybe_err(i)
    end
    return s
  end)
  assert(not ok_b and tostring(err_b):find("BRIDGE_BOOM", 1, true))

  -- 18c. Recursive tree traversal called from hot Tier-2 loop!
  local function tree_sum(node)
    local s = node.v
    if node.ch then
      for i = 1, #node.ch do
        s = s + tree_sum(node.ch[i])
      end
    end
    return s
  end
  local function make_tree(d)
    if d == 0 then return { v = 1 } end
    return { v = d, ch = { make_tree(d - 1), make_tree(d - 1) } }
  end
  local root = make_tree(4)
  local expected_one = tree_sum(root)
  local total = 0
  for i = 1, 400 do
    total = total + tree_sum(root)
  end
  assert(total == expected_one * 400)
end

-- 23. Track 17A: Direct Native Tier-2 -> Tier-1 Trampoline (Stack Growth + Vararg + Deep Recursion)
do
  -- Deep recursion with stack growth inside Tier-1 called from Tier-2 loop!
  local function deep_rec(n)
    local a, b, c, d = n, n + 1, n + 2, n + 3
    if n <= 0 then return a + b + c + d end
    return deep_rec(n - 1) + 1
  end
  local sum_rec = 0
  for i = 1, 300 do
    sum_rec = sum_rec + deep_rec(40)
  end
  assert(sum_rec == (0 + 1 + 2 + 3 + 40) * 300)

  -- Vararg bridged function called from Tier-2 loop (must route via vm_pcall safely)
  local function varg_bridge(tag, ...)
    local c = tag
    local f = function() return c end  -- forces BC_FNEW -> bridged!
    local n = select("#", ...)
    local s = f()
    for i = 1, n do s = s + (select(i, ...) or 0) end
    return s
  end
  local vs = 0
  for i = 1, 300 do
    vs = vs + varg_bridge(i, 1, 2, 3)
  end
  assert(vs == (300 * 301) / 2 + 6 * 300)
end

-- 25. Track 18A: Re-entrant Nested Tier-2 <-> Tier-1 Execution (Depth 1..12, pcall, Uncaught Error, Stack Grow, Deferred Flush!)
do
  -- 25a. T2_outer -> T1_mid (BC_FNEW) -> T2_inner (hot loop) -> T1_leaf (BC_FNEW)
  local function leaf_fnew(x, do_err)
    local cap = x
    local f = function() cap = cap + 1; return cap end
    if do_err then error("DEPTH2_BOOM_" .. tostring(x)) end
    return f()
  end

  local function inner_t2_loop(n, err_at)
    local s = 0
    for i = 1, n do
      s = s + leaf_fnew(i, i == err_at)
    end
    return s
  end

  -- Pre-warm inner_t2_loop into Tier-2!
  assert(inner_t2_loop(120, -1) == 120 * 121 / 2 + 120)

  local function mid_t1_bridge(n, err_at, catch_inner)
    local tag = n
    local f = function() return tag end  -- BC_FNEW -> bridged to Tier-1
    if catch_inner then
      local ok, res = pcall(inner_t2_loop, n, err_at)
      if not ok then
        return f() + (tostring(res):find("DEPTH2_BOOM_", 1, true) and 100000 or -1)
      end
      return f() + res
    else
      return f() + inner_t2_loop(n, err_at)
    end
  end

  -- Normal nested T2 -> T1 -> T2 -> T1
  local acc = 0
  for i = 1, 200 do
    acc = acc + mid_t1_bridge(20, -1, false)
  end
  assert(acc == 200 * (20 + (20 * 21 / 2 + 20)))

  -- Error thrown at depth 2 caught by pcall at depth 1 (depth 0 outer T2 trace MUST continue cleanly!)
  local caught_acc = 0
  for i = 1, 150 do
    caught_acc = caught_acc + mid_t1_bridge(20, (i == 100) and 15 or -1, true)
  end
  assert(caught_acc == 149 * (20 + (20 * 21 / 2 + 20)) + (20 + 100000))

  -- Uncaught error thrown at depth 2 unwinds cleanly all the way out of depth 0 outer T2 trace!
  local ok_unc, err_unc = pcall(function()
    local s = 0
    for i = 1, 150 do
      s = s + mid_t1_bridge(20, (i == 120) and 12 or -1, false)
    end
    return s
  end)
  assert(not ok_unc and tostring(err_unc):find("DEPTH2_BOOM_12", 1, true))

  -- Deep mutual recursion exceeding SJ_CCALL_MAX_DEPTH (= 8) safely falls back at depth >= 8!
  local mut_b
  local function mut_a(d)
    local k = d
    local f = function() return k end
    if d <= 0 then return f() end
    return f() + mut_b(d - 1)
  end
  mut_b = function(d)
    local s = 0
    for i = 1, 2 do
      if d > 0 then s = s + mut_a(d - 1) end
    end
    return s + d
  end
  local m_exp = mut_a(10)
  local m_sum = 0
  for i = 1, 120 do
    m_sum = m_sum + mut_a(10)
  end
  assert(m_sum == m_exp * 120)

  -- Stack reallocation inside depth 2 (deep recursion inside inner T2 -> T1)
  local function grow_rec(n)
    local a, b, c, d, e = n, n + 1, n + 2, n + 3, n + 4
    if n <= 0 then return a + b + c + d + e end
    return grow_rec(n - 1) + 1
  end
  local function mid_grow(n)
    local f = function() return 1 end
    return f() + grow_rec(n)
  end
  local g_sum = 0
  for i = 1, 150 do
    g_sum = g_sum + mid_grow((i == 120) and 180 or 10)
  end
  assert(g_sum == 149 * (1 + 10 + 10) + (1 + 10 + 180))

  -- Deferred jit.flush() triggered inside depth 2 must wait until depth == 0 and never crash!
  if jit and jit.flush then
    local function leaf_flush(do_flush)
      local f = function() return 7 end
      if do_flush then jit.flush() end
      return f()
    end
    local function inner_flush(do_flush)
      local s = 0
      for i = 1, 60 do
        s = s + leaf_flush(do_flush and i == 40)
      end
      return s
    end
    inner_flush(false)
    local function mid_flush(do_flush)
      local f = function() return 3 end
      return f() + inner_flush(do_flush)
    end
    local fl_sum = 0
    for i = 1, 120 do
      fl_sum = fl_sum + mid_flush(i == 100)
    end
    assert(fl_sum == 120 * (3 + 60 * 7))
  end
end

-- 26. Track 18A: Recursive BRIDGE_ME BC_JITERL (BehaviourNode:Stop pattern) + STUB_ITERC FF_ipairs_aux Edge Cases
do
  local Node = {}
  Node.__index = Node
  function Node:Stop()
    local cnt = 1
    if self.children then
      for i, child in ipairs(self.children) do
        cnt = cnt + child:Stop()
      end
    end
    return cnt
  end
  local function build_bt(depth, fanout)
    local n = setmetatable({ id = depth }, Node)
    if depth > 0 then
      n.children = {}
      for i = 1, fanout do
        n.children[i] = build_bt(depth - 1, fanout)
      end
    end
    return n
  end
  local bt_root = build_bt(3, 3)  -- 1 + 3 + 9 + 27 = 40 nodes
  -- First warm up Node:Stop's inner ipairs loop directly so BC_JITERL compiles!
  local flat = setmetatable({ children = {} }, Node)
  for i = 1, 80 do flat.children[i] = setmetatable({}, Node) end
  for i = 1, 5 do assert(flat:Stop() == 81) end
  -- Now call recursive bt_root:Stop() from a hot Tier-2 outer loop!
  local stop_sum = 0
  for i = 1, 300 do
    stop_sum = stop_sum + bt_root:Stop()
  end
  assert(stop_sum == 300 * 40)

  -- STUB_ITERC FF_ipairs_aux edge cases (empty, hole, hash-part integer keys, rb == 2, custom iter)
  local function test_iterc_edges()
    local s1 = 0
    for i, v in ipairs({}) do s1 = s1 + i + v end
    assert(s1 == 0)

    local s2 = 0
    for i, v in ipairs({ 10, 20, nil, 40 }) do s2 = s2 + i * 100 + v end
    assert(s2 == 110 + 220)

    -- Hash-part integer keys (hmask != 0) must still iterate properly!
    local ht = { a = 1, b = 2, c = 3 }
    ht[1] = 11; ht[2] = 22; ht[3] = 33
    local s3 = 0
    for i, v in ipairs(ht) do s3 = s3 + i * 100 + v end
    assert(s3 == 111 + 222 + 333)

    -- Single loop variable (rb == 2: `for i in ipairs(t)`)
    local s4 = 0
    for i in ipairs({ "a", "b", "c", "d" }) do s4 = s4 + i end
    assert(s4 == 10)

    -- Custom iterator (non-ipairs) via BC_ITERC
    local function range_it(lim, cur)
      cur = cur + 1
      if cur <= lim then return cur, cur * 10 end
    end
    local s5 = 0
    for k, v in range_it, 5, 0 do s5 = s5 + k + v end
    assert(s5 == 15 + 150)
    return s2 + s3 + s4 + s5
  end
  for i = 1, 60 do
    assert(test_iterc_edges() == 330 + 666 + 10 + 165)
  end
end

-- 32. Track 19A: LUNROLL Inside Called Function Auto-Marks BRIDGE_ME Cleanly!
do
  local function multi_loop_callee(n)
    local s = 0
    for i = 1, n do s = s + i end
    for i = 1, n do s = s + i * 2 end
    return s
  end
  local acc = 0
  for i = 1, 200 do
    acc = acc + multi_loop_callee(15)
  end
  assert(acc == 200 * (120 + 240))
end

-- 36. Track 20A Regression: Tier-2 patches BC_ITERN / down-recursive BC_RET* to BC_JLOOP
--     BEFORE Tier-1.5 compiles the proto -> mjit_compile_proto MUST unwrap BC_JLOOP via
--     mjit_orig_loop_ins() instead of miscompiling BC_ITERN as a no-op BC_LOOP (infinite spin!).
do
  -- 36a. BC_ITERN patched to BC_JLOOP on call #1, then Tier-1.5 compiles proto on call #10,
  --      then jit.flush() unpatches BC_JLOOP back to BC_ITERN and runs in Tier-1.5!
  local big = {}
  for i = 1, 200 do big["comp_" .. i] = i end

  local function find_comp(comps, target)
    local found = nil
    for k, v in pairs(comps) do
      if v == target then
        found = k
        break
      end
    end
    return found
  end

  -- Call 1..3: 200 iterations per call makes Tier-2 compile BC_ITERN -> BC_JLOOP BEFORE
  -- find_comp hits Tier-1.5 hotfunc threshold!
  assert(find_comp(big, 199) == "comp_199")
  assert(find_comp(big, 200) == "comp_200")
  -- Calls 4..30: Tier-1.5 compiles find_comp WHILE pc holds BC_JLOOP(BC_ITERN)!
  for i = 1, 30 do
    assert(find_comp(big, (i % 200) + 1) == "comp_" .. ((i % 200) + 1))
  end
  -- Flush Tier-2 traces so BC_JLOOP unpatches back to BC_ITERN and Tier-1.5 executes
  -- its compiled loop natively (would infinite-loop forever if BC_ITERN was miscompiled!).
  if jit and jit.flush then jit.flush() end
  local small = { a = 10, b = 20, c = 30 }
  for i = 1, 50 do
    assert(find_comp(small, 20) == "b")
    assert(find_comp(small, 999) == nil)
  end

  -- 36b. Down-recursive BC_RET1 patched to BC_JLOOP before Tier-1.5 compiles the proto!
  local function down_rec(n)
    if n <= 0 then return 0 end
    return down_rec(n - 1) + 1
  end
  -- Single deep call triggers Tier-2 down-recursion trace (patches BC_RET1 -> BC_JLOOP)
  -- before down_rec is compiled by Tier-1.5!
  assert(down_rec(150) == 150)
  for i = 1, 40 do
    assert(down_rec(10) == 10)
  end
  if jit and jit.flush then jit.flush() end
  for i = 1, 40 do
    assert(down_rec(12) == 12)
  end
end

-- 41. Track 22A: Pure-x64 Generic FF_C Direct Call, Direct BC_JFUNCF Dispatch,
--     Unified STUB_TNEW_ZERO steady-state empty {} & Polymorphic rec_tnew!
do
  local ok_jit, jmod = pcall(require, "jit")
  if not ok_jit and type(starvejit) == "table" then ok_jit, jmod = true, starvejit end

  -- 41a. Pure-x64 Generic FF_C (bc_cfunc_int): void, 1-ret, multi-ret, MULTRET, error unwind!
  local function test_gen_c(s, list, bad_pat)
    -- nres1 == 1 (void call)
    table.remove(list, 1)
    -- nres1 == 2 (1 result)
    local sub = string.sub(s, 2, 4)
    -- nres1 == 4 (3 results -> 2 actual + 1 nil-fill)
    local a, b, c = string.find(s, "cde")
    -- nres1 == 0 (MULTRET into table constructor via BC_TSETM!)
    local mr = { string.byte(s, 1, 3) }
    -- Error unwind from C function through STUB_CALL (verifies CFA = rsp + 16!)
    if bad_pat then
      return string.find(s, "[unclosed")
    end
    return sub, a, b, c, mr[1], mr[2], mr[3]
  end
  if ok_jit and jmod.off then jmod.off(test_gen_c) end

  for i = 1, 40 do
    local l = { 10, 20, 30 }
    local sub, a, b, c, b1, b2, b3 = test_gen_c("abcdef", l, false)
    assert(#l == 2 and l[1] == 20)
    assert(sub == "bcd" and a == 3 and b == 5 and c == nil)
    assert(b1 == 97 and b2 == 98 and b3 == 99)
  end
  local ok_ce, err_ce = pcall(test_gen_c, "abcdef", { 1, 2 }, true)
  assert(not ok_ce and tostring(err_ce):find("malformed pattern", 1, true))

  -- 41b. Direct BC_JFUNCF dispatch: multi-ret + error unwind + stack growth!
  local function t2_multi(x, bomb)
    if bomb then error("T2_BOOM_22A") end
    return x + 1, x + 2
  end
  for i = 1, 200 do
    local p, q = t2_multi(i, false)
    assert(p == i + 1 and q == i + 2)
  end
  local function t15_call_t2(x, bomb)
    t2_multi(x, false) -- nres1 == 1
    local a, b, c = t2_multi(x, bomb) -- nres1 == 4 (2 results + nil)
    return a, b, c
  end
  if ok_jit and jmod.off then jmod.off(t15_call_t2) end
  for i = 1, 30 do
    local a, b, c = t15_call_t2(i, false)
    assert(a == i + 1 and b == i + 2 and c == nil)
  end
  local ok_t2e, err_t2e = pcall(t15_call_t2, 5, true)
  assert(not ok_t2e and tostring(err_t2e):find("T2_BOOM_22A", 1, true))

  -- 41c. Unified STUB_TNEW_ZERO steady-state empty {} + polymorphic Class(props) presize!
  local function make_empty_t15()
    return {}
  end
  if ok_jit and jmod.off then jmod.off(make_empty_t15) end
  for i = 1, 100 do
    local t = make_empty_t15()
    assert(type(t) == "table" and next(t) == nil)
  end
end

-- 42. Track 23A: Compact HLOAD(IRT_NIL, HREF(tab, str)) Stubs, Register-Preserving
--     lj_vm_next_fast, Loop modset Precision, and IR_TBAR Coalescing / tab-first Order!
do
  -- 42a. HLOAD(IRT_NIL, HREF(tab, str)): bloom miss, saturated bloom collision,
  --      tombstones (val==nil), dynamic string keys, and live GPR/XMM side-exit!
  local sat = {}
  for i = 1, 64 do sat["sat_key_" .. i] = i end  -- saturates all 32 bloom bits!
  sat.tomb_const = 123; sat.tomb_const = nil      -- tombstone with key present, val == nil
  sat.tomb_dyn = 456; sat.tomb_dyn = nil

  local sparse = { a = 1 }
  local empty = {}
  local objs = { empty, sparse, sat }
  local dyn_keys = { "absent_dyn_1", "tomb_dyn", "absent_dyn_2" }

  local function probe_absent(list, dkeys, flip_at)
    local f1, f2, f3, f4, f5, f6 = 1.25, 2.5, 3.75, 4.125, 5.5, 6.25
    local hits = 0
    for iter = 1, 180 do
      if iter == flip_at then
        sat.const_miss = 99
        sat.absent_dyn_2 = 77
      end
      for j = 1, #list do
        local t = list[j]
        local v1 = t.const_miss
        local v2 = t.tomb_const
        local v3 = t[dkeys[(iter % 3) + 1]]
        if v1 then hits = hits + v1 end
        if v2 then hits = hits + v2 end
        if v3 then hits = hits + v3 end
      end
      f1 = f1 + 0.5; f2 = f2 + 0.25; f3 = f3 + 0.125
      f4 = f4 + 0.5; f5 = f5 + 0.25; f6 = f6 + 0.125
    end
    return hits, f1 + f2 + f3 + f4 + f5 + f6
  end

  local h, fsum = probe_absent(objs, dyn_keys, 120)
  -- flip_at = 120: iterations 120..180 (61 iters) see sat.const_miss=99;
  -- dkeys[(iter%3)+1] == "absent_dyn_2" when iter%3 == 2 (iters 122,125,...,179 -> 20 iters)
  assert(h == 61 * 99 + 20 * 77)
  local exp_fsum = (1.25+2.5+3.75+4.125+5.5+6.25) + 180 * (0.5+0.25+0.125)*2
  assert(math.abs(fsum - exp_fsum) < 1e-9)

  -- Clean up sat keys for re-entry
  sat.const_miss = nil; sat.absent_dyn_2 = nil

  -- 42b. Register-preserving lj_vm_next_fast: array, hash, mixed, sparse holes,
  --      empty, 10 live XMM float accumulators, deletion, and invalid-key error!
  local arr_only = { 10, 20, 30, 40, 50 }
  local hash_only = { a = 1, b = 2, c = 3, d = 4, e = 5, f = 6 }
  local mixed = { 100, 200, nil, 400, x = 7, y = 8, z = 9 }
  local sparse_arr = { [1] = 3, [4] = 6, [9] = 12 }
  local mt_empty = {}
  local all_tabs = { arr_only, hash_only, mixed, sparse_arr, mt_empty }

  local function sum_pairs_xmm(tabs)
    local a1, a2, a3, a4, a5, a6, a7, a8 = 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0
    local kcnt = 0
    for r = 1, 150 do
      for ti = 1, #tabs do
        for k, v in pairs(tabs[ti]) do
          kcnt = kcnt + 1
          a1 = a1 + v
          a2 = a2 + v * 0.5
          a3 = a3 + v * 0.25
          a4 = a4 + v * 0.125
          a5 = a5 + 1.0
          a6 = a6 + (type(k) == "number" and k or 0)
          a7 = a7 + v * 2.0
          a8 = a8 + 0.5
        end
      end
    end
    return kcnt, a1, a2, a3, a4, a5, a6, a7, a8
  end

  local kcnt, a1, a2, a3, a4, a5, a6, a7, a8 = sum_pairs_xmm(all_tabs)
  local per_kcnt = 5 + 6 + 6 + 3 + 0
  local per_vsum = (10+20+30+40+50) + (1+2+3+4+5+6) + (100+200+400+7+8+9) + (3+6+12)
  local per_nksum = (1+2+3+4+5) + (1+2+4) + (1+4+9)
  assert(kcnt == 150 * per_kcnt)
  assert(a1 == 150 * per_vsum)
  assert(a2 == 150 * per_vsum * 0.5)
  assert(a3 == 150 * per_vsum * 0.25)
  assert(a4 == 150 * per_vsum * 0.125)
  assert(a5 == 150 * per_kcnt)
  assert(a6 == 150 * per_nksum)
  assert(a7 == 150 * per_vsum * 2.0)
  assert(a8 == 150 * per_kcnt * 0.5)

  -- Invalid key to next() in a hot loop MUST still raise error cleanly!
  local function bad_next_loop(t)
    local last = nil
    for i = 1, 100 do
      local k = (i == 90) and "no_such_key_xyz" or nil
      last = next(t, k)
    end
    return last
  end
  local ok_bn, err_bn = pcall(bad_next_loop, hash_only)
  assert(not ok_bn and tostring(err_bn):find("invalid key", 1, true))

  -- Mid-iteration key deletion under pairs()
  for r = 1, 100 do
    local dt = { a = 1, b = 2, c = 3, d = 4 }
    local s = 0
    for k, v in pairs(dt) do
      s = s + v
      dt[k] = nil
    end
    assert(s == 10 and next(dt) == nil)
  end

  -- 42c. IR_TBAR coalescing + tab->marked-first ordering GC stress
  --      (young white tables + aged black tables + loop-boundary mutations!)
  local function init_20_fields(o, idx)
    o.k1 = { v = idx + 1 }
    o.k2 = "s_" .. idx
    o.k3 = function() return idx end
    o.k4 = idx * 2
    o.k5 = { v = idx + 5 }
    o.k6 = idx * 3
    o.k7 = { v = idx + 7 }
    o.k8 = "t_" .. idx
    o.k9 = idx
    o.k10 = { v = idx + 10 }
    o.k11 = idx + 11; o.k12 = idx + 12; o.k13 = idx + 13; o.k14 = idx + 14
    o.k15 = { v = idx + 15 }
    o.k16 = idx + 16; o.k17 = idx + 17; o.k18 = idx + 18; o.k19 = idx + 19
    o.k20 = { v = idx + 20 }
    return o
  end

  -- Young tables + periodic aging into old generation + GC stress
  local old_pool = {}
  for i = 1, 80 do old_pool[i] = { seed = i } end
  collectgarbage("collect")  -- promote old_pool[*] to old/black generation!

  local retained = {}
  for i = 1, 240 do
    -- Mutate an OLD/BLACK table with 20 mixed fields (tests coalesced TBAR on black table!)
    local ot = old_pool[((i - 1) % #old_pool) + 1]
    init_20_fields(ot, i)
    -- Also initialize a brand-new WHITE table with 20 mixed fields
    local yt = init_20_fields({}, i + 1000)
    if i % 10 == 0 then
      retained[#retained + 1] = yt
      collectgarbage("step", 2)
    end
  end
  collectgarbage("collect")
  collectgarbage("collect")
  -- Verify EVERY retained old and young table survived GC completely intact!
  for idx = 1, #old_pool do
    local ot = old_pool[idx]
    local last_i = 160 + idx  -- last write to slot idx in 1..240
    assert(ot.k1.v == last_i + 1)
    assert(ot.k2 == "s_" .. last_i)
    assert(ot.k3() == last_i)
    assert(ot.k15.v == last_i + 15)
    assert(ot.k20.v == last_i + 20)
  end
  assert(retained[#retained].k1.v == 1241 and retained[#retained].k20.v == 1260)

  -- Loop-boundary TBAR safety: table allocated outside loop, mutated each iter with GC!
  local outer_t = { anchor = true }
  collectgarbage("collect")
  for i = 1, 200 do
    outer_t.cur = { n = i }
    outer_t.str = "loop_" .. i
    if i % 20 == 0 then collectgarbage("step", 3) end
  end
  collectgarbage("collect")
  assert(outer_t.cur.n == 200 and outer_t.str == "loop_200")
end

-- ============================================================================
-- 43. Round 24A: Polymorphic pairs/IFORL/IITERL unrolling, tab_isempty folding,
--     polymorphic property-proxy guard, SJ_TAB_NOMETA_INDEX invalidation, and
--     polymorphic OOP receiver HREF promotion.
-- ============================================================================
do
  -- 43a. Polymorphic closure pairs() inline unrolling (0..16 props + 13-bc body)
  local function make_factory(props)
    local c = {}
    c.__index = function(t, k)
      local p = rawget(t, "_")[k]
      if p ~= nil then return p[1] end
      return getmetatable(t)[k]
    end
    c.__newindex = function(t, k, v)
      local p = rawget(t, "_")[k]
      if p == nil then rawset(t, k, v)
      else local old = p[1]; p[1] = v; p[2](t, v, old) end
    end
    local mt = {}
    mt.__call = function(cls, val)
      local obj = {}
      if props ~= nil then
        obj._ = {}
        for k, v in pairs(props) do
          obj._[k] = { nil, v }
        end
      end
      setmetatable(obj, c)
      obj.base_val = val
      return obj
    end
    setmetatable(c, mt)
    return c
  end
  local prop_hits = 0
  local function on_p(self, v, old) prop_hits = prop_hits + v - (old or 0) end
  local factories = {}
  local prop_counts = { 0, 1, 3, 6, 12, 16 }
  for i = 1, #prop_counts do
    local pr = {}
    for p = 1, prop_counts[i] do pr["p" .. p] = on_p end
    factories[i] = make_factory(pr)
  end
  for r = 1, 120 do
    for i = 1, #factories do
      local o = factories[i](r)
      assert(o.base_val == r)
      if prop_counts[i] >= 1 then
        o.p1 = 5
        assert(o.p1 == 5)
        o.p1 = 7
        assert(o.p1 == 7)
      end
      if prop_counts[i] >= 16 then
        o.p16 = 3
        assert(o.p16 == 3)
      end
    end
  end
  assert(prop_hits == 120 * (5 * 7 + 3))

  -- Wider pairs() loop body (12+ bytecodes, like GoToState SGTagsToEntTags)
  local tag_map = { busy = "B", idle = "I", attack = "A", moving = "M" }
  local function apply_tags(dst, active)
    for k, v in pairs(tag_map) do
      if active[k] then
        dst[v] = (dst[v] or 0) + 1
      else
        dst[v] = (dst[v] or 0)
      end
    end
  end
  local acc = {}
  local act = { busy = true, attack = true }
  for r = 1, 200 do apply_tags(acc, act) end
  assert(acc.B == 200 and acc.A == 200 and acc.I == 0 and acc.M == 0)

  -- 43b. Blacklisted BC_IFORL / BC_IITERL inline unrolling (0..25 elements)
  local function remove_by_val(t, val)
    for i, v in ipairs(t) do
      if v == val then
        table.remove(t, i)
        break
      end
    end
  end
  local function sum_small_for(n)
    local s = 0
    for i = 1, n do s = s + i end
    return s
  end
  -- First warm up small helpers so their inner loops blacklist if leaving early
  for r = 1, 100 do
    local arr = { 10, 20, 30 }
    remove_by_val(arr, 20)
    assert(#arr == 2 and arr[1] == 10 and arr[2] == 30)
  end
  local tot_for = 0
  for r = 1, 200 do
    local n = (r == 195) and 25 or ((r % 4) + 1)
    tot_for = tot_for + sum_small_for(n)
    local arr = { 1, 2, 3, 4 }
    if r == 190 then
      arr = {}
      for j = 1, 25 do arr[j] = j end
      remove_by_val(arr, 24)
      assert(#arr == 24)
    else
      remove_by_val(arr, (r % 5))
      assert(#arr == ((r % 5 == 0) and 4 or 3))
    end
  end
  assert(tot_for > 0)

  -- 43c. sj_tab_proven_nonempty (next(t) == nil / if next(t)) soundness
  local empty_cnt, nonempty_cnt = 0, 0
  local function check_remove_and_next(t, k, do_clear)
    local v = t[k]
    if v then
      if do_clear then t[k] = nil end
      if next(t) == nil then empty_cnt = empty_cnt + 1
      else nonempty_cnt = nonempty_cnt + 1 end
    end
  end
  for r = 1, 200 do
    local t = { a = 1 }
    check_remove_and_next(t, "a", (r % 2 == 0))
  end
  assert(empty_cnt == 100 and nonempty_cnt == 100)

  -- Weak table GC between read and next(t) == nil must NOT fold across GC!
  local wt = setmetatable({}, { __mode = "v" })
  local weak_empties = 0
  for r = 1, 120 do
    wt.k = { x = r }
    local tmp = wt.k
    assert(tmp.x == r)
    tmp = nil
    if r >= 100 then
      collectgarbage("collect")
    end
    if next(wt) == nil then weak_empties = weak_empties + 1 end
  end
  assert(weak_empties == 21)

  -- Table with only key `false`: `if next(t)` is falsy, `next(t) == nil` is false!
  local ft = { [false] = 123 }
  local ft_truthy, ft_isnil = 0, 0
  for r = 1, 120 do
    assert(ft[false] == 123)
    if next(ft) then ft_truthy = ft_truthy + 1 end
    if next(ft) == nil then ft_isnil = ft_isnil + 1 end
  end
  assert(ft_truthy == 0 and ft_isnil == 0)

  -- 43d. Polymorphic property-proxy guard + setfenv soundness
  local F1 = make_factory({ a = on_p })
  local F2 = make_factory({ a = on_p })
  local F3 = make_factory({ a = on_p })
  local custom_rawset_calls = 0
  local custom_env = setmetatable({
    rawget = rawget,
    getmetatable = getmetatable,
    rawset = function(t, k, v)
      custom_rawset_calls = custom_rawset_calls + 1
      return rawset(t, k, v)
    end,
  }, { __index = _G })
  local objs_d = { F1(1), F2(2), F3(3) }
  for r = 1, 150 do
    if r == 100 then
      setfenv(getmetatable(objs_d[2]).__newindex, custom_env)
    end
    for i = 1, 3 do
      objs_d[i]["dyn_" .. r] = r
    end
  end
  assert(custom_rawset_calls == 51)

  -- 43e. SJ_TAB_NOMETA_INDEX + SJ_TAB_IS_MT2 adversarial invalidation
  local function make_oop_cls(nf)
    local c = {}
    c.__index = c
    local mt2 = { __call = function(cls, id)
      local o = { id = id }
      for f = 1, nf do o["f" .. f] = f end
      return setmetatable(o, cls)
    end }
    return setmetatable(c, mt2), mt2
  end
  local C_A, MT2_A = make_oop_cls(3)
  local C_B, MT2_B = make_oop_cls(12)
  local oA = C_A(1)
  local oB = C_B(2)
  -- Warm up absent lookups through obj -> C -> MT2 (sets SJ_TAB_NOMETA_INDEX!)
  local sum_e = 0
  for r = 1, 200 do
    local o = (r % 2 == 0) and oA or oB
    local x = o.ghost
    if x then sum_e = sum_e + x end
  end
  assert(sum_e == 0)
  -- Adversarial #1: reparent C_A via setmetatable(C_A, new_mt2) inside a hot loop
  local sum_e1 = 0
  for r = 1, 200 do
    if r == 120 then
      setmetatable(C_A, { __index = { ghost = 7 } })
    end
    local o = (r % 2 == 0) and oA or oB
    local x = o.ghost
    if x then sum_e1 = sum_e1 + x end
  end
  assert(sum_e1 == 41 * 7)  -- even r in 120..200 => 41 hits!
  -- Adversarial #2: mutate MT2_B.__index directly (must trip sj_mt2_index_epoch!)
  local sum_e2 = 0
  for r = 1, 200 do
    if r == 120 then
      MT2_B.__index = { ghost = 11 }
    end
    local x = oB.ghost
    if x then sum_e2 = sum_e2 + x end
  end
  assert(sum_e2 == 81 * 11)
  -- Adversarial #3: brand-new class after epoch flip still works 100%
  local C_C, MT2_C = make_oop_cls(6)
  local oC = C_C(3)
  local sum_e3 = 0
  for r = 1, 200 do
    if r == 100 then rawset(MT2_C, "__index", { ghost = 5 }) end
    local x = oC.ghost
    if x then sum_e3 = sum_e3 + x end
  end
  assert(sum_e3 == 101 * 5)

  -- 43f. Polymorphic OOP receiver HREF promotion across 16 subclasses with varying hmask
  local PolySubs, poly_objs = {}, {}
  for i = 1, 16 do
    local c = {}
    c.__index = c
    local tag = i
    c.Compute = function(self)
      return self.x + self.y + tag
    end
    PolySubs[i] = c
    local o = { x = i * 2, y = i * 3 }
    for f = 1, (i % 4) * 6 + 1 do o["pad_" .. i .. "_" .. f] = f end
    poly_objs[i] = setmetatable(o, c)
  end
  local poly_sum = 0
  for r = 1, 200 do
    for i = 1, 16 do
      poly_sum = poly_sum + poly_objs[i]:Compute()
    end
  end
  assert(poly_sum == 200 * (16 * 17 / 2) * 6)
end


print("CONFORMANCE_MJIT_T2_BRIDGE_OK")
