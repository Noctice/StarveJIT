-- Conformance & regression suite for giant DST Cave save files (>20MB map_fn
-- with 1M+ array literals / nested {x,y} pairs) and expanded BC_KEXT0..BC_KEXT31
-- 2,097,152-entry extended constant pools.

-- 1. Boundary & mixed table constructor parity around narr = 32767 / 32768 / 32769,
--    interleaved dynamic [expr]=val & record fields, trailing multret VCALL right
--    at narr == 32768 and narr > 32768, plus string.dump() round-trip.
do
  -- 1a. Trailing multret call landing right on element 32768 (exact lazy has_ireg boundary).
  local p1 = { "local function tail3() return 'A32768', 'B32769', 'C32770' end\nreturn {" }
  local chunk = {}
  for i = 1, 32767 do
    chunk[#chunk + 1] = tostring((i * 17) % 97)
  end
  p1[#p1 + 1] = table.concat(chunk, ",")
  p1[#p1 + 1] = ", tail3() }"
  local src1 = table.concat(p1)
  p1, chunk = nil, nil
  local fn1 = assert(loadstring(src1, "@boundary_32768_vcall"))
  src1 = nil
  local t1 = fn1()
  assert(#t1 == 32770, "expected #t1 == 32770, got " .. tostring(#t1))
  assert(t1[1] == 17)
  assert(t1[255] == (255 * 17) % 97)
  assert(t1[256] == (256 * 17) % 97)
  assert(t1[32767] == (32767 * 17) % 97)
  assert(t1[32768] == "A32768")
  assert(t1[32769] == "B32769")
  assert(t1[32770] == "C32770")
  assert(t1[32771] == nil)

  -- Verify string.dump() round-trip on the exact 32768 VCALL boundary.
  local d1 = assert(loadstring(string.dump(fn1)))()
  assert(#d1 == 32770 and d1[32767] == t1[32767] and d1[32768] == "A32768" and d1[32770] == "C32770")
  fn1, t1, d1 = nil, nil, nil
  collectgarbage()

  -- 1b. Mixed giant array (>33,100 elements) + [0] hash + dynamic [k]=v + name=v + trailing VCALL.
  local p2 = {
    "local dk = 'dyn_' .. tostring(42)\n",
    "local function fsingle(x) return x + 1000 end\n",
    "local function ftail() return 900001, 900002, 900003 end\n",
    "return { [0] = -77, pre_tag = 'ok', ",
  }
  local c_pre = {}
  for i = 1, 32768 do
    c_pre[i] = tostring((i * 31) % 113)
  end
  p2[#p2 + 1] = table.concat(c_pre, ",")
  c_pre = nil
  p2[#p2 + 1] = ", [dk] = fsingle(23), mid_tag = 'mid', [0.5] = 'half', "
  local c_post = {}
  for i = 32769, 33105 do
    c_post[#c_post + 1] = tostring((i * 31) % 113)
  end
  p2[#p2 + 1] = table.concat(c_post, ",")
  c_post = nil
  p2[#p2 + 1] = ", ftail() }"
  local src2 = table.concat(p2)
  p2 = nil
  local fn2 = assert(loadstring(src2, "@mixed_33k_table"))
  src2 = nil

  local function check_t2(t)
    assert(#t == 33108, "expected #t == 33108, got " .. tostring(#t))
    assert(t[0] == -77)
    assert(t.pre_tag == "ok")
    assert(t["dyn_42"] == 1023)
    assert(t.mid_tag == "mid")
    assert(t[0.5] == "half")
    for _, idx in ipairs({ 1, 2, 254, 255, 256, 257, 32766, 32767, 32768, 32769, 32770, 33000, 33105 }) do
      assert(t[idx] == (idx * 31) % 113, "mismatch at idx=" .. idx)
    end
    assert(t[33106] == 900001)
    assert(t[33107] == 900002)
    assert(t[33108] == 900003)
    assert(t[33109] == nil)
  end

  check_t2(fn2())
  check_t2(assert(loadstring(string.dump(fn2)))())
  fn2 = nil
  collectgarbage()

  -- 1c. High local-register pressure fallback (195 active locals -> graceful fallback
  --     when near LJ_MAX_SLOTS, and exact slot reservation without LJ_ERR_XSLOTS).
  local p3 = {}
  for i = 1, 195 do
    p3[#p3 + 1] = string.format("local L%d = %d\n", i, i)
  end
  p3[#p3 + 1] = "local t = {"
  local c3 = {}
  for i = 1, 32900 do c3[i] = tostring(i % 13) end
  p3[#p3 + 1] = table.concat(c3, ",")
  c3 = nil
  p3[#p3 + 1] = "}\nreturn L1 + L195 + #t + t[32767] + t[32768] + t[32900]"
  local fn3 = assert(loadstring(table.concat(p3), "@high_reg_32k"))
  p3 = nil
  local r3 = fn3()
  assert(r3 == 1 + 195 + 32900 + (32767 % 13) + (32768 % 13) + (32900 % 13))
  fn3 = nil
  collectgarbage()
end

-- 2. Giant DST Cave save simulation (>750,000 numeric literals in one map_fn chunk:
--    600 distinct densities floats so nkn > 255, 650,000 flat grid integers exceeding
--    the old 524,288 + 65,000 constant limit, and 70,000 nested {x, y} pairs exceeding
--    upstream LuaJIT 2.1's 65,536 GCtab constant limit).
do
  local parts = { "return function()\n  return {\n    densities = {" }
  for i = 1, 600 do
    parts[#parts + 1] = string.format("p%d=%.5f,", i, i * 0.3125 + 0.00001)
  end
  parts[#parts + 1] = "},\n    undertile = {"
  local row100 = {}
  for i = 1, 100 do row100[i] = tostring((i * 11) % 23) end
  local line100 = table.concat(row100, ",") .. ","
  for _ = 1, 6500 do
    parts[#parts + 1] = line100
  end
  parts[#parts + 1] = "},\n    flattenedPoints = {"
  local pair50 = {}
  for i = 1, 50 do
    pair50[i] = string.format("{%d,%d}", (i * 19) % 512, (i * 37) % 512)
  end
  local pline50 = table.concat(pair50, ",") .. ","
  for _ = 1, 1400 do
    parts[#parts + 1] = pline50
  end
  parts[#parts + 1] = "}\n  }\nend"
  local src = table.concat(parts)
  parts = nil
  local loader = assert(loadstring(src, "@cave_session_map_fn"))
  src = nil
  local map_fn = loader()
  loader = nil
  local world = map_fn()
  map_fn = nil
  assert(#world.undertile == 650000)
  assert(world.undertile[1] == 11)
  assert(world.undertile[32767] == (67 * 11) % 23)
  assert(world.undertile[32768] == (68 * 11) % 23)
  assert(world.undertile[650000] == (100 * 11) % 23)
  assert(#world.flattenedPoints == 70000)
  assert(world.flattenedPoints[1][1] == 19)
  assert(world.flattenedPoints[32768][1] == (18 * 19) % 512)
  assert(world.flattenedPoints[70000][2] == (50 * 37) % 512)
  world = nil
  collectgarbage()
end

-- 3. Expanded BC_KEXT0..BC_KEXT31 constant pool (>650,000 genuinely distinct float
--    and string constants in a single function, exceeding the old 589,288 ceiling
--    and exercising BC_KEXT8..BC_KEXT10 across interpreter / MJIT / Trace JIT).
if rawget(_G, "starvejit") then
  local parts = { "local acc = 0\nlocal last_s\n" }
  -- 620,000 distinct non-int16 floats (> 65,000 base kn + 524,288 old kext = 589,288!)
  -- grouped into compact arithmetic lines to keep bytecode count small and fast.
  local line_buf = {}
  local idx = 1
  for blk = 1, 31000 do
    for j = 1, 20 do
      -- Non-integer doubles (idx + 0.25) never fit in BC_KSHORT, forcing const_num_ext.
      line_buf[j] = tostring(idx) .. ".25"
      idx = idx + 1
    end
    parts[#parts + 1] = "acc = acc + " .. table.concat(line_buf, "+") .. "\n"
  end
  -- Plus 70,000 distinct strings (> 61,440 base kgc, spilling into high kext slots too).
  local s_buf = {}
  for blk = 1, 7000 do
    for j = 1, 10 do
      s_buf[j] = string.format("'s_%d_%d'", blk, j)
    end
    parts[#parts + 1] = "last_s = " .. table.concat(s_buf, " or ") .. "\n"
  end
  -- Read back specific high-KEXT constants inside a hot loop to exercise Tier-2 Trace JIT
  -- recording of BC_KEXT8 / BC_KEXT9 alongside interpreter execution.
  parts[#parts + 1] = [[
local hot = 0
for i = 1, 120 do
  hot = hot + 619999.25 + 620000.25
  if 's_7000_10' ~= 's_7000_10' then error('bad kext str') end
end
return acc, last_s, hot
]]
  local src = table.concat(parts)
  parts = nil
  local fn = assert(loadstring(src, "@kext_690k_unique"))
  src = nil
  local acc, last_s, hot = fn()
  fn = nil
  -- Sum_{k=1}^{620000} (k + 0.25) = 620000 * 620001 / 2 + 620000 * 0.25 = 192200465000
  assert(acc == 192200465000, "unexpected acc=" .. string.format("%.2f", acc))
  assert(last_s == "s_7000_1", "unexpected last_s=" .. tostring(last_s))
  assert(hot == 120 * (619999.25 + 620000.25), "unexpected hot=" .. tostring(hot))
  collectgarbage()
end

print("GIANT_SAVE_CONFORMANCE_OK")
