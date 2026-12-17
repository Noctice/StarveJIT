-- Conformance & regression suite for Klei DST Build 765779 Official Lua 5.1
-- VM / parser / transpiler / standard-library limits parity.

-- Helper: little-endian 32-bit / 64-bit / Lua 5.1 instruction encoders for .luac tests.
local function u32le(x)
  local b1 = x % 256; x = (x - b1) / 256
  local b2 = x % 256; x = (x - b2) / 256
  local b3 = x % 256; x = (x - b3) / 256
  local b4 = x % 256
  return string.char(b1, b2, b3, b4)
end

local PTR_SZ = string.byte(string.dump(function() end), 9)
local function sizet_le(x)
  if PTR_SZ == 8 then
    return u32le(x) .. "\0\0\0\0"
  end
  return u32le(x)
end

local function l51_abc(op, a, b, c)
  return u32le(op + a * 64 + c * 16384 + b * 8388608)
end

local function l51_abx(op, a, bx)
  return u32le(op + a * 64 + bx * 16384)
end

-- ============================================================================
-- 1. LUAI_MAXUPVALUES = 160 (DST custom bump from vanilla 60)
--    Parser, string.dump, .luac loader, Interpreter, Tier-1 MJIT, & Tier-2 NYI
-- ============================================================================
do
  local function build_uv_src(nuv)
    local p = {}
    for i = 1, nuv do
      p[#p + 1] = string.format("local u%d = %d\n", i, i)
    end
    p[#p + 1] = "local function step(d)\n"
    p[#p + 1] = "  u1 = u1 + d\n"
    if nuv >= 128 then
      p[#p + 1] = "  u127 = u127 + d\n  u128 = u128 + d\n"
    end
    if nuv >= 129 then
      p[#p + 1] = "  u129 = u129 + d\n"
    end
    p[#p + 1] = string.format("  u%d = u%d + d\n", nuv, nuv)
    local terms = {}
    for i = 1, nuv do terms[i] = "u" .. i end
    p[#p + 1] = "  return " .. table.concat(terms, " + ") .. "\nend\n"
    p[#p + 1] = "return step"
    return table.concat(p)
  end

  -- 160 upvalues must succeed across cold interpreter + hot JIT loop + string.dump.
  local mk160 = assert(loadstring(build_uv_src(160), "@uv160"))
  local step160 = mk160()
  local base_sum = (160 * 161) / 2
  local last = 0
  for i = 1, 500 do
    last = step160(1)
  end
  -- 5 mutated upvalues (u1, u127, u128, u129, u160) incremented by 1 on each of 500 calls.
  assert(last == base_sum + 5 * 500, "unexpected 160-upvalue sum: " .. tostring(last))

  local dumped160 = assert(string.dump(step160))
  assert(#dumped160 > 0)

  -- 161 upvalues must be rejected by the parser.
  local fn161, err161 = loadstring(build_uv_src(161), "@uv161")
  assert(fn161 == nil and tostring(err161):find("more than 160 upvalues", 1, true),
         "expected >160 upvalues error, got: " .. tostring(err161))

  -- Craft minimal .luac with nups = 160 (accepted) vs nups = 161 (rejected).
  local hdr = string.sub(string.dump(function() end), 1, 12)
  local function make_nups_luac(nups)
    return table.concat({
      hdr,
      sizet_le(0),                -- empty source
      u32le(1), u32le(1),         -- linedefined, lastlinedefined
      string.char(nups, 0, 0, 2), -- nups, numparams=0, is_vararg=0, maxstacksize=2
      u32le(1),                   -- sizecode = 1
      l51_abc(30, 0, 1, 0),       -- OP_RETURN 0, 1
      u32le(0),                   -- sizek = 0
      u32le(0),                   -- sizep = 0
      u32le(0), u32le(0), u32le(0), -- debug
    })
  end
  local f_luac160 = assert(loadstring(make_nups_luac(160)))
  assert(type(f_luac160) == "function")
  local f_luac161, e_luac161 = loadstring(make_nups_luac(161))
  assert(f_luac161 == nil and tostring(e_luac161):find("upvalue", 1, true),
         "expected .luac nups=161 rejection, got: " .. tostring(e_luac161))
end

-- ============================================================================
-- 2. LUAI_MAXVARS = 200 active locals, fs->minline param error line parity,
--    and vstack reuse across sibling functions / sequential scopes
-- ============================================================================
do
  local function varlist(n)
    local t = {}
    for i = 1, n do t[i] = "a" .. i end
    return table.concat(t, ",")
  end

  -- 200 active locals allowed; 201 rejected (top-level & inner function).
  local f200 = assert(loadstring("local " .. varlist(200) .. " = 7; return a1, a200"))
  local v1, v200 = f200()
  assert(v1 == 7 and v200 == nil)

  local f201, e201 = loadstring("local " .. varlist(201) .. " = 7")
  assert(f201 == nil and tostring(e201):find("main function has more than 200 local variables", 1, true),
         "unexpected 201 top-level error: " .. tostring(e201))

  -- 200 params allowed; 201 params rejected with exact function definition line!
  local fp200 = assert(loadstring("\n\nreturn function(" .. varlist(200) .. ") return a1 + a200 end"))()
  local args200 = {}
  for i = 1, 200 do args200[i] = i end
  assert(fp200(unpack(args200)) == 201)

  local fp201, ep201 = loadstring("\n\nreturn function(" .. varlist(201) .. ") end")
  assert(fp201 == nil and tostring(ep201):find("function at line 3 has more than 200 local variables", 1, true),
         "expected exact line 3 param limit error, got: " .. tostring(ep201))

  -- Method implicit `self` counts as local #1: 199 explicit params allowed, 200 rejected at exact line.
  local fm199 = assert(loadstring("\n\n\nlocal t = {}\nfunction t:m(" .. varlist(199) .. ") return self, a199 end\nreturn t"))()
  local s_self, s_199 = fm199:m(unpack(args200, 1, 199))
  assert(s_self == fm199 and s_199 == 199)

  local fm200, em200 = loadstring("\n\n\nlocal t = {}\nfunction t:m(" .. varlist(200) .. ") end")
  assert(fm200 == nil and tostring(em200):find("function at line 5 has more than 200 local variables", 1, true),
         "expected exact line 5 method param limit error, got: " .. tostring(em200))

  -- Sibling functions reset ls->vtop (500 functions x 150 locals = 75,000 > 65,536).
  local sib = { "local fns = {}\n" }
  local body150 = "local " .. varlist(150) .. " = 9; return a1\n"
  for i = 1, 500 do
    sib[#sib + 1] = "fns[" .. i .. "] = function() " .. body150 .. "end\n"
  end
  sib[#sib + 1] = "return fns[1]() + fns[500]()"
  local fsib = assert(loadstring(table.concat(sib), "@sibling_75k_locals"))
  sib = nil
  assert(fsib() == 18)
end

-- ============================================================================
-- 3. MAXSTACK = 250 function register slots (.lua, .luac transpiler, string.dump)
-- ============================================================================
do
  local locs200 = {}
  for i = 1, 200 do locs200[i] = "a" .. i end
  local decl200 = "local " .. table.concat(locs200, ",")

  -- 3a. 200 locals + 48-arg and 49-arg call in .lua source (250..251 slots with LJ_FR2=1).
  for _, k in ipairs({ 48, 49 }) do
    local ones = {}
    for i = 1, k do ones[i] = tostring(i) end
    local src = decl200 .. " = function(...) return select('#', ...), select(" .. k .. ", ...) end\n"
      .. "return a1(" .. table.concat(ones, ",") .. ")"
    local fn = assert(loadstring(src, "@slots_call_" .. k))
    local cnt, tailv = fn()
    assert(cnt == k and tailv == k)
  end

  -- 3b. 200 locals + 49-way concat (249 slots) -> string.dump() lazy scratch registers!
  local cats = {}
  for i = 1, 49 do cats[i] = "a1" end
  local cat_src = decl200 .. " = 'z'; return " .. table.concat(cats, "..")
  local cat_fn = assert(loadstring(cat_src, "@slots_concat_249"))
  assert(#cat_fn() == 49)
  local cat_dumped = assert(string.dump(cat_fn))
  local cat_reloaded = assert(loadstring(cat_dumped))
  assert(cat_reloaded() == ("z"):rep(49))

  -- 3c. Hand-assembled 250-slot Lua 5.1 .luac chunk (maxstacksize = 250) that:
  --     - uses R(249) via OP_CALL R(200), B=50 (49 args in R(201..249)), C=2
  --     - uses OP_GETTABLE with constant K(260) (>255, forcing scratch T->tmp0!)
  --     - uses OP_SELF R(200), R(0), R(1) (forcing scratch T->tmp2 when c >= a!)
  local hdr = string.sub(string.dump(function() end), 1, 12)
  local code51 = {}
  -- R(0) = parameter `t` (table with [260] = 777 and m = function(self, ...) return select('#', ...) end)
  -- R(1) = "m" (K(0))
  code51[#code51 + 1] = l51_abx(1, 1, 0)              -- LOADK R(1), K(0) ("m")
  -- OP_GETTABLE R(2), R(0), RK(260) -> in Lua 5.1, K>=256 must be LOADK'd first, or
  -- OP_LOADK R(249), K(260); OP_GETTABLE R(2), R(0), R(249)
  code51[#code51 + 1] = l51_abx(1, 249, 260)          -- LOADK R(249), K(260) (number 260)
  code51[#code51 + 1] = l51_abc(6, 2, 0, 249)         -- GETTABLE R(2), R(0), R(249)
  -- OP_SELF R(200), R(0), R(201) after loading "m" into R(201) -> triggers T->tmp2!
  code51[#code51 + 1] = l51_abx(1, 201, 0)            -- LOADK R(201), K(0) ("m")
  code51[#code51 + 1] = l51_abc(11, 200, 0, 201)      -- SELF R(200), R(0), R(201) (R(200)=t.m, R(201)=t)
  for r = 202, 249 do
    code51[#code51 + 1] = l51_abx(1, r, 1)            -- LOADK R(r), K(1) (number 1)
  end
  code51[#code51 + 1] = l51_abc(28, 200, 50, 2)       -- CALL R(200), B=50 (49 args: self + 48 ones), C=2 (1 result -> R(200))
  code51[#code51 + 1] = l51_abc(12, 200, 200, 2)      -- ADD R(200), R(200), R(2)
  code51[#code51 + 1] = l51_abc(30, 200, 2, 0)        -- RETURN R(200), B=2

  local kpool = {}
  -- K(0) = "m"
  kpool[#kpool + 1] = "\4" .. sizet_le(2) .. "m\0"
  -- K(1..260) = numbers 1..260 (IEEE-754 little-endian doubles via string.dump helper)
  -- Fast way: dump a small chunk or encode IEEE754? Even simpler: string constants K(2..259) + K(260) = "k260"!
  kpool[2] = "\4" .. sizet_le(2) .. "x\0"
  for ki = 2, 259 do
    kpool[ki + 1] = "\0" -- L51_TNIL (1 byte each!)
  end
  kpool[261] = "\4" .. sizet_le(5) .. "k260\0"

  local luac250 = table.concat({
    hdr,
    sizet_le(0),
    u32le(1), u32le(1),
    string.char(0, 1, 0, 250), -- nups=0, numparams=1, is_vararg=0, maxstacksize=250!
    u32le(#code51),
    table.concat(code51),
    u32le(261),
    table.concat(kpool),
    u32le(0),
    u32le(0), u32le(0), u32le(0),
  })
  local fn_luac250 = assert(loadstring(luac250))
  local obj = {
    k260 = 700,
    m = function(self, ...)
      assert(self.k260 == 700)
      return select("#", ...)
    end,
  }
  for iter = 1, 200 do
    assert(fn_luac250(obj) == 48 + 700)
  end
  local re_dumped = assert(string.dump(fn_luac250))
  assert(assert(loadstring(re_dumped))(obj) == 748)
end

-- ============================================================================
-- 4. LJ_MAX_XLEVEL = 200 syntactic nesting & multi-assignment LHS limits
-- ============================================================================
do
  assert(loadstring(("do "):rep(198) .. ("end "):rep(198)))
  local f_do, e_do = loadstring(("do "):rep(200) .. ("end "):rep(200))
  assert(f_do == nil and tostring(e_do):find("too many syntax levels", 1, true))

  assert(loadstring("local x = " .. ("("):rep(197) .. "1" .. (")"):rep(197)))
  local f_par, e_par = loadstring("local x = " .. ("("):rep(200) .. "1" .. (")"):rep(200))
  assert(f_par == nil and tostring(e_par):find("too many syntax levels", 1, true))

  local lhs198 = {}
  for i = 1, 198 do lhs198[i] = "a" end
  assert(loadstring("local a; " .. table.concat(lhs198, ",") .. " = 1"))
  lhs198[199], lhs198[200], lhs198[201] = "a", "a", "a"
  local f_asn, e_asn = loadstring("local a; " .. table.concat(lhs198, ",") .. " = 1")
  assert(f_asn == nil and e_asn ~= nil)
end

-- ============================================================================
-- 5. MAXTAGLOOP = 100 (__index & __newindex table chains across Interp & JIT)
-- ============================================================================
do
  local function make_chain(n)
    local t = {}
    t[n] = { x = 42 }
    for i = n - 1, 1, -1 do
      t[i] = setmetatable({}, { __index = t[i + 1], __newindex = t[i + 1] })
    end
    return t[1], t[n]
  end

  -- 100 tables (99 hops) must succeed.
  local head100, tail100 = make_chain(100)
  local acc = 0
  for i = 1, 200 do
    acc = acc + head100.x
    head100.y = i
  end
  assert(acc == 200 * 42 and tail100.y == 200)

  -- 101 tables (100 hops) must throw "loop in gettable" / "loop in settable".
  local head101 = make_chain(101)
  local okg, errg = pcall(function()
    local s = 0
    for i = 1, 200 do s = s + head101.x end
    return s
  end)
  assert(not okg and tostring(errg):find("loop in gettable", 1, true),
         "expected loop in gettable, got: " .. tostring(errg))

  local oks, errs = pcall(function()
    for i = 1, 200 do head101.y = i end
  end)
  assert(not oks and tostring(errs):find("loop in settable", 1, true),
         "expected loop in settable, got: " .. tostring(errs))
end

-- ============================================================================
-- 6. LUAI_MAXCCALLS = 200 (C stack overflow + +25 error-handler headroom)
--    & MJIT C-helper recursion safety (coroutine.resume, wrap, gsub, xpcall)
-- ============================================================================
do
  -- 6a. coroutine.resume chain (2 rounds to verify zero counter drift).
  local d_res1, d_res2
  for round = 1, 2 do
    local d = 0
    local function f()
      d = d + 1
      local co = coroutine.create(f)
      local ok, err = coroutine.resume(co)
      if not ok then error(err, 0) end
    end
    local ok, err = pcall(f)
    assert(not ok and tostring(err) == "C stack overflow",
           "unexpected coroutine.resume result: " .. tostring(err))
    assert(d >= 195 and d <= 200, "unexpected coroutine.resume depth: " .. tostring(d))
    if round == 1 then d_res1 = d else d_res2 = d end
  end
  assert(d_res1 == d_res2, "coroutine.resume depth drifted: " .. d_res1 .. " vs " .. d_res2)

  -- 6b. coroutine.wrap chain (2 rounds).
  local d_wrp1, d_wrp2
  for round = 1, 2 do
    local d = 0
    local function f()
      d = d + 1
      return coroutine.wrap(f)()
    end
    local ok, err = pcall(f)
    assert(not ok and tostring(err):find("C stack overflow", 1, true),
           "unexpected coroutine.wrap error: " .. tostring(err))
    if round == 1 then d_wrp1 = d else d_wrp2 = d end
  end
  assert(d_wrp1 == d_wrp2, "coroutine.wrap depth drifted: " .. d_wrp1 .. " vs " .. d_wrp2)

  -- 6c. string.gsub callback recursion (2 rounds + caller location prefix).
  local d_gs1, d_gs2
  for round = 1, 2 do
    local d = 0
    local function f()
      d = d + 1
      string.gsub("a", "a", f)
    end
    local ok, err = pcall(f)
    assert(not ok and tostring(err):find(": C stack overflow", 1, true),
           "expected located C stack overflow, got: " .. tostring(err))
    assert(d >= 195 and d <= 200, "unexpected gsub depth: " .. tostring(d))
    if round == 1 then d_gs1 = d else d_gs2 = d end
  end
  assert(d_gs1 == d_gs2, "gsub depth drifted: " .. d_gs1 .. " vs " .. d_gs2)

  -- 6d. xpcall error handler executes cleanly using +25 headroom at C stack overflow,
  --     and infinite C recursion inside error handler terminates with "error in error handling".
  local function c_boom() string.gsub("a", "a", c_boom) end
  local ok_xh, msg_xh = xpcall(c_boom, function(e)
    return (string.gsub(tostring(e), "C stack overflow", "HANDLED_CSTKOV"))
  end)
  assert(not ok_xh and tostring(msg_xh):find("HANDLED_CSTKOV", 1, true),
         "xpcall handler failed at C stack overflow: " .. tostring(msg_xh))

  local h_depth = 0
  local function bad_errh()
    h_depth = h_depth + 1
    string.gsub("a", "a", bad_errh)
  end
  local ok_bh, msg_bh = xpcall(c_boom, bad_errh)
  assert(not ok_bh and msg_bh == "error in error handling",
         "expected error in error handling, got: " .. tostring(msg_bh))
  assert(h_depth == 25, "expected +25 error-handler headroom, got: " .. tostring(h_depth))

  -- Verify post-error-handler C-call state is completely clean.
  assert((string.gsub("abc", "b", function() return "B" end)) == "aBc")

  -- 6e. MJIT NEEDSARG vararg recursion reaches LUAI_MAXCALLS (~20,000) cleanly.
  local v_depth = 0
  local function vrec(...)
    v_depth = v_depth + 1
    if arg[1] then return arg.n end
    local r = vrec(false)
    return r
  end
  for i = 1, 100 do assert(vrec(true, 1, 2) == 3) end
  v_depth = 0
  local ok_vr, err_vr = pcall(vrec, false)
  assert(not ok_vr and tostring(err_vr):find("stack overflow", 1, true))
  assert(v_depth >= 19950 and v_depth <= 20005, "unexpected NEEDSARG depth: " .. tostring(v_depth))
end

-- ============================================================================
-- 7. LUAI_MAXCSTACK = 8000, LUA_MAXCAPTURES = 32, LJ_MAX_PATDEPTH = 4096,
--    and LUA_IDSIZE = 60
-- ============================================================================
do
  -- unpack & string.byte around LUAI_MAXCSTACK = 8000
  local t = {}
  for i = 1, 7999 do t[i] = i end
  local function count_args(...) return select("#", ...) end
  assert(count_args(unpack(t)) == 7999)
  t[8000] = 8000
  local ok_u8000, err_u8000 = pcall(unpack, t)
  assert(not ok_u8000 and tostring(err_u8000):find("too many results to unpack", 1, true))

  local s8005 = ("A"):rep(8005)
  assert(count_args(string.byte(s8005, 1, 7997)) == 7997)
  local ok_b8001, err_b8001 = pcall(string.byte, s8005, 1, 8001)
  assert(not ok_b8001 and tostring(err_b8001):find("string slice too long", 1, true))

  -- LUA_MAXCAPTURES = 32
  local c32 = { string.match(("x"):rep(32), ("(x)"):rep(32)) }
  assert(#c32 == 32 and c32[1] == "x" and c32[32] == "x")
  local ok_c33, err_c33 = pcall(string.match, ("x"):rep(33), ("(x)"):rep(33))
  assert(not ok_c33 and tostring(err_c33):find("too many captures", 1, true))

  -- Pattern match recursion depth > 200 (DST Lua 5.1.4 parity) up to LJ_MAX_PATDEPTH = 4096
  for _, n in ipairs({ 200, 201, 600, 2500 }) do
    local m = string.match(("a"):rep(n), ("a?"):rep(n))
    assert(m and #m == n, "deep pattern match failed at n=" .. n)
  end
  local ok_p4100, err_p4100 = pcall(string.match, ("a"):rep(4100), ("a?"):rep(4100))
  assert(not ok_p4100 and tostring(err_p4100):find("pattern too complex", 1, true))

  -- LUA_IDSIZE = 60 short_src formatting (matches PUC-Rio Lua 5.1 luaO_chunkid)
  local fn_at = assert(loadstring("return debug.getinfo(1, 'S').short_src", "@" .. ("p"):rep(100)))
  assert(fn_at() == "..." .. ("p"):rep(52))
  local fn_eq = assert(loadstring("return debug.getinfo(1, 'S').short_src", "=" .. ("q"):rep(100)))
  assert(fn_eq() == ("q"):rep(59))
  local fn_str = assert(loadstring("return debug.getinfo(1, 'S').short_src", ("r"):rep(100)))
  assert(fn_str() == '[string "' .. ("r"):rep(43) .. '..."]')
end

print("DST_LIMITS_PARITY_OK")
