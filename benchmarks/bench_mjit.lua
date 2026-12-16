-- StarveJIT Tier-1 Method JIT vs Pure Tracing JIT vs Interpreter Benchmark
-- Realistic DST OOP / Branchy / Recursive / Loop patterns:
--   1. Polymorphic Class + AddComponent (65 component classes, props, ListenForEvent)
--   2. Recursive BehaviourNode:Stop() (30-node trees x 10,000 calls)
--   3. Branchy PushEvent + WateryProtection / Freezable
--   4. Tight numeric / entity loop (verifying Tier-2 Tracing JIT full speed!)

local clock = os.clock

-- Minimal DST Class() implementation (self-indexing metatable + props)
local function Class(base, _ctor)
  local c = {}
  if type(base) == "function" then
    _ctor = base
    base = nil
  end
  c.__index = c
  local mt = {}
  mt.__call = function(cls, ...)
    local obj = {}
    setmetatable(obj, cls)
    if cls._ctor then
      cls._ctor(obj, ...)
    end
    return obj
  end
  c._ctor = _ctor
  setmetatable(c, mt)
  return c
end

-- =========================================================================
-- Benchmark 1: Polymorphic Class + AddComponent (65 classes) + ListenForEvent
-- =========================================================================
local function bench_addcomponent()
  local EntityScript = {}
  EntityScript.__index = EntityScript

  function EntityScript:ListenForEvent(event, fn, source)
    source = source or self
    local listeners = source.event_listeners
    if not listeners then
      listeners = {}
      source.event_listeners = listeners
    end
    local by_ev = listeners[event]
    if not by_ev then
      by_ev = {}
      listeners[event] = by_ev
    end
    local fns = by_ev[self]
    if not fns then
      fns = {}
      by_ev[self] = fns
    end
    fns[#fns + 1] = fn
    local listening = self.event_listening
    if not listening then
      listening = {}
      self.event_listening = listening
    end
    local lby = listening[event]
    if not lby then
      lby = {}
      listening[event] = lby
    end
    local lfns = lby[source]
    if not lfns then
      lfns = {}
      lby[source] = lfns
    end
    lfns[#lfns + 1] = fn
  end

  local comp_classes = {}
  local comp_names = {}
  for i = 1, 65 do
    local name = "comp_" .. i
    comp_names[i] = name
    local id = i
    comp_classes[name] = Class(function(self, inst)
      self.inst = inst
      self.id = id
      self.val = id * 3
      self.enabled = true
      if id % 2 == 0 then
        inst:ListenForEvent("onremove", function() end)
      else
        inst:ListenForEvent("onupdate", function() end)
      end
    end)
  end

  function EntityScript:AddComponent(name)
    if self.components[name] then return self.components[name] end
    local cls = comp_classes[name]
    local cmp = cls(self)
    self.components[name] = cmp
    if cmp.enabled then
      self.active_count = self.active_count + 1
    end
    return cmp
  end

  local t0 = clock()
  local total = 0
  for e = 1, 500 do
    local inst = setmetatable({ components = {}, active_count = 0, id = e }, EntityScript)
    for c = 1, 65 do
      local cmp = inst:AddComponent(comp_names[c])
      total = total + cmp.val
    end
  end
  local dt = (clock() - t0) * 1000.0
  assert(total == 500 * (65 * 66 / 2) * 3)
  return dt
end

-- =========================================================================
-- Benchmark 2: Recursive BehaviourNode:Stop() (30-node trees x 10,000 calls)
-- =========================================================================
local function bench_behaviournode()
  local BehaviourNode = {}
  BehaviourNode.__index = BehaviourNode

  function BehaviourNode:Stop()
    if self.status == "RUNNING" then
      self.status = "READY"
      self.stops = self.stops + 1
    end
    if self.children then
      local ch = self.children
      for i = 1, #ch do
        ch[i]:Stop()
      end
    end
  end

  function BehaviourNode:Reset()
    self.status = "RUNNING"
    if self.children then
      local ch = self.children
      for i = 1, #ch do
        ch[i]:Reset()
      end
    end
  end

  -- Build a 30-node tree (root -> 3 mid -> 3 sub -> 2 leaves + extra)
  local count = 0
  local function make_node(depth, fanout)
    count = count + 1
    local n = setmetatable({ status = "RUNNING", stops = 0, id = count }, BehaviourNode)
    if depth > 0 then
      local ch = {}
      for i = 1, fanout do
        ch[i] = make_node(depth - 1, depth == 2 and 3 or 2)
      end
      n.children = ch
    end
    return n
  end
  -- 1 + 3 + 9 + 18 = 31 nodes
  local root = make_node(3, 3)

  local t0 = clock()
  for i = 1, 10000 do
    root:Reset()
    root:Stop()
  end
  local dt = (clock() - t0) * 1000.0
  assert(root.stops == 10000)
  return dt
end

-- =========================================================================
-- Benchmark 3: Branchy PushEvent + WateryProtection / Freezable
-- =========================================================================
local function bench_branchy_events()
  local Entity = {}
  Entity.__index = Entity

  function Entity:PushEvent(ev, data)
    local listeners = self.listeners
    if not listeners then return 0 end
    local list = listeners[ev]
    if not list then return 0 end
    local sum = 0
    for i = 1, #list do
      sum = sum + list[i](self, data)
    end
    return sum
  end

  local function watery_freezable(self, data)
    local temp = self.temp
    local wet = self.wetness
    local state = self.state
    local delta = 0
    if data.kind == "water" then
      wet = wet + data.amount
      if wet > 100 then wet = 100 end
      if state == "BURNING" then
        state = "SMOLDERING"
        delta = -20
      elseif state == "SMOLDERING" then
        state = "NORMAL"
        delta = -10
      elseif temp < 5 then
        state = "FROZEN"
        delta = -5
      else
        delta = -2
      end
    elseif data.kind == "fire" then
      wet = wet - data.amount * 0.5
      if wet < 0 then wet = 0 end
      if state == "FROZEN" then
        state = "NORMAL"
        delta = 15
      elseif wet < 10 then
        state = "BURNING"
        delta = 25
      else
        delta = 5
      end
    elseif data.kind == "cold" then
      if self.insulated then
        delta = -1
      elseif wet > 50 then
        state = "FROZEN"
        delta = -30
      else
        delta = -8
      end
    else
      delta = 1
    end
    self.wetness = wet
    self.state = state
    self.temp = temp + delta * 0.1
    return delta
  end

  local function handler_b(self, data)
    if data.amount > 10 then
      return self.temp + data.amount
    else
      return self.temp - data.amount
    end
  end

  local ents = {}
  for i = 1, 200 do
    ents[i] = setmetatable({
      temp = 20, wetness = (i * 13) % 100,
      state = (i % 3 == 0) and "BURNING" or ((i % 3 == 1) and "FROZEN" or "NORMAL"),
      insulated = (i % 5 == 0),
      listeners = {
        env = { watery_freezable, handler_b },
        tick = { handler_b },
      },
    }, Entity)
  end

  local payloads = {
    { kind = "water", amount = 15 },
    { kind = "fire",  amount = 12 },
    { kind = "cold",  amount = 8  },
    { kind = "other", amount = 5  },
  }

  local t0 = clock()
  local acc = 0
  for step = 1, 500 do
    local p = payloads[(step % 4) + 1]
    for i = 1, 200 do
      acc = acc + ents[i]:PushEvent("env", p)
    end
  end
  local dt = (clock() - t0) * 1000.0
  assert(acc == acc)
  return dt
end

-- =========================================================================
-- Benchmark 4: Tight Numeric / Entity Physics Loop (Tier-2 Tracing JIT!)
-- =========================================================================
local function bench_tight_loop()
  local xs, ys, vxs, vys = {}, {}, {}, {}
  local N = 2000
  for i = 1, N do
    xs[i] = i * 0.5
    ys[i] = i * 0.25
    vxs[i] = 0.01 * ((i % 7) - 3)
    vys[i] = 0.01 * ((i % 5) - 2)
  end

  local function step_physics(xs, ys, vxs, vys, n, dt)
    local sum = 0.0
    for i = 1, n do
      local x = xs[i] + vxs[i] * dt
      local y = ys[i] + vys[i] * dt
      xs[i] = x
      ys[i] = y
      sum = sum + x * x + y * y
    end
    return sum
  end

  local t0 = clock()
  local total = 0.0
  for f = 1, 2000 do
    total = total + step_physics(xs, ys, vxs, vys, N, 0.033)
  end
  local dt = (clock() - t0) * 1000.0
  assert(total > 0)
  return dt
end

local d1 = bench_addcomponent()
local d2 = bench_behaviournode()
local d3 = bench_branchy_events()
local d4 = bench_tight_loop()

-- Collect Tier-2 trace stats & Tier-1 MJIT stats
local ok, jutil = pcall(require, "starvejit.util")
local t2_traces, t2_mcode = 0, 0
local t1_funcs, t1_mcode, t1_ms = 0, 0, 0
if ok and jutil then
  local tno = 1
  while true do
    local ti = jutil.traceinfo(tno)
    if not ti then break end
    t2_traces = t2_traces + 1
    local mc = jutil.tracemc(tno)
    if mc then t2_mcode = t2_mcode + #mc end
    tno = tno + 1
  end
  if jutil.mjitstats then
    local ms = jutil.mjitstats()
    if ms.enabled then
      t1_funcs = ms.compiled or 0
      t1_mcode = ms.mcode_bytes or 0
      t1_ms = (ms.compile_ns or 0) / 1e6
    end
  end
end

print(string.format(
  "AddComp=%.2fms | StopRec=%.2fms | BranchyEv=%.2fms | TightLoop=%.2fms || T1: %dfuncs %.1fKB %.2fms | T2: %dtraces %.1fKB",
  d1, d2, d3, d4, t1_funcs, t1_mcode / 1024, t1_ms, t2_traces, t2_mcode / 1024))
