-- StarveJIT Round 32A Conformance Test:
--  P1: Slab freelist prefetcht0 across all 17 slab-pop sites (tables/closures/upvals)
--  P2A: Address-ordered slab freelist rebuild in sj_slab_trim
--  P3: Zero-fault pre-faulted 64 KB Linux slab reserve + trim recycling
--  P4: Pre-faulted 2 MB huge-page Tier-1.5 MJIT arenas + Tier-2 MCode slabs + flush/reclaim

local function check(cond, msg)
  if not cond then error("R32_FAIL: " .. tostring(msg), 2) end
end

-- 1. Multi-wave slab allocation + sweep + trim + address-ordered freelist reuse
-- Exercises ALL slab shapes: empty {}, array, colocated hash, large hash, mixed, closures + upvalues.
do
  local function make_wave(wave_id)
    local out = {}
    for i = 1, 2500 do
      local cap = wave_id * 10000 + i
      local e = {}
      local a = { i, i + 1, i + 2, i + 3 }
      local h2 = { x = i, y = wave_id }
      local h6 = { a = i, b = i * 2, c = i * 3, d = i * 4, e = i * 5, f = cap }
      local mix = { i, i + 1, k1 = "s" .. (i % 17), k2 = cap }
      local uv1, uv2 = i, cap
      local fn = function(dx) return uv1 + uv2 + dx end
      out[i] = { e = e, a = a, h2 = h2, h6 = h6, mix = mix, fn = fn }
    end
    return out
  end

  local keep_odd = {}
  for w = 1, 4 do
    local wave = make_wave(w)
    local sum = 0
    for i = 1, #wave do
      local o = wave[i]
      check(next(o.e) == nil, "empty table corrupted")
      check(o.a[1] == i and o.a[4] == i + 3, "array table corrupted")
      check(o.h2.x == i and o.h2.y == w, "h2 table corrupted")
      check(o.h6.f == w * 10000 + i, "h6 table corrupted")
      check(o.mix[2] == i + 1 and o.mix.k2 == w * 10000 + i, "mixed table corrupted")
      sum = sum + o.fn(1)
      if i % 31 == 0 then
        keep_odd[#keep_odd + 1] = o
      end
    end
    local expected = 0
    for i = 1, 2500 do expected = expected + i + (w * 10000 + i) + 1 end
    check(sum == expected, "wave closure sum mismatch")
    wave = nil
    collectgarbage("collect")
    collectgarbage("collect")
  end

  -- Verify surviving objects across all 4 waves remained 100% intact after trim/sort/reuse.
  check(#keep_odd == 4 * math.floor(2500 / 31), "survivor count mismatch")
  for idx = 1, #keep_odd do
    local o = keep_odd[idx]
    check(o.h6.f == o.mix.k2, "survivor corrupted after slab trim")
    check(o.fn(0) == o.h2.x + o.h6.f, "survivor closure corrupted")
  end
  keep_odd = nil
  collectgarbage("collect")
end

-- 2. Large hash table growth (>16 keys, non-colocated hash + pairs() integrity)
do
  local bigs = {}
  for w = 1, 3 do
    for i = 1, 400 do
      local t = {}
      for k = 1, 20 do
        t["k_" .. k] = w * 1000 + i * 31 + k
      end
      bigs[i] = t
    end
    for i = 1, 400 do
      local t = bigs[i]
      local n, s = 0, 0
      for _, v in pairs(t) do n = n + 1; s = s + v end
      check(n == 20, "big table key count")
      local exp = 20 * (w * 1000 + i * 31) + 210
      check(s == exp, "big table sum mismatch")
    end
    bigs = {}
    collectgarbage("collect")
  end
end

-- 3. Tier-1.5 MJIT + Tier-2 MCode 2 MB huge-page allocation, flush, sizemcode switch, and recompilation
do
  local has_jit, jit_mod = pcall(require, "jit")
  local fns = {}
  for i = 1, 180 do
    local src = string.format(
      "return function(n) local s = %d; for j = 1, n do s = s + j * %d end; return s end",
      i, (i % 7) + 1
    )
    local chunk, err = loadstring(src)
    check(chunk ~= nil, err)
    fns[i] = chunk()
  end

  local function run_all(n)
    local total = 0
    for i = 1, #fns do
      total = total + fns[i](n)
    end
    return total
  end

  local ref = 0
  for i = 1, #fns do
    local m = (i % 7) + 1
    ref = ref + i + m * (40 * 41 / 2)
  end

  -- Trigger MJIT + Tier-2 compilation
  for _ = 1, 6 do
    check(run_all(40) == ref, "pre-flush JIT/MJIT sum mismatch")
  end

  if has_jit and jit_mod and jit_mod.status and jit_mod.status() then
    -- Flush Tier-2 MCode (tests mcode_huge_free_all) and recompile under multiple sizemcode settings
    jit_mod.flush()
    for _ = 1, 4 do
      check(run_all(40) == ref, "post-flush-1 sum mismatch")
    end
    if jit_mod.opt and jit_mod.opt.start then
      jit_mod.flush()
      jit_mod.opt.start("sizemcode=64")
      for _ = 1, 4 do
        check(run_all(40) == ref, "sizemcode=64 sum mismatch")
      end
      jit_mod.flush()
      jit_mod.opt.start("sizemcode=256")
      for _ = 1, 4 do
        check(run_all(40) == ref, "sizemcode=256 sum mismatch")
      end
      jit_mod.flush()
      jit_mod.opt.start("sizemcode=128")
      for _ = 1, 4 do
        check(run_all(40) == ref, "sizemcode=128 sum mismatch")
      end
    end
  end
end

print("R32_VM_OPT_OK")
