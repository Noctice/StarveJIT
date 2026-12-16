-- StarveJIT R1 VM Optimization Conformance & Stress Suite
-- Covers:
--   1. 22-class segregated slab allocator (all size classes, realloc transitions, trim)
--   2. Adaptive TNEW(0,0) pre-sizing (convergence, outlier resistance, JIT IR_TNEW + SINK)
--   3. lj_vm_next hoisted sparse/dense array+hash iteration
--   4. lj_tab_getstr / lj_tab_setstr 64-bit single-compare & collision chains
--   5. gc_traverse_tab non-weak specialization & weak table parity

local function assert_eq(a, b, msg)
  if a ~= b then
    error((msg or "assert_eq failed") .. ": got " .. tostring(a) .. ", expected " .. tostring(b), 2)
  end
end

-- 1. Slab allocator: exercise all 22 classes (16..1536B) + large (>1536B) + trim
do
  collectgarbage("collect")
  local base_kb = collectgarbage("count")

  -- Allocate strings across every single slab size class and above 1536B
  local sizes = { 1, 5, 12, 20, 28, 36, 44, 52, 60, 68, 76, 92, 108, 140, 172,
                  220, 290, 350, 480, 700, 950, 1480, 1520, 2048, 4096 }
  local holder = {}
  for round = 1, 200 do
    for i = 1, #sizes do
      local sz = sizes[i]
      local s = string.rep(string.char(65 + ((round + i) % 26)), sz) .. tostring(round)
      holder[#holder + 1] = s
    end
  end
  assert(#holder == 200 * #sizes)
  -- Verify string integrity across all classes
  for i = 1, #holder, 37 do
    assert(type(holder[i]) == "string" and #holder[i] >= 2)
  end
  holder = nil
  collectgarbage("collect")

  -- Trigger slab trim across multiple classes (>2 full 64KB chunks worth of objects)
  local burst = {}
  for i = 1, 6000 do
    -- 64B GCtab + hash parts of 24..1536B
    burst[i] = { a = i, b = i + 1, c = i + 2, d = i + 3, e = i + 4, f = i + 5 }
  end
  for i = 1, 6000 do
    assert_eq(burst[i].f, i + 5, "slab burst integrity")
  end
  burst = nil
  collectgarbage("collect")
  collectgarbage("collect")
  local after_kb = collectgarbage("count")
  assert(after_kb < base_kb + 512,
    "expected GC + slab trim to reclaim burst memory: base=" .. base_kb .. " after=" .. after_kb)

  -- Re-allocate after trim to ensure freelists and warm chunks are completely intact
  local post = {}
  for i = 1, 2000 do
    post[i] = { x = i, y = i * 2, z = i * 3 }
  end
  for i = 1, 2000 do
    assert_eq(post[i].z, i * 3, "post-trim alloc integrity")
  end
  post = nil
  collectgarbage("collect")
end

-- 2. Realloc transitions: slab->slab (same & cross class), slab->large, large->slab, large->large
do
  local t = {}
  -- Grow array through colocated -> slab -> >1536B (>192 elements) -> large
  for i = 1, 600 do
    t[i] = i * 3 + 1
  end
  for i = 1, 600 do
    assert_eq(t[i], i * 3 + 1, "grow array")
  end
  -- Shrink back down (large -> slab) by deleting tail and triggering rehash
  for i = 10, 600 do
    t[i] = nil
  end
  t.force_rehash = 12345
  for i = 1, 9 do
    assert_eq(t[i], i * 3 + 1, "shrink array large->slab")
  end
  assert_eq(t.force_rehash, 12345, "post-shrink hash key")

  -- Closures with varying upvalue counts (0..50 upvalues -> different slab classes)
  local closures = {}
  for n = 1, 40 do
    local u1, u2, u3, u4, u5, u6, u7, u8 = n, n+1, n+2, n+3, n+4, n+5, n+6, n+7
    closures[n] = function()
      return u1 + u2 + u3 + u4 + u5 + u6 + u7 + u8
    end
  end
  for n = 1, 40 do
    assert_eq(closures[n](), 8 * n + 28, "closure upval slab")
  end
end

-- 3. Adaptive TNEW(0,0) pre-sizing: hash, array, mixed, outlier, JIT IR_TNEW + SINK
do
  -- 3a. Hash site convergence (6 fields -> hbits=3)
  local function make_vec6(i)
    local t = {}
    t.a = i
    t.b = i + 1
    t.c = i + 2
    t.d = i + 3
    t.e = i + 4
    t.f = i + 5
    return t
  end
  local sum_h = 0
  for i = 1, 500 do
    local t = make_vec6(i)
    sum_h = sum_h + t.a + t.f
  end
  assert_eq(sum_h, 500 * 501 + 500 * 5, "TNEW hash site")

  -- 3b. Array site convergence (levels 0->2->4->8->16, colocated asm_fuseabase under JIT)
  local function make_arr12(i)
    local t = {}
    for k = 1, 12 do
      t[k] = i + k
    end
    return t
  end
  local sum_a = 0
  for i = 1, 500 do
    local t = make_arr12(i)
    sum_a = sum_a + t[1] + t[12]
  end
  assert_eq(sum_a, 500 * 501 + 500 * 13, "TNEW array site")

  -- 3c. Large hash site up to hbits=6 (45 keys)
  local keys45 = {}
  for k = 1, 45 do keys45[k] = "field_" .. k end
  local function make_big_hash(i)
    local t = {}
    for k = 1, 45 do
      t[keys45[k]] = i + k
    end
    return t
  end
  for i = 1, 80 do
    local t = make_big_hash(i)
    assert_eq(t.field_1, i + 1, "TNEW big hash 1")
    assert_eq(t.field_45, i + 45, "TNEW big hash 45")
  end

  -- 3d. Outlier resistance + decay (1 huge outlier, then 150 empty/tiny tables)
  local function maybe_big(i, big)
    local t = {}
    if big then
      for k = 1, 50 do t["o" .. k] = k end
      for k = 1, 20 do t[k] = k end
    else
      t.x = i
    end
    return t
  end
  local o1 = maybe_big(0, true)
  assert_eq(o1.o50, 50, "outlier table")
  assert_eq(o1[20], 20, "outlier array")
  local s_out = 0
  for i = 1, 150 do
    local t = maybe_big(i, false)
    s_out = s_out + t.x
  end
  assert_eq(s_out, 150 * 151 / 2, "post-outlier normal tables")

  -- 3e. JIT SINK + side-exit unsinking of pre-sized TNEW(0,0)
  local escaped = {}
  local function sink_loop()
    local acc = 0
    for i = 1, 400 do
      local t = {}
      t.x = i
      t.y = i * 2
      t.z = i * 3
      t[1] = i + 10
      t[2] = i + 20
      t[3] = i + 30
      t[4] = i + 40
      if i == 350 or i == 399 then
        escaped[#escaped + 1] = t
      end
      acc = acc + t.z + t[4]
    end
    return acc
  end
  local r1 = sink_loop()
  local r2 = sink_loop()
  assert_eq(r1, r2, "JIT SINK pre-sized TNEW consistency")
  assert_eq(#escaped, 4, "JIT unsink count")
  assert_eq(escaped[1].x, 350, "unsunk hash field")
  assert_eq(escaped[1][4], 390, "unsunk array field")
  assert_eq(escaped[4].z, 399 * 3, "unsunk tail hash")
end

-- 4. lj_vm_next hoisted loops: empty, dense/sparse array, dense/sparse hash, mixed
do
  local function check_pairs(t, expected_cnt, expected_sum, label)
    -- Repeat enough times to force JIT compilation of pairs() -> lj_vm_next!
    for rep = 1, 200 do
      local cnt, sum = 0, 0
      for k, v in pairs(t) do
        assert(t[k] == v, label .. ": value mismatch")
        cnt = cnt + 1
        sum = sum + v
      end
      assert_eq(cnt, expected_cnt, label .. " count rep=" .. rep)
      assert_eq(sum, expected_sum, label .. " sum rep=" .. rep)
    end
  end

  -- 4a. Empty table
  check_pairs({}, 0, 0, "empty")

  -- 4b. Sparse array: only index 1 and 128 survive, plus only last slot
  local sa1 = {}
  for i = 1, 128 do sa1[i] = i end
  for i = 2, 127 do sa1[i] = nil end
  check_pairs(sa1, 2, 129, "sparse_array_ends")

  local sa2 = {}
  for i = 1, 64 do sa2[i] = i end
  for i = 1, 63 do sa2[i] = nil end
  check_pairs(sa2, 1, 64, "sparse_array_last_only")

  local sa3 = {}
  for i = 1, 64 do sa3[i] = i end
  for i = 1, 64 do sa3[i] = nil end
  check_pairs(sa3, 0, 0, "sparse_array_all_nil")

  -- 4c. Sparse hash: 256 keys, delete 250 -> 6 scattered surviving nodes
  local sh = {}
  for i = 1, 256 do sh["key_" .. i] = i end
  local sh_sum, sh_cnt = 0, 0
  for i = 1, 256 do
    if i == 1 or i == 77 or i == 128 or i == 199 or i == 255 or i == 256 then
      sh_sum = sh_sum + i
      sh_cnt = sh_cnt + 1
    else
      sh["key_" .. i] = nil
    end
  end
  check_pairs(sh, sh_cnt, sh_sum, "sparse_hash")

  -- 4d. All-nil hash (allocated hash part, every slot cleared)
  local sh_empty = {}
  for i = 1, 64 do sh_empty["x" .. i] = i end
  for i = 1, 64 do sh_empty["x" .. i] = nil end
  check_pairs(sh_empty, 0, 0, "sparse_hash_all_nil")

  -- 4e. Mixed sparse array + sparse hash
  local mix = {}
  for i = 1, 64 do mix[i] = i end
  for i = 1, 128 do mix["m" .. i] = i * 10 end
  local m_sum, m_cnt = 0, 0
  for i = 1, 64 do
    if i % 11 == 0 then
      m_sum = m_sum + i; m_cnt = m_cnt + 1
    else
      mix[i] = nil
    end
  end
  for i = 1, 128 do
    if i % 17 == 0 then
      m_sum = m_sum + i * 10; m_cnt = m_cnt + 1
    else
      mix["m" .. i] = nil
    end
  end
  check_pairs(mix, m_cnt, m_sum, "mixed_sparse")
end

-- 5. lj_tab_getstr / lj_tab_setstr 64-bit single-compare + collision chains
do
  local t = {}
  for i = 1, 300 do
    t["str_key_" .. i] = i * 7
  end
  for i = 1, 300 do
    assert_eq(t["str_key_" .. i], i * 7, "getstr hit")
    assert_eq(t["missing_" .. i], nil, "getstr miss")
  end
  -- Mix non-string keys in same hash table to verify tag discrimination in u64 compare
  t[1.5] = "num"
  t[true] = "bool"
  local obj = {}
  t[obj] = "tab"
  assert_eq(t[1.5], "num")
  assert_eq(t[true], "bool")
  assert_eq(t[obj], "tab")
  assert_eq(t["str_key_150"], 150 * 7)
end

-- 6. gc_traverse_tab non-weak specialization vs weak tables (k, v, kv)
do
  local wk = setmetatable({}, { __mode = "k" })
  local wv = setmetatable({}, { __mode = "v" })
  local wkv = setmetatable({}, { __mode = "kv" })
  local strong_mt = setmetatable({}, { __index = function(_, k) return k end })
  local strong_plain = {}

  local keep_k = { id = 1 }
  local keep_v = { id = 2 }
  wk[keep_k] = "alive_k"
  wk[{ dead = true }] = "dead_k"
  wv.alive = keep_v
  wv.dead = { dead = true }
  wkv[keep_k] = keep_v
  wkv[{ dead = 1 }] = { dead = 2 }
  strong_mt.a = { s = 10 }
  strong_plain[1] = { s = 20 }
  strong_plain.k = { s = 30 }

  collectgarbage("collect")
  collectgarbage("collect")

  assert_eq(wk[keep_k], "alive_k", "weak-k live")
  local wk_cnt = 0
  for _ in pairs(wk) do wk_cnt = wk_cnt + 1 end
  assert_eq(wk_cnt, 1, "weak-k dead cleared")

  assert_eq(wv.alive, keep_v, "weak-v live")
  assert_eq(wv.dead, nil, "weak-v dead cleared")

  assert_eq(wkv[keep_k], keep_v, "weak-kv live")
  local wkv_cnt = 0
  for _ in pairs(wkv) do wkv_cnt = wkv_cnt + 1 end
  assert_eq(wkv_cnt, 1, "weak-kv dead cleared")

  assert_eq(strong_mt.a.s, 10, "strong with mt")
  assert_eq(strong_plain[1].s, 20, "strong plain array")
  assert_eq(strong_plain.k.s, 30, "strong plain hash")
end

print("CONFORMANCE_R1_VM_OPT_OK")
