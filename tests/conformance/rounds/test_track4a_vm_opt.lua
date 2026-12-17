-- Track 4A Conformance & Stress Test:
--   1. string.lower / string.upper O(1) zero-alloc SWAR fast path (interp + JIT)
--   2. recff_string_find generic "[^X]*$" and "[^X]+$" pattern support
--   3. Dynamic lazy SJPIC (growth 32->64->128->256->512, SJPIC_MAX=256)
--   4. Side-trace maxside blacklisting + short inner-loop unrolling
--   5. Slab trimming beyond 512 chunks (>32 MB single size class)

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

-- Reference ASCII lower/upper for exact byte-by-byte verification.
local function ref_lower(s)
  s = tostring(s)
  local t = {}
  for i = 1, #s do
    local b = string.byte(s, i)
    if b >= 65 and b <= 90 then b = b + 32 end
    t[i] = string.char(b)
  end
  return table.concat(t)
end

local function ref_upper(s)
  s = tostring(s)
  local t = {}
  for i = 1, #s do
    local b = string.byte(s, i)
    if b >= 97 and b <= 122 then b = b - 32 end
    t[i] = string.char(b)
  end
  return table.concat(t)
end

-- ============================================================================
-- 1. string.lower / string.upper O(1) zero-alloc fast path
-- ============================================================================
do
  -- All 256 byte values individually and combined
  local all_bytes = {}
  for b = 0, 255 do all_bytes[b + 1] = string.char(b) end
  local all256 = table.concat(all_bytes)

  local cases = {
    "",
    "a", "A", "z", "Z", "@", "[", "`", "{", "\0", "\127", "\128", "\255",
    string.char(0xC1, 0xDA, 0xE1, 0xFA), -- high-bit set ('A'|0x80 etc.)
    "locomotor",
    "COMBAT",
    "health",
    "1234567890_!@#$%^&*()",
    "1234567", "12345678", "123456789",
    "abcdefgH", "abcdefghI", "ABCDEFGh", "ABCDEFGHi",
    "0123456789abcdef",
    "0123456789abcdeF",
    "0123456789ABCDEF",
    "0123456789ABCDEf",
    string.rep("x", 127),
    string.rep("x", 128),
    string.rep("x", 129),
    string.rep("x", 127) .. "Z",
    string.rep("x", 128) .. "Z",
    string.rep("X", 127) .. "z",
    string.rep("X", 128) .. "z",
    string.rep("ab\0cd\193\225", 40),
    string.rep("AB\0CD\193\225", 40),
    all256,
  }

  local exp_lo, exp_up = {}, {}
  for i = 1, #cases do
    exp_lo[i] = ref_lower(cases[i])
    exp_up[i] = ref_upper(cases[i])
  end

  -- Run hot loop so JIT compiles string.lower and string.upper
  for rep = 1, 200 do
    for i = 1, #cases do
      local lo = string.lower(cases[i])
      local up = string.upper(cases[i])
      assert(lo == exp_lo[i], "lower mismatch at case " .. i)
      assert(up == exp_up[i], "upper mismatch at case " .. i)
    end
  end

  -- Non-string coercion + constant folding inside JIT trace
  local n_ok = 0
  for rep = 1, 120 do
    assert(string.lower(12345) == "12345")
    assert(string.upper(42.5) == "42.5")
    assert(string.lower("HELLO_WORLD") == "hello_world")
    assert(string.upper("hello_world") == "HELLO_WORLD")
    n_ok = n_ok + 1
  end
  assert(n_ok == 120)

  -- Concatenation interaction with tmpbuf (both <=128 and >128 bytes)
  local long_mix = string.rep("abc", 60) .. "XYZ"
  local long_low = string.rep("abc", 60) .. "xyz"
  local long_up = string.rep("ABC", 60) .. "XYZ"
  for rep = 1, 120 do
    local s1 = "pre:" .. string.lower(long_mix) .. ":post"
    local s2 = "pre:" .. string.upper(long_mix) .. ":post"
    local s3 = "pre:" .. string.lower("locomotor") .. ":post"
    assert(s1 == "pre:" .. long_low .. ":post")
    assert(s2 == "pre:" .. long_up .. ":post")
    assert(s3 == "pre:locomotor:post")
  end

  -- Zero-allocation verification for already-lowercased / uppercased strings
  if jit_on then
    local lows = { "locomotor", "combat", "health", "inventory", "workable", "sanity" }
    local ups  = { "LOCOMOTOR", "COMBAT", "HEALTH", "INVENTORY", "WORKABLE", "SANITY" }
    -- Warm up
    local dummy = 0
    for rep = 1, 200 do
      for i = 1, #lows do
        if string.lower(lows[i]) == lows[i] then dummy = dummy + 1 end
        if string.upper(ups[i]) == ups[i] then dummy = dummy + 1 end
      end
    end
    collectgarbage("collect")
    local mem_before = collectgarbage("count")
    for rep = 1, 5000 do
      for i = 1, #lows do
        if string.lower(lows[i]) == lows[i] then dummy = dummy + 1 end
        if string.upper(ups[i]) == ups[i] then dummy = dummy + 1 end
      end
    end
    local mem_after = collectgarbage("count")
    assert(dummy == (200 + 5000) * #lows * 2)
    assert(mem_after - mem_before < 4,
           string.format("expected zero-alloc string.lower/upper, grew by %.2f KB", mem_after - mem_before))
  end
end

-- ============================================================================
-- 2. recff_string_find generic "[^X]*$" and "[^X]+$" pattern support
-- ============================================================================
do
  local function ref_find_notchar_end(s, ch, is_plus, init)
    s = tostring(s)
    local len = #s
    local st = init or 1
    if st < 0 then st = len + st + 1 end
    if st < 1 then st = 1 end
    if st > len + 1 then st = len + 1 end
    -- Find rightmost occurrence of ch in s[st..len]
    local last = st - 1
    for i = len, st, -1 do
      if string.byte(s, i) == ch then
        last = i
        break
      end
    end
    local mstart = last + 1
    if is_plus and mstart > len then
      return nil, nil
    end
    return mstart, len
  end

  local subjects = {
    "", "a", "/", "//", "a/", "/a", "abc", "a/b/c",
    "prefabs/wilson", "/a/b/", "a\0b/c\0d", "a/b\0", "a.b.c", "foo:bar:baz",
    "no_delim_at_all_1234567890", "dash-a-b-c",
  }
  local inits = { nil, 1, 2, 3, 5, 100, 0, -1, -2, -3, -100 }
  local delims = { "/", ".", ":", "-", "_" }

  -- Star pattern: "[^X]*$"
  for _, d in ipairs(delims) do
    local pat = "[^" .. d .. "]*$"
    local ch = string.byte(d, 1)
    for rep = 1, 80 do
      for _, s in ipairs(subjects) do
        for _, init in ipairs(inits) do
          local a, b
          if init == nil then
            a, b = string.find(s, pat)
          else
            a, b = string.find(s, pat, init)
          end
          local ea, eb = ref_find_notchar_end(s, ch, false, init)
          assert(a == ea and b == eb,
                 string.format("find(%q, %q, %s): got %s,%s exp %s,%s",
                               s, pat, tostring(init), tostring(a), tostring(b),
                               tostring(ea), tostring(eb)))
        end
      end
    end
  end

  -- Plus pattern: "[^X]+$"
  for _, d in ipairs(delims) do
    local pat = "[^" .. d .. "]+$"
    local ch = string.byte(d, 1)
    for rep = 1, 80 do
      for _, s in ipairs(subjects) do
        for _, init in ipairs(inits) do
          local a, b
          if init == nil then
            a, b = string.find(s, pat)
          else
            a, b = string.find(s, pat, init)
          end
          local ea, eb = ref_find_notchar_end(s, ch, true, init)
          assert(a == ea and b == eb,
                 string.format("find+(%q, %q, %s): got %s,%s exp %s,%s",
                               s, pat, tostring(init), tostring(a), tostring(b),
                               tostring(ea), tostring(eb)))
        end
      end
    end
  end

  -- Number coercion & SpawnPrefab idiom
  for rep = 1, 100 do
    local a, b = string.find(12345, "[^3]*$")
    assert(a == 4 and b == 5)
    local s1 = "prefabs/spider"
    local i1, j1 = string.find(s1, "[^/]*$")
    assert(string.sub(s1, i1, j1) == "spider")
    local s2 = "wilson"
    local i2, j2 = string.find(s2, "[^/]*$")
    assert(string.sub(s2, i2, j2) == "wilson")
  end

  -- Patterns that must still fall back to full Lua pattern matcher
  for rep = 1, 80 do
    local a, b = string.find("hello world", "[^%s]*$")
    assert(a == 7 and b == 11)
    local c, d = string.find("abc]def", "[^]]*$")
    assert(c == 5 and d == 7)
    local e, f = string.find("a/b/c", "[^/]-$")
    assert(e == 5 and f == 5)
    local g, h = string.find("a/b/c", "[^/a]*$")
    assert(g == 5 and h == 5)
  end

  -- Profiler verification: ZERO NYI aborts on hot string.find(name, "[^/]*$")!
  if jit_on and prof then
    jit.flush()
    assert(prof.start({ sample_us = 0, alloc_bytes = 0, label = "t4a_strfind" }) == true)
    local names = { "wilson", "prefabs/spider", "beefalo", "a/b/c/deerclops", "trailing/", "" }
    local total = 0
    for rep = 1, 300 do
      for i = 1, #names do
        local a, b = string.find(names[i], "[^/]*$")
        total = total + a + b
      end
    end
    local sum = prof.stop()
    assert(total > 0)
    assert(sum.jit.compiles >= 1, "expected string.find([^/]*$) loop to compile")
    assert(sum.jit.aborts == 0,
           string.format("expected 0 aborts on string.find([^/]*$), got %d", sum.jit.aborts))
  end
end

-- ============================================================================
-- 3. Dynamic Lazy SJPIC (growth 32->64->128->256->512, SJPIC_MAX=256)
-- ============================================================================
do
  local function test_poly_n(ncls, reps)
    local fns = {}
    for c = 1, ncls do
      fns[c] = assert(loadstring(string.format(
        "return function(x) return x * 2 + %d end", c)))()
    end

    if jit_on and prof then
      jit.flush()
      assert(prof.start({ sample_us = 0, alloc_bytes = 0, label = "t4a_pic_" .. ncls }) == true)
    end

    local sum = 0
    for r = 1, reps do
      for i = 1, ncls do
        local x = (i == 5) and -r or (r + 0.25)
        sum = sum + fns[i](x)
      end
      if r == math.floor(reps / 2) then
        collectgarbage("collect")
      end
    end

    local expected = 0
    for r = 1, reps do
      for i = 1, ncls do
        local x = (i == 5) and -r or (r + 0.25)
        expected = expected + x * 2 + i
      end
    end
    assert(sum == expected,
           string.format("PIC(%d) sum mismatch: %s vs %s", ncls, tostring(sum), tostring(expected)))

    if jit_on and prof then
      local psum = prof.stop()
      assert(psum.jit.pic_promoted >= 1, "expected PIC promotion for ncls=" .. ncls)
      assert(psum.jit.pic_inserts >= math.floor(ncls * 0.8),
             string.format("expected >= %d PIC inserts for ncls=%d, got %d",
                           math.floor(ncls * 0.8), ncls, psum.jit.pic_inserts))
      assert(psum.jit.pic_full_exits == 0,
             string.format("expected 0 pic-full exits for ncls=%d (<=256), got %d",
                           ncls, psum.jit.pic_full_exits))
    end
  end

  -- 150 classes (> old SJPIC_MAX=64; exercises 32->64->128->256->512 growth!)
  test_poly_n(150, 140)
  -- 220 classes (exercises full 512-slot table, near SJPIC_MAX=256!)
  test_poly_n(220, 180)
end

-- ============================================================================
-- 4. Short Inner-Loop Unrolling (exact class.lua _is_a pattern)
-- ============================================================================
do
  local Base = {}
  local Mid = { _base = Base }
  local Leaf = { _base = Mid }
  local Other = {}

  local function is_a(cls, target)
    local m = cls
    while m do
      if m == target then return true end
      m = m._base
    end
    return false
  end

  local arr = { Leaf, Mid, Base, Other, Leaf, Other, Mid, Base }
  local hits = 0
  for rep = 1, 400 do
    for i = 1, #arr do
      if is_a(arr[i], Base) then
        hits = hits + 1
      end
    end
  end
  assert(hits == 400 * 6, "is_a hits mismatch: " .. tostring(hits))
end

-- ============================================================================
-- 5. Slab Trimming Beyond 512 Chunks (> 32 MB in a single size class)
-- ============================================================================
do
  collectgarbage("collect")
  collectgarbage("collect")
  local base_kb = collectgarbage("count")
  do
    -- Allocate 600,000 small tables (~64B-class GCtab -> >550 64KB slab chunks!)
    local holder = {}
    for i = 1, 600000 do
      holder[i] = { a = i }
    end
    assert(#holder == 600000 and holder[600000].a == 600000)
    holder = nil
  end
  collectgarbage("collect")
  collectgarbage("collect")
  local after_kb = collectgarbage("count")
  -- Lua GC byte count must return close to baseline (slab chunks freed & accounted!)
  assert(after_kb < base_kb + 4096,
         string.format("slab trim retention? base=%.1f KB after=%.1f KB", base_kb, after_kb))
end

print("CONFORMANCE_TRACK4A_VM_OPT_OK")
