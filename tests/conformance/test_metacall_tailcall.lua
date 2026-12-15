-- Regression tests for STARVEJIT-4B (lj_record_stop / canonicalize_slots baseslot==0)
-- and STARVEJIT-4A (lj_BC_GGET shifted L->base -> KBASE = g->tmptv2 / bad ptr).
-- Root cause: recff_metacall_cp() called lj_record_tailcall() which took StarveJIT's
-- BC_CALLT !isluafunc(fn) frame-preserving branch, pushing a phantom frame (+1 framedepth,
-- +2 baseslot) even though vm_call_tail replaces the fast-function frame in-place.

-- 1. STARVEJIT-4B exact reproducer: BC_FUNCF root -> cbase=2 caller -> tostring(obj)
--    with fast/C __tostring -> return to outer -> BC_RET0 -> lj_record_stop(LJ_TRLINK_RETURN).
do
  local function test_4b(mm, exp_first)
    local obj = setmetatable({ tag = "k1" }, { __tostring = mm })
    local got
    local function inner(a, b)
      got = tostring(b)
      return
    end
    local function outer(a, b)
      inner(a, b)
      return
    end
    -- Unrolled calls force BC_FUNCF root trace on outer (exact Win64 Tier-2 trigger)
    local src = {}
    for i = 1, 200 do src[i] = "outer(1, obj)" end
    local run = assert(loadstring("local outer, obj = ...;\n" .. table.concat(src, "\n")))
    run(outer, obj)
    assert(got == exp_first, "4B unrolled mismatch: got=" .. tostring(got))

    -- Also loop-root variant (previously crashed in snapshot_slots / JIT mcode)
    for i = 1, 200 do
      outer(i, obj)
      assert(got == exp_first, "4B loop mismatch at " .. i)
    end
  end

  test_4b(type, "table")
  test_4b(next, "tag")
  test_4b(io.type, nil)
  test_4b(coroutine.running, nil)
  local mt_self = {}
  mt_self.__tostring = getmetatable
  do
    local obj = setmetatable({}, mt_self)
    local got
    local function inner(a, b) got = tostring(b); return end
    local function outer(a, b) inner(a, b); return end
    local src = {}
    for i = 1, 200 do src[i] = "outer(1, obj)" end
    assert(loadstring("local outer, obj = ...;\n" .. table.concat(src, "\n")))(outer, obj)
    assert(got == mt_self)
    for i = 1, 200 do outer(i, obj); assert(got == mt_self) end
  end
  test_4b(function(t) return "lua:" .. t.tag end, "lua:k1")
end

-- 2. STARVEJIT-4A exact reproducer: recff_metacall followed by side-exit into BC_GGET
--    with GCfuncC (fast func `type` and LJLIB_CF `print` whose pc == &g->bc_cfunc_int)
--    or GCudata (`newproxy(true)`) in slot[0].
do
  _G.__SJ_4A_GLOBAL = 4242

  local function test_4a(ff_slot0, mm)
    local obj = setmetatable({ k = 1 }, { __tostring = mm })
    local cfg = { trigger = 0 }
    local _tostr = tostring
    local function mid(ff, b, c, d, c2)
      local s = _tostr(b)
      if c.trigger == 1 then
        return __SJ_4A_GLOBAL
      end
      local m = collectgarbage("count")
      return m, s
    end
    local function top()
      local r = mid(ff_slot0, obj, cfg, 0, cfg)
      return r
    end
    local src = {}
    for i = 1, 140 do src[i] = "top()" end
    src[141] = "cfg.trigger = 1; return top()"
    local go = assert(loadstring("local top, cfg = ...;\n" .. table.concat(src, "\n")))
    local res = go(top, cfg)
    assert(res == 4242, "4A side-exit BC_GGET mismatch: " .. tostring(res))
  end

  test_4a(type, type)
  test_4a(print, type)
  test_4a(type, io.type)
  test_4a(print, io.type)
  test_4a(next, next)
  if newproxy then
    local ud = newproxy(true)
    test_4a(ud, type)
    test_4a(ud, io.type)
  end

  _G.__SJ_4A_GLOBAL = nil
end

-- 3. DST Luna userdata pattern: newproxy(true) userdata with C / fast / Lua __tostring
do
  if newproxy then
    local function test_ud(mm, exp)
      local u = newproxy(true)
      getmetatable(u).__tostring = mm
      local function wrap(a, b)
        local s = tostring(b)
        return s
      end
      local function call_wrap(a, b)
        return wrap(a, b)
      end
      for i = 1, 200 do
        assert(call_wrap(i, u) == exp)
      end
      local src = {}
      for i = 1, 200 do src[i] = "assert(call_wrap(1, u) == exp)" end
      assert(loadstring("local call_wrap, u, exp = ...;\n" .. table.concat(src, "\n")))(call_wrap, u, exp)
    end

    test_ud(type, "userdata")
    test_ud(io.type, nil)
    test_ud(function() return "ud_lua" end, "ud_lua")
  end
end

-- 4. Tail-call to fast function that triggers recff_metacall:
--    `return tostring(obj)`, `return pairs(obj)`, `return ipairs(obj)`, vararg `BC_CALLMT`
do
  local obj_fast = setmetatable({ a = 1 }, { __tostring = type })
  local obj_next = setmetatable({ onlykey = 7 }, { __tostring = next })
  local obj_c    = setmetatable({ a = 1 }, { __tostring = io.type })
  local obj_lua  = setmetatable({ tag = "hi" }, { __tostring = function(t) return "L:" .. t.tag end })
  local obj_call_fast = setmetatable({ a = 1 }, {
    __tostring = setmetatable({}, { __call = type }),
  })
  local obj_call_lua = setmetatable({ tag = "ct" }, {
    __tostring = setmetatable({ p = "C:" }, { __call = function(m, t) return m.p .. t.tag end }),
  })

  local function tc_tostr(x)
    return tostring(x)
  end
  local function tc_tostr_2(a, x)
    return tostring(x)
  end
  local function tc_tostr_varg(...)
    return tostring(...)
  end
  local function tc_pairs(t)
    return pairs(t)
  end
  local function tc_ipairs(t)
    return ipairs(t)
  end

  local arr = { 10, 20, 30 }
  local map = { k = 99 }

  for i = 1, 200 do
    assert(tc_tostr(obj_fast) == "table")
    local nk, nv = tc_tostr(obj_next)
    assert(nk == "onlykey" and nv == 7)
    assert(tc_tostr(obj_c) == nil)
    assert(tc_tostr(obj_lua) == "L:hi")
    assert(tc_tostr(obj_call_fast) == "table")
    assert(tc_tostr(obj_call_lua) == "C:ct")
    assert(tc_tostr_2(i, obj_fast) == "table")
    assert(tc_tostr_2(i, obj_c) == nil)
    assert(tc_tostr_2(i, obj_lua) == "L:hi")
    assert(tc_tostr_varg(obj_fast) == "table")
    assert(tc_tostr_varg(obj_c) == nil)
    assert(tc_tostr_varg(obj_lua) == "L:hi")

    local sum = 0
    for k, v in tc_pairs(map) do
      assert(k == "k")
      sum = sum + v
    end
    assert(sum == 99)

    local isum = 0
    for idx, v in tc_ipairs(arr) do
      isum = isum + idx * v
    end
    assert(isum == 140)
  end

  -- Unrolled BC_FUNCF roots for tail-call tostring
  local src = {}
  for i = 1, 160 do
    src[i] = "assert(tc_tostr(o1) == 'table'); assert(tc_tostr(o2) == nil); assert(tc_tostr(o3) == 'L:hi')"
  end
  assert(loadstring("local tc_tostr, o1, o2, o3 = ...;\n" .. table.concat(src, "\n")))(
    tc_tostr, obj_fast, obj_c, obj_lua)
end

-- 5. Polymorphic tostring() loop mixing C, fast, Lua __tostring, string, and number
do
  local items = {
    setmetatable({}, { __tostring = type }),
    setmetatable({ z = 1 }, { __tostring = next }),
    setmetatable({}, { __tostring = io.type }),
    setmetatable({ v = "s" }, { __tostring = function(t) return t.v end }),
    "plain",
    123,
  }
  local expected = { "table", "z", nil, "s", "plain", "123" }

  local function poly_step(x)
    local s = tostring(x)
    return s
  end
  local function poly_outer(x)
    local r = poly_step(x)
    return r
  end

  for round = 1, 80 do
    for idx = 1, #items do
      local r = poly_outer(items[idx])
      assert(r == expected[idx], "poly mismatch round=" .. round .. " idx=" .. idx .. " got=" .. tostring(r))
    end
  end
end

-- 6. FFI cdata __pairs / __ipairs / __tostring with C/fast metamethods (exercises recff_xpairs)
do
  local ok, ffi = pcall(require, "ffi")
  if ok and ffi then
    ffi.cdef[[ typedef struct sj_mc_box_t { int32_t x; } sj_mc_box_t; ]]
    local Box = ffi.metatype("sj_mc_box_t", {
      __tostring = type,
      __pairs = function(self)
        local done = false
        return function(_, k)
          if not done then done = true; return "x", self.x end
        end, self, nil
      end,
      __ipairs = function(self)
        return function(_, i)
          if i == 0 then return 1, self.x end
        end, self, 0
      end,
    })
    local b = Box(77)
    local function tc_box_str(v) return tostring(v) end
    local function tc_box_pairs(v) return pairs(v) end
    local function tc_box_ipairs(v) return ipairs(v) end
    for i = 1, 200 do
      assert(tc_box_str(b) == "cdata")
      local acc = 0
      for k, v in tc_box_pairs(b) do
        assert(k == "x"); acc = acc + v
      end
      for idx, v in tc_box_ipairs(b) do
        assert(idx == 1); acc = acc + v
      end
      assert(acc == 154)
    end
  end
end

-- 7. Verify BC_CALLT Lua 5.1 parity (C/fast tail-call preserves Lua frame) stays intact
do
  local function direct_tc_type(x) return type(x) end
  local function direct_tc_iotype(x) return io.type(x) end
  local function direct_tc_pcall(f, x) return pcall(f, x) end
  local function inc(x) return x + 1 end
  for i = 1, 200 do
    assert(direct_tc_type(i) == "number")
    assert(direct_tc_iotype(i) == nil)
    local ok, v = direct_tc_pcall(inc, i)
    assert(ok and v == i + 1)
  end
end

-- 8. STARVEJIT-31 / STARVEJIT-5S exact JIT-mcode BC_GGET side-trace reproducer:
--    Loop side-trace enters callee with 10-byte GCstr in slot[0], executes
--    recff_metacall (tostring with fast/C/callable __tostring), then HLOAD + BC_GGET.
--    In v1.2.1 the phantom +2 baseslot shift made getcurrf(J) return slot[0] (IRT_STR)
--    into IR_FLOAD(IRT_STR, IRFL_FUNC_ENV), crashing at [GCstr+0x10]+0x34.
--    Also exercises BC_CALLT + __call (fast/C/Lua metamethods) + HLOAD + BC_GGET.
do
  _G.__SJ_31_5S_GVAL = 42
  local obj_fast = setmetatable({ k = 1 }, { __tostring = type })
  local obj_c = setmetatable({ k = 1 }, { __tostring = io.type })
  local callable_fast = setmetatable({ x = 1 }, { __call = type })
  local callable_c = setmetatable({ x = 1 }, { __call = io.type })
  local callable_lua = setmetatable({ x = 1 }, { __call = function(_, a) return a end })
  local obj_call = setmetatable({ k = 1 }, { __tostring = callable_fast })
  local tab = { sub = { marker = 7 } }
  local s10 = "targettime"

  local function inner_gget(s, u, t1, t2, t3)
    local r = tostring(u)
    local sub = t1.sub
    local g = __SJ_31_5S_GVAL
    return r, sub, g
  end

  local function tc_call(s, c, x)
    return c(x)
  end

  local function outer_tc_gget(s, c, t1, x)
    local r = tc_call(s, c, x)
    local sub = t1.sub
    local g = __SJ_31_5S_GVAL
    return r, sub, g
  end

  local acc = 0
  for i = 1, 200 do
    if i > 100 then
      local r1, sub1, g1 = inner_gget(s10, obj_fast, tab, tab, tab)
      local r2, sub2, g2 = inner_gget(s10, obj_c, tab, tab, tab)
      local r3, sub3, g3 = inner_gget(s10, obj_call, tab, tab, tab)
      local r4, sub4, g4 = outer_tc_gget(s10, callable_fast, tab, s10)
      local r5, sub5, g5 = outer_tc_gget(s10, callable_c, tab, s10)
      local r6, sub6, g6 = outer_tc_gget(s10, callable_lua, tab, s10)
      assert(r1 == "table" and sub1.marker == 7 and g1 == 42)
      assert(r2 == nil and sub2.marker == 7 and g2 == 42)
      assert(r3 == "table" and sub3.marker == 7 and g3 == 42)
      assert(r4 == "table" and sub4.marker == 7 and g4 == 42)
      assert(r5 == nil and sub5.marker == 7 and g5 == 42)
      assert(r6 == s10 and sub6.marker == 7 and g6 == 42)
      acc = acc + g1
    end
  end
  assert(acc == 4200)
  _G.__SJ_31_5S_GVAL = nil
end

print("CONFORMANCE_METACALL_TAILCALL_OK")
