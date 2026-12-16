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
-- STARVEJIT-1W/1X/1Z/20..28: asm_fuseloadk64 vs emit_loadk64 mctoporig parity
-- When a trace has per-trace cold stubs (sj_cold_base != NULL via inlined call
-- or IR_RETF) AND high FPR pressure (<=1 free XMM reg), an out-of-2GB IR_KNUM
-- interned at as->mcbot (Win64 high-VA MCode slabs) must use as->mctoporig in
-- BOTH emit_loadk64 and asm_fuseloadk64; mismatching as->mctop reads either
-- below the MCode slab (0xC0000005) or garbage constants above mcbot.
-- =========================================================================
do
  local sj = package.loaded.starvejit or package.loaded.jit
  -- Case A: Inlined Lua call (sj_max_fdepth > 0 -> 32B cold stub) + 16 live FPRs
  -- sharing non-zero IR_KNUM constants across both fused ops and unfused loads.
  local function step_call(x)
    return x * 1.25 - 0.375
  end
  local function run_k64_call(n)
    local a1, a2, a3, a4 = 1.5, 2.5, 3.5, 4.5
    local a5, a6, a7, a8 = 5.5, 6.5, 7.5, 8.5
    local a9, a10, a11, a12 = 9.5, 10.5, 11.5, 12.5
    local a13, a14, a15, a16 = 13.5, 14.5, 15.5, 16.5
    local out = {}
    for i = 1, n do
      local v = step_call(i)
      a1  = a1  + v - 0.125
      a2  = a2  + v * 1.25
      a3  = a3  + v / 2.5
      a4  = a4  - 0.375 + a1 * 0.125
      a5  = a5  + a2 * 0.25 - 0.125
      a6  = a6  + a3 / 2.5 + 1.25
      a7  = a7  + a4 - 0.375
      a8  = a8  + a5 * 0.125
      a9  = a9  + a6 / 2.5
      a10 = a10 + a7 - 1.25
      a11 = a11 + a8 + 0.375
      a12 = a12 + a9 * 0.25
      a13 = a13 + a10 - 0.125
      a14 = a14 + a11 / 2.5
      a15 = a15 + a12 * 1.25
      a16 = a16 + a13 - 0.375
      out[1] = 0.125
      out[2] = 1.25
      out[3] = 2.5
      out[4] = 0.375
      out[5] = 0.25
    end
    return a1 + a2 + a3 + a4 + a5 + a6 + a7 + a8 +
           a9 + a10 + a11 + a12 + a13 + a14 + a15 + a16 +
           out[1] + out[2] + out[3] + out[4] + out[5]
  end

  -- Case B: Down-recursion (IR_RETF + calldepth cold stubs -> 52B+ cold_res)
  -- with 16 live FPRs sharing IR_KNUM across fused ops and unfused loads.
  local function run_k64_retf(depth, x)
    if depth <= 0 then
      return x * 1.25 - 0.375
    end
    local r = run_k64_retf(depth - 1, x + 0.125)
    local b1, b2, b3, b4 = r + 0.125, r * 1.25, r / 2.5, r - 0.375
    local b5, b6, b7, b8 = b1 + 0.25, b2 - 0.125, b3 + 1.25, b4 / 2.5
    local b9, b10, b11, b12 = b5 * 0.125, b6 + 0.375, b7 - 0.25, b8 * 1.25
    local b13, b14, b15, b16 = b9 / 2.5, b10 - 0.125, b11 + 1.25, b12 - 0.375
    return (b1 + b2 + b3 + b4 + b5 + b6 + b7 + b8 +
            b9 + b10 + b11 + b12 + b13 + b14 + b15 + b16) * 0.0625
  end

  -- Exact PUC-Rio Lua 5.1 reference values (catches both Win64 AV & silent k64 skew).
  local expected_call = 13877066915.051016
  local ref_retf = run_k64_retf(6, 1.0)
  for iter = 1, 3 do
    if sj and sj.flush then sj.flush() end
    local v_call = run_k64_call(120)
    assert(v_call == v_call and math.abs(v_call - expected_call) < 1e-3,
           "k64_call mismatch: got=" .. tostring(v_call) .. " exp=" .. tostring(expected_call))
    if sj and sj.flush then sj.flush() end
    local acc = 0
    for j = 1, 150 do
      local vr = run_k64_retf(6, 1.0)
      assert(vr == vr and math.abs(vr - ref_retf) < 1e-9,
             "k64_retf mismatch at j=" .. j .. ": got=" .. tostring(vr) .. " exp=" .. tostring(ref_retf))
      acc = acc + vr
    end
    assert(acc == acc)
  end
end

-- =========================================================================
-- v1.1.5: Traced table.remove(t, pos) -> vm_tab_remove_shift_fast (r8d len)
-- Guards against >2 GiB Win64 emit_call_() RAX clobber + loop r8d modset.
-- =========================================================================
do
  local sj = rawget(_G, "starvejit")

  -- Case 1: Front removal (const pos=1, dynamic len) under high GPR pressure.
  local function drain_front(n)
    local t = {}
    for i = 1, n do t[i] = i * 3 + 1 end
    local sum = 0
    local g1, g2, g3, g4, g5 = 1, 2, 3, 4, 5
    local g6, g7, g8, g9, g10 = 6, 7, 8, 9, 10
    for step = 1, n do
      local v = table.remove(t, 1)
      sum = sum + v * step
      -- Keep all 10 integer GPRs live across the traced remove_shift stub.
      g1 = g1 + 1; g2 = g2 + 2; g3 = g3 + 3; g4 = g4 + 4; g5 = g5 + 5
      g6 = g6 + 6; g7 = g7 + 7; g8 = g8 + 8; g9 = g9 + 9; g10 = g10 + 10
    end
    assert(#t == 0 and rawget(t, 1) == nil, "drain_front leftover")
    local gsum = g1 + g2 + g3 + g4 + g5 + g6 + g7 + g8 + g9 + g10
    return sum, gsum
  end

  -- Case 2: Dynamic middle & near-end removal + exact element & nil-tail verification.
  local function remove_middle_and_tail(iters)
    local t = {}
    for i = 1, 32 do t[i] = i end
    local acc = 0
    for k = 1, iters do
      -- Refill up to 32 items, then remove at pos=1, mid, n-1, and n (tail).
      for i = #t + 1, 32 do t[i] = k * 100 + i end
      local v1 = table.remove(t, 1)
      local mid = math.floor(#t / 2)
      local v2 = table.remove(t, mid)
      local near = #t - 1
      local v3 = table.remove(t, near)
      local tail_pos = #t
      local v4 = table.remove(t, tail_pos)
      assert(#t == 28, "unexpected len after 4 removals: " .. tostring(#t))
      assert(rawget(t, 29) == nil and rawget(t, 30) == nil and
             rawget(t, 31) == nil and rawget(t, 32) == nil,
             "nil tail corruption after traced table.remove")
      acc = acc + v1 + v2 + v3 + v4
    end
    return acc, #t, t[1], t[#t]
  end

  -- Case 3: Repeated in-place shift on fixed-length array (insert at end, remove at pos).
  local function sliding_window(n, pos)
    local t = {}
    for i = 1, 16 do t[i] = i end
    local acc = 0
    for i = 1, n do
      t[#t + 1] = i + 100
      local v = table.remove(t, pos)
      acc = acc + v
    end
    assert(#t == 16 and rawget(t, 17) == nil, "sliding_window len/tail mismatch")
    local rem = 0
    for i = 1, 16 do rem = rem + t[i] end
    return acc, rem
  end

  local exp_sum1, exp_gsum1 = 0, 55 + 55 * 120
  for step = 1, 120 do exp_sum1 = exp_sum1 + (step * 3 + 1) * step end

  for round = 1, 3 do
    if sj and sj.flush then sj.flush() end
    local s1, g1 = drain_front(120)
    assert(s1 == exp_sum1 and g1 == exp_gsum1,
           "drain_front mismatch: s1=" .. tostring(s1) .. " g1=" .. tostring(g1))

    if sj and sj.flush then sj.flush() end
    local acc2, len2, first2, last2 = remove_middle_and_tail(150)
    assert(len2 == 28 and first2 > 0 and last2 > 0 and acc2 > 0,
           "remove_middle_and_tail mismatch")

    -- Verify sliding_window at pos=1, pos=8, pos=16, pos=17 (pos==len).
    for _, pos in ipairs({1, 8, 16, 17}) do
      if sj and sj.flush then sj.flush() end
      local acc3, rem3 = sliding_window(200, pos)
      local total_in = (16 * 17) / 2 + 200 * 100 + (200 * 201) / 2
      assert(acc3 + rem3 == total_in,
             "sliding_window conservation failed at pos=" .. pos ..
             " got=" .. tostring(acc3 + rem3) .. " exp=" .. tostring(total_in))
    end
  end
end

-- =========================================================================
-- Klei / PUC-Rio Lua 5.1.4 luaO_chunkid (short_src) exact boundary parity
-- =========================================================================
do
  local function mk(n, ch)
    return string.rep(ch or "a", n)
  end

  -- 1. Plain string chunks: max = LUA_IDSIZE - sizeof(" [string \"...\"] ") = 60 - 17 = 43.
  for _, n in ipairs({0, 1, 42, 43, 44, 45, 47, 52, 53, 56, 60, 80}) do
    local name = mk(n, "s")
    local fn = assert(loadstring("return 1", name))
    local info = debug.getinfo(fn, "S")
    local exp = (n <= 43) and ('[string "' .. name .. '"]')
                          or  ('[string "' .. name:sub(1, 43) .. '..."]')
    assert(info.short_src == exp,
           string.format("plain len=%d: got %q, exp %q", n, info.short_src, exp))

    -- Runtime error location uses the exact same short_src.
    local efn = assert(loadstring("error('BOOM')", name))
    local ok, err = pcall(efn)
    assert(not ok and err == exp .. ":1: BOOM",
           string.format("plain err len=%d: got %q", n, tostring(err)))

    -- Syntax error location uses PUC-Rio 5.1.4 MAXSRC=80 (80 - 17 = 63).
    local exp_lex = (n <= 63) and ('[string "' .. name .. '"]')
                              or  ('[string "' .. name:sub(1, 63) .. '..."]')
    local sfn, serr = loadstring("return @", name)
    assert(sfn == nil and serr:sub(1, #exp_lex + 3) == exp_lex .. ":1:",
           string.format("plain syn len=%d: got %q, exp prefix %q", n, tostring(serr), exp_lex))
  end

  -- 2. Plain string chunks stop ONLY at '\n' or '\r' (preserving '\t' and other ctrl chars).
  do
    local tab_cases = {
      { "a\tb", '[string "a\tb"]' },
      { "a\001b", '[string "a\001b"]' },
      { mk(20, "x") .. "\t" .. mk(22, "y"), '[string "' .. mk(20, "x") .. "\t" .. mk(22, "y") .. '"]' },
      { mk(20, "x") .. "\t" .. mk(23, "y"), '[string "' .. mk(20, "x") .. "\t" .. mk(22, "y") .. '..."]' },
      { "a\nb", '[string "a..."]' },
      { "a\rb", '[string "a..."]' },
      { "\nabc", '[string "..."]' },
      { "\rabc", '[string "..."]' },
      { mk(43, "k") .. "\n", '[string "' .. mk(43, "k") .. '..."]' },
      { mk(43, "k") .. "\r", '[string "' .. mk(43, "k") .. '..."]' },
      { mk(42, "k") .. "\n" .. "z", '[string "' .. mk(42, "k") .. '..."]' },
    }
    for _, tc in ipairs(tab_cases) do
      local fn = assert(loadstring("return 1", tc[1]))
      local got = debug.getinfo(fn, "S").short_src
      assert(got == tc[2], string.format("ctrl %q: got %q, exp %q", tc[1], got, tc[2]))
    end
  end

  -- 3. '@' file chunks: max = LUA_IDSIZE - sizeof(" '...' ") = 60 - 8 = 52.
  for _, n in ipairs({0, 1, 42, 43, 44, 45, 47, 52, 53, 56, 60, 80}) do
    local body = ""
    for i = 1, n do body = body .. string.char(97 + ((i - 1) % 26)) end
    local fn = assert(loadstring("return 1", "@" .. body))
    local info = debug.getinfo(fn, "S")
    local exp = (n <= 52) and body or ("..." .. body:sub(n - 52 + 1))
    assert(info.short_src == exp,
           string.format("@file len=%d: got %q, exp %q", n, info.short_src, exp))
  end

  -- 4. '=' custom chunks: verbatim up to LUA_IDSIZE - 1 = 59 bytes.
  for _, n in ipairs({0, 1, 42, 43, 44, 45, 47, 52, 53, 56, 59, 60, 75}) do
    local body = ""
    for i = 1, n do body = body .. string.char(65 + ((i - 1) % 26)) end
    local fn = assert(loadstring("return 1", "=" .. body))
    local info = debug.getinfo(fn, "S")
    local exp = body:sub(1, 59)
    assert(info.short_src == exp,
           string.format("=custom len=%d: got %q, exp %q", n, info.short_src, exp))
  end
end

-- =========================================================================
-- VM P2-1: Huge decimal exponents (PUC-Rio Lua 5.1.4 strtod overflow/underflow)
-- =========================================================================
do
  assert(assert(loadstring("return 1e1048576"))() == math.huge)
  assert(assert(loadstring("return -1e1048576"))() == -math.huge)
  assert(assert(loadstring("return 1e-1048576"))() == 0)
  assert(assert(loadstring("return 0e1048576"))() == 0)
  assert(assert(loadstring("return 1e999999999999"))() == math.huge)
  assert(assert(loadstring("return 1e-999999999999"))() == 0)
  assert(tonumber("1e1048576") == math.huge)
  assert(tonumber("-1e1048576") == -math.huge)
  assert(tonumber("1e-1048576") == 0)
  assert(tonumber("0e1048576") == 0)
  assert(loadstring("return 1e1048576abc") == nil)
  assert(tonumber("1e1048576abc") == nil)
  -- VM R2 P2-1: Huge cancelling displacements must not saturate into wrong finite values
  assert(tonumber("0." .. string.rep("0", 1048574) .. "1e10485760") == math.huge)
  assert(tonumber("-0." .. string.rep("0", 1048574) .. "1e10485760") == -math.huge)
  assert(tonumber("0." .. string.rep("0", 1048574) .. "0e10485760") == 0)
  do
    local z_neg = tonumber("-0." .. string.rep("0", 1048574) .. "0e10485760")
    assert(z_neg == 0 and 1 / z_neg == -math.huge)
  end
  assert(tonumber("1" .. string.rep("0", 1048574) .. "e-10485760") == 0)
  do
    local u_neg = tonumber("-1" .. string.rep("0", 1048574) .. "e-10485760")
    assert(u_neg == 0 and 1 / u_neg == -math.huge)
  end
  assert(tonumber("0." .. string.rep("0", 1048574) .. "1e1048576") == 10)
  assert(tonumber("0." .. string.rep("0", 1048574) .. "1e10485760abc") == nil)
  -- Carbon HD-5 + VM R3 P2-3: >= 1,048,576 fractional zeros must NOT fail before exponent/underflow
  assert(tonumber("0." .. string.rep("0", 1048576) .. "1") == 0)
  assert(tonumber("0." .. string.rep("0", 1048576) .. "1e1048577") == 1)
  assert(tonumber("0." .. string.rep("0", 1048576) .. "1e10485760") == math.huge)
  assert(tonumber("-0." .. string.rep("0", 1048576) .. "1e10485760") == -math.huge)
  assert(tonumber("0." .. string.rep("0", 1048576) .. "1e1048577abc") == nil)
end

-- =========================================================================
-- VM P2-3: Main chunk lastlinedefined == 0 (PUC-Rio Lua 5.1.4 parity)
-- =========================================================================
do
  local src = "local a = 1\nlocal b = 2\nlocal function inner()\n  return a + b\nend\nreturn inner\n"
  local main_fn = assert(loadstring(src, "=p23_chunk"))
  local minfo = debug.getinfo(main_fn, "S")
  assert(minfo.what == "main" and minfo.linedefined == 0 and minfo.lastlinedefined == 0,
         string.format("P2-3 main chunk mismatch: what=%s line=%d last=%d",
                       tostring(minfo.what), minfo.linedefined, minfo.lastlinedefined))
  local inner_fn = main_fn()
  local iinfo = debug.getinfo(inner_fn, "S")
  assert(iinfo.what == "Lua" and iinfo.linedefined == 3 and iinfo.lastlinedefined == 5,
         string.format("P2-3 inner func mismatch: what=%s line=%d last=%d",
                       tostring(iinfo.what), iinfo.linedefined, iinfo.lastlinedefined))
  -- Verify string.dump round-trip preserves main lastlinedefined == 0 too.
  local dumped = string.dump(main_fn)
  local reloaded = assert(loadstring(dumped, "=p23_reloaded"))
  local rinfo = debug.getinfo(reloaded, "S")
  assert(rinfo.what == "main" and rinfo.linedefined == 0 and rinfo.lastlinedefined == 0,
         string.format("P2-3 reloaded main mismatch: what=%s line=%d last=%d",
                       tostring(rinfo.what), rinfo.linedefined, rinfo.lastlinedefined))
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
