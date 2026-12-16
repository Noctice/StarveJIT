-- Track 6A Conformance & Stress Test:
--   1. Native C + JIT fast-path for table.remove (1-arg pop, 2-arg middle/end,
--      out-of-range, float truncation, numeric strings, NaN/Inf, errors, raw
--      metatable semantics, holes, hash-part fallback, GC safety, XMM/FP
--      preservation across memmove, alias analysis / ALOAD & ALEN freshness,
--      polymorphic discarded-result path, zero inner-loop aborts).
--   2. High-cardinality TNEW(0,0) sites exercising expanded SJTNewFB (8192) &
--      SJProtoTpl pool (>512 templates).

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

local function assert_eq(a, b, msg)
  if a ~= b then
    error(string.format("%s: expected %s, got %s", msg or "mismatch", tostring(b), tostring(a)), 2)
  end
end

-- ============================================================================
-- 1A. Exact Lua 5.1 edge-case parity for table.remove
-- ============================================================================
do
  -- Empty table returns 0 results (select("#", ...) == 0)
  assert_eq(select("#", table.remove({})), 0, "empty 1-arg nres")
  assert_eq(select("#", table.remove({}, nil)), 0, "empty nil nres")
  assert_eq(select("#", table.remove({}, 0)), 0, "empty pos=0 nres")
  assert_eq(select("#", table.remove({}, 1)), 0, "empty pos=1 nres")
  assert_eq(select("#", table.remove({}, -1)), 0, "empty pos=-1 nres")

  -- Out-of-range pos on non-empty table returns 0 results and does NOT mutate t
  do
    local t = { [0] = "z", [-1] = "m", "a", "b", "c" }
    assert_eq(select("#", table.remove(t, 0)), 0, "n3 pos=0 nres")
    assert_eq(select("#", table.remove(t, -1)), 0, "n3 pos=-1 nres")
    assert_eq(select("#", table.remove(t, 4)), 0, "n3 pos=4 nres")
    assert_eq(select("#", table.remove(t, 100)), 0, "n3 pos=100 nres")
    assert_eq(select("#", table.remove(t, 0 / 0)), 0, "n3 pos=NaN nres")
    assert_eq(select("#", table.remove(t, 1 / 0)), 0, "n3 pos=+Inf nres")
    assert_eq(select("#", table.remove(t, -1 / 0)), 0, "n3 pos=-Inf nres")
    assert_eq(select("#", table.remove(t, 1e20)), 0, "n3 pos=1e20 nres")
    assert_eq(t[-1], "m", "t[-1] intact")
    assert_eq(t[0], "z", "t[0] intact")
    assert_eq(t[1], "a", "t[1] intact")
    assert_eq(t[2], "b", "t[2] intact")
    assert_eq(t[3], "c", "t[3] intact")
    assert_eq(#t, 3, "#t intact")
  end

  -- Float truncation (PUC-Rio Lua 5.1 truncates pos via luaL_optint)
  do
    local t = { "a", "b", "c" }
    assert_eq(table.remove(t, 1.9), "a", "float 1.9 truncates to 1")
    assert_eq(t[1], "b", "post-1.9 t[1]")
    assert_eq(t[2], "c", "post-1.9 t[2]")
    assert_eq(t[3], nil, "post-1.9 t[3]")
    assert_eq(#t, 2, "post-1.9 #t")
  end

  -- Numeric string coercion
  do
    local t = { "a", "b", "c" }
    assert_eq(table.remove(t, "2"), "b", "string '2'")
    assert_eq(t[1], "a", "post-str t[1]")
    assert_eq(t[2], "c", "post-str t[2]")
    assert_eq(t[3], nil, "post-str t[3]")
  end

  -- Extra trailing arguments ignored; nil pos defaults to #t
  do
    local t = { "a", "b", "c" }
    assert_eq(table.remove(t, nil, "extra"), "c", "nil pos + extra arg")
    assert_eq(#t, 2, "nil pos #t")
    assert_eq(table.remove(t, 1, "extra"), "a", "pos=1 + extra arg")
    assert_eq(t[1], "b", "pos=1 remaining")
  end

  -- Error messages match PUC-Rio Lua 5.1
  do
    local ok, err = pcall(function() return table.remove(123) end)
    assert(not ok and err:find("bad argument #1 to 'remove'", 1, true), "bad arg1 err: " .. tostring(err))
    ok, err = pcall(function() return table.remove({ 1, 2 }, "abc") end)
    assert(not ok and err:find("bad argument #2 to 'remove'", 1, true), "bad arg2 err: " .. tostring(err))
    ok, err = pcall(function() return table.remove({}, "abc") end)
    assert(not ok and err:find("bad argument #2 to 'remove'", 1, true), "empty bad arg2 err: " .. tostring(err))
    ok, err = pcall(function() return table.remove({}, true) end)
    assert(not ok and err:find("bad argument #2 to 'remove'", 1, true), "empty bool arg2 err: " .. tostring(err))
  end

  -- Raw access semantics: __index and __newindex must NEVER be invoked
  do
    local mm_hits = 0
    local mt = {
      __index = function() mm_hits = mm_hits + 1; return "MM" end,
      __newindex = function() mm_hits = mm_hits + 1 end,
    }
    local m = setmetatable({ "x", "y", "z" }, mt)
    assert_eq(table.remove(m, 1), "x", "raw remove 1")
    assert_eq(rawget(m, 1), "y", "raw m[1]")
    assert_eq(rawget(m, 2), "z", "raw m[2]")
    assert_eq(rawget(m, 3), nil, "raw m[3]")
    assert_eq(table.remove(m), "z", "raw pop")
    assert_eq(rawget(m, 2), nil, "raw m[2] nil")
    assert_eq(mm_hits, 0, "metamethods must never fire")

    -- Holes inside array
    local h = setmetatable({ "x", nil, "z" }, mt)
    assert_eq(#h, 3, "hole #h")
    assert_eq(table.remove(h, 1), "x", "hole remove 1")
    assert_eq(rawget(h, 1), nil, "hole h[1] is nil")
    assert_eq(rawget(h, 2), "z", "hole h[2] is z")
    assert_eq(rawget(h, 3), nil, "hole h[3] is nil")
    assert_eq(mm_hits, 0, "metamethods must never fire on holes")
  end

  -- Hash-part fallback (integer keys stored in hash part, len >= asize)
  do
    local t = {}
    -- Populate high keys first so keys live in hash part
    for i = 20, 1, -1 do t[i] = { id = i } end
    assert_eq(#t, 20, "hash-part #t")
    local r1 = table.remove(t, 1)
    assert_eq(r1.id, 1, "hash-part remove(1)")
    assert_eq(#t, 19, "hash-part #t after remove(1)")
    assert_eq(t[1].id, 2, "hash-part t[1]")
    assert_eq(t[19].id, 20, "hash-part t[19]")
    assert_eq(t[20], nil, "hash-part t[20]")
    local rlast = table.remove(t)
    assert_eq(rlast.id, 20, "hash-part pop")
    assert_eq(#t, 18, "hash-part #t after pop")
    -- Drain with GC active to verify popped element is properly GC-rooted
    for step = 1, 18 do
      collectgarbage("step", 1)
      local v = table.remove(t, 1)
      assert_eq(v.id, step + 1, "hash-part drain step " .. step)
    end
    assert_eq(#t, 0, "hash-part drained")
  end
end

-- ============================================================================
-- 1B. JIT-compiled fast-paths: pop, middle shift, out-of-range, holes,
--     float/string pos, tailcall, pcall, select("#", ...), polymorphic discard
-- ============================================================================
do
  -- Pure-IR 1-arg pop + 2-arg end pop + 2-arg middle shift in hot loops
  local sum_end, sum_mid, sum_pos_end = 0, 0, 0
  local t = {}
  for iter = 1, 400 do
    for i = 1, 16 do t[i] = i end
    -- Middle removal at index 1
    sum_mid = sum_mid + table.remove(t, 1)
    -- Middle removal at index 5 (now holding 6)
    sum_mid = sum_mid + table.remove(t, 5)
    -- Explicit end removal (pos == #t == 14, holding 16)
    sum_pos_end = sum_pos_end + table.remove(t, #t)
    -- 1-arg pop until empty
    while #t > 0 do
      sum_end = sum_end + table.remove(t)
    end
    assert_eq(#t, 0, "empty after drain")
    assert_eq(select("#", table.remove(t)), 0, "JIT empty 1-arg nres")
  end
  assert_eq(sum_mid, 400 * (1 + 6), "JIT middle removal sum")
  assert_eq(sum_pos_end, 400 * 16, "JIT explicit-end removal sum")
  -- Remaining elements summed: 1..16 minus 1, 6, 16 = 136 - 23 = 113
  assert_eq(sum_end, 400 * 113, "JIT 1-arg pop sum")

  -- JIT out-of-range guards (pos < 1, pos > len, float truncation, numeric str)
  do
    local out_cnt = 0
    local float_sum = 0
    local str_sum = 0
    local a = { 10, 20, 30, 40 }
    for i = 1, 300 do
      out_cnt = out_cnt + select("#", table.remove(a, 0))
      out_cnt = out_cnt + select("#", table.remove(a, -i))
      out_cnt = out_cnt + select("#", table.remove(a, 5))
      out_cnt = out_cnt + select("#", table.remove(a, 0 / 0))
      assert_eq(#a, 4, "out-of-range left #a untouched")
    end
    assert_eq(out_cnt, 0, "JIT out-of-range always returns 0 values")

    for i = 1, 200 do
      local b = { 10, 20, 30 }
      float_sum = float_sum + table.remove(b, 1.9)
      str_sum = str_sum + table.remove(b, "2")
      assert_eq(#b, 1, "float+str remaining #b")
      assert_eq(b[1], 20, "float+str remaining b[1]")
    end
    assert_eq(float_sum, 200 * 10, "JIT float pos truncation")
    assert_eq(str_sum, 200 * 30, "JIT string pos coercion")
  end

  -- Discarded return value (results_wanted == 0) on polymorphic element types
  do
    local items = { 1, "str", {}, true, false, function() return 1 end }
    for iter = 1, 300 do
      local list = {}
      for k = 1, #items do list[k] = items[k] end
      -- Discard results for both middle removal and end pop
      table.remove(list, 1)
      table.remove(list, 2)
      table.remove(list)
      table.remove(list, #list)
      assert_eq(#list, 2, "poly discard len")
      assert_eq(list[1], "str", "poly discard list[1]")
      assert_eq(list[2], true, "poly discard list[2]")
    end
  end

  -- Tailcall & pcall wrappers
  do
    local function tc_remove(tbl, p)
      return table.remove(tbl, p)
    end
    local acc = 0
    for iter = 1, 250 do
      local tbl = { 5, 10, 15 }
      acc = acc + tc_remove(tbl, 2)
      local ok, v = pcall(table.remove, tbl)
      assert(ok and v == 15, "pcall table.remove")
      tc_remove(tbl, 1) -- 0 results wanted through tailcall!
      assert_eq(#tbl, 0, "tailcall 0-res drained")
    end
    assert_eq(acc, 250 * 10, "tailcall remove sum")
  end

  -- Hole removal returning nil under JIT
  do
    local nil_cnt = 0
    for iter = 1, 200 do
      local h = { "a", nil, "c" }
      assert_eq(#h, 3, "JIT hole #h")
      local v = table.remove(h, 2)
      if v == nil then nil_cnt = nil_cnt + 1 end
      assert_eq(h[1], "a", "JIT hole h[1]")
      assert_eq(h[2], "c", "JIT hole h[2]")
      assert_eq(h[3], nil, "JIT hole h[3]")
    end
    assert_eq(nil_cnt, 200, "JIT hole returned nil every time")
  end
end

-- ============================================================================
-- 1C. Alias analysis, store-to-load forwarding, ALEN freshness & DSE safety
-- ============================================================================
do
  -- Read t[1], mutate via table.remove(t, 1), read t[1] and #t again in same trace!
  -- If FWD/CSE forwarded stale ALOAD or ALEN across lj_tab_remove_shift, this fails.
  local check_sum = 0
  for iter = 1, 300 do
    local t = { 100, 200, 300, 400 }
    local before1 = t[1]
    local len_before = #t
    local removed = table.remove(t, 1)
    local after1 = t[1]
    local after3 = t[3]
    local len_after = #t
    assert_eq(before1, 100, "before1")
    assert_eq(len_before, 4, "len_before")
    assert_eq(removed, 100, "removed")
    assert_eq(after1, 200, "after1 must NOT be stale 100")
    assert_eq(after3, 400, "after3 must be shifted 400")
    assert_eq(len_after, 3, "len_after must NOT be stale 4")
    -- Also test DSE: write t[2], remove(t, 1) shifts t[2] into t[1], overwrite t[2]
    t[2] = 999
    table.remove(t, 1) -- shifts 999 into t[1]
    t[2] = 888
    assert_eq(t[1], 999, "DSE must NOT drop t[2]=999 before table.remove(t,1)")
    assert_eq(t[2], 888, "post-shift overwrite t[2]")
    assert_eq(#t, 2, "post-shift #t")
    check_sum = check_sum + after1 + t[1]
  end
  assert_eq(check_sum, 300 * (200 + 999), "alias/DSE check sum")

  -- Same check for 1-arg pure-IR pop (ASTORE nil invalidates ALOAD & ALEN)
  for iter = 1, 300 do
    local t = { 11, 22, 33 }
    local l1 = #t
    local v3 = t[3]
    local p = table.remove(t)
    local l2 = #t
    local v3_after = t[3]
    assert_eq(l1, 3, "pop l1")
    assert_eq(v3, 33, "pop v3")
    assert_eq(p, 33, "pop p")
    assert_eq(l2, 2, "pop l2")
    assert_eq(v3_after, nil, "pop v3_after")
  end
end

-- ============================================================================
-- 1D. XMM / FP register preservation across IRCALL_lj_tab_remove_shift (memmove)
-- ============================================================================
do
  local function fp_kernel(n)
    local acc = 0.0
    local t = {}
    for i = 1, n do
      local f1 = i * 1.125 + 0.5
      local f2 = i * 2.25 - 0.25
      local f3 = i * 3.5 + 1.0
      local f4 = i * 0.75 + 2.0
      local f5 = f1 + f2
      local f6 = f3 - f4
      local f7 = f5 * 0.5
      local f8 = f6 * 0.25
      local f9 = f1 + f3
      local f10 = f2 + f4
      local f11 = f7 + f9
      local f12 = f8 + f10

      -- Build 64-element array so memmove exercises AVX/SSE vector copy loops
      for j = 1, 64 do t[j] = j end
      table.remove(t, 1)
      table.remove(t, 17)
      table.remove(t, 33)
      assert_eq(#t, 61, "fp_kernel #t")

      acc = acc + f1 + f2 + f3 + f4 + f5 + f6 + f7 + f8 + f9 + f10 + f11 + f12
    end
    return acc
  end

  local expected = 0.0
  for i = 1, 200 do
    local f1 = i * 1.125 + 0.5
    local f2 = i * 2.25 - 0.25
    local f3 = i * 3.5 + 1.0
    local f4 = i * 0.75 + 2.0
    local f5 = f1 + f2
    local f6 = f3 - f4
    local f7 = f5 * 0.5
    local f8 = f6 * 0.25
    local f9 = f1 + f3
    local f10 = f2 + f4
    local f11 = f7 + f9
    local f12 = f8 + f10
    expected = expected + f1 + f2 + f3 + f4 + f5 + f6 + f7 + f8 + f9 + f10 + f11 + f12
  end
  assert_eq(fp_kernel(200), expected, "FP/XMM registers must be preserved across memmove shift")
end

-- ============================================================================
-- 1E. RemoveByValue hot loop: zero inner-loop aborts under JIT
-- ============================================================================
if jit_on and prof then
  jit.flush()
  prof.start({ sample_us = 0, vm = true })
  local function remove_by_value(list, val)
    for i = 1, #list do
      if list[i] == val then
        table.remove(list, i)
        return true
      end
    end
    return false
  end
  local t = {}
  local hits = 0
  for iter = 1, 1500 do
    for j = 1, 16 do t[j] = j end
    if remove_by_value(t, 1) then hits = hits + 1 end
    if remove_by_value(t, 8) then hits = hits + 1 end
    if remove_by_value(t, 16) then hits = hits + 1 end
    while #t > 0 do table.remove(t) end
  end
  local sum = prof.stop()
  assert_eq(hits, 4500, "RemoveByValue hits")
  for _, a in ipairs(sum.top_aborts or {}) do
    assert(a.reason == "leaving loop in root trace",
           "RemoveByValue + table.remove unexpected abort: " .. tostring(a.reason))
  end
  assert(sum.jit.aborts <= 2,
         "RemoveByValue + table.remove abort storm: got " .. tostring(sum.jit.aborts))
  assert(sum.jit.compiles >= 2, "expected JIT traces compiled")
end

-- ============================================================================
-- 1F. Generational & incremental GC stress with table.remove on young objects
-- ============================================================================
do
  local list = {}
  for round = 1, 300 do
    for i = 1, 20 do
      list[#list + 1] = { tag = round * 100 + i, s = "val_" .. tostring(i) }
    end
    if round % 7 == 0 then collectgarbage("step", 2) end
    -- Remove 10 from front and 10 from back
    for i = 1, 10 do
      local o = table.remove(list, 1)
      assert_eq(o.tag, round * 100 + i, "GC front tag")
      assert_eq(o.s, "val_" .. tostring(i), "GC front str")
    end
    for i = 20, 11, -1 do
      local o = table.remove(list)
      assert_eq(o.tag, round * 100 + i, "GC back tag")
      assert_eq(o.s, "val_" .. tostring(i), "GC back str")
    end
    assert_eq(#list, 0, "GC round drained")
  end
end

print("TRACK6A_VM_OPT_OK")
