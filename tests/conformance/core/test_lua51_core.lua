-- StarveJIT Conformance Suite: Core Lua 5.1 Language & Standard Library

-- 1. Types, arithmetic, coercion, IEEE-754 edge cases
assert(type(nil) == "nil" and type(true) == "boolean" and type(1) == "number")
assert(type("a") == "string" and type({}) == "table" and type(print) == "function")
assert(type(coroutine.create(function() end)) == "thread")

assert(10 + 5 == 15 and 10 - 5 == 5 and 10 * 5 == 50 and 10 / 4 == 2.5)
assert(10 % 3 == 1 and (-10) % 3 == 2 and 2 ^ 10 == 1024 and -(-7) == 7)
assert("10" + "2.5" == 12.5 and "15" - 3 == 12)
local nan = 0 / 0
assert(nan ~= nan and not (nan == nan) and not (nan < 0) and not (nan <= 0) and not (nan > 0) and not (nan >= 0))
local pz = 0.0
local nz = -pz
assert(nz == pz and 1 / nz == -math.huge and 1 / pz == math.huge)

-- 2. Lexical scoping, closures, open/closed upvalues, mutual recursion
do
  local funcs = {}
  for i = 1, 5 do
    local captured = i * 10
    funcs[i] = function(d)
      captured = captured + d
      return captured
    end
  end
  assert(funcs[1](1) == 11 and funcs[5](2) == 52 and funcs[1](3) == 14)
end

do
  local even, odd
  function even(n) if n == 0 then return true end return odd(n - 1) end
  function odd(n) if n == 0 then return false end return even(n - 1) end
  assert(even(200) == true and odd(201) == true)
end

-- 3. Metatables & every metamethod
do
  local mt = {
    __add = function(a, b) return setmetatable({ v = a.v + b.v }, getmetatable(a)) end,
    __sub = function(a, b) return setmetatable({ v = a.v - b.v }, getmetatable(a)) end,
    __mul = function(a, b) return setmetatable({ v = a.v * b.v }, getmetatable(a)) end,
    __div = function(a, b) return setmetatable({ v = a.v / b.v }, getmetatable(a)) end,
    __mod = function(a, b) return setmetatable({ v = a.v % b.v }, getmetatable(a)) end,
    __pow = function(a, b) return setmetatable({ v = a.v ^ b.v }, getmetatable(a)) end,
    __unm = function(a) return setmetatable({ v = -a.v }, getmetatable(a)) end,
    __concat = function(a, b) return tostring(a.v) .. ":" .. tostring(b.v) end,
    __eq = function(a, b) return a.v == b.v end,
    __lt = function(a, b) return a.v < b.v end,
    __le = function(a, b) return a.v <= b.v end,
    __call = function(a, x) return a.v + x end,
    __tostring = function(a) return "Box(" .. a.v .. ")" end,
    __index = function(a, k) if k == "double" then return a.v * 2 end end,
    __newindex = function(a, k, val) rawset(a, "set_" .. k, val) end,
  }
  local a = setmetatable({ v = 10 }, mt)
  local b = setmetatable({ v = 3 }, mt)
  assert((a + b).v == 13 and (a - b).v == 7 and (a * b).v == 30)
  assert((a % b).v == 1 and (b ^ b).v == 27 and (-b).v == -3)
  assert((a .. b) == "10:3" and a ~= b and b < a and b <= a and not (a < b))
  assert(a(5) == 15 and tostring(a) == "Box(10)" and a.double == 20)
  a.foo = 99
  assert(a.set_foo == 99)
end

-- 4. Coroutines & yielding across calls
do
  local co = coroutine.create(function(x)
    local y = coroutine.yield(x + 1)
    local z = coroutine.yield(y * 2)
    return z + 10
  end)
  local ok1, r1 = coroutine.resume(co, 5)
  local ok2, r2 = coroutine.resume(co, 7)
  local ok3, r3 = coroutine.resume(co, 3)
  assert(ok1 and r1 == 6 and ok2 and r2 == 14 and ok3 and r3 == 13)
  assert(coroutine.status(co) == "dead")
end

-- 5. Weak tables
do
  local wk = setmetatable({}, { __mode = "k" })
  local wv = setmetatable({}, { __mode = "v" })
  do
    local k = {}
    local v = {}
    wk[k] = "alive"
    wv["k"] = v
  end
  collectgarbage("collect")
  collectgarbage("collect")
  assert(next(wk) == nil and next(wv) == nil)
end

-- 6. String patterns, gsub, gmatch, gfind, format
do
  assert(string.gfind == string.gmatch)
  local words = {}
  for w in string.gfind("one two three", "%a+") do words[#words + 1] = w end
  assert(table.concat(words, "-") == "one-two-three")
  assert(string.gsub("hello world", "(%w+)", function(w) return w:upper() end) == "HELLO WORLD")
  assert(string.format("%04d %.2f %s", 7, 3.14159, "ok") == "0007 3.14 ok")
end

-- 7. Table library & Lua 5.1 compat APIs
do
  local t = { 5, 2, 8, 1, 9 }
  assert(table.getn(t) == 5 and table.maxn(t) == 5)
  table.sort(t)
  assert(table.concat(t, ",") == "1,2,5,8,9")
  table.insert(t, 2, 99)
  assert(table.remove(t, 2) == 99)
  assert(not pcall(table.setn, t, 3))
  local a, b, c = unpack({ 10, 20, 30 })
  assert(a == 10 and b == 20 and c == 30)
end

-- 8. Math library & Lua 5.1 compat APIs + LuaBitOp (bit.*)
do
  assert(math.mod == math.fmod)
  assert(math.pow(2, 8) == 256)
  assert(math.abs(math.atan2(1, 1) - math.pi / 4) < 1e-12)
  assert(math.log10(1000) == 3)
  assert(type(bit) == "table")
  assert(bit.band(0xF0, 0x3C) == 0x30)
  assert(bit.bor(0xF0, 0x0F) == 0xFF)
  assert(bit.bxor(0xAA, 0xFF) == 0x55)
  assert(bit.lshift(1, 8) == 256 and bit.rshift(256, 8) == 1)
end

-- 9. Varargs, select, nested multires, table constructors
do
  local function h() return 3, 4, 5 end
  local function g(a, ...) return a * 10, ... end
  local function f(a, b, c, d, e) return a + b + c + d + e end
  assert(f(1, g(2, h())) == 33)
  assert(select("#", 1, nil, 3, nil) == 4)
  assert(select(3, 10, 20, 30, 40) == 30)
  local arr = { 10, 20, h() }
  assert(#arr == 5 and arr[1] == 10 and arr[5] == 5)
end

-- 10. module() & package.loaders (Lua 5.1!)
do
  assert(type(package.loaders) == "table" and #package.loaders >= 4)
  local env_saved = getfenv(1)
  local function mkmod()
    module("sj_test_mod_51", package.seeall)
    answer = 42
  end
  mkmod()
  assert(package.loaded.sj_test_mod_51.answer == 42)
  assert(_G.sj_test_mod_51.answer == 42)
  _G.sj_test_mod_51 = nil
  package.loaded.sj_test_mod_51 = nil
  setfenv(1, env_saved)
end

print("CONFORMANCE_LUA51_CORE_OK")
