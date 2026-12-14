-- StarveJIT Conformance Suite: Encrypted & Obfuscated Mod Quirks
-- Exercises anti-LuaJIT stealth, LJLIB_LUA C-builtin masking, hostile/obfuscated
-- \x1bLuaQ bytecode (32-bit & 64-bit), debugger/VM-protector integrity checks,
-- and JIT edge cases for closures, varargs, upvalues, string.gsub, and GC stress.
-- 100% standard Lua 5.1 syntax so it runs under source JIT=ON, source JIT=OFF,
-- and luac5.1-precompiled .luac round-trip (JIT=ON and JIT=OFF).

-- =========================================================================
-- Helpers: Minimal Lua 5.1 \x1bLuaQ bytecode assembler (32-bit & 64-bit)
-- =========================================================================
local function u32le(v)
  if v < 0 then v = v + 4294967296 end
  local b0 = v % 256
  local b1 = math.floor(v / 256) % 256
  local b2 = math.floor(v / 65536) % 256
  local b3 = math.floor(v / 16777216) % 256
  return string.char(b0, b1, b2, b3)
end

local function u64le(v)
  local lo = v % 4294967296
  local hi = math.floor(v / 4294967296)
  return u32le(lo) .. u32le(hi)
end

-- Encode IEEE-754 little-endian double (handles 0, positive/negative finite numbers)
local function f64le(x)
  if x == 0 then
    return "\0\0\0\0\0\0\0\0"
  end
  local sign = 0
  if x < 0 then sign = 128; x = -x end
  local mant, exp = math.frexp(x)
  -- x = mant * 2^exp with 0.5 <= mant < 1 -> normalized mantissa in [1, 2)
  local e = exp + 1022
  local frac = (mant * 2 - 1) * 4503599627370496 -- 2^52
  local hi20 = math.floor(frac / 4294967296)
  local lo32 = frac - hi20 * 4294967296
  local b0 = lo32 % 256
  local b1 = math.floor(lo32 / 256) % 256
  local b2 = math.floor(lo32 / 65536) % 256
  local b3 = math.floor(lo32 / 16777216) % 256
  local b4 = hi20 % 256
  local b5 = math.floor(hi20 / 256) % 256
  local b6 = (e % 16) * 16 + (math.floor(hi20 / 65536) % 16)
  local b7 = sign + math.floor(e / 16)
  return string.char(b0, b1, b2, b3, b4, b5, b6, b7)
end

local function pack_abc(op, a, b, c)
  a = a or 0; b = b or 0; c = c or 0
  return (op % 64) + (a % 256) * 64 + (c % 512) * 16384 + (b % 512) * 8388608
end

local function pack_abx(op, a, bx)
  return (op % 64) + (a % 256) * 64 + (bx % 262144) * 16384
end

local function pack_asbx(op, a, sbx)
  return pack_abx(op, a, sbx + 131071)
end

local function build_luac51(code, consts, opts)
  opts = opts or {}
  local sizet = opts.sizet or 8
  local nups = opts.nups or 0
  local numparams = opts.numparams or 0
  local is_vararg = opts.is_vararg or 2
  local maxstack = opts.maxstack or 16
  local pack_sizet = (sizet == 4) and u32le or u64le

  local parts = {}
  -- Header: ESC "Lua" 0x51 0x00 endian=1 int=4 size_t ins=4 num=8 integral=0
  parts[#parts + 1] = "\27Lua\81\0\1\4" .. string.char(sizet) .. "\4\8\0"
  -- Stripped source name (size_t == 0)
  parts[#parts + 1] = pack_sizet(0)
  -- linedefined, lastlinedefined
  parts[#parts + 1] = u32le(0) .. u32le(0)
  -- nups, numparams, is_vararg, maxstacksize
  parts[#parts + 1] = string.char(nups, numparams, is_vararg, maxstack)
  -- code vector
  parts[#parts + 1] = u32le(#code)
  for i = 1, #code do
    parts[#parts + 1] = u32le(code[i])
  end
  -- constants
  consts = consts or {}
  parts[#parts + 1] = u32le(#consts)
  for i = 1, #consts do
    local c = consts[i]
    local tc = type(c)
    if tc == "nil" then
      parts[#parts + 1] = "\0"
    elseif tc == "boolean" then
      parts[#parts + 1] = c and "\1\1" or "\1\0"
    elseif tc == "number" then
      parts[#parts + 1] = "\3" .. f64le(c)
    elseif tc == "string" then
      parts[#parts + 1] = "\4" .. pack_sizet(#c + 1) .. c .. "\0"
    end
  end
  -- protos=0, lineinfo=0, locvars=0, upvalues=0
  parts[#parts + 1] = u32le(0) .. u32le(0) .. u32le(0) .. u32le(0)
  return table.concat(parts)
end

-- =========================================================================
-- 1. Anti-LuaJIT / Stealth Detection
-- =========================================================================
do
  assert(_VERSION == "Lua 5.1", "Expected _VERSION == 'Lua 5.1'")
  assert(rawget(_G, "jit") == nil, "rawget(_G, 'jit') must be nil")
  assert(rawget(_G, "ffi") == nil, "rawget(_G, 'ffi') must be nil")
  assert(package.loaded.jit == nil, "package.loaded.jit leaked")
  assert(package.loaded.ffi == nil, "package.loaded.ffi leaked")
  assert(package.loaded["jit.opt"] == nil, "package.loaded['jit.opt'] leaked")
  assert(package.loaded["jit.util"] == nil, "package.loaded['jit.util'] leaked")
  assert(package.loaded["jit.profile"] == nil, "package.loaded['jit.profile'] leaked")
  assert(package.preload.jit == nil, "package.preload.jit leaked")
  assert(package.preload.ffi == nil, "package.preload.ffi leaked")
  assert(package.preload["jit.opt"] == nil, "package.preload['jit.opt'] leaked")
  assert(package.preload["jit.util"] == nil, "package.preload['jit.util'] leaked")
  assert(package.preload["jit.profile"] == nil, "package.preload['jit.profile'] leaked")

  for k in pairs(package.loaded) do
    local s = tostring(k)
    assert(not s:match("^jit") and s ~= "ffi", "Leaked package.loaded key: " .. s)
  end
  for k in pairs(package.preload) do
    local s = tostring(k)
    assert(not s:match("^jit") and s ~= "ffi", "Leaked package.preload key: " .. s)
  end

  assert(not package.path:lower():find("luajit", 1, true), "package.path leaked luajit")
  assert(not package.cpath:lower():find("luajit", 1, true), "package.cpath leaked luajit")
  local ok_j, err_j = pcall(require, "jit")
  assert(not ok_j and not tostring(err_j):lower():find("luajit", 1, true))
  local ok_f, err_f = pcall(require, "ffi")
  assert(not ok_f and not tostring(err_f):lower():find("luajit", 1, true))
  -- Isolated FFI lexer gate: 64-bit LL/ULL and imaginary literals must remain
  -- Lua 5.1 syntax errors outside plugin imports even when LJ_HASFFI=1.
  local fn_ll, err_ll = loadstring("return 1LL")
  assert(fn_ll == nil and type(err_ll) == "string", "1LL literal leaked outside plugin import")
  local fn_ull, err_ull = loadstring("return 1ULL")
  assert(fn_ull == nil and type(err_ull) == "string", "1ULL literal leaked outside plugin import")
  local fn_img, err_img = loadstring("return 1i")
  assert(fn_img == nil and type(err_img) == "string", "1i literal leaked outside plugin import")
end

-- =========================================================================
-- 2. LJLIB_LUA & C-Builtin Masking (what=="C", linedefined==-1, short_src=="[C]")
-- =========================================================================
do
  local builtins = {
    { "pairs", pairs },
    { "ipairs", ipairs },
    { "next", next },
    { "pcall", pcall },
    { "xpcall", xpcall },
    { "select", select },
    { "unpack", unpack },
    { "rawget", rawget },
    { "rawset", rawset },
    { "type", type },
    { "tostring", tostring },
    { "tonumber", tonumber },
    { "loadstring", loadstring },
    { "setfenv", setfenv },
    { "getfenv", getfenv },
    { "string.gsub", string.gsub },
    { "string.find", string.find },
    { "string.len", string.len },
    { "string.sub", string.sub },
    { "string.byte", string.byte },
    { "string.char", string.char },
    { "string.format", string.format },
    { "table.sort", table.sort },
    { "table.insert", table.insert },
    { "table.remove", table.remove },
    { "table.concat", table.concat },
    { "table.foreach", table.foreach },
    { "table.foreachi", table.foreachi },
    { "table.getn", table.getn },
    { "math.deg", math.deg },
    { "math.rad", math.rad },
    { "math.random", math.random },
    { "math.randomseed", math.randomseed },
  }
  for _, item in ipairs(builtins) do
    local name, fn = item[1], item[2]
    local info = debug.getinfo(fn, "SlufL")
    assert(info.what == "C", name .. ": expected what=='C', got " .. tostring(info.what))
    assert(info.source == "=[C]", name .. ": expected source=='=[C]', got " .. tostring(info.source))
    assert(info.short_src == "[C]", name .. ": expected short_src=='[C]', got " .. tostring(info.short_src))
    assert(info.linedefined == -1, name .. ": expected linedefined==-1, got " .. tostring(info.linedefined))
    assert(info.lastlinedefined == -1, name .. ": expected lastlinedefined==-1")
    assert(info.currentline == -1, name .. ": expected currentline==-1")
    assert(info.activelines == nil, name .. ": expected activelines==nil")
    assert(select("#", debug.getupvalue(fn, 1)) == 0, name .. ": getupvalue must return 0 values")
    assert(select("#", debug.setupvalue(fn, 1, nil)) == 0, name .. ": setupvalue must return 0 values")
    assert(not pcall(string.dump, fn), name .. ": string.dump must fail on C builtin")
    assert(not pcall(setfenv, fn, {}), name .. ": setfenv must fail on C builtin")
  end

  -- Active frame introspection inside callbacks invoked by C/LJLIB_LUA builtins
  local seen_frames = {}
  string.gsub("ab", "(.)", function(c)
    local ci = debug.getinfo(2, "Sl")
    seen_frames.gsub = ci.what .. ":" .. ci.short_src .. ":" .. tostring(ci.linedefined)
    return c
  end)
  table.sort({ 2, 1 }, function(a, b)
    local ci = debug.getinfo(2, "Sl")
    seen_frames.sort = ci.what .. ":" .. ci.short_src .. ":" .. tostring(ci.linedefined)
    return a < b
  end)
  table.foreach({ k = 1 }, function()
    local ci = debug.getinfo(2, "Sl")
    seen_frames.foreach = ci.what .. ":" .. ci.short_src .. ":" .. tostring(ci.linedefined)
    local tb = debug.traceback("FE")
    assert(not tb:find("[builtin", 1, true), "traceback leaked [builtin: " .. tb)
  end)
  assert(seen_frames.gsub == "C:[C]:-1")
  assert(seen_frames.sort == "C:[C]:-1")
  assert(seen_frames.foreach == "C:[C]:-1")
end

-- =========================================================================
-- 3. Obfuscated / Hostile \x1bLuaQ Bytecode Quirks
-- =========================================================================
do
  -- 3a. 32-bit (size_t=4) & 64-bit (size_t=8) headers + anti-decompiler OP_JMP spaghetti
  -- Includes dead unreachable code, LOADBOOL C=1 skip, forward/backward jumps,
  -- and non-JMP instruction following OP_LT.
  local code_spaghetti = {
    pack_abx(1, 0, 0),      -- [0] LOADK R0, 10
    pack_abx(1, 1, 1),      -- [1] LOADK R1, 20
    pack_asbx(22, 0, 2),    -- [2] JMP +2 -> [5] (jump over dead block)
    pack_abx(1, 0, 2),      -- [3] DEAD: LOADK R0, 999
    pack_abc(30, 0, 2, 0),  -- [4] DEAD: RETURN R0
    pack_abc(24, 1, 0, 1),  -- [5] LT 1, R0, R1 (10 < 20 is true -> exec [6], non-JMP!)
    pack_abc(2, 2, 1, 1),   -- [6] LOADBOOL R2, true, C=1 (skip [7])
    pack_abc(2, 2, 0, 0),   -- [7] LOADBOOL R2, false
    pack_abc(26, 2, 0, 1),  -- [8] TEST R2, C=1 (true -> exec [9])
    pack_asbx(22, 0, 1),    -- [9] JMP +1 -> [11]
    pack_abx(1, 3, 2),      -- [10] DEAD: LOADK R3, 999
    pack_abc(12, 3, 0, 1),  -- [11] ADD R3, R0, R1 (30)
    pack_abc(30, 2, 3, 0),  -- [12] RETURN R2, R3
  }
  for _, sz in ipairs({ 4, 8 }) do
    local blob = build_luac51(code_spaghetti, { 10, 20, 999 }, { sizet = sz, maxstack = 8 })
    local fn = assert(loadstring(blob), "failed to load size_t=" .. sz .. " obfuscated .luac")
    for iter = 1, 80 do
      local ok, sum = fn()
      assert(ok == true and sum == 30, "size_t=" .. sz .. " spaghetti mismatch")
    end
  end

  -- 3b. Non-canonical FORPREP/FORLOOP (dead code between FORPREP and body)
  local code_noncanon_for = {
    pack_abx(1, 0, 0),      -- [0] R0 = 1 (init)
    pack_abx(1, 1, 1),      -- [1] R1 = 100 (limit)
    pack_abx(1, 2, 0),      -- [2] R2 = 1 (step)
    pack_abx(1, 4, 2),      -- [3] R4 = 0 (acc)
    pack_asbx(32, 0, 2),    -- [4] FORPREP R0 -> [7]
    pack_abx(1, 4, 1),      -- [5] DEAD code between FORPREP and body!
    pack_abc(12, 4, 4, 3),  -- [6] R4 = R4 + R3 (body)
    pack_asbx(31, 0, -2),   -- [7] FORLOOP R0 -> [6]
    pack_abc(30, 4, 2, 0),  -- [8] RETURN R4
  }
  for _, sz in ipairs({ 4, 8 }) do
    local fn = assert(loadstring(build_luac51(code_noncanon_for, { 1, 100, 0 }, { sizet = sz, maxstack = 8 })))
    assert(fn() == 5050, "non-canonical FORLOOP failed for size_t=" .. sz)
  end

  -- 3c. Non-canonical TFORLOOP (JMP over dead code to TFORLOOP + JMP back to body)
  -- Iterates ipairs({10, 20, 30, 40}) via GETGLOBAL "ipairs" + CALL + JMP -> TFORLOOP.
  -- Register layout: R0=table, R1=sum, R2..R4=iter/state/var, R5=k, R6=v.
  local code_noncanon_tfor = {
    pack_abc(10, 0, 4, 0),  -- [0] NEWTABLE R0, array=4
    pack_abx(1, 1, 0),      -- [1] R1 = 10
    pack_abx(1, 2, 1),      -- [2] R2 = 20
    pack_abx(1, 3, 2),      -- [3] R3 = 30
    pack_abx(1, 4, 3),      -- [4] R4 = 40
    pack_abc(34, 0, 4, 1),  -- [5] SETLIST R0, 4, 1
    pack_abx(1, 1, 5),      -- [6] R1 = 0 (sum)
    pack_abx(5, 2, 4),      -- [7] GETGLOBAL R2, "ipairs"
    pack_abc(0, 3, 0, 0),   -- [8] MOVE R3, R0
    pack_abc(28, 2, 2, 4),  -- [9] CALL R2, 1 arg, 3 results -> R2(iter), R3(state), R4(var)
    pack_asbx(22, 0, 2),    -- [10] JMP +2 -> [13] (skip dead [11] & body [12])
    pack_abx(1, 1, 3),      -- [11] DEAD code before TFORLOOP body!
    pack_abc(12, 1, 1, 6),  -- [12] R1 = R1 + R6 (loop body: val is in R6 = R(A+4))
    pack_abc(33, 2, 0, 2),  -- [13] TFORLOOP R2, C=2 -> R5(k), R6(v)
    pack_asbx(22, 0, -3),   -- [14] JMP -3 -> [12] (body)
    pack_abc(30, 1, 2, 0),  -- [15] RETURN R1
  }
  for _, sz in ipairs({ 4, 8 }) do
    local fn = assert(loadstring(build_luac51(
      code_noncanon_tfor, { 10, 20, 30, 40, "ipairs", 0 }, { sizet = sz, maxstack = 10 }
    )))
    for iter = 1, 80 do
      assert(fn() == 100, "non-canonical TFORLOOP failed for size_t=" .. sz)
    end
  end

  -- 3d. Uninitialized locals & uninitialized captured upvalues (luac5.1 elides entry LOADNIL)
  do
    local function dirty_stack(a, b, c, d, e, f) return a + b + c + d + e + f end
    local function uninit_test()
      local u1, u2, u3
      local function reader() return u1, u2, u3 end
      local function writer(v) u2 = v end
      local a, b, c = reader()
      writer(777)
      local d, e, f = reader()
      return a, b, c, d, e, f
    end
    for _, fn in ipairs({ uninit_test, assert(loadstring(string.dump(uninit_test))) }) do
      dirty_stack(11, 22, 33, 44, 55, 66)
      local a, b, c, d, e, f = fn()
      assert(a == nil and b == nil and c == nil and d == nil and e == 777 and f == nil)
    end
  end

  -- 3e. 128 and 160 upvalues in a single function (source + string.dump \x1bLuaQ round-trip)
  for _, nup in ipairs({ 128, 160 }) do
    local lines = {}
    local terms = {}
    for i = 1, nup do
      lines[#lines + 1] = string.format("local u%d = %d", i, i)
      terms[#terms + 1] = "u" .. i
    end
    lines[#lines + 1] = "local function f()"
    lines[#lines + 1] = "  local s = 0"
    lines[#lines + 1] = "  for k = 1, 5 do s = s + " .. table.concat(terms, " + ") .. " end"
    lines[#lines + 1] = "  return s"
    lines[#lines + 1] = "end"
    lines[#lines + 1] = "return f()"
    local chunk = assert(loadstring(table.concat(lines, "\n")))
    local expected = 5 * (nup * (nup + 1) / 2)
    assert(chunk() == expected, "upval count " .. nup .. " failed from source")
    local dumped = assert(string.dump(chunk))
    assert(dumped:sub(1, 5) == "\27LuaQ")
    local reloaded = assert(loadstring(dumped))
    assert(reloaded() == expected, "upval count " .. nup .. " failed after dump round-trip")
  end

  -- 3f. Huge constant pool (>65,536 distinct constants in one function + dump round-trip)
  -- Wrapped in its own function to avoid tripping a known VM bug in lj_snap_replay
  -- (stale TREF_FRAME in J->base[func+1] when .luac T.tmp0 jumps J->maxslot in a
  -- proto whose later child closures capture func+1).
  local function test_huge_const_pool()
    local parts = { "local t = {\n" }
    local N = 70000
    for i = 1, N do
      parts[#parts + 1] = string.format('"c%d",', i)
      if i % 100 == 0 then parts[#parts + 1] = "\n" end
    end
    parts[#parts + 1] = "}\nreturn #t, t[1], t[65536], t[65537], t[70000]\n"
    local chunk = assert(loadstring(table.concat(parts)))
    local dumped = assert(string.dump(chunk))
    assert(dumped:sub(1, 5) == "\27LuaQ")
    for _, fn in ipairs({ chunk, assert(loadstring(dumped)) }) do
      local len, c1, c65k, c65k1, c70k = fn()
      assert(len == N and c1 == "c1" and c65k == "c65536" and c65k1 == "c65537" and c70k == "c70000")
    end
  end
  test_huge_const_pool()

  -- 3g. Nested VARARG_NEEDSARG (arg + arg.n across nested closures, sandboxes, nil holes, '...')
  do
    local function outer(head, ...)
      local function mid(...)
        local function inner()
          return head, arg.n, arg[1], arg[2], arg[3]
        end
        return inner()
      end
      return arg.n, arg[1], arg[2], mid("m1", nil, "m3")
    end
    local on, o1, o2, h, mn, m1, m2, m3 = outer("H", nil, 99)
    assert(on == 2 and o1 == nil and o2 == 99 and h == "H" and mn == 3 and m1 == "m1" and m2 == nil and m3 == "m3")

    -- Capture outer implicit `arg` inside nested closure + empty sandbox
    local function capture_arg(...)
      local a = arg
      return function() return a.n, a[1], a[2], a[3] end
    end
    setfenv(capture_arg, {})
    local reader = capture_arg(10, nil, 30)
    local cn, c1, c2, c3 = reader()
    assert(cn == 3 and c1 == 10 and c2 == nil and c3 == 30)

    -- Round-trip VARARG_NEEDSARG through string.dump -> \x1bLuaQ -> loadstring
    local dumped_va = assert(string.dump(capture_arg))
    assert(dumped_va:sub(1, 5) == "\27LuaQ")
    local reloaded_va = assert(loadstring(dumped_va))
    setfenv(reloaded_va, {})
    local rn, r1, r2, r3 = reloaded_va("x", nil, "z")()
    assert(rn == 3 and r1 == "x" and r2 == nil and r3 == "z")
  end

  -- 3h. string.dump -> \x1bLuaQ -> loadstring round-trips (TSETM nil holes, CALLMT, closures, stripped)
  do
    _G.__sj_em_holes = function() return nil, "B", nil, "D", nil end
    _G.__sj_em_pair = function() return 13, 29 end
    _G.__sj_em_add = function(a, b) return a + b end
    local up_secret = 100
    local function complex_fn(mode)
      if mode == "callmt" then
        return _G.__sj_em_add(_G.__sj_em_pair())
      elseif mode == "tsetm" then
        local t = { "A", _G.__sj_em_holes() }
        return #t, t[1], t[2], t[3], t[4], t[5]
      else
        local cl = function(x) return up_secret + x end
        return cl(23)
      end
    end
    -- Full (unstripped) dump works on both source-compiled and .luac-loaded protos
    do
      local bc = assert(string.dump(complex_fn, false))
      assert(bc:sub(1, 5) == "\27LuaQ")
      local f2 = assert(loadstring(bc))
      debug.setupvalue(f2, 1, 200)
      assert(f2("callmt") == 42)
      local n, a1, a2, a3, a4, a5 = f2("tsetm")
      assert(n == 3 and a1 == "A" and a2 == nil and a3 == "B" and a4 == nil and a5 == "D")
      assert(f2("cl") == 223)
    end
    -- Stripped dump directly on .luac-loaded proto (VM Bug #2 regression)
    do
      local dumped_s = string.dump(complex_fn, true)
      assert(dumped_s:sub(1, 5) == "\27LuaQ")
      local f2s = assert(loadstring(dumped_s))
      debug.setupvalue(f2s, 1, 200)
      assert(f2s("callmt") == 42)
      local n, a1, a2, a3, a4, a5 = f2s("tsetm")
      assert(n == 3 and a1 == "A" and a2 == nil and a3 == "B" and a4 == nil and a5 == "D")
      assert(f2s("cl") == 223)
    end
    -- Stripped dump on source-compiled proto (covers TSETM + CALLMT + closures)
    do
      local src_complex = assert(loadstring([[
        local up_secret = 100
        return function(mode)
          if mode == "callmt" then
            return _G.__sj_em_add(_G.__sj_em_pair())
          elseif mode == "tsetm" then
            local t = { "A", _G.__sj_em_holes() }
            return #t, t[1], t[2], t[3], t[4], t[5]
          else
            local cl = function(x) return up_secret + x end
            return cl(23)
          end
        end
      ]]))()
      local bc_s = assert(string.dump(src_complex, true))
      assert(bc_s:sub(1, 5) == "\27LuaQ")
      local f2 = assert(loadstring(bc_s))
      debug.setupvalue(f2, 1, 200)
      assert(f2("callmt") == 42)
      local n, a1, a2, a3, a4, a5 = f2("tsetm")
      assert(n == 3 and a1 == "A" and a2 == nil and a3 == "B" and a4 == nil and a5 == "D")
      assert(f2("cl") == 223)
    end
    -- Stripped dump directly on .luac-loaded closure with upvalues + CALLMT
    do
      local function strip_cl_fn(flag)
        if flag then return _G.__sj_em_add(_G.__sj_em_pair()) end
        return up_secret + 23
      end
      local bc_s = assert(string.dump(strip_cl_fn, true))
      assert(bc_s:sub(1, 5) == "\27LuaQ")
      local f2 = assert(loadstring(bc_s))
      debug.setupvalue(f2, 1, 200)
      assert(f2(true) == 42 and f2(false) == 223)
    end
    _G.__sj_em_holes = nil
    _G.__sj_em_pair = nil
    _G.__sj_em_add = nil
  end
end

-- =========================================================================
-- 4. Debugger / VM-Protector Integrity Checks
-- =========================================================================
do
  -- 4a. debug.sethook: line, call, return, count, per-thread masks, firing during JIT, clean unhook
  local function hot_work(n)
    local s = 0
    for i = 1, n do s = s + i end
    return s
  end
  -- Warm up JIT trace first
  assert(hot_work(5000) == 12502500)

  -- Line/call/return hook must fire cleanly even on previously JIT-compiled functions
  local ev_counts = { call = 0, ["return"] = 0, line = 0, count = 0 }
  debug.sethook(function(ev)
    ev_counts[ev] = (ev_counts[ev] or 0) + 1
  end, "crl")
  assert(hot_work(10) == 55)
  debug.sethook()
  assert(ev_counts.call >= 1 and ev_counts["return"] >= 1 and ev_counts.line >= 10)
  assert(debug.gethook() == nil)

  -- Count hook must preempt a pre-JIT-compiled infinite/huge loop
  debug.sethook(function() error("preempted_by_hook") end, "", 500)
  local ok_pre, err_pre = pcall(hot_work, 1e9)
  debug.sethook()
  assert(not ok_pre and tostring(err_pre):find("preempted_by_hook", 1, true))
  -- Clean unhooking restores normal execution
  assert(hot_work(5000) == 12502500)

  -- Per-thread concurrent hook masks across two coroutines + main thread
  local co1 = coroutine.create(function()
    local a = 1
    a = a + 2
    coroutine.yield(a)
    return a * 10
  end)
  local co2 = coroutine.create(function()
    local function step(x) return x + 1 end
    local r = step(5)
    coroutine.yield(r)
    return step(r)
  end)
  local m_ev, c1_ev, c2_ev = {}, {}, {}
  debug.sethook(function(ev) m_ev[ev] = (m_ev[ev] or 0) + 1 end, "", 20)
  debug.sethook(co1, function(ev) c1_ev[ev] = (c1_ev[ev] or 0) + 1 end, "l")
  debug.sethook(co2, function(ev) c2_ev[ev] = (c2_ev[ev] or 0) + 1 end, "cr")
  local ok1, v1 = coroutine.resume(co1)
  local ok2, v2 = coroutine.resume(co2)
  assert(ok1 and v1 == 3 and ok2 and v2 == 6)
  assert((c1_ev.line or 0) > 0 and (c1_ev.call or 0) == 0)
  assert((c2_ev.call or 0) > 0 and (c2_ev["return"] or 0) > 0 and (c2_ev.line or 0) == 0)
  local ok1b, v1b = coroutine.resume(co1)
  local ok2b, v2b = coroutine.resume(co2)
  assert(ok1b and v1b == 30 and ok2b and v2b == 7)
  debug.sethook(co1)
  debug.sethook(co2)
  debug.sethook()
  assert(debug.gethook() == nil and debug.gethook(co1) == nil and debug.gethook(co2) == nil)

  -- 4b. debug.getinfo / getlocal / setlocal across Lua & C tailcalls
  local function c_tail_inspect()
    return debug.getinfo(1, "Sn")
  end
  local function lua_tail_to_c()
    return c_tail_inspect()
  end
  local function host_frame()
    local r = lua_tail_to_c()
    return r
  end
  local ci = host_frame()
  assert(ci.what == "Lua" and ci.name == nil)

  local function tail_mutate_target(x)
    local y = x * 2
    local n1, v1 = debug.getlocal(1, 1)
    local n2, v2 = debug.getlocal(1, 2)
    assert(n1 == "x" and v1 == 7 and n2 == "y" and v2 == 14)
    debug.setlocal(1, 2, 100)
    return y, debug.getinfo(2, "S").what
  end
  local function tail_wrapper(x) return tail_mutate_target(x) end
  local function non_tail_caller()
    local a, b = tail_wrapper(7)
    return a, b
  end
  local tv, twhat = non_tail_caller()
  assert(tv == 100 and twhat == "tail")

  -- 4c. pcall / xpcall error handlers & stack preservation
  local outer_local = "intact"
  local handler_saw_boom = false
  local ok_x, res_x = xpcall(function()
    local function boom() error("sentinel_error_42") end
    boom()
  end, function(err)
    local tb = debug.traceback(tostring(err), 2)
    handler_saw_boom = (tb:find("sentinel_error_42", 1, true) ~= nil and tb:find("boom", 1, true) ~= nil)
    return "WRAPPED:" .. tostring(err)
  end)
  assert(not ok_x and handler_saw_boom and res_x:find("WRAPPED:", 1, true) and outer_local == "intact")

  -- Nested xpcall + error inside error handler
  local ok_eieh, msg_eieh = xpcall(function()
    error("first")
  end, function()
    error("handler_exploded")
  end)
  assert(not ok_eieh and msg_eieh == "error in error handling")

  -- 4d. setfenv / getfenv sandboxing
  local sandbox = { answer = 41, add1 = function(x) return x + 1 end }
  local untrusted = assert(loadstring("computed = add1(answer); return computed, _G"))
  setfenv(untrusted, sandbox)
  local sv, sg = untrusted()
  assert(sv == 42 and sg == nil and sandbox.computed == 42 and rawget(_G, "computed") == nil)
  assert(getfenv(untrusted) == sandbox)

  -- 4e. string.format %s / %q parity (reject non-string/non-number even with __tostring)
  local mt_ts = setmetatable({}, { __tostring = function() return "BAD_COERCE" end })
  local ud_ts = newproxy(true)
  getmetatable(ud_ts).__tostring = function() return "BAD_UD" end
  local function fmt_s(v) return string.format("%s", v) end
  local function fmt_q(v) return string.format("%q", v) end
  for i = 1, 100 do
    assert(fmt_s("ok") == "ok" and fmt_q("a\"b") == '"a\\"b"')
  end
  assert(fmt_s(123) == "123" and fmt_q(45) == '"45"')
  for _, bad in ipairs({ { {}, "table" }, { mt_ts, "table" }, { ud_ts, "userdata" }, { true, "boolean" } }) do
    local oks, errs = pcall(fmt_s, bad[1])
    local okq, errq = pcall(fmt_q, bad[1])
    assert(not oks and errs:find("string expected, got " .. bad[2], 1, true))
    assert(not okq and errq:find("string expected, got " .. bad[2], 1, true))
  end

  -- 4f. { f() } BC_TSETM #t parity (including nil holes & JIT side-exits)
  local function ret_var(i)
    if i > 60 then return true, nil, "end" else return "one" end
  end
  for i = 1, 120 do
    local t = { k = i, [2] = "old", ret_var(i) }
    if i > 60 then
      assert(#t == 3 and t[1] == true and t[2] == nil and t[3] == "end")
    else
      assert(#t == 2 and t[1] == "one" and t[2] == "old")
    end
  end

  -- 4g. pairs() order parity (exact PUC-Rio Lua 5.1 key order)
  local pt = { alpha = 1, beta = 2, gamma = 3, delta = 4, [0] = "z", [1] = "o", [3] = "t", [3.5] = "f", [true] = "T", [false] = "F" }
  local porder = {}
  for k, v in pairs(pt) do porder[#porder + 1] = tostring(k) .. "=" .. tostring(v) end
  assert(table.concat(porder, ",") == "0=z,beta=2,1=o,alpha=1,false=F,true=T,3=t,3.5=f,delta=4,gamma=3",
         "pairs() order diverged from Lua 5.1: " .. table.concat(porder, ","))

  -- 4h. math.randomseed >= 2^31 & deterministic Lua 5.1 PRNG parity
  math.randomseed(424242)
  local s42 = string.format("%.15g %.15g %d %d", math.random(), math.random(), math.random(1000), math.random(-25, 25))
  math.randomseed(424242)
  local s42_b = string.format("%.15g %.15g %d %d", math.random(), math.random(), math.random(1000), math.random(-25, 25))
  assert(s42 == s42_b, "PRNG not deterministic on seed 424242")
  if package.config:sub(1, 1) == "/" then
    assert(s42 == "0.204736239372164 0.0469830529983076 438 15", "PRNG mismatch on seed 424242: " .. s42)
  end
  math.randomseed(3000000000)
  local s3b = string.format("%.15g %.15g %d", math.random(), math.random(), math.random(10000))
  math.randomseed(3000000000)
  local s3b_b = string.format("%.15g %.15g %d", math.random(), math.random(), math.random(10000))
  assert(s3b == s3b_b, "PRNG not deterministic on seed 3000000000")
  if package.config:sub(1, 1) == "/" then
    assert(s3b == "0.958399435951561 0.397899843937671 4296", "PRNG mismatch on seed 3000000000: " .. s3b)
  end
  math.randomseed(2147483648)
  local r_2g = math.random()
  math.randomseed(4294967295)
  local r_max = math.random()
  assert(r_2g ~= r_max, "seeds 2^31 and 2^32-1 collapsed")
end

-- =========================================================================
-- 5. JIT Edge Cases: Closures, Varargs, Upvalues, string.gsub, GC Stress
-- =========================================================================
do
  -- 5a. Self-recursive `local function f()` + self-capturing closures in hot JIT loop
  local function fib(n)
    if n < 2 then return n end
    return fib(n - 1) + fib(n - 2)
  end
  local fib_sum = 0
  for i = 1, 120 do
    fib_sum = fib_sum + fib(10)
  end
  assert(fib_sum == 120 * 55)

  local function make_self_rec(scale)
    local function rec(n)
      if n <= 0 then return 0 end
      return scale * n + rec(n - 1)
    end
    return rec
  end
  local rsum = 0
  for i = 1, 100 do
    local f = make_self_rec(i)
    rsum = rsum + f(5) -- 15 * i
  end
  assert(rsum == 15 * (100 * 101 / 2))

  -- 5b. for-loop closures capturing numeric & generic loop vars + inner locals under JIT
  local num_closures = {}
  for i = 1, 200 do
    local inner = i * 3
    num_closures[i] = function(d)
      inner = inner + d
      return i, inner
    end
  end
  for i = 1, 200 do
    local ci, cv = num_closures[i](10)
    assert(ci == i and cv == i * 3 + 10, "numeric for-loop closure corrupted at " .. i)
  end

  local src_tab = {}
  for i = 1, 120 do src_tab["k" .. i] = i * 7 end
  local gen_closures = {}
  for k, v in pairs(src_tab) do
    local extra = v + 1
    gen_closures[#gen_closures + 1] = function() return k, v, extra end
  end
  assert(#gen_closures == 120)
  for _, fn in ipairs(gen_closures) do
    local k, v, extra = fn()
    assert(src_tab[k] == v and extra == v + 1, "generic for-loop closure corrupted")
  end

  -- 5c. debug.setlocal on active frames with open closures (JIT + interp)
  local function setlocal_with_closure(n)
    local acc = 0
    local captured_fns = {}
    for i = 1, n do
      local x = i
      local f = function() return x end
      -- Mutate active local `x` via debug.setlocal while open upvalue points to it
      local idx = 1
      while true do
        local nm = debug.getlocal(1, idx)
        if not nm then break end
        if nm == "x" then
          debug.setlocal(1, idx, i * 100)
          break
        end
        idx = idx + 1
      end
      assert(f() == i * 100, "open closure did not observe debug.setlocal")
      captured_fns[i] = f
      acc = acc + x
    end
    for i = 1, n do
      assert(captured_fns[i]() == i * 100, "closed closure lost debug.setlocal value")
    end
    return acc
  end
  assert(setlocal_with_closure(100) == 100 * (100 * 101 / 2))

  -- 5d. BC_VARG MULTRES with 0..8 varargs and changing counts in hot JIT loops
  local function varg_pack(...)
    local n = select("#", ...)
    local t = { ... }
    return n, t
  end
  local function varg_fwd(prefix, ...)
    local function sink(a, b, c, d, e, f, g, h, i)
      return (a or 0) + (b or 0) + (c or 0) + (d or 0) + (e or 0) + (f or 0) + (g or 0) + (h or 0) + (i or 0)
    end
    return sink(prefix, ...)
  end
  local function varg_tail(...)
    return select("#", ...)
  end
  local varg_calls = {
    function() return varg_pack() end,
    function() return varg_pack(1) end,
    function() return varg_pack(1, 2) end,
    function() return varg_pack(1, nil, 3) end,
    function() return varg_pack(1, 2, 3, 4) end,
    function() return varg_pack(1, 2, nil, 4, 5) end,
    function() return varg_pack(1, 2, 3, 4, 5, 6) end,
    function() return varg_pack(1, 2, 3, nil, 5, 6, 7) end,
    function() return varg_pack(1, 2, 3, 4, 5, 6, 7, 8) end,
  }
  local varg_fwd_calls = {
    function() return varg_fwd(10) end,
    function() return varg_fwd(10, 1) end,
    function() return varg_fwd(10, 1, 2) end,
    function() return varg_fwd(10, 1, 2, 3) end,
    function() return varg_fwd(10, 1, 2, 3, 4) end,
    function() return varg_fwd(10, 1, 2, 3, 4, 5) end,
    function() return varg_fwd(10, 1, 2, 3, 4, 5, 6) end,
    function() return varg_fwd(10, 1, 2, 3, 4, 5, 6, 7) end,
    function() return varg_fwd(10, 1, 2, 3, 4, 5, 6, 7, 8) end,
  }
  local varg_tail_calls = {
    function() return varg_tail() end,
    function() return varg_tail(1) end,
    function() return varg_tail(1, 2) end,
    function() return varg_tail(1, nil, 3) end,
    function() return varg_tail(1, 2, 3, 4) end,
    function() return varg_tail(1, 2, 3, 4, 5) end,
    function() return varg_tail(1, 2, 3, 4, 5, 6) end,
    function() return varg_tail(1, 2, 3, 4, 5, 6, 7) end,
    function() return varg_tail(1, 2, 3, 4, 5, 6, 7, 8) end,
  }
  for iter = 1, 120 do
    local k = (iter % 9) + 1 -- 1..9 -> 0..8 varargs
    local arity = k - 1
    local n, t = varg_calls[k]()
    assert(n == arity, "varg_pack arity mismatch: got " .. n .. " expected " .. arity)
    if arity > 0 then assert(t[arity] == arity) end
    local expected_sum = 10 + (arity * (arity + 1) / 2)
    assert(varg_fwd_calls[k]() == expected_sum)
    assert(varg_tail_calls[k]() == arity)
  end

  -- 5e. BC_UCLO with outer open upvalues vs none (early break/return in hot JIT loops)
  local function test_uclo_with_outer()
    local outer = 0
    local inc_outer = function(d) outer = outer + d; return outer end
    local saved = {}
    for i = 1, 150 do
      local inner = i * 10
      if i % 3 == 0 then
        -- Branch without creating inner closure (still must not disturb outer open upvalue!)
        inc_outer(1)
      else
        saved[#saved + 1] = function() return inner, outer end
        if i == 140 then break end
      end
    end
    inc_outer(1000)
    -- All saved closures must see their own closed `inner` AND the live updated `outer`
    for idx = 1, #saved do
      local iv, ov = saved[idx]()
      assert(iv % 10 == 0 and ov == outer, "UCLO corrupted outer/inner upval")
    end
    return outer, #saved
  end
  local u_out, u_cnt = test_uclo_with_outer()
  assert(u_out == 1046 and u_cnt == 94)

  local function test_uclo_no_outer()
    local saved = {}
    for i = 1, 150 do
      do
        local a = i
        if i % 2 == 0 then
          local b = i * 2
          saved[#saved + 1] = function() return a + b end
        end
      end
    end
    local s = 0
    for idx = 1, #saved do s = s + saved[idx]() end
    return s
  end
  -- sum_{k=1..75} (3 * 2k) = 6 * (75*76/2) = 17100
  assert(test_uclo_no_outer() == 17100)

  -- 5f. string.gsub edge cases: NUL bytes, magic chars, % captures, function & table replacers
  -- NUL bytes in subject, pattern, and replacement
  local nul_in = "a\0b\0c"
  local nul_out, nul_n = string.gsub(nul_in, "%z", "|")
  assert(nul_out == "a|b|c" and nul_n == 2)
  local nul_back, nul_n2 = string.gsub("a|b|c", "|", "\0")
  assert(nul_back == "a\0b\0c" and #nul_back == 5 and nul_n2 == 2)

  -- Regex magic characters escaped literally
  local magic = "^$()%.[]*+-?"
  local escaped = string.gsub(magic, "([%^%$%(%)%%%.%[%]%*%+%-%?])", "%%%1")
  assert(escaped == "%^%$%(%)%%%.%[%]%*%+%-%?")
  local lit_out, lit_n = string.gsub("[" .. magic .. "]", escaped, "MATCH")
  assert(lit_out == "[MATCH]" and lit_n == 1)

  -- %0..%9 captures & %% literal percent
  local cap_out, cap_n = string.gsub("2026-12-06", "(%d%d%d%d)%-(%d%d)%-(%d%d)", "%3/%2/%1 [%0] 100%%")
  assert(cap_out == "06/12/2026 [2026-12-06] 100%" and cap_n == 1)

  -- Function replacer: string, number, nil/false (keep original), match limit `n`, upval mutation
  local calls = 0
  local fn_out, fn_n = string.gsub("a1 b2 c3 d4", "(%a)(%d)", function(l, d)
    calls = calls + 1
    if d == "2" then return nil end
    if d == "3" then return false end
    return l:upper() .. ":" .. tostring(tonumber(d) * 10)
  end, 3)
  assert(fn_out == "A:10 b2 c3 d4" and fn_n == 3 and calls == 3)

  -- Table replacer: missing key, false value, number value, metatable __index
  local rep_tab = setmetatable({ a = "ALPHA", b = false, c = 99 }, {
    __index = function(_, k)
      if k == "d" then return "META_D" end
      return nil
    end,
  })
  local tab_out, tab_n = string.gsub("a b c d e", "(%a)", rep_tab)
  assert(tab_out == "ALPHA b 99 META_D e" and tab_n == 5)

  -- Hot JIT loop calling string.gsub with NULs + captures + function/table replacers
  for iter = 1, 150 do
    local s1 = string.gsub("x\0y\0z", "%z", "-")
    local s2 = string.gsub("k1=10,k2=20", "(%w+)=(%d+)", "%2:%1")
    local s3 = string.gsub("a c d", "(%a)", rep_tab)
    assert(s1 == "x-y-z" and s2 == "10:k1,20:k2" and s3 == "ALPHA 99 META_D")
  end

  -- 5g. GC stress inside closure-creating hot loops
  collectgarbage("setpause", 0)
  collectgarbage("setstepmul", 1000)
  local pool = {}
  for i = 1, 400 do
    local a = i
    local b = "str_" .. i
    local tbl = { v = i * 2 }
    local trash = { i, i + 1, i + 2, s = "tmp_" .. i }
    if i % 5 == 0 then collectgarbage("step", 25) end
    pool[i] = function(delta)
      a = a + delta
      return a, b, tbl.v
    end
    assert(trash[1] == i)
  end
  collectgarbage("collect")
  collectgarbage("collect")
  for i = 1, 400 do
    local ra, rb, rv = pool[i](5)
    assert(ra == i + 5 and rb == "str_" .. i and rv == i * 2, "GC corrupted closure at " .. i)
  end
  collectgarbage("setpause", 200)
  collectgarbage("setstepmul", 200)
end

-- =========================================================================
-- 6. Lua-in-Lua Custom Bytecode VM Loops (64-opcode binary-search dispatch,
--    register stack, unpack(stack, a, b), recursive VM frames, 12KB string decrypt)
-- =========================================================================
local function test_lua_in_lua_custom_vm()
  -- 64-opcode binary-search dispatcher mimicking IronBrew / Luraph / Prometheus / MoonSec
  local run_vm
  run_vm = function(proto, args)
    local code = proto.code
    local consts = proto.consts
    local subs = proto.subs or {}
    local stack = {}
    if args then
      for i = 1, #args do stack[i] = args[i] end
    end
    local pc = 1
    while true do
      local ins = code[pc]
      pc = pc + 1
      local op = ins[1]
      local a, b, c = ins[2], ins[3], ins[4]
      if op <= 32 then
        if op <= 16 then
          if op <= 8 then
            if op <= 4 then
              if op == 1 then stack[a] = consts[b]                     -- LOADK
              elseif op == 2 then stack[a] = stack[b]                  -- MOVE
              elseif op == 3 then stack[a] = nil                       -- LOADNIL
              elseif op == 4 then stack[a] = (b ~= 0)                  -- LOADBOOL
              end
            else
              if op == 5 then stack[a] = stack[b] + stack[c]           -- ADD
              elseif op == 6 then stack[a] = stack[b] - stack[c]       -- SUB
              elseif op == 7 then stack[a] = stack[b] * stack[c]       -- MUL
              elseif op == 8 then stack[a] = stack[b] / stack[c]       -- DIV
              end
            end
          else
            if op <= 12 then
              if op == 9 then stack[a] = stack[b] % stack[c]           -- MOD
              elseif op == 10 then stack[a] = stack[b] ^ stack[c]      -- POW
              elseif op == 11 then stack[a] = -stack[b]                -- UNM
              elseif op == 12 then stack[a] = not stack[b]             -- NOT
              end
            else
              if op == 13 then stack[a] = #stack[b]                    -- LEN
              elseif op == 14 then stack[a] = stack[b] .. stack[c]     -- CONCAT2
              elseif op == 15 then stack[a] = {}                       -- NEWTABLE
              elseif op == 16 then stack[a] = stack[b][stack[c]]       -- GETTABLE
              end
            end
          end
        else
          if op <= 24 then
            if op <= 20 then
              if op == 17 then stack[a][stack[b]] = stack[c]           -- SETTABLE
              elseif op == 18 then pc = pc + a                         -- JMP
              elseif op == 19 then if stack[a] == stack[b] then pc = pc + c end -- EQ
              elseif op == 20 then if stack[a] < stack[b] then pc = pc + c end  -- LT
              end
            else
              if op == 21 then if stack[a] <= stack[b] then pc = pc + c end     -- LE
              elseif op == 22 then if stack[a] then pc = pc + b end             -- TESTT
              elseif op == 23 then if not stack[a] then pc = pc + b end         -- TESTF
              elseif op == 24 then stack[a] = stack[a] + b                      -- ADDI
              end
            end
          else
            if op <= 28 then
              if op == 25 then stack[a] = stack[a] - b                 -- SUBI
              elseif op == 26 then stack[a] = stack[a] * b             -- MULI
              elseif op == 27 then stack[a] = math.floor(stack[b])     -- FLOOR
              elseif op == 28 then stack[a] = string.byte(stack[b], stack[c])   -- SBYTE
              end
            else
              if op == 29 then stack[a] = string.char(stack[b])        -- SCHAR
              elseif op == 30 then stack[a] = table.concat(stack[b])   -- TCONCAT
              elseif op == 31 then                                     -- CALL_LUA (unpack stack)
                local fn = stack[a]
                local res = { fn(unpack(stack, a + 1, a + b)) }
                for k = 1, c do stack[a + k - 1] = res[k] end
              elseif op == 32 then                                     -- CALL_SUBVM (recursive)
                local sub = subs[b]
                local sub_args = { unpack(stack, a + 1, a + c) }
                stack[a] = run_vm(sub, sub_args)
              end
            end
          end
        end
      else
        if op <= 48 then
          if op <= 40 then
            if op <= 36 then
              if op == 33 then return unpack(stack, a, b)              -- RETURN_RANGE
              elseif op == 34 then return stack[a]                     -- RETURN1
              elseif op == 35 then stack[a] = bit.bxor(stack[b], stack[c])      -- BXOR
              elseif op == 36 then stack[a] = bit.band(stack[b], stack[c])      -- BAND
              end
            else
              if op == 37 then stack[a] = bit.bor(stack[b], stack[c])  -- BOR
              elseif op == 38 then stack[a] = bit.lshift(stack[b], stack[c])    -- LSHIFT
              elseif op == 39 then stack[a] = bit.rshift(stack[b], stack[c])    -- RSHIFT
              elseif op == 40 then stack[a] = tostring(stack[b])       -- TOSTR
              end
            end
          else
            if op <= 44 then
              if op == 41 then stack[a] = tonumber(stack[b])           -- TONUM
              elseif op == 42 then stack[a] = type(stack[b])           -- TYPEOF
              elseif op == 43 then stack[a] = rawget(stack[b], stack[c])        -- RAWGET
              elseif op == 44 then rawset(stack[a], stack[b], stack[c])         -- RAWSET
              end
            else
              if op == 45 then stack[a] = select("#", unpack(stack, b, c))      -- SELCOUNT
              elseif op == 46 then stack[a] = string.sub(stack[b], stack[c], stack[c]) -- SUB1
              elseif op == 47 then stack[a] = stack[b] + 1             -- INC
              elseif op == 48 then stack[a] = stack[b] - 1             -- DEC
              end
            end
          end
        else
          if op <= 56 then
            if op <= 52 then
              if op == 49 then stack[a] = math.min(stack[b], stack[c]) -- MIN
              elseif op == 50 then stack[a] = math.max(stack[b], stack[c])      -- MAX
              elseif op == 51 then stack[a] = math.abs(stack[b])       -- ABS
              elseif op == 52 then stack[a] = string.len(stack[b])     -- SLEN
              end
            else
              if op == 53 then stack[a] = stack[b] * 2                 -- SHL1
              elseif op == 54 then stack[a] = math.floor(stack[b] / 2) -- SHR1
              elseif op == 55 then stack[a] = (stack[b] ~= stack[c])   -- NEQ_VAL
              elseif op == 56 then stack[a] = (stack[b] == stack[c])   -- EQ_VAL
              end
            end
          else
            if op <= 60 then
              if op == 57 then stack[a] = (stack[b] < stack[c])        -- LT_VAL
              elseif op == 58 then stack[a] = (stack[b] <= stack[c])   -- LE_VAL
              elseif op == 59 then stack[a] = stack[b] + stack[c] + 1  -- ADD1
              elseif op == 60 then stack[a] = stack[b] * stack[c] + 1  -- MADD1
              end
            else
              if op == 61 then stack[a] = stack[b] % 256               -- MOD256
              elseif op == 62 then stack[a] = (stack[b] + stack[c]) % 256       -- ADDMOD256
              elseif op == 63 then stack[a] = { unpack(stack, b, c) }  -- PACK_RANGE
              elseif op == 64 then return                              -- NOP_RET
              end
            end
          end
        end
      end
    end
  end

  -- Sub-VM proto: recursive factorial fact(n) via op=32 (CALL_SUBVM)
  local fact_proto = {
    consts = { 1 },
    code = {
      { 1, 2, 1 },       -- [1] R2 = 1
      { 21, 1, 2, 1 },   -- [2] if R1 <= 1 then pc += 1 -> [4]
      { 18, 1 },         -- [3] JMP -> [5]
      { 34, 2 },         -- [4] RETURN1 R2
      { 48, 4, 1 },      -- [5] R4 = R1 - 1
      { 32, 3, 1, 1 },   -- [6] R3 = CALL_SUBVM(subs[1], R4)
      { 7, 5, 1, 3 },    -- [7] R5 = R1 * R3
      { 34, 5 },         -- [8] RETURN1 R5
    },
  }
  fact_proto.subs = { fact_proto }
  assert(run_vm(fact_proto, { 10 }) == 3628800)

  -- Main VM proto: calls Lua helper via unpack(stack, a, b), invokes recursive sub-VM, returns multi-values
  local main_proto = {
    consts = {
      function(x, y, z) return x + y * 10 + z * 100, x * y * z end,
      3, 4, 5, 7,
    },
    subs = { fact_proto },
    code = {
      { 1, 1, 1 },       -- [1] R1 = helper fn
      { 1, 2, 2 },       -- [2] R2 = 3
      { 1, 3, 3 },       -- [3] R3 = 4
      { 1, 4, 4 },       -- [4] R4 = 5
      { 31, 1, 3, 2 },   -- [5] R1, R2 = R1(R2, R3, R4) -> 543, 60
      { 1, 6, 5 },       -- [6] R6 = 7
      { 32, 5, 1, 1 },   -- [7] R5 = fact(7) = 5040
      { 2, 3, 5 },       -- [8] R3 = R5
      { 33, 1, 3 },      -- [9] RETURN_RANGE R1..R3 -> 543, 60, 5040
    },
  }
  for iter = 1, 80 do
    local r1, r2, r3 = run_vm(main_proto)
    assert(r1 == 543 and r2 == 60 and r3 == 5040)
  end

  -- Encrypted string-table decryption loop (>12KB bytes via byte-XOR + string.char + table.concat)
  local plain_chunks = {}
  for i = 1, 400 do
    plain_chunks[i] = string.format("ITEM_%04d:PAYLOAD_DATA_XYZ|", i)
  end
  local expected_plain = table.concat(plain_chunks)
  assert(#expected_plain > 10000)

  -- Encrypt with rolling key (k = (i * 37 + 91) % 256)
  local enc_bytes = {}
  for i = 1, #expected_plain do
    local key = (i * 37 + 91) % 256
    local b = string.byte(expected_plain, i)
    -- Pure arithmetic XOR (works identically on Lua 5.1 without requiring bit.*)
    local x, p, bv, kv = 0, 1, b, key
    for _ = 1, 8 do
      if (bv % 2) ~= (kv % 2) then x = x + p end
      bv = math.floor(bv / 2)
      kv = math.floor(kv / 2)
      p = p * 2
    end
    enc_bytes[i] = string.char(x)
  end
  local enc_blob = table.concat(enc_bytes)

  -- Decrypt inside the 64-opcode custom VM loop using op=28 (SBYTE), op=35 (BXOR), op=29 (SCHAR), op=30 (TCONCAT)
  local dec_proto = {
    consts = { 1, 37, 91, 256 },
    code = {
      -- args: R1 = enc_blob
      { 52, 2, 1 },      -- [1] R2 = #enc_blob
      { 15, 3 },         -- [2] R3 = {} (out table)
      { 1, 4, 1 },       -- [3] R4 = 1 (i)
      { 1, 5, 2 },       -- [4] R5 = 37
      { 1, 6, 3 },       -- [5] R6 = 91
      { 1, 7, 4 },       -- [6] R7 = 256
      -- loop header [7]:
      { 21, 4, 2, 1 },   -- [7] if R4 <= R2 then pc += 1 -> [9]
      { 18, 9 },         -- [8] JMP -> [18] (exit)
      { 28, 8, 1, 4 },   -- [9] R8 = string.byte(R1, R4)
      { 7, 9, 4, 5 },    -- [10] R9 = i * 37
      { 5, 9, 9, 6 },    -- [11] R9 = i * 37 + 91
      { 61, 9, 9 },      -- [12] R9 = R9 % 256
      { 35, 10, 8, 9 },  -- [13] R10 = bxor(R8, R9)
      { 29, 11, 10 },    -- [14] R11 = string.char(R10)
      { 17, 3, 4, 11 },  -- [15] R3[R4] = R11
      { 47, 4, 4 },      -- [16] R4 = R4 + 1
      { 18, -11 },       -- [17] JMP -> [7]
      { 30, 12, 3 },     -- [18] R12 = table.concat(R3)
      { 34, 12 },        -- [19] RETURN1 R12
    },
  }
  local decrypted = run_vm(dec_proto, { enc_blob })
  assert(decrypted == expected_plain, "12KB VM string decryption mismatch")
end
test_lua_in_lua_custom_vm()

-- =========================================================================
-- 7. Hostile / Hand-Crafted \x1bLuaQ Bytecode Tricks & Extreme Shapes
-- =========================================================================
local function test_hostile_luac_and_extreme_shapes()
  -- 7a. Dead-code junk instructions after OP_RETURN & OP_JMP (anti-decompiler padding)
  local code_dead_tail = {
    pack_abx(1, 0, 0),      -- [0] R0 = 123
    pack_asbx(22, 0, 2),    -- [1] JMP +2 -> [4]
    pack_abx(1, 0, 1),      -- [2] JUNK after JMP
    pack_abc(12, 0, 0, 0),  -- [3] JUNK after JMP
    pack_abc(30, 0, 2, 0),  -- [4] RETURN R0 (123)
    pack_abx(1, 1, 1),      -- [5] JUNK after RETURN
    pack_abc(12, 0, 0, 1),  -- [6] JUNK after RETURN
    pack_asbx(22, 0, -2),   -- [7] JUNK backward JMP after RETURN
    pack_abc(30, 0, 1, 0),  -- [8] trailing RETURN
  }
  for _, sz in ipairs({ 4, 8 }) do
    local fn = assert(loadstring(build_luac51(code_dead_tail, { 123, 999 }, { sizet = sz, maxstack = 4 })))
    assert(fn() == 123)
  end

  -- 7b. Chained OP_LOADBOOL with C=1 skip-next anti-decompiler trick
  local code_loadbool_chain = {
    pack_abc(2, 0, 1, 1),   -- [0] R0 = true, skip [1]
    pack_abc(2, 0, 0, 0),   -- [1] TRAP: R0 = false
    pack_abc(2, 1, 0, 1),   -- [2] R1 = false, skip [3]
    pack_abc(2, 1, 1, 0),   -- [3] TRAP: R1 = true
    pack_abc(2, 2, 1, 1),   -- [4] R2 = true, skip [5]
    pack_abc(2, 2, 0, 0),   -- [5] TRAP: R2 = false
    pack_abc(30, 0, 4, 0),  -- [6] RETURN R0, R1, R2
  }
  for _, sz in ipairs({ 4, 8 }) do
    local fn = assert(loadstring(build_luac51(code_loadbool_chain, {}, { sizet = sz, maxstack = 4 })))
    local b0, b1, b2 = fn()
    assert(b0 == true and b1 == false and b2 == true)
  end

  -- 7c. Dense multi-return chains:
  --     CALL(C=0) -> CALL(B=0,C=0) -> TAILCALL(B=0) -> RETURN(B=0)
  --     and VARARG(B=0) -> SETLIST(B=0)
  do
    local function leaf() return 10, nil, 30, 40 end
    local function mid(a, b, c, d) return a, b, c, d, 50 end
    local function tail_chain() return mid(leaf()) end
    local function full_chain() return tail_chain() end
    local function varg_setlist(...) return { "head", ... } end
    for iter = 1, 100 do
      local r1, r2, r3, r4, r5 = full_chain()
      assert(r1 == 10 and r2 == nil and r3 == 30 and r4 == 40 and r5 == 50)
      local vt = varg_setlist(1, nil, 3, 4)
      assert(#vt == 5 and vt[1] == "head" and vt[2] == 1 and vt[3] == nil and vt[4] == 3 and vt[5] == 4)
    end
  end

  -- 7d. OP_CLOSE edge cases (multiple nested closures + break + hand-crafted OP_CLOSE A=0)
  do
    local closed_list = {}
    for i = 1, 80 do
      local a = i
      do
        local b = i * 2
        closed_list[#closed_list + 1] = function() return a, b end
        if i == 50 then break end
      end
    end
    assert(#closed_list == 50)
    for i = 1, 50 do
      local a, b = closed_list[i]()
      assert(a == i and b == i * 2)
    end

    -- Hand-crafted \x1bLuaQ with explicit OP_CLOSE A=0 (opcode 35)
    local code_close0 = {
      pack_abx(1, 0, 0),      -- [0] R0 = 77
      pack_abc(35, 0, 0, 0),  -- [1] CLOSE A=0
      pack_abc(30, 0, 2, 0),  -- [2] RETURN R0
    }
    local fn_c0 = assert(loadstring(build_luac51(code_close0, { 77 }, { sizet = 8, maxstack = 4 })))
    assert(fn_c0() == 77)
  end

  -- 7e. OP_TFORLOOP with custom non-pairs iterators returning 1, 2, 3, and 5 values
  do
    local function iter1(st, prev)
      local n = (prev or 0) + 1
      if n <= st then return n end
    end
    local function iter2(st, prev)
      local n = (prev or 0) + 1
      if n <= st then return n, n * 10 end
    end
    local function iter3(st, prev)
      local n = (prev or 0) + 1
      if n <= st then return n, n * 2, n * 3 end
    end
    local function iter5(st, prev)
      local n = (prev or 0) + 1
      if n <= st then return n, n + 1, n + 2, n + 3, n + 4 end
    end

    local s1, s2, s3, s5 = 0, 0, 0, 0
    for _ = 1, 40 do
      for a in iter1, 5, 0 do s1 = s1 + a end
      for a, b in iter2, 5, 0 do s2 = s2 + a + b end
      for a, b, c in iter3, 5, 0 do s3 = s3 + a + b + c end
      for a, b, c, d, e in iter5, 5, 0 do s5 = s5 + a + b + c + d + e end
    end
    assert(s1 == 40 * 15)
    assert(s2 == 40 * (15 + 150))
    assert(s3 == 40 * (15 * 6))
    assert(s5 == 40 * (5 * 15 + 5 * 10))
  end

  -- 7f. Extreme prototype shapes: ~195 locals (MAXSTACK), 155 upvalues,
  --     closure nesting depth 12, empty function, stripped debug info
  do
    -- 195 locals
    local lsrc = { "local function f195()" }
    local sumt = {}
    for i = 1, 195 do
      lsrc[#lsrc + 1] = string.format("local v%d = %d", i, i)
      sumt[#sumt + 1] = "v" .. i
    end
    lsrc[#lsrc + 1] = "return " .. table.concat(sumt, "+")
    lsrc[#lsrc + 1] = "end; return f195()"
    local fn195 = assert(loadstring(table.concat(lsrc, "\n")))
    assert(fn195() == 195 * 196 / 2)

    -- 155 upvalues
    local usrc = {}
    local uterm = {}
    for i = 1, 155 do
      usrc[#usrc + 1] = string.format("local u%d = %d", i, i)
      uterm[#uterm + 1] = "u" .. i
    end
    usrc[#usrc + 1] = "return (function() return " .. table.concat(uterm, "+") .. " end)()"
    local fn155 = assert(loadstring(table.concat(usrc, "\n")))
    assert(fn155() == 155 * 156 / 2)

    -- Closure nesting depth 12
    local dsrc = { "local acc = 0" }
    for d = 1, 12 do
      dsrc[#dsrc + 1] = string.format("local l%d = %d; local function f%d()", d, d, d)
      dsrc[#dsrc + 1] = string.format("acc = acc + l%d", d)
    end
    dsrc[#dsrc + 1] = "return acc"
    for d = 12, 1, -1 do
      dsrc[#dsrc + 1] = string.format("end; return f%d()", d)
    end
    local fn12 = assert(loadstring(table.concat(dsrc, "\n")))
    assert(fn12() == 78)
    assert(assert(loadstring(string.dump(fn12, true)))() == 78)

    -- Empty function + stripped debug info round-trip
    local empty_fn = function() end
    local empty_bc = string.dump(empty_fn, true)
    assert(empty_bc:sub(1, 5) == "\27LuaQ")
    assert(assert(loadstring(empty_bc))() == nil)
  end

  -- 7g. Streaming load(reader) 1-byte-at-a-time on .luac bytecode (+ mid-stream "" EOF check)
  do
    local bc = string.dump(function(a, b)
      local s = 0
      for i = a, b do s = s + i end
      return s
    end)
    assert(bc:sub(1, 5) == "\27LuaQ")
    local pos = 1
    local streamed = assert(load(function()
      if pos > #bc then return nil end
      local ch = bc:sub(pos, pos)
      pos = pos + 1
      return ch
    end))
    assert(streamed(1, 100) == 5050)

    -- Mid-stream "" signals EOF in Lua 5.1 -> truncated .luac must cleanly fail (nil, err)
    local pos2, step2 = 1, 0
    local fn_trunc, err_trunc = load(function()
      step2 = step2 + 1
      if step2 == 6 then return "" end
      if pos2 > #bc then return nil end
      local ch = bc:sub(pos2, pos2)
      pos2 = pos2 + 1
      return ch
    end)
    assert(fn_trunc == nil and type(err_trunc) == "string")
  end
end
test_hostile_luac_and_extreme_shapes()

-- =========================================================================
-- 8. Anti-Tamper / Integrity Checks (string.dump, debug.getinfo, error objects)
-- =========================================================================
local function test_antitamper_and_errors()
  -- 8a. C builtins rejected by string.dump; Lua functions always emit \x1bLuaQ
  for _, fn in ipairs({ print, pairs, ipairs, string.len, string.gsub, table.sort, table.remove, math.deg }) do
    assert(not pcall(string.dump, fn))
  end
  local function lua_sample(x) return x + 1 end
  local dumped = string.dump(lua_sample)
  assert(dumped:sub(1, 5) == "\27LuaQ")

  -- 8b. Exhaustive debug.getinfo field checks + nil past stack top
  local up_a, up_b = 1, 2
  local function probed_fn()
    local cur = debug.getinfo(1, "Snluf")
    return cur, up_a + up_b
  end
  local pinfo = probed_fn()
  assert(pinfo.what == "Lua" and pinfo.nups == 2 and pinfo.func == probed_fn)
  assert(pinfo.linedefined > 0 and pinfo.lastlinedefined >= pinfo.linedefined)
  assert(pinfo.currentline >= pinfo.linedefined and pinfo.currentline <= pinfo.lastlinedefined)
  assert(type(pinfo.source) == "string" and type(pinfo.short_src) == "string")
  assert(debug.getinfo(9999, "S") == nil)

  -- 8c. Non-string error objects, error(msg, 0), error(msg, 2), xpcall non-string return & nesting
  local ok_tbl, err_tbl = pcall(error, { code = 42, msg = "custom" })
  assert(not ok_tbl and type(err_tbl) == "table" and err_tbl.code == 42 and err_tbl.msg == "custom")

  local ok_bool, err_bool = pcall(error, false)
  assert(not ok_bool and err_bool == false)

  local ok_lv0, err_lv0 = pcall(error, "raw_no_prefix", 0)
  assert(not ok_lv0 and err_lv0 == "raw_no_prefix")

  local function err_level2()
    error("caller_blame", 2)
  end
  local function call_err_level2()
    local line_here
    local ok, err = pcall(function()
      line_here = debug.getinfo(1, "l").currentline + 1
      err_level2()
    end)
    return ok, err, line_here
  end
  local ok_lv2, err_lv2, expected_line = call_err_level2()
  assert(not ok_lv2 and tostring(err_lv2):find(":" .. expected_line .. ": caller_blame", 1, true),
         "error(..., 2) did not report caller line " .. expected_line .. ": " .. tostring(err_lv2))

  -- xpcall error handler returning non-string object + nested xpcall
  local ok_xp, res_xp = xpcall(function()
    local ok_in, res_in = xpcall(function()
      error({ inner = 7 })
    end, function(e)
      return { wrapped_inner = e.inner * 2 }
    end)
    assert(not ok_in and res_in.wrapped_inner == 14)
    error({ outer = res_in.wrapped_inner + 1 })
  end, function(e)
    return { final_code = e.outer * 3 }
  end)
  assert(not ok_xp and type(res_xp) == "table" and res_xp.final_code == 45)
end
test_antitamper_and_errors()

-- =========================================================================
-- 9. STARVEJIT-F: JIT Tail-Call Flush Across Non-Side-Exit Trace Links
--    (LJ_TRLINK_ROOT, LJ_TRLINK_STITCH, LJ_TRLINK_INTERP, LJ_TRLINK_RETURN)
--    + side-exit-before-link vs link-to-root parity (no drops / no double-count)
-- =========================================================================
local function test_jit_tailcall_trace_links()
  local raw_getinfo = debug.getinfo
  local dummy = { a = 1, b = 2, c = 3, d = 4 }

  -- (a) Wrapped debug.getinfo compiling to a BC_JFUNCF root trace (stitching to C),
  --     matching workshop-3750536829 bbgoat_upvaluehelper + workshop-2130351510 Auto Refuel.
  local function getinfo_stitch(level, what)
    local s = dummy.a + dummy.b + dummy.c + dummy.d
    if s < 0 then return nil end
    if type(level) == "number" then level = level + 1 end
    local r = raw_getinfo(level, what)
    return r
  end
  local function getinfo_tailret(level, what)
    local s = dummy.a + dummy.b + dummy.c + dummy.d
    if s < 0 then return nil end
    if type(level) == "number" then level = level + 1 end
    return raw_getinfo(level, what)
  end
  for i = 1, 200 do
    local ok1, i1 = pcall(getinfo_stitch, 1, "f")
    local ok2, i2 = pcall(getinfo_tailret, 1, "f")
    assert(ok1 and i1 and ok2 and i2)
  end

  -- (b) load(reader) with BC_CALLT -> M hitting:
  --     - root trace -> LJ_TRLINK_ROOT into getinfo_stitch & getinfo_tailret
  --     - uncompiled side exit BEFORE link (lj_snap_restore)
  --     - hot side trace -> LJ_TRLINK_ROOT into getinfo_stitch
  local side_mode = 0
  local side1_hits, side2_hits, root_hits = 0, 0, 0
  local snap_anchor = { v = 0 }

  local function M(idx)
    snap_anchor.v = idx  -- force snapshot after BC_CALLT so side-exit uses snap->sj_tc_*
    if side_mode == 1 then
      side1_hits = side1_hits + 1
      local it = raw_getinfo(2, "S")
      local il = raw_getinfo(3, "f")
      assert(it and it.what == "tail", "side-exit missing tail at idx=" .. idx)
      assert(il and il.func == load, "side-exit wrong depth at idx=" .. idx)
    elseif side_mode == 2 then
      side2_hits = side2_hits + 1
      local it = getinfo_stitch(2, "S")
      local il = getinfo_stitch(3, "f")
      assert(it and it.what == "tail", "side-trace missing tail at idx=" .. idx)
      assert(il and il.func == load, "side-trace wrong depth at idx=" .. idx)
    else
      root_hits = root_hits + 1
      local i1 = getinfo_stitch(1, "f")
      local i2 = getinfo_stitch(2, "S")
      local i3 = getinfo_stitch(3, "f")
      assert(i1 and i1.func == M, "root func mismatch at idx=" .. idx)
      assert(i2 and i2.what == "tail", "root missing tail at idx=" .. idx)
      assert(i3 and i3.func == load, "root wrong depth at idx=" .. idx)
      local j2 = getinfo_tailret(2, "S")
      local j3 = getinfo_tailret(3, "f")
      assert(j2 and j2.what == "tail", "tailret missing tail at idx=" .. idx)
      assert(j3 and j3.func == load, "tailret wrong depth at idx=" .. idx)
    end
    if idx > 400 then return nil end
    if idx == 1 then return "local acc = 0\n" end
    if idx == 400 then return "return acc\n" end
    return "acc = acc + 1\n"
  end

  local idx = 0
  local function reader()
    idx = idx + 1
    if idx >= 120 and idx <= 130 then
      side_mode = 1
    elseif idx >= 200 and idx <= 320 then
      side_mode = 2
    else
      side_mode = 0
    end
    return M(idx)
  end

  local fn, err = load(reader, "=starvejit_f_repro")
  assert(fn, "load(reader) failed: " .. tostring(err))
  assert(fn() == 398)
  assert(side1_hits == 11 and side2_hits == 121 and root_hits == 269)

  -- (c) IR_RETF runtime L->sj_tc prune: tail-called callee returns via compiled
  --     IR_RETF, then caller reuses the exact same stack slot for a non-tail
  --     wrapped debug.getinfo call — must NOT leave phantom (tail call) frames!
  do
    local function getinfo_wrapper(lvl)
      if lvl >= 1 then lvl = lvl + 1 end
      local info = raw_getinfo(lvl, "Sl")
      return info
    end
    local function inner(n)
      local s = 0
      for i = 1, n do s = s + i end
      return s
    end
    local function tail_to_inner(n) return inner(n) end
    local function driver()
      local acc = 0
      for iter = 1, 200 do
        acc = acc + tail_to_inner(60)
        local info = getinfo_wrapper(1)
        assert(info and info.what == "Lua",
               ("IR_RETF phantom tail call at iter=%d: what=%s (%s)"):format(
                 iter, tostring(info and info.what), tostring(info and info.short_src)))
      end
      return acc
    end
    assert(driver() == 200 * 1830)
    -- Also verify an outer (tail call) below old_slot is PRESERVED while inner IR_RETF prunes >= old_slot
    local function outer_body()
      local acc = 0
      for iter = 1, 200 do
        acc = acc + tail_to_inner(60)
        local i1 = getinfo_wrapper(1)
        local i2 = getinfo_wrapper(2)
        assert(i1 and i1.what == "Lua", "inner stale tail at iter=" .. iter)
        assert(i2 and i2.what == "tail", "outer tail lost by IR_RETF at iter=" .. iter)
      end
      return acc
    end
    local function outer_tail() return outer_body() end
    assert(outer_tail() == 200 * 1830)
  end

  -- (d) Same-trace return after tail-call + continuation (metamethod) tail-call return:
  --     returning out of a tail-called frame inside a trace must prune J->sj_tc_rec
  --     so subsequent calls at the same slot see zero phantom tail-call frames.
  do
    local function leaf(x) return x + 1 end
    local function tc_leaf(x) return leaf(x) end
    local mt = {
      __add = function(a, b)
        return leaf(a.v + b)
      end,
    }
    local obj = setmetatable({ v = 10 }, mt)
    local function driver_same_trace()
      local s = 0
      for iter = 1, 200 do
        s = s + tc_leaf(iter) + (obj + iter)
        if iter >= 180 then
          local info1 = raw_getinfo(1, "S")
          local info2 = raw_getinfo(2, "S")
          assert(info1 and info1.what == "Lua" and info2 and info2.what ~= "tail",
                 "stale sj_tc after same-trace/metamethod return at iter=" .. iter)
        end
      end
      return s
    end
    assert(driver_same_trace() > 0)
  end
end
test_jit_tailcall_trace_links()

-- =========================================================================
-- 10. STARVEJIT-C/D: Lua 5.1 Call-Frame Depth Parity (LUAI_MAXCALLS=20000),
--     High-Stack lua_Debug.i_ci (>65536 slots + >1022 sentinel), & s0101
-- =========================================================================
local function test_lua51_call_frame_depth_parity()
  -- 10a. Layer 1 (Chilla-VM runtime classifier): wide ~80-slot 16-arg recursion
  --      depth=4096 must succeed cleanly AND debug APIs/hooks must work >65536 slots.
  local function wide_probe(n, a1,a2,a3,a4,a5,a6,a7,a8,a9,a10,a11,a12,a13,a14,a15,a16)
    local l1,l2,l3,l4,l5,l6,l7,l8,l9,l10 = a1,a2,a3,a4,a5,a6,a7,a8,a9,a10
    local l11,l12,l13,l14,l15,l16,l17,l18,l19,l20 = a11,a12,a13,a14,a15,a16,1,2,3,4
    local l21,l22,l23,l24,l25,l26,l27,l28,l29,l30 = 5,6,7,8,9,10,11,12,13,14
    local l31,l32,l33,l34,l35,l36,l37,l38,l39,l40 = 15,16,17,18,19,20,21,22,23,24
    local l41,l42,l43,l44,l45,l46,l47,l48,l49,l50 = 25,26,27,28,29,30,31,32,33,34
    if n <= 0 then
      local info = debug.getinfo(1, "Snlfu")
      assert(info and info.what == "Lua" and info.func == wide_probe and info.currentline > 0)
      local lk, lv = debug.getlocal(1, 1)
      assert(lk == "n" and lv == 0)
      debug.setlocal(1, 1, 77)
      assert(n == 77)
      n = 0
      local hook_hits = 0
      debug.sethook(function()
        hook_hits = hook_hits + 1
        local hi = debug.getinfo(2, "Snlf")
        assert(hi and hi.func == wide_probe)
      end, "l")
      local tmp = l1 + l50
      debug.sethook()
      assert(hook_hits >= 1)
      return tmp - l50 + a16
    end
    local r = wide_probe(n - 1, a1,a2,a3,a4,a5,a6,a7,a8,a9,a10,a11,a12,a13,a14,a15,a16)
    return r + l1 - l1 + l20 - l20 + l40 - l40 + l50 - l50
  end

  local ok1, res1 = pcall(wide_probe, 4096, 1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16)
  assert(ok1 and res1 == 17, "Layer 1 4096-deep wide recursion failed: " .. tostring(res1))

  -- 10b. lua_Debug.i_ci >1022-slot sentinel fallback combined with >65536 slot offset
  local big = {}
  for i = 1, 1200 do big[i] = i end
  local function inspect_big(...)
    assert(select("#", ...) == 1200)
    local function inner()
      local info = debug.getinfo(2, "Snlfu")
      assert(info and info.func == inspect_big and info.what == "Lua" and info.currentline > 0)
      local k1, v1 = debug.getlocal(2, -1)
      local k2, v2 = debug.getlocal(2, -1200)
      assert(k1 == "(*vararg)" and v1 == 1)
      assert(k2 == "(*vararg)" and v2 == 1200)
    end
    inner()
  end
  local function deep_then_big(n)
    local l1,l2,l3,l4,l5,l6,l7,l8,l9,l10,l11,l12,l13,l14,l15,l16,l17,l18,l19,l20 =
      1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20
    local l21,l22,l23,l24,l25,l26,l27,l28,l29,l30,l31,l32,l33,l34,l35,l36,l37,l38,l39,l40 =
      1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20
    if n <= 0 then
      inspect_big(unpack(big))
      return l1 + l40
    end
    local r = deep_then_big(n - 1)
    return r + l1 - l1
  end
  assert(deep_then_big(1800) == 21)

  -- 10c. Layer 2 (Chilla s0101): run IMMEDIATELY AFTER stack is already grown (>320k slots),
  --      with NO GC in between! Verify exact D vs D+1 for loadstring, table.concat, rawget,
  --      both narrow frames and wide ~78-slot frames, and verify Lua wrappers overflow at D.
  local function probe_s0101(n, fn, ...)
    if n <= 0 then
      local r = fn(...)
      return r
    end
    local r = probe_s0101(n - 1, fn, ...)
    return r
  end
  local function run_s0101(d, fn, ...)
    return pcall(probe_s0101, d, fn, ...)
  end
  local function find_D(target, ...)
    local lo, hi = 1, 25000
    while lo < hi do
      local mid = math.floor((lo + hi + 1) / 2)
      local ok = pcall(probe_s0101, mid, target, ...)
      if ok then lo = mid else hi = mid - 1 end
    end
    return lo
  end

  local D_ls = find_D(loadstring, "return 42")
  local D_tc = find_D(table.concat, { "a", "b" })
  local D_rg = find_D(rawget, { k = 7 }, "k")
  assert(D_ls >= 19975 and D_ls <= 20000, "unexpected LUAI_MAXCALLS D_ls=" .. D_ls)
  assert(D_tc == D_ls and D_rg == D_ls, "inconsistent D across builtins")

  local ok_ls, fn_ls = run_s0101(D_ls, loadstring, "return 42")
  assert(ok_ls and type(fn_ls) == "function" and fn_ls() == 42)
  local ok_ls1, err_ls1 = run_s0101(D_ls + 1, loadstring, "return 42")
  assert(not ok_ls1 and tostring(err_ls1):find("stack overflow", 1, true))

  local ok_tc, res_tc = run_s0101(D_tc, table.concat, { "a", "b" }, "-")
  assert(ok_tc and res_tc == "a-b")
  local ok_tc1, err_tc1 = run_s0101(D_tc + 1, table.concat, { "a", "b" }, "-")
  assert(not ok_tc1 and tostring(err_tc1):find("stack overflow", 1, true))

  local hooked_ls_tail = function(...) return loadstring(...) end
  local hooked_tc_norm = function(...) local r = table.concat(...); return r end
  local ok_h1, err_h1 = run_s0101(D_ls, hooked_ls_tail, "return 42")
  assert(not ok_h1 and tostring(err_h1):find("stack overflow", 1, true))
  local ok_h2, err_h2 = run_s0101(D_tc, hooked_tc_norm, { "a", "b" })
  assert(not ok_h2 and tostring(err_h2):find("stack overflow", 1, true))

  -- Wide ~78-slot frames at full LUAI_MAXCALLS depth (~1.56M TValue slots)
  local function wide_s0101(n, fn, a)
    local l1,l2,l3,l4,l5,l6,l7,l8,l9,l10 = 1,2,3,4,5,6,7,8,9,10
    local l11,l12,l13,l14,l15,l16,l17,l18,l19,l20 = 1,2,3,4,5,6,7,8,9,10
    local l21,l22,l23,l24,l25,l26,l27,l28,l29,l30 = 1,2,3,4,5,6,7,8,9,10
    local l31,l32,l33,l34,l35,l36,l37,l38,l39,l40 = 1,2,3,4,5,6,7,8,9,10
    local l41,l42,l43,l44,l45,l46,l47,l48,l49,l50 = 1,2,3,4,5,6,7,8,9,10
    local l51,l52,l53,l54,l55,l56,l57,l58,l59,l60 = 1,2,3,4,5,6,7,8,9,10
    local l61,l62,l63,l64,l65,l66,l67,l68,l69,l70 = 1,2,3,4,5,6,7,8,9,10
    if n <= 0 then local r = fn(a); return r end
    local r = wide_s0101(n - 1, fn, a)
    return r
  end
  local function run_wide(d, fn, a) return pcall(wide_s0101, d, fn, a) end
  local ok_w, fn_w = run_wide(D_ls, loadstring, "return 99")
  assert(ok_w and type(fn_w) == "function" and fn_w() == 99)
  local ok_w1, err_w1 = run_wide(D_ls + 1, loadstring, "return 99")
  assert(not ok_w1 and tostring(err_w1):find("stack overflow", 1, true))

  -- 10d. Error-handler overflow recovery + coroutine isolation + GC stack shrinking
  local function boom() boom() end
  local function bad_handler(e) local r = bad_handler(e); return r end
  local ok_bh = xpcall(boom, bad_handler)
  assert(not ok_bh)
  local co = coroutine.create(function()
    local ok_co, e_co = pcall(boom)
    assert(not ok_co and tostring(e_co):find("stack overflow", 1, true))
    return true
  end)
  local cok, cres = coroutine.resume(co)
  assert(cok and cres == true)
  for _ = 1, 20 do collectgarbage("collect") end
  assert(collectgarbage("count") < 2048, "grown stack did not shrink under GC")

  -- 10e. Multi-coroutine global active flags (sj_tc_active + sj_deep_active)
  --      with yielded & GC-collected threads while another thread executes JIT IR_RETF/fib.
  do
    local function tc_yield_inner()
      coroutine.yield("tc_held")
      return debug.getinfo(2, "S").what
    end
    local function tc_yield_outer()
      return tc_yield_inner()
    end
    local co_tc = coroutine.create(tc_yield_outer)
    local ok1, v1 = coroutine.resume(co_tc)
    assert(ok1 and v1 == "tc_held")

    local function deep_yield(n)
      local a,b,c,d,e,f,g,h = 1,2,3,4,5,6,7,8
      if n <= 0 then
        coroutine.yield("deep_held")
        return a + b + c + d + e + f + g + h
      end
      local r = deep_yield(n - 1)
      return r
    end
    local co_deep = coroutine.create(function() return deep_yield(4500) end)
    local ok2, v2 = coroutine.resume(co_deep)
    assert(ok2 and v2 == "deep_held")

    -- While BOTH sj_tc_active > 0 and sj_deep_active > 0 from suspended coroutines,
    -- run recursive fib (triggers JIT IR_RETF + calldepth cold stubs on main thread).
    local function fib_cold(n)
      if n < 2 then return n end
      return fib_cold(n - 1) + fib_cold(n - 2)
    end
    assert(fib_cold(22) == 17711)

    -- Verify suspended tail-call coroutine still sees its own tail-call frame when resumed.
    local ok3, what3 = coroutine.resume(co_tc)
    assert(ok3 and what3 == "tail", "coroutine tail-call entry clobbered: " .. tostring(what3))

    -- Abandon a suspended deep+tail coroutine and let GC free it (tests lj_state_free cleanup).
    local co_abandoned = coroutine.create(function() return tc_yield_outer() end)
    local ok4, v4 = coroutine.resume(co_abandoned)
    assert(ok4 and v4 == "tc_held")
    co_abandoned = nil
    co_deep = nil
    for _ = 1, 10 do collectgarbage("collect") end
    assert(fib_cold(20) == 6765)
  end
end
test_lua51_call_frame_depth_parity()

-- =========================================================================
-- 11. STARVEJIT-2Q: Lua vs C Tail-Call Depth Parity (cx:s0101) & Deep O(1)
--     Tail Recursion
-- =========================================================================
local function test_tailcall_depth_parity_s0101()
  -- Exact cx:s0101 pattern from workshop-3783735406: tail-call leaf `return fn(...)`
  -- must hit the EXACT same call-frame limit D whether `fn` is a Lua function
  -- or a C/fast builtin (loadstring, table.concat, rawget).
  local function tail1(n, fn, a, b)
    if n <= 0 then
      return fn(a, b)
    end
    local r = tail1(n - 1, fn, a, b)
    return r
  end

  local function tail1_vararg(n, fn, ...)
    if n <= 0 then
      return fn(...)
    end
    local r = tail1_vararg(n - 1, fn, ...)
    return r
  end

  local function leaf_lua(a, b)
    return a
  end

  local function run_probe(runner, d, target, a, b)
    return pcall(runner, d, target, a, b)
  end

  local function find_D(runner, target, a, b)
    local lo, hi = 1, 25000
    while lo < hi do
      local mid = math.floor((lo + hi + 1) / 2)
      local ok = pcall(runner, mid, target, a, b)
      if ok then lo = mid else hi = mid - 1 end
    end
    return lo
  end

  -- Warm up JIT / MJIT before measuring so compiled tail-call paths are also tested.
  for i = 1, 200 do
    assert(tail1(2, leaf_lua, 123, 456) == 123)
    assert(tail1_vararg(2, leaf_lua, 123, 456) == 123)
  end

  -- Fixed-arg caller (BC_CALLT)
  local D_lua = find_D(tail1, leaf_lua, 42, nil)
  local D_ls  = find_D(tail1, loadstring, "return 42", nil)
  local D_tc  = find_D(tail1, table.concat, { "a", "b" }, "-")
  local D_rg  = find_D(tail1, rawget, { k = 7 }, "k")

  assert(D_lua >= 19970 and D_lua <= 20000, "unexpected tail1 D_lua=" .. tostring(D_lua))
  assert(D_lua == D_ls, "tail1 Lua vs loadstring parity mismatch: " .. D_lua .. " vs " .. D_ls)
  assert(D_lua == D_tc, "tail1 Lua vs table.concat parity mismatch: " .. D_lua .. " vs " .. D_tc)
  assert(D_lua == D_rg, "tail1 Lua vs rawget parity mismatch: " .. D_lua .. " vs " .. D_rg)

  local ok_d, val_d = run_probe(tail1, D_lua, leaf_lua, 99, nil)
  assert(ok_d and val_d == 99, "tail1 at exact D_lua failed: " .. tostring(val_d))
  local ok_d1, err_d1 = run_probe(tail1, D_lua + 1, leaf_lua, 99, nil)
  assert(not ok_d1 and tostring(err_d1):find("stack overflow", 1, true),
         "tail1 at D_lua+1 did not overflow: " .. tostring(err_d1))

  -- Vararg caller (BC_CALLMT + FRAME_VARG collapse)
  local Dv_lua = find_D(tail1_vararg, leaf_lua, 42, nil)
  local Dv_ls  = find_D(tail1_vararg, loadstring, "return 42", nil)
  local Dv_tc  = find_D(tail1_vararg, table.concat, { "a", "b" }, "-")
  local Dv_rg  = find_D(tail1_vararg, rawget, { k = 7 }, "k")

  assert(Dv_lua >= 19970 and Dv_lua <= 20000, "unexpected tail1_vararg Dv_lua=" .. tostring(Dv_lua))
  assert(Dv_lua == Dv_ls, "tail1_vararg Lua vs loadstring mismatch: " .. Dv_lua .. " vs " .. Dv_ls)
  assert(Dv_lua == Dv_tc, "tail1_vararg Lua vs table.concat mismatch: " .. Dv_lua .. " vs " .. Dv_tc)
  assert(Dv_lua == Dv_rg, "tail1_vararg Lua vs rawget mismatch: " .. Dv_lua .. " vs " .. Dv_rg)

  local ok_vd, val_vd = run_probe(tail1_vararg, Dv_lua, leaf_lua, 99, nil)
  assert(ok_vd and val_vd == 99, "tail1_vararg at exact Dv_lua failed: " .. tostring(val_vd))
  local ok_vd1, err_vd1 = run_probe(tail1_vararg, Dv_lua + 1, leaf_lua, 99, nil)
  assert(not ok_vd1 and tostring(err_vd1):find("stack overflow", 1, true),
         "tail1_vararg at Dv_lua+1 did not overflow: " .. tostring(err_vd1))

  -- 500,000-iteration O(1) deep infinite tail recursion while stack is deep
  -- (stacksize >= 32768 and sj_deep_active > 0 at depth D_lua - 10).
  local function tail_loop(n, acc)
    if n <= 0 then return acc end
    return tail_loop(n - 1, acc + 1)
  end
  local ok_inf, res_inf = pcall(tail1, D_lua - 10, tail_loop, 500000, 0)
  assert(ok_inf and res_inf == 500000,
         "500k deep tail recursion failed: ok=" .. tostring(ok_inf) .. " res=" .. tostring(res_inf))

  -- Mutual tail recursion at deep stack (D_lua - 10)
  local ping, pong
  function ping(n, acc)
    if n <= 0 then return acc end
    return pong(n - 1, acc + 1)
  end
  function pong(n, acc)
    if n <= 0 then return acc end
    return ping(n - 1, acc + 1)
  end
  local ok_mut, res_mut = pcall(tail1, D_lua - 10, ping, 200000, 0)
  assert(ok_mut and res_mut == 200000,
         "200k deep mutual tail recursion failed: ok=" .. tostring(ok_mut) .. " res=" .. tostring(res_mut))

  for _ = 1, 10 do collectgarbage("collect") end
end
test_tailcall_depth_parity_s0101()

-- =========================================================================
-- 12. STARVEJIT-3J: load(reader) PUC-Rio Lua 5.1 reader & "c" hook parity
--     (workshop-3014076942 obfuscator B==5 empty-reader probe + stateful
--     empty-then-chunk readers + on-demand \x1bLuaQ bytecode streaming)
-- =========================================================================
local function test_load_reader_lua51_parity_3j()
  local function probe(chunks, expect_rcalls, expect_hcalls, expect_ok, expect_val)
    local rcalls, hcalls = 0, 0
    local function reader()
      rcalls = rcalls + 1
      return chunks[rcalls]
    end
    local function hook()
      hcalls = hcalls + 1
    end
    debug.sethook(hook, "c")
    local fn, err = load(reader)
    debug.sethook()
    assert(rcalls == expect_rcalls,
           string.format("load reader rcalls mismatch: got %d expected %d (err=%s)",
                         rcalls, expect_rcalls, tostring(err)))
    if expect_hcalls ~= nil then
      assert(hcalls == expect_hcalls,
             string.format("load reader hcalls mismatch: got %d expected %d",
                           hcalls, expect_hcalls))
    end
    if expect_ok then
      assert(type(fn) == "function", "expected compiled chunk, got err=" .. tostring(err))
      local v = fn()
      assert(v == expect_val,
             string.format("load reader result mismatch: got %s expected %s",
                           tostring(v), tostring(expect_val)))
    else
      assert(fn == nil, "expected load failure, got function")
      if expect_val then
        assert(tostring(err):find(expect_val, 1, true),
               "unexpected load error: " .. tostring(err))
      end
    end
  end

  -- Empty / immediate-EOF readers: PUC-Rio Lua 5.1 calls reader TWICE
  -- (luaZ_lookahead -> EOZ, then luaX_setinput -> next -> luaZ_fill -> EOZ).
  -- Call hook count inside debug.sethook(hook, "c"): load + 2*reader + sethook = 4.
  probe({ nil }, 2, 4, true, nil)
  probe({ "" }, 2, 4, true, nil)
  probe({ "   \n  ", nil }, 2, 4, true, nil)
  probe({ "return 1", nil }, 2, 4, true, 1)
  probe({ "ret", "urn ", "42", nil }, 4, 6, true, 42)
  probe({ "-- comment only", nil }, 2, 4, true, nil)
  probe({ "return 1", "", "return 2" }, 2, 4, true, 1)

  -- Stateful empty-then-nonempty readers: call #1 returns nil/"" (lookahead EOZ),
  -- call #2 returns real text chunk (parsed in text mode!), call #3 returns nil.
  probe({ "", "return 9", nil }, 3, 5, true, 9)
  probe({ nil, "return 1", nil }, 3, 5, true, 1)
  -- Double empty/nil stops at 2 calls without invoking call #3.
  probe({ "", "", "return 2" }, 2, 4, true, nil)
  probe({ nil, nil, "return 3" }, 2, 4, true, nil)

  -- Non-string / number / throwing readers
  probe({ 123, nil }, 2, 4, false, "unexpected symbol")
  probe({ {}, nil }, 1, nil, false, "reader function must return a string")
  do
    local rcalls = 0
    local function bad_reader()
      rcalls = rcalls + 1
      error("boom_3j")
    end
    local fn, err = load(bad_reader)
    assert(fn == nil and rcalls == 1 and tostring(err):find("boom_3j", 1, true),
           "throwing reader mismatch: rcalls=" .. rcalls .. " err=" .. tostring(err))
  end

  -- Bytecode (\x1bLuaQ) streaming: on-demand reader matches PUC-Rio luaU_undump
  -- (never calls reader past end of dump; infinite bytecode reader completes in 1 call).
  local bc = string.dump(function() return 7 end)
  probe({ bc, nil }, 1, 3, true, 7)
  probe({ bc:sub(1, 1), bc:sub(2), nil }, 2, 4, true, 7)
  -- Split-header cases where bcread_want(ls, 3) buffers into ls->sb before sj_luac51_read:
  probe({ bc:sub(1, 2), bc:sub(3), nil }, 2, 4, true, 7)
  probe({ bc:sub(1, 3), bc:sub(4), nil }, 2, 4, true, 7)
  probe({ bc:sub(1, 1), bc:sub(2, 2), bc:sub(3, 3), bc:sub(4, 4), bc:sub(5), nil }, 5, 7, true, 7)
  do
    local n_inf = 0
    local fn_inf, err_inf = load(function()
      n_inf = n_inf + 1
      assert(n_inf <= 2, "infinite bytecode reader was not stopped on demand")
      return bc
    end)
    assert(type(fn_inf) == "function" and n_inf == 1 and fn_inf() == 7,
           "infinite bytecode reader failed: n=" .. n_inf .. " err=" .. tostring(err_inf))
  end
  -- Stateful nil-then-bytecode: call #1 EOZ commits to text parser (never enters undump).
  probe({ nil, bc, nil }, 2, 4, false, nil)

  -- Mid-bytecode-stream throwing & non-string readers (unwind-safe cleanup of
  -- ls->sb, L51Proto tree incl. nested children, and TrCtx chain on lj_err_throw).
  do
    local parts = { "local function f0() local t = {}" }
    for i = 1, 80 do
      parts[#parts + 1] = ("t[%d] = %q"):format(i, ("k_%03d_"):format(i) .. string.rep("a", 16))
    end
    parts[#parts + 1] = "return function(x) return function(y) return t[1], x + y end end end return f0()"
    local nested_bc = string.dump(assert(loadstring(table.concat(parts, "\n"))))
    assert(nested_bc:sub(1, 5) == "\27LuaQ", "expected Lua 5.1 bytecode dump")

    -- Test cuts across header, root constants, nested child protos, and trailing debug info.
    local cuts = { 2, 6, 16, math.floor(#nested_bc / 3), math.floor(#nested_bc * 2 / 3), #nested_bc - 10 }
    for _, cut in ipairs(cuts) do
      -- Mid-stream error() throw
      local step = 0
      local fn, err = load(function()
        step = step + 1
        if step == 1 then return nested_bc:sub(1, cut) end
        error("mid_bc_boom_" .. cut)
      end)
      assert(fn == nil and step == 2 and tostring(err):find("mid_bc_boom_" .. cut, 1, true),
             "mid-stream throw failed at cut=" .. cut .. ": " .. tostring(err))

      -- Split header ("\27L") + mid-stream error() throw
      if cut > 2 then
        local s2 = 0
        local fn2, err2 = load(function()
          s2 = s2 + 1
          if s2 == 1 then return nested_bc:sub(1, 2) end
          if s2 == 2 then return nested_bc:sub(3, cut) end
          error("split_bc_boom_" .. cut)
        end)
        assert(fn2 == nil and s2 == 3 and tostring(err2):find("split_bc_boom_" .. cut, 1, true),
               "split mid-stream throw failed at cut=" .. cut .. ": " .. tostring(err2))
      end

      -- Mid-stream non-string return
      local s3 = 0
      local fn3, err3 = load(function()
        s3 = s3 + 1
        if s3 == 1 then return nested_bc:sub(1, cut) end
        return {}
      end)
      assert(fn3 == nil and s3 == 2 and tostring(err3):find("reader function must return a string", 1, true),
             "mid-stream non-string failed at cut=" .. cut .. ": " .. tostring(err3))
    end

    -- Repeated mid-stream throws must not leak C heap or Lua GC memory.
    local prefix = nested_bc:sub(1, #nested_bc - 10)
    local function read_rss_kb()
      local f = io.open("/proc/self/status", "r")
      if not f then return nil end
      local txt = f:read("*a")
      f:close()
      return tonumber(txt:match("VmRSS:%s*(%d+)"))
    end
    for _ = 1, 20 do
      local st = 0
      local fn, err = load(function()
        st = st + 1
        if st == 1 then return prefix end
        error("leak_warmup")
      end)
      assert(fn == nil and tostring(err):find("leak_warmup", 1, true))
    end
    collectgarbage("collect"); collectgarbage("collect")
    local rss0 = read_rss_kb()
    for _ = 1, 400 do
      local st = 0
      local fn, err = load(function()
        st = st + 1
        if st == 1 then return prefix end
        error("leak_probe_3j")
      end)
      assert(fn == nil and tostring(err):find("leak_probe_3j", 1, true))
    end
    collectgarbage("collect"); collectgarbage("collect")
    local rss1 = read_rss_kb()
    if rss0 and rss1 then
      assert(rss1 - rss0 < 4096,
             string.format("STARVEJIT-3J mid-stream throw RSS leak: %d KB -> %d KB (+%d KB)",
                           rss0, rss1, rss1 - rss0))
    end
  end

  -- Exact workshop-3014076942 obfuscator B==5 probe inside an outer load(reader):
  -- Every outer chunk installs debug.sethook(y, "c") around load(empty) + debug.gethook()
  -- and advances chunk index ONLY when B == 5 (load + reader#1 + reader#2 + gethook + sethook).
  do
    local payload = { "local a = 10\n", "local b = 32\n", "return a + b\n" }
    local idx = 1
    local guard = 0
    local function outer_reader()
      guard = guard + 1
      assert(guard <= 20, "STARVEJIT-3J regression: outer_reader stuck (B ~= 5)")
      local B = 0
      local function y() B = B + 1 end
      debug.sethook(y, "c")
      load(function() return nil end)
      local cur_h = debug.gethook()
      debug.sethook()
      assert(cur_h == y, "debug.gethook mismatch")
      local chunk = payload[idx]
      if B == 5 then
        idx = idx + 1
      end
      return chunk
    end
    local fn, err = load(outer_reader, "=(obf_3j)")
    assert(type(fn) == "function", "obf_3j load failed: " .. tostring(err))
    assert(fn() == 42 and idx == 5 and guard == 4,
           string.format("obf_3j mismatch: idx=%d guard=%d", idx, guard))
  end
end
test_load_reader_lua51_parity_3j()

-- =========================================================================
-- 13. Call-hook hotcall suppression (workshop-3783735406 Chilla-VM cx:d):
--     lj_dispatch_call() must return BC_IFUNCF/BC_IFUNCV (non-hotcounting)
--     whenever (g->hookmask & HOOK_EVENTMASK) != 0 so repeated calls under
--     debug.sethook(fn, "c") never decrement hotcount, compile BC_JFUNCF,
--     or swallow call-hook events mid-probe.
-- =========================================================================
local function test_call_hook_hotcall_suppression_cxd()
  local sj = rawget(_G, "starvejit")
  local had_opt = sj and type(sj.opt) == "table" and type(sj.opt.start) == "function"
  local had_attach = sj and type(sj.attach) == "function"

  local function run_probes(tag)
    local tbl = {}
    for i = 1, 64 do tbl[i] = i * 3 end

    local function leaf_fixed(x)
      return tbl[x - 10950]
    end
    local function leaf_vararg(x, ...)
      return tbl[x - 10950] + select("#", ...)
    end
    local function rec_probe(n)
      local v = leaf_fixed(10951 + (n % 32))
      if n <= 1 then return v end
      return v + rec_probe(n - 1)
    end

    -- Warm up JIT traces BEFORE installing hooks (matches real DST / mod load)
    local warm = 0
    for i = 1, 300 do
      warm = warm + leaf_fixed(10951 + (i % 32))
    end
    assert(warm > 0)

    local compiled_under_hook = 0
    local hook_active = false
    local function on_trace(what)
      if hook_active and (what == "start" or what == "stop") then
        compiled_under_hook = compiled_under_hook + 1
      end
    end
    if had_attach then sj.attach(on_trace, "trace") end

    -- 1) High-count direct fixed-arg calls under "c" hook (well past hotloop)
    local c1 = 0
    hook_active = true
    debug.sethook(function() c1 = c1 + 1 end, "c")
    for i = 1, 400 do
      leaf_fixed(10951 + (i % 32))
    end
    debug.sethook()
    hook_active = false
    -- PUC-Rio Lua 5.1: 400 calls to leaf_fixed + 1 call to debug.sethook() = 401
    assert(c1 == 401,
           string.format("[%s] fixed-arg call hook swallowed calls: got %d expected 401", tag, c1))

    -- 2) High-count vararg calls (BC_FUNCV) under "c" hook
    local c2 = 0
    hook_active = true
    debug.sethook(function() c2 = c2 + 1 end, "c")
    for i = 1, 200 do
      leaf_vararg(10951 + (i % 32), 1, 2)
    end
    debug.sethook()
    hook_active = false
    -- PUC-Rio Lua 5.1: 200 * (leaf_vararg + select) + debug.sethook() = 401
    assert(c2 == 401,
           string.format("[%s] vararg call hook swallowed calls: got %d expected 401", tag, c2))

    -- 3) 7 consecutive Chilla-VM cx:d-style recursive call-hook probes
    --    interleaved with hot loops that re-populate traces & hotcounts.
    local depths = { 1, 2, 3, 5, 8, 12, 16 }
    local got = {}
    for p = 1, #depths do
      -- Re-warm traces between probes so each debug.sethook("c") flushes live traces
      local s = 0
      for i = 1, 200 do s = s + leaf_fixed(10951 + (i % 32)) end
      assert(s > 0)

      local cnt = 0
      hook_active = true
      debug.sethook(function() cnt = cnt + 1 end, "c")
      rec_probe(depths[p])
      debug.sethook()
      hook_active = false
      -- PUC-Rio Lua 5.1: depths[p] * (rec_probe + leaf_fixed) + debug.sethook()
      local expected = depths[p] * 2 + 1
      got[p] = cnt
      assert(cnt == expected,
             string.format("[%s] cx:d probe #%d (depth=%d) mismatch: got %d expected %d",
                           tag, p, depths[p], cnt, expected))
    end

    if had_attach then sj.attach(on_trace) end
    assert(compiled_under_hook == 0,
           string.format("[%s] JIT compiled %d trace events while debug.sethook('c') was active",
                         tag, compiled_under_hook))

    -- 4) Verify JIT resumes cleanly after debug.sethook() clears the hook
    local after = 0
    for i = 1, 300 do
      after = after + leaf_fixed(10951 + (i % 32))
    end
    assert(after == warm)
  end

  run_probes("default")
  if had_opt then
    sj.opt.start("hotloop=4")
    sj.flush()
    local ok, err = pcall(run_probes, "hotloop=4")
    sj.opt.start("hotloop=56")
    sj.flush()
    assert(ok, err)
  end
end
test_call_hook_hotcall_suppression_cxd()

print("CONFORMANCE_ENCRYPTED_MOD_QUIRKS_OK")
