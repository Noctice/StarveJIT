-- Conformance & Regression Suite for VM Optimization #4 (Slim OOP Dispatch)
-- Must pass under JIT ON, JIT OFF (-joff), .luac, MJIT=1/0, and SJ_MCODE_VERIFY=1.

local sj = rawget(_G, "starvejit") or rawget(_G, "jit")
if not sj then
  local ok, m = pcall(require, "starvejit")
  if ok then sj = m end
end
local util
do
  local ok, m = pcall(require, "starvejit.util")
  if ok then util = m end
end
local jit_on = (sj ~= nil) and sj.status()

-- ============================================================================
-- 1. Item #4: Slim SJ_STR_IN_OOP_INST OOP Dispatch Correctness & Edge Cases
-- ============================================================================
do
  -- (a) Self-indexing OOP class: own-key override mid-trace, via MJIT helper, and via dynamic key
  local Cls = {}
  Cls.__index = Cls
  function Cls:m_alpha(x) return x + 1 end
  function Cls:m_beta(x)  return x + 10 end
  function Cls:m_gamma(x) return x + 100 end
  function Cls:m_delta(x) return x + 1000 end

  local insts = {}
  for i = 1, 8 do
    insts[i] = setmetatable({ id = i }, Cls)
  end

  local function mjit_mutate_beta(t, fn)
    t.m_beta = fn
  end
  -- Warm up mjit_mutate_beta so MJIT compiles it (if MJIT=1)
  local dummy_tbl = {}
  for i = 1, 40 do mjit_mutate_beta(dummy_tbl, i) end

  local custom_alpha = function(self, x) return x + 5000 end
  local custom_beta  = function(self, x) return x + 6000 end
  local custom_gamma = function(self, x) return x + 7000 end
  local dyn_key = "m_" .. "delta"
  local custom_delta = function(self, x) return x + 8000 end

  local total = 0
  for it = 1, 200 do
    -- Mid-trace IR_NEWREF own-key override on insts[2]
    if it == 80 then insts[2].m_alpha = custom_alpha end
    -- MJIT-compiled helper own-key override on insts[3]
    if it == 110 then mjit_mutate_beta(insts[3], custom_beta) end
    -- Mid-trace dynamic string key override on insts[4]
    if it == 140 then insts[4][dyn_key] = custom_delta end
    -- C-level rawset own-key override on insts[5]
    if it == 170 then rawset(insts[5], "m_gamma", custom_gamma) end

    for i = 1, 8 do
      local o = insts[i]
      total = total + o:m_alpha(1) + o:m_beta(1) + o:m_gamma(1) + o:m_delta(1)
    end
  end

  local exp = 0
  for it = 1, 200 do
    for i = 1, 8 do
      local a = (i == 2 and it >= 80)  and 5001 or 2
      local b = (i == 3 and it >= 110) and 6001 or 11
      local g = (i == 5 and it >= 170) and 7001 or 101
      local d = (i == 4 and it >= 140) and 8001 or 1001
      exp = exp + a + b + g + d
    end
  end
  assert(total == exp, string.format("Item #4 (a) OOP own-key override mismatch: %s vs %s", tostring(total), tostring(exp)))

  -- (b) Dead tombstone table entering setmetatable(t, Class) (former sj_oop_inst_disabled!)
  --     Must NOT disable OOP fast-path globally AND must read re-inserted tombstone key!
  local TombCls = {}
  TombCls.__index = TombCls
  function TombCls:tomb_meth() return 11 end
  function TombCls:other_meth() return 22 end

  local clean1 = setmetatable({ tag = 1 }, TombCls)
  local clean2 = setmetatable({ tag = 2 }, TombCls)

  -- Warm up traces on clean instances first so tomb_meth is guarded via SJ_STR_IN_OOP_INST
  local wsum = 0
  for _ = 1, 150 do
    wsum = wsum + clean1:tomb_meth() + clean2:tomb_meth() + clean1:other_meth()
  end
  assert(wsum == 150 * (11 + 11 + 22))

  -- Now create a table with a dead tombstone for "tomb_meth" BEFORE setmetatable!
  local dirty = { tomb_meth = 999, dead_junk = 123 }
  dirty.tomb_meth = nil
  dirty.dead_junk = nil
  collectgarbage("collect")
  setmetatable(dirty, TombCls)

  -- Verify dirty delegates to TombCls initially
  local mix = { clean1, dirty, clean2 }
  local s1 = 0
  for _ = 1, 120 do
    for i = 1, 3 do
      s1 = s1 + mix[i]:tomb_meth() + mix[i]:other_meth()
    end
  end
  assert(s1 == 120 * 3 * (11 + 22), "Item #4 (b) tombstone pre-override mismatch")

  -- Now overwrite dirty's tombstone slot with an own-key override!
  local s2 = 0
  for it = 1, 120 do
    if it == 60 then
      dirty.tomb_meth = function() return 777 end
    end
    for i = 1, 3 do
      s2 = s2 + mix[i]:tomb_meth() + mix[i]:other_meth()
    end
  end
  local exp_s2 = 59 * 3 * 33 + 61 * (33 + (777 + 22) + 33)
  assert(s2 == exp_s2, string.format("Item #4 (b) tombstone re-insert mismatch: %s vs %s", tostring(s2), tostring(exp_s2)))

  -- (c) Table whose metatable had a tombstone before setmetatable (Invariant I2 test:
  --     mt must NOT falsely get SJ_TAB_SELFIDX_BIT without EVER_MT|OOP_MT!)
  local TombMT = { __index = nil, stale = 1 }
  TombMT.stale = nil
  TombMT.__index = TombMT
  function TombMT:tomb_mt_fn() return 33 end
  local tm_inst = setmetatable({ tomb_mt_fn = function() return 444 end }, TombMT)
  local normal_mt = {}; normal_mt.__index = normal_mt
  function normal_mt:tomb_mt_fn() return 55 end
  local nm_inst = setmetatable({}, normal_mt)
  local mix_mt = { nm_inst, tm_inst }
  local s3 = 0
  for _ = 1, 150 do
    for i = 1, 2 do
      s3 = s3 + mix_mt[i]:tomb_mt_fn()
    end
  end
  assert(s3 == 150 * (55 + 444), "Item #4 (c) tombstone MT mismatch: " .. tostring(s3))

  -- (d) Metatable __index mutation invalidates self-indexing safely
  local MutMT = {}
  MutMT.__index = MutMT
  function MutMT:mut_m() return 10 end
  local AltIdx = { mut_m = function() return 99 end }
  local mi = setmetatable({}, MutMT)
  local s4 = 0
  for it = 1, 150 do
    if it == 75 then MutMT.__index = AltIdx end
    s4 = s4 + mi:mut_m()
  end
  assert(s4 == 74 * 10 + 76 * 99, "Item #4 (d) MT __index mutation mismatch: " .. tostring(s4))

  -- (e) Prop-proxy OOP class (DST Class(props) pattern) + own-key override
  local PropCls = {}
  PropCls.__index = function(t, k)
    local p = rawget(t, "_")[k]
    if p ~= nil then return p[1] end
    return rawget(PropCls, k)
  end
  function PropCls:prop_meth(x) return x + self.hp end
  local p1 = setmetatable({ _ = { hp = { 50 } } }, PropCls)
  local p2 = setmetatable({ _ = { hp = { 70 } } }, PropCls)
  local s5 = 0
  for it = 1, 150 do
    if it == 80 then p2.prop_meth = function(self, x) return x + 900 end end
    s5 = s5 + p1:prop_meth(1) + p2:prop_meth(1)
  end
  assert(s5 == 79 * (51 + 71) + 71 * (51 + 901), "Item #4 (e) prop-proxy override mismatch: " .. tostring(s5))

  -- (f) Mid-trace same-iteration write + read of a guarded OOP method key
  --     (tests lj_opt_fwd_fload IR_NEWREF barrier on IRFL_STR_HASHALG!)
  local SameCls = {}
  SameCls.__index = SameCls
  function SameCls:same_iter_key() return 5 end
  local si_objs = {}
  for i = 1, 120 do si_objs[i] = setmetatable({}, SameCls) end
  local s6 = 0
  for i = 1, 120 do
    local o = si_objs[i]
    local a = o:same_iter_key()
    if i == 90 then
      o.same_iter_key = function() return 500 end
    end
    local b = o:same_iter_key()
    s6 = s6 + a + b
  end
  assert(s6 == 119 * 10 + (5 + 500), "Item #4 (f) mid-trace write+read mismatch: " .. tostring(s6))
end

-- ============================================================================
-- 2. Programmatic IR verification for Item #4 (only when JIT + util active)
-- ============================================================================
if jit_on and util then
  sj.flush()
  local IRCls = {}
  IRCls.__index = IRCls
  function IRCls:ir_k1(x) return x + 1 end
  function IRCls:ir_k2(x) return x + 2 end
  function IRCls:ir_k3(x) return x + 3 end
  local arr = {}
  for i = 1, 10 do arr[i] = setmetatable({}, IRCls) end
  local sum = 0
  for rep = 1, 120 do
    for i = 1, 10 do
      local o = arr[i]
      sum = sum + o:ir_k1(i) + o:ir_k2(i) + o:ir_k3(i)
    end
  end
  assert(sum == 120 * 225)
  local checked = false
  for tr = 1, 16 do
    local info = util.traceinfo(tr)
    if info and info.linktype == "loop" and info.nins >= 40 then
      assert(info.nins < 95, "Expected slim OOP loop trace (< 95 IR), got " .. tostring(info.nins))
      checked = true
      break
    end
  end
  assert(checked, "Expected compiled loop trace for Item #4 IR verification")

  -- (g) Per-key isolation: writing an unrelated absent optional OOP field
  --     must NOT invalidate compiled traces guarding other OOP method keys!
  sj.flush()
  local IsoCls = {}
  IsoCls.__index = IsoCls
  function IsoCls:iso_keep(x) return x + 7 end
  local iso_arr = {}
  for i = 1, 10 do iso_arr[i] = setmetatable({}, IsoCls) end
  local function run_iso_loop()
    local s = 0
    for _ = 1, 120 do
      for i = 1, 10 do s = s + iso_arr[i]:iso_keep(i) end
    end
    return s
  end
  assert(run_iso_loop() == 120 * 125)
  assert(run_iso_loop() == 120 * 125)
  -- Also trace reading absent optional fields on an OOP instance (the exact DST pattern!)
  local opt_inst = setmetatable({}, IsoCls)
  local opt_nil_cnt = 0
  for _ = 1, 80 do
    if opt_inst.iso_opt_a == nil and opt_inst.iso_opt_b == nil then
      opt_nil_cnt = opt_nil_cnt + 1
    end
  end
  assert(opt_nil_cnt == 80)
  local traces_before = 0
  for tr = 1, 32 do if util.traceinfo(tr) then traces_before = traces_before + 1 end end

  -- Now write those previously-absent optional fields for the first time
  opt_inst.iso_opt_a = 1
  opt_inst.iso_opt_b = 2

  -- Re-run the exact same hot loop: must stay on the same traces (0 extra traces!)
  assert(run_iso_loop() == 120 * 125)
  local traces_after = 0
  for tr = 1, 32 do if util.traceinfo(tr) then traces_after = traces_after + 1 end end
  assert(traces_after == traces_before,
         string.format("Cross-key OOP invalidation regression: traces %d -> %d",
                       traces_before, traces_after))
end

print("CONFORMANCE_OPT_TRACE_IR_OK")
