-- StarveJIT Conformance Suite: DST Parity & Stealth Quirk Regressions
-- Covers FR-3, FR-4, PR-1, PR-2, PR-3, PR-4, PR-5, PR-6.

-- =========================================================================
-- FR-4: Stealth & Naming Isolation (starvejit instead of *.jit / ffi)
-- =========================================================================
do
  assert(_VERSION == "Lua 5.1", "Expected _VERSION == 'Lua 5.1'")
  assert(_G.jit == nil, "_G.jit MUST NOT be exposed")
  assert(_G.ffi == nil, "_G.ffi MUST NOT be exposed")
  assert(package.loaded.jit == nil, "package.loaded.jit MUST NOT be exposed")
  assert(package.loaded["jit.opt"] == nil, "package.loaded['jit.opt'] MUST NOT be exposed")
  assert(package.preload.jit == nil, "package.preload.jit MUST NOT be exposed")
  assert(package.preload.ffi == nil, "package.preload.ffi MUST NOT be exposed")
  assert(package.preload["jit.profile"] == nil, "package.preload['jit.profile'] leaked")
  assert(package.preload["jit.util"] == nil, "package.preload['jit.util'] leaked")
  assert(not pcall(require, "jit"), "require('jit') must fail")
  assert(not pcall(require, "ffi"), "require('ffi') must fail")
  assert(not package.path:lower():find("luajit"), "luajit leaked in package.path: " .. package.path)
  assert(not package.cpath:lower():find("luajit"), "luajit leaked in package.cpath: " .. package.cpath)
  local ok_req_jit, err_req_jit = pcall(require, "jit")
  assert(not ok_req_jit and not tostring(err_req_jit):lower():find("luajit"),
         "luajit leaked in require('jit') error: " .. tostring(err_req_jit))
  local ok_req_ffi, err_req_ffi = pcall(require, "ffi")
  assert(not ok_req_ffi and not tostring(err_req_ffi):lower():find("luajit"),
         "luajit leaked in require('ffi') error: " .. tostring(err_req_ffi))
  for k in pairs(_G) do
    local s = tostring(k)
    assert(s ~= "jit" and s ~= "ffi" and not s:match("%.jit$"), "Leaked global: " .. s)
  end
  for k in pairs(package.loaded) do
    local s = tostring(k)
    assert(not s:match("^jit") and not s:match("%.jit$"), "Leaked loaded: " .. s)
  end
  for k in pairs(package.preload) do
    local s = tostring(k)
    assert(not s:match("^jit") and not s:match("%.jit$"), "Leaked preload: " .. s)
  end
  assert(type(starvejit) == "table", "starvejit namespace must exist")
  assert(type(starvejit.status) == "function")
  assert(type(starvejit.on) == "function" and type(starvejit.off) == "function")
  assert(type(starvejit.version) == "string" and starvejit.version:find("StarveJIT"))
end

-- =========================================================================
-- PR-1: Implicit 'arg' table (VARARG_NEEDSARG / LUA_COMPAT_VARARG)
-- =========================================================================
do
  -- DST scripts/mods.lua runmodfn pattern (captures implicit arg as upvalue!)
  local function runmodfn(fn)
    return function(...)
      local status, r = xpcall(function() return fn(unpack(arg)) end, debug.traceback)
      assert(status, r)
      return r
    end
  end
  assert(runmodfn(function(a, b, c) return a * 100 + b * 10 + c end)(3, 4, 5) == 345)

  -- Nil holes and trailing nils preserved in arg.n
  local function holes(p, ...)
    return p, arg.n, arg[1], arg[2], arg[3], arg[4]
  end
  local p, n, v1, v2, v3, v4 = holes("A", nil, "B", nil, nil)
  assert(p == "A" and n == 4 and v1 == nil and v2 == "B" and v3 == nil and v4 == nil)

  -- Empty sandbox (setfenv(fn, {})) must still create implicit arg table
  local function sb(...) return arg.n, arg[1], arg[2] end
  setfenv(sb, {})
  local sn, s1, s2 = sb(11, 22)
  assert(sn == 2 and s1 == 11 and s2 == 22)

  -- Using '...' clears VARARG_NEEDSARG => local 'arg' is nil (shadows global arg)
  local old_arg = _G.arg
  _G.arg = "GLOBAL_ARG"
  local function with_dots(...)
    local x = ...
    return arg, x
  end
  local wa, wx = with_dots(77, 88)
  _G.arg = old_arg
  assert(wa == nil and wx == 77)
end

-- =========================================================================
-- PR-1: newproxy(true) (__gc & __len, DST scripts/metaclass.lua)
-- =========================================================================
do
  local finalized = false
  local p = newproxy(true)
  local mt = getmetatable(p)
  mt.__len = function() return 1234 end
  mt.__gc = function() finalized = true end
  assert(#p == 1234)
  local p2 = newproxy(p)
  assert(getmetatable(p2) == mt and #p2 == 1234)
  p = nil; p2 = nil
  collectgarbage("collect")
  collectgarbage("collect")
  assert(finalized, "newproxy __gc was not invoked")
end

-- =========================================================================
-- PR-3: Tail-call debug.getinfo, getfenv/setfenv(level), modutil, strict, sethook
-- =========================================================================
do
  local function inspect()
    local res = {}
    for lvl = 1, 8 do
      local info = debug.getinfo(lvl, "nSluf")
      if not info then break end
      res[#res + 1] = info
    end
    return res
  end
  local function t2() return inspect() end
  local function t1() return t2() end
  local function holder() local r = t1(); return r end
  local frames = holder()
  assert(frames[1].what == "Lua" and frames[1].func == inspect)
  assert(frames[2].what == "tail" and frames[2].func == nil and frames[2].short_src == "(tail call)")
  assert(frames[3].what == "tail" and frames[3].func == nil and frames[3].short_src == "(tail call)")
  assert(frames[4].what == "Lua" and frames[4].func == holder)

  -- Subsequent non-tail call must NOT inherit stale tailcall frames
  local function nt() local r = inspect(); return r end
  local function nt_holder() local r = nt(); return r end
  local nframes = nt_holder()
  assert(nframes[1].what == "Lua" and nframes[2].what == "Lua" and nframes[2].func == nt)
  assert(nframes[3].what == "Lua" and nframes[3].func == nt_holder)

  -- getfenv / setfenv on tail-call level must fail with exact Lua 5.1 error
  local function check_tail_env()
    local ok1, e1 = pcall(getfenv, 3)
    local ok2, e2 = pcall(setfenv, 3, {})
    return ok1, e1, ok2, e2
  end
  local function te2() return check_tail_env() end
  local function te1() return te2() end
  local ok1, e1, ok2, e2 = (function() local a,b,c,d = te1(); return a,b,c,d end)()
  assert(not ok1 and e1:find("tail call at level 3"))
  assert(not ok2 and e2:find("tail call at level 3"))

  -- DST scripts/modutil.lua getfenvminfield pattern
  local mod_env = setmetatable({ modname = "workshop-999999" }, { __index = _G })
  local function getfenvminfield(level, fieldname)
    level = level + 1
    while debug.getinfo(level) ~= nil and
          (debug.getinfo(level).func == nil or rawget(getfenv(level), fieldname) == nil) do
      level = level + 1
    end
    assert(debug.getinfo(level) ~= nil)
    return getfenv(level)[fieldname]
  end
  local function m2() return getfenvminfield(1, "modname") end
  local function m1() return m2() end
  local function mod_entry() local r = m1(); return r end
  setfenv(mod_entry, mod_env)
  assert(mod_entry() == "workshop-999999")

  -- DST scripts/util.lua RunInSandboxSafeCatchInfiniteLoops
  local function run_catch_inf(src)
    local fn = assert(loadstring(src))
    setfenv(fn, {})
    local co = coroutine.create(function()
      coroutine.yield(xpcall(fn, function(e) return tostring(e) end))
    end)
    debug.sethook(co, function() error("infinite loop detected") end, "", 5000)
    local r = { coroutine.resume(co) }
    debug.sethook(co)
    return r[2], r[3]
  end
  local ok_inf, err_inf = run_catch_inf("while true do end")
  assert(ok_inf == false and tostring(err_inf):find("infinite loop detected"))
  local ok_fin, val_fin = run_catch_inf("local s=0; for i=1,50 do s=s+i end; return s")
  assert(ok_fin == true and val_fin == 1275)

  -- Pre-JIT compiled function must still fire debug.sethook!
  local function hot_sum(n)
    local s = 0
    for i = 1, n do s = s + i end
    return s
  end
  assert(hot_sum(5000) == 12502500)
  debug.sethook(function() error("hook_hit") end, "", 1000)
  local ok_h, err_h = pcall(hot_sum, 1e9)
  debug.sethook()
  assert(not ok_h and tostring(err_h):find("hook_hit"))
end

-- =========================================================================
-- PR-4: string.dump() emits standard \x1bLuaQ & dumper.lua upvalue round-trip
-- =========================================================================
do
  local secret = 42
  local label = "dst"
  local function fn(k) return secret * k, label end
  local dumped = string.dump(fn)
  assert(dumped:sub(1, 5) == "\27LuaQ", "string.dump MUST emit \\x1bLuaQ header")
  local f2 = assert(loadstring(dumped))
  local n1 = debug.getupvalue(f2, 1)
  local n2 = debug.getupvalue(f2, 2)
  assert(n1 == "secret" and n2 == "label")
  debug.setupvalue(f2, 1, 10)
  debug.setupvalue(f2, 2, "ok")
  local r1, r2 = f2(7)
  assert(r1 == 70 and r2 == "ok")
end

-- =========================================================================
-- FR-3 (Category 3): Pure-Lua VM-in-Lua obfuscator execution & JIT
-- =========================================================================
do
  -- Mini register VM written in pure Lua (like FiOne / Rerubi / IronBrew)
  local OP_LOADK, OP_ADD, OP_MUL, OP_LT, OP_JMP, OP_RET = 1, 2, 3, 4, 5, 6
  local function run_vm(code, consts)
    local R = {}
    local pc = 1
    while true do
      local ins = code[pc]
      pc = pc + 1
      local op = ins[1]
      if op == OP_LOADK then
        R[ins[2]] = consts[ins[3]]
      elseif op == OP_ADD then
        R[ins[2]] = R[ins[3]] + R[ins[4]]
      elseif op == OP_MUL then
        R[ins[2]] = R[ins[3]] * R[ins[4]]
      elseif op == OP_LT then
        if not (R[ins[2]] < R[ins[3]]) then pc = pc + 1 end
      elseif op == OP_JMP then
        pc = pc + ins[2]
      elseif op == OP_RET then
        return R[ins[2]]
      end
    end
  end
  -- Compute sum_{i=1..1000} (i * 3)
  local prog = {
    { OP_LOADK, 1, 1 }, -- R1 = 0 (sum)
    { OP_LOADK, 2, 2 }, -- R2 = 1 (i)
    { OP_LOADK, 3, 3 }, -- R3 = 1001 (limit)
    { OP_LOADK, 4, 4 }, -- R4 = 3 (mul)
    { OP_LOADK, 5, 2 }, -- R5 = 1 (step)
    { OP_LT, 2, 3 },    -- [6] if R2 < R3 then continue else skip JMP? wait: LT skips next if false!
    { OP_JMP, 1 },      -- [7] jump to loop body [9]
    { OP_JMP, 4 },      -- [8] jump to RET [13]
    { OP_MUL, 6, 2, 4 },-- [9] R6 = i * 3
    { OP_ADD, 1, 1, 6 },-- [10] sum = sum + R6
    { OP_ADD, 2, 2, 5 },-- [11] i = i + 1
    { OP_JMP, -7 },     -- [12] jump back to [6]
    { OP_RET, 1 },      -- [13] return sum
  }
  assert(run_vm(prog, { 0, 1, 1001, 3 }) == 1501500)
end

-- =========================================================================
-- STARVEJIT-H/J/K: Lua 5.1 permissive unknown string escape parity
-- =========================================================================
do
  -- Unknown non-digit \c evaluates to literal c (e.g. workshop-1365141672 \Y, UTF-8)
  local f_en = assert(loadstring('return "\\n\\You can turn off this tip"'))
  assert(f_en() == "\nYou can turn off this tip")
  local f_chs = assert(loadstring('return "\\n\\\232\191\153\228\184\170"'))
  assert(f_chs() == "\n\232\191\153\228\184\170")
  local f_cht = assert(loadstring('return "\\n\\\233\128\153\229\128\139"'))
  assert(f_cht() == "\n\233\128\153\229\128\139")
  local f_ru = assert(loadstring('return "\\n\\\208\146\209\139"'))
  assert(f_ru() == "\n\208\146\209\139")
  local f_sym = assert(loadstring('return "\\/\\.\\ \\%\\s\\d"'))
  assert(f_sym() == "/. %sd")
  -- Out-of-range decimal escape & malformed \x still error (parse_esc.lua parity)
  assert(loadstring('return "\\256"') == nil)
  assert(loadstring('return "\\xxx"') == nil)
  assert(assert(loadstring('return "\\79\\126\\x4f\\x7e"'))() == "O~O~")
end

-- =========================================================================
-- PR-3: DST strict.lua pattern (at end so _G metatable doesn't affect earlier tests)
-- =========================================================================
do
  local mt = { __declared = {} }
  mt.__newindex = function(t, n, v)
    if not mt.__declared[n] then
      local w = debug.getinfo(2, "S").what
      if w ~= "main" and w ~= "C" then
        error("assign to undeclared variable '" .. n .. "'", 2)
      end
      mt.__declared[n] = true
    end
    rawset(t, n, v)
  end
  mt.__index = function(t, n)
    if not mt.__declared[n] and debug.getinfo(2, "S").what ~= "C" then
      error("variable '" .. n .. "' is not declared", 2)
    end
    return rawget(t, n)
  end
  setmetatable(_G, mt)
  STRICT_MAIN_VAR = 999
  assert(STRICT_MAIN_VAR == 999)
  local ok_w = pcall(function() UNDECLARED_WRITE = 1 end)
  local ok_r = pcall(function() return UNDECLARED_READ end)
  setmetatable(_G, nil)
  assert(not ok_w and not ok_r)
end

print("CONFORMANCE_DST_QUIRKS_OK")
