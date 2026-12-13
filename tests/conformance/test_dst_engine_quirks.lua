-- StarveJIT Conformance Suite: Real DST Lua Engine Quirks
-- Exercises strict.lua idioms, DST Class() OOP & metamethods, UpvalueHacker &
-- mod-hooking (setupvalue/setfenv after JIT), DataDumper/json idioms (UTF-8,
-- cyclic tables, -0.0, NaN), coroutine scheduler & debug hooks, and Lua 5.1
-- legacy builtins / namespace hygiene.
-- 100% standard Lua 5.1 syntax (runs under source JIT/interp & .luac JIT/interp).

-- =========================================================================
-- 1. strict.lua Idioms (_G __index/__newindex, debug.getinfo(2,"S").what,
--    JIT loops, tailcalls, pcall, .luac chunks, rawget/rawset)
-- =========================================================================
local function test_strict_idioms()
  local declared = {}
  local saved_mt = getmetatable(_G)
  local mt = {
    __newindex = function(t, n, v)
      if not declared[n] then
        local info = debug.getinfo(2, "S")
        local w = info and info.what or "C"
        if w ~= "main" and w ~= "C" then
          error("assign to undeclared variable '" .. tostring(n) .. "'", 2)
        end
        declared[n] = true
      end
      rawset(t, n, v)
    end,
    __index = function(t, n)
      if not declared[n] then
        local info = debug.getinfo(2, "S")
        local w = info and info.what or "C"
        if w ~= "C" then
          error("variable '" .. tostring(n) .. "' is not declared", 2)
        end
      end
      return rawget(t, n)
    end,
  }

  local ok_suite, err_suite = pcall(function()
    setmetatable(_G, mt)

    -- "main" chunk (source AND .luac dumped chunk) may declare globals
    local chunk_src = "SJ_STRICT_DECL_A = 111; return SJ_STRICT_DECL_A"
    local fn_src = assert(loadstring(chunk_src))
    assert(fn_src() == 111 and declared.SJ_STRICT_DECL_A)

    local fn_bc = assert(loadstring(string.dump(assert(loadstring("SJ_STRICT_DECL_B = 222; return SJ_STRICT_DECL_B")))))
    assert(fn_bc() == 222 and declared.SJ_STRICT_DECL_B)

    -- Lua function writing/reading undeclared global must fail
    local ok_w, ew = pcall(function() SJ_STRICT_BAD_W = 1 end)
    assert(not ok_w and tostring(ew):find("assign to undeclared variable 'SJ_STRICT_BAD_W'", 1, true))
    local ok_r, er = pcall(function() return SJ_STRICT_BAD_R end)
    assert(not ok_r and tostring(er):find("variable 'SJ_STRICT_BAD_R' is not declared", 1, true))

    -- Lua function writing/reading declared global succeeds in hot JIT loop
    local sum = 0
    for i = 1, 200 do
      SJ_STRICT_DECL_A = SJ_STRICT_DECL_A + 1
      sum = sum + SJ_STRICT_DECL_A
    end
    assert(SJ_STRICT_DECL_A == 311 and sum == 200 * (112 + 311) / 2)

    -- Tailcall into a helper reading an undeclared global must still error
    local function read_undecl() return SJ_STRICT_TAIL_R end
    local function via_tail() return read_undecl() end
    local ok_tr = pcall(via_tail)
    assert(not ok_tr)

    -- Direct C frame (pcall -> __index via gettable on _G) or rawget/rawset bypasses strict
    assert(rawget(_G, "SJ_STRICT_NEVER") == nil)
    local raw_acc = 0
    for i = 1, 200 do
      rawset(_G, "SJ_STRICT_RAW_K", i)
      raw_acc = raw_acc + rawget(_G, "SJ_STRICT_RAW_K")
    end
    assert(raw_acc == 200 * 201 / 2)
    rawset(_G, "SJ_STRICT_RAW_K", nil)
    rawset(_G, "SJ_STRICT_DECL_A", nil)
    rawset(_G, "SJ_STRICT_DECL_B", nil)
  end)

  setmetatable(_G, saved_mt)
  assert(ok_suite, err_suite)
end
test_strict_idioms()

-- =========================================================================
-- 2. DST Class() OOP, Props Getters/Setters, Vector3 Metamethods (JIT + interp)
-- =========================================================================
local function test_dst_class_and_vector3()
  -- Authentic DST-style Class(base, _ctor, props) constructor with getters/setters
  local function Class(base, _ctor, props)
    local c = {}
    if type(base) == "function" then
      props = _ctor
      _ctor = base
      base = nil
    elseif type(base) == "table" then
      for i, v in pairs(base) do c[i] = v end
      c._base = base
    end

    local merged_props
    if type(base) == "table" and base._props then
      merged_props = {}
      for k, v in pairs(base._props) do merged_props[k] = v end
    end
    if props then
      merged_props = merged_props or {}
      for k, v in pairs(props) do merged_props[k] = v end
    end
    c._props = merged_props

    if merged_props then
      c.__index = function(t, k)
        local getter = merged_props[k]
        if getter and getter.get then return getter.get(t) end
        return c[k]
      end
      c.__newindex = function(t, k, v)
        local setter = merged_props[k]
        if setter and setter.set then
          setter.set(t, v)
          return
        end
        rawset(t, k, v)
      end
    else
      c.__index = c
    end

    local mt = {}
    mt.__call = function(class_tbl, ...)
      local obj = {}
      setmetatable(obj, c)
      if c._ctor then c._ctor(obj, ...) end
      return obj
    end
    c._ctor = _ctor
    c.is_a = function(self, klass)
      local m = getmetatable(self)
      while m do
        if m == klass then return true end
        m = m._base
      end
      return false
    end
    setmetatable(c, mt)
    return c
  end

  -- 3-level inheritance with props getter/setter closures
  local Entity = Class(function(self, name)
    rawset(self, "_name", name)
    rawset(self, "_hp", 100)
  end, {
    hp = {
      get = function(self) return rawget(self, "_hp") end,
      set = function(self, v) rawset(self, "_hp", v < 0 and 0 or v) end,
    },
  })
  function Entity:Tag() return "E:" .. rawget(self, "_name") end

  local Mob = Class(Entity, function(self, name, dmg)
    Entity._ctor(self, name)
    rawset(self, "_dmg", dmg)
  end, {
    hp = {
      get = function(self) return rawget(self, "_hp") end,
      set = function(self, v) rawset(self, "_hp", v < 0 and 0 or v) end,
    },
    dmg = {
      get = function(self) return rawget(self, "_dmg") end,
      set = function(self, v) rawset(self, "_dmg", v) end,
    },
  })
  function Mob:Attack(target) target.hp = target.hp - self.dmg end

  local Boss = Class(Mob, function(self, name, dmg, mult)
    Mob._ctor(self, name, dmg)
    rawset(self, "_mult", mult)
  end)
  function Boss:Special(target) target.hp = target.hp - self.dmg * rawget(self, "_mult") end

  local hero = Entity("wilson")
  local boss = Boss("deerclops", 15, 2)
  assert(boss:is_a(Boss) and boss:is_a(Mob) and boss:is_a(Entity))
  assert(hero:is_a(Entity) and not hero:is_a(Mob))
  assert(boss:Tag() == "E:deerclops")
  boss:Attack(hero)
  assert(hero.hp == 85)
  boss:Special(hero)
  assert(hero.hp == 55)
  boss:Special(hero)
  boss:Special(hero)
  assert(hero.hp == 0, "props setter clamping failed")

  -- Vector3-style metamethods: __add, __sub, __mul, __div, __unm, __eq, __lt, __le, __tostring
  local Vec3 = Class(function(self, x, y, z)
    self.x = x or 0
    self.y = y or 0
    self.z = z or 0
  end)
  Vec3.__add = function(a, b) return Vec3(a.x + b.x, a.y + b.y, a.z + b.z) end
  Vec3.__sub = function(a, b) return Vec3(a.x - b.x, a.y - b.y, a.z - b.z) end
  Vec3.__mul = function(a, s) return Vec3(a.x * s, a.y * s, a.z * s) end
  Vec3.__div = function(a, s) return Vec3(a.x / s, a.y / s, a.z / s) end
  Vec3.__unm = function(a) return Vec3(-a.x, -a.y, -a.z) end
  Vec3.__eq = function(a, b) return a.x == b.x and a.y == b.y and a.z == b.z end
  Vec3.__lt = function(a, b) return (a.x*a.x + a.y*a.y + a.z*a.z) < (b.x*b.x + b.y*b.y + b.z*b.z) end
  Vec3.__le = function(a, b) return (a.x*a.x + a.y*a.y + a.z*a.z) <= (b.x*b.x + b.y*b.y + b.z*b.z) end
  Vec3.__tostring = function(a) return string.format("(%.1f, %.1f, %.1f)", a.x, a.y, a.z) end

  local acc = Vec3(0, 0, 0)
  local step = Vec3(1, 2, 3)
  for i = 1, 200 do
    acc = acc + step
  end
  assert(acc == Vec3(200, 400, 600))
  assert((acc / 200) == step)
  assert(((step * 4) - (step * 2)) == (step * 2))
  assert((-step) == Vec3(-1, -2, -3))
  assert(step < acc and step <= acc and step <= Vec3(1, 2, 3) and not (acc < step))
  assert(tostring(step) == "(1.0, 2.0, 3.0)")
  -- Lua 5.1 parity: string.format("%s", obj) rejects table even with __tostring;
  -- DST calls string.format("%s", tostring(obj)).
  local ok_fmt, err_fmt = pcall(string.format, "%s", step)
  assert(not ok_fmt and tostring(err_fmt):find("string expected, got table", 1, true))
  assert(string.format("pos=%s", tostring(step)) == "pos=(1.0, 2.0, 3.0)")
end
test_dst_class_and_vector3()

-- =========================================================================
-- 3. DST UpvalueHacker / Mod-Hooking Quirks (setupvalue, setfenv, getlocal)
-- =========================================================================
local function test_upvaluehacker_and_mod_hooking()
  -- Recursive UpvalueHacker finder/setter
  local function find_upvalue(fn, target, seen)
    seen = seen or {}
    if seen[fn] then return nil end
    seen[fn] = true
    local i = 1
    while true do
      local name, val = debug.getupvalue(fn, i)
      if not name then break end
      if name == target then return val, fn, i end
      if type(val) == "function" then
        local found, owner, idx = find_upvalue(val, target, seen)
        if owner then return found, owner, idx end
      end
      i = i + 1
    end
    return nil
  end

  -- 3a. Recursive upvalue lookup + mutation on mutable upvalue AFTER JIT warmup
  do
    local secret_mul = 3
    local function bump_secret(v) secret_mul = v end -- makes secret_mul mutable
    local function inner(x) return x * secret_mul end
    local function outer(x) return inner(x) + 1 end
    local function hot_run(n)
      local s = 0
      for i = 1, n do s = s + outer(i) end
      return s
    end
    assert(hot_run(200) == 3 * (200 * 201 / 2) + 200)
    local old_v, owner, idx = find_upvalue(outer, "secret_mul")
    assert(old_v == 3 and owner == inner and idx == 1)
    assert(debug.setupvalue(owner, idx, 10) == "secret_mul")
    assert(hot_run(200) == 10 * (200 * 201 / 2) + 200)
    bump_secret(3)
    assert(hot_run(10) == 3 * 55 + 10)
  end

  -- 3b. debug.setupvalue on an immutable upvalue (hot-loop caller inlining callee — VM Bug #3 regression)
  do
    local imm = 10
    local function get_imm() return imm end
    local function hot_caller(n)
      local acc = 0
      for i = 1, n do acc = acc + get_imm() end
      return acc
    end
    assert(hot_caller(200) == 2000)
    debug.setupvalue(get_imm, 1, 99)
    assert(hot_caller(200) == 19800, "debug.setupvalue must invalidate constified JIT traces")
  end
  do
    local imm = 10
    local function get_imm() return imm end
    local s1 = 0
    for i = 1, 200 do s1 = s1 + get_imm() end
    assert(s1 == 2000)
    assert(debug.setupvalue(get_imm, 1, 99) == "imm")
    assert(get_imm() == 99)
    local s2 = 0
    for i = 1, 200 do s2 = s2 + get_imm() end
    assert(s2 == 19800)
  end

  -- 3c. setfenv / getfenv on functions, stack levels (0, 1, 2), mod inheritance, AFTER JIT warmup
  do
    local env1 = setmetatable({ MOD_VAL = 7 }, { __index = _G })
    local env2 = setmetatable({ MOD_VAL = 42 }, { __index = _G })
    local function mod_fn() return MOD_VAL + math.floor(1.5) end
    setfenv(mod_fn, env1)
    assert(getfenv(mod_fn) == env1)
    local function run_mod(n)
      local s = 0
      for i = 1, n do s = s + mod_fn() end
      return s
    end
    assert(run_mod(200) == 200 * 8)
    -- Swap environment AFTER JIT compilation of run_mod!
    setfenv(mod_fn, env2)
    assert(getfenv(mod_fn) == env2)
    assert(run_mod(200) == 200 * 43)

    -- Stack-level getfenv(1) / getfenv(2) / setfenv(1, ...)
    local level_env = setmetatable({ TAG = "LVL" }, { __index = _G })
    local function child_check()
      return getfenv(2).TAG, getfenv(0) == _G
    end
    local function parent_check()
      setfenv(1, level_env)
      local a, b = child_check()
      return a, b, TAG
    end
    local a, b, c = parent_check()
    assert(a == "LVL" and b == true and c == "LVL")
  end

  -- 3d. debug.getlocal / debug.setlocal positive, zero, and out-of-range indices
  do
    local function loc_fn(p1, p2)
      local loc = p1 + p2
      local n1, v1 = debug.getlocal(1, 1)
      local n2, v2 = debug.getlocal(1, 2)
      local n3, v3 = debug.getlocal(1, 3)
      assert(n1 == "p1" and v1 == 10 and n2 == "p2" and v2 == 20 and n3 == "loc" and v3 == 30)
      assert(debug.getlocal(1, 0) == nil)
      assert(debug.getlocal(1, 99) == nil)
      assert(debug.setlocal(1, 0, 123) == nil)
      assert(debug.setlocal(1, 99, 123) == nil)
      assert(debug.setlocal(1, 3, 777) == "loc")
      return loc
    end
    assert(loc_fn(10, 20) == 777)
  end
end
test_upvaluehacker_and_mod_hooking()

-- =========================================================================
-- 4. DST DataDumper & json.lua Idioms (UTF-8, escapes, cyclic, sparse, -0.0, NaN)
-- =========================================================================
local function test_dumper_and_json_idioms()
  -- 4a. loadstring("return " .. string.format("%q", s)) with escapes & UTF-8 Chinese strings
  local samples = {
    "登仙",
    "古代松树",
    "饥荒联机版\nline2\t\"quoted\"\\slash",
    "a\rb\nc\td\"e'f\\g",
    "",
  }
  for _, s in ipairs(samples) do
    local quoted = string.format("%q", s)
    local round = assert(loadstring("return " .. quoted))()
    assert(round == s, "string.format %q roundtrip failed for: " .. s)
  end

  -- Byte-escaped strings (including NUL & high bytes) via loadstring
  local bin = "pre\0mid\255post"
  local esc = bin:gsub(".", function(ch) return string.format("\\%03d", string.byte(ch)) end)
  local bin_round = assert(loadstring('return "' .. esc .. '"'))()
  assert(bin_round == bin and #bin_round == #bin)

  -- 4b. Cyclic table traversal with visited set (DataDumper graph serialization pattern)
  local node_a = { name = "古代松树", id = 1 }
  local node_b = { name = "登仙", id = 2, parent = node_a }
  node_a.child = node_b
  node_a.self = node_a
  local visited, count = {}, 0
  local function walk(t)
    if visited[t] then return end
    visited[t] = true
    count = count + 1
    for _, v in pairs(t) do
      if type(v) == "table" then walk(v) end
    end
  end
  walk(node_a)
  assert(count == 2 and visited[node_a] and visited[node_b])

  -- 4c. Mixed sparse/dense table
  local mix = { 10, 20, 30, [1000] = "far", foo = "bar", ["登仙"] = 99 }
  assert(mix[1] == 10 and mix[3] == 30 and mix[1000] == "far" and mix.foo == "bar" and mix["登仙"] == 99)
  assert(table.maxn(mix) == 1000)

  -- 4d. -0.0 key normalization in interpreter & hot JIT loops
  local zt = {}
  local pz = 0.0
  local nz = -pz
  zt[pz] = "zero"
  assert(zt[nz] == "zero")
  for i = 1, 200 do
    local k = (i % 2 == 0) and nz or pz
    zt[k] = i
    assert(zt[0] == i and zt[nz] == i)
  end
  -- Ensure only ONE zero key exists in the table
  local zkeys = 0
  for _ in pairs(zt) do zkeys = zkeys + 1 end
  assert(zkeys == 1, "negative zero created duplicate table key")

  -- 4e. NaN key assignment must raise Lua 5.1 error ("table index is NaN")
  local nan = 0 / 0
  local ok_nan, err_nan = pcall(function()
    local t = {}
    t[nan] = 1
  end)
  assert(not ok_nan and tostring(err_nan):find("table index is NaN", 1, true))
  local t_read = { a = 1 }
  assert(t_read[nan] == nil)
end
test_dumper_and_json_idioms()

-- =========================================================================
-- 5. DST Coroutines & Scheduler Idioms
-- =========================================================================
local function test_coroutines_and_scheduler()
  -- 5a. coroutine.create / resume / yield / wrap / status / running inside pcall
  local co_basic = coroutine.create(function(init)
    assert(coroutine.running() ~= nil)
    local a = coroutine.yield(init + 1)
    local ok_in, v_in = pcall(function(x) return x * 3 end, a)
    assert(ok_in)
    return v_in + 10
  end)
  assert(coroutine.status(co_basic) == "suspended")
  local ok_p1, ok_r1, v1 = pcall(coroutine.resume, co_basic, 5)
  assert(ok_p1 and ok_r1 and v1 == 6 and coroutine.status(co_basic) == "suspended")
  local ok_p2, ok_r2, v2 = pcall(coroutine.resume, co_basic, 7)
  assert(ok_p2 and ok_r2 and v2 == 31 and coroutine.status(co_basic) == "dead")

  local w = coroutine.wrap(function(n)
    for i = 1, n do coroutine.yield(i * i) end
    return "fin"
  end)
  assert(w(3) == 1 and w() == 4 and w() == 9 and w() == "fin")

  -- 5b. Yielding inside pairs() and ipairs() loops
  local list = { 10, 20, 30, 40, 50 }
  local co_ip = coroutine.create(function()
    local s = 0
    for i, v in ipairs(list) do
      s = s + v
      coroutine.yield(i, s)
    end
    return s
  end)
  local last_s = 0
  for expect_i = 1, 5 do
    local ok, idx, cur = coroutine.resume(co_ip)
    assert(ok and idx == expect_i and cur == last_s + list[expect_i])
    last_s = cur
  end
  local ok_end, final_s = coroutine.resume(co_ip)
  assert(ok_end and final_s == 150)

  local map = { a = 1, b = 2, c = 3, d = 4 }
  local co_p = coroutine.create(function()
    local tot = 0
    for k, v in pairs(map) do
      tot = tot + v
      coroutine.yield(k, v)
    end
    return tot
  end)
  local seen_sum = 0
  while coroutine.status(co_p) ~= "dead" do
    local ok, a, b = coroutine.resume(co_p)
    assert(ok)
    if b ~= nil then seen_sum = seen_sum + b else assert(a == 10) end
  end
  assert(seen_sum == 10)

  -- 5c. Yielding with open upvalues shared with external closures
  local get_shared, set_shared
  local co_uv = coroutine.create(function()
    local shared = 100
    get_shared = function() return shared end
    set_shared = function(v) shared = v end
    coroutine.yield(shared)
    shared = shared + 50
    coroutine.yield(shared)
    return shared
  end)
  local ok_u1, u1 = coroutine.resume(co_uv)
  assert(ok_u1 and u1 == 100 and get_shared() == 100)
  set_shared(200)
  local ok_u2, u2 = coroutine.resume(co_uv)
  assert(ok_u2 and u2 == 250 and get_shared() == 250)
  local ok_u3, u3 = coroutine.resume(co_uv)
  assert(ok_u3 and u3 == 250 and get_shared() == 250)

  -- 5d. debug.getinfo(co, level, ...) on suspended coroutine
  local function co_target()
    coroutine.yield("paused")
  end
  local co_dbg = coroutine.create(function()
    co_target()
  end)
  local ok_d1, d1 = coroutine.resume(co_dbg)
  assert(ok_d1 and d1 == "paused")
  local di0 = debug.getinfo(co_dbg, 0, "Snf")
  local di1 = debug.getinfo(co_dbg, 1, "Snfl")
  assert(di0 and di0.what == "C" and di0.func == coroutine.yield)
  assert(di1 and di1.what == "Lua" and di1.func == co_target and di1.currentline > 0)
  assert(debug.getinfo(co_dbg, 99, "S") == nil)

  -- 5e. Per-coroutine debug.sethook(co, ...) scheduler isolation
  local ev_a, ev_b = 0, 0
  local co_a = coroutine.create(function()
    for i = 1, 5 do coroutine.yield(i) end
  end)
  local co_b = coroutine.create(function()
    local function h(x) return x + 1 end
    for i = 1, 5 do coroutine.yield(h(i)) end
  end)
  debug.sethook(co_a, function() ev_a = ev_a + 1 end, "l")
  debug.sethook(co_b, function() ev_b = ev_b + 1 end, "c")
  for i = 1, 5 do
    local oka, va = coroutine.resume(co_a)
    local okb, vb = coroutine.resume(co_b)
    assert(oka and va == i and okb and vb == i + 1)
  end
  assert(ev_a > 0 and ev_b > 0)
  debug.sethook(co_a)
  debug.sethook(co_b)

  -- 5f. GC of suspended coroutine whose closure escapes with live upvalues
  local escaped_reader
  do
    local co_gc = coroutine.create(function()
      local val = 12345
      local tag = "alive_after_co_gc"
      escaped_reader = function(d)
        val = val + d
        return val, tag
      end
      coroutine.yield("suspended_forever")
    end)
    local ok_g, vg = coroutine.resume(co_gc)
    assert(ok_g and vg == "suspended_forever")
    co_gc = nil
  end
  collectgarbage("collect")
  collectgarbage("collect")
  local gv, gt = escaped_reader(5)
  assert(gv == 12350 and gt == "alive_after_co_gc")
end
test_coroutines_and_scheduler()

-- =========================================================================
-- 6. Lua 5.1 Legacy / Undocumented Builtins & Namespace Hygiene
-- =========================================================================
local function test_lua51_legacy_and_hygiene()
  -- 6a. newproxy(true) + newproxy(existing) + __gc finalizer + resurrection + weak tables
  local gc_hits = 0
  local rescued = nil
  do
    local p1 = newproxy(true)
    local mt = getmetatable(p1)
    mt.__len = function() return 77 end
    mt.__tostring = function() return "PROXY" end
    mt.__gc = function(self)
      gc_hits = gc_hits + 1
      if not rescued then rescued = self end
    end
    local p2 = newproxy(p1)
    assert(getmetatable(p2) == mt)
    assert(#p1 == 77 and #p2 == 77 and tostring(p2) == "PROXY")
  end
  collectgarbage("collect")
  collectgarbage("collect")
  assert(gc_hits == 2, "expected both proxies finalized, got " .. gc_hits)
  assert(type(rescued) == "userdata" and #rescued == 77 and tostring(rescued) == "PROXY")
  rescued = nil
  collectgarbage("collect")

  -- Weak tables: "k", "v", "kv"
  local wk = setmetatable({}, { __mode = "k" })
  local wv = setmetatable({}, { __mode = "v" })
  local wkv = setmetatable({}, { __mode = "kv" })
  local anchor_k = {}
  do
    local ephemeral_k, ephemeral_v = {}, {}
    wk[ephemeral_k] = "v1"
    wv["k1"] = ephemeral_v
    wkv[anchor_k] = ephemeral_v
    wkv[ephemeral_k] = "v2"
  end
  collectgarbage("collect")
  collectgarbage("collect")
  assert(next(wk) == nil and next(wv) == nil and next(wkv) == nil)
  assert(type(anchor_k) == "table")

  -- 6b. table.maxn, table.getn, table.foreach, table.foreachi, math.mod, string.gfind, unpack, select
  assert(table.getn({ 1, 2, 3 }) == 3)
  assert(table.maxn({ [1] = "a", [42] = "b" }) == 42)
  assert(table.maxn({}) == 0)

  local fe_sum = 0
  table.foreach({ a = 10, b = 20, c = 30 }, function(_, v) fe_sum = fe_sum + v end)
  assert(fe_sum == 60)
  local fe_early = table.foreach({ a = 1, b = 2 }, function(k, v) if v == 2 then return k end end)
  assert(fe_early == "b")

  local fei_out = {}
  table.foreachi({ "x", "y", "z" }, function(i, v) fei_out[i] = v .. i end)
  assert(table.concat(fei_out, ",") == "x1,y2,z3")

  assert(math.mod == math.fmod and math.mod(10, 3) == 1 and math.mod(-10, 3) == -1)
  assert(string.gfind == string.gmatch)
  local gf = {}
  for w in string.gfind("dst lua 51", "%w+") do gf[#gf + 1] = w end
  assert(table.concat(gf, "-") == "dst-lua-51")

  -- unpack(t, i, j) with nil holes & explicit bounds
  local sparse = { "a", nil, "c", nil, "e" }
  local u1, u2, u3, u4, u5 = unpack(sparse, 1, 5)
  assert(u1 == "a" and u2 == nil and u3 == "c" and u4 == nil and u5 == "e")
  local s2, s3 = unpack(sparse, 2, 3)
  assert(s2 == nil and s3 == "c")

  -- select("#", ...) with trailing nils
  local function count_args(...) return select("#", ...) end
  assert(count_args() == 0)
  assert(count_args(1, nil, nil) == 3)
  assert(count_args(nil, nil, nil, nil) == 4)

  -- 6c. Strict Lua 5.1 namespace hygiene
  assert(rawget(_G, "_ENV") == nil, "_ENV must not exist in Lua 5.1")
  assert(rawget(_G, "rawlen") == nil, "rawlen must not exist in Lua 5.1")
  assert(rawget(_G, "bit32") == nil, "bit32 must not exist in Lua 5.1")
  assert(table.pack == nil, "table.pack must not exist in Lua 5.1")
  assert(table.unpack == nil, "table.unpack must not exist in Lua 5.1")

  -- 6d. `goto` allowed as a Lua 5.1 identifier (local, table field, function name)
  assert(assert(loadstring("local goto = 1; return goto"))() == 1)
  assert(assert(loadstring("local t = { goto = 42 }; return t.goto"))() == 42)
  assert(assert(loadstring("local function goto(x) return x + 1 end; return goto(9)"))() == 10)

  -- 6e. Lua 5.1 permissive unknown string escapes (STARVEJIT-H/J/K)
  assert(assert(loadstring('return "\\n\\You\\\232\191\153\\/\\.\\ \\d"'))() == "\nYou\232\191\153/. d")
  assert(loadstring('return "\\256"') == nil)
end
test_lua51_legacy_and_hygiene()

print("CONFORMANCE_DST_ENGINE_QUIRKS_OK")
