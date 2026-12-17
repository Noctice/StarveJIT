/* Lua method identity and behavioral parity across the old installer ABI.
 * Exercise event and component mutations, iterator order, scheduler overrides,
 * upvalue changes and heavy collections with the interpreter and JIT.
 */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>

#include "lua.h"
#include "lauxlib.h"
#include "lualib.h"
#include "luajit.h"

#define CHECK(cond) do { \
  if (!(cond)) { \
    fprintf(stderr, "FAIL at %s:%d: %s\n", __FILE__, __LINE__, #cond); \
    exit(1); \
  } \
} while (0)

static void run_chunk(lua_State *L, const char *code, const char *chunkname)
{
  if (luaL_loadbuffer(L, code, strlen(code), chunkname) != 0) {
    fprintf(stderr, "LOAD ERROR (%s): %s\n", chunkname, lua_tostring(L, -1));
    exit(1);
  }
  if (lua_pcall(L, 0, 0, 0) != 0) {
    fprintf(stderr, "RUN ERROR (%s): %s\n", chunkname, lua_tostring(L, -1));
    exit(1);
  }
}

/* Exact replica of Klei's native C toarrayornil(...) global. */
static int l_dst_toarrayornil(lua_State *L)
{
  int n = lua_gettop(L);
  int i;
  while (n > 0 && lua_isnil(L, n))
    n--;
  if (n == 0)
    return 0;
  lua_createtable(L, n, 0);
  for (i = 1; i <= n; i++) {
    lua_pushinteger(L, i);
    lua_pushvalue(L, i);
    lua_rawset(L, -3);
  }
  return 1;
}

/* ---- Stock DST Lua modules (verbatim semantics from scripts.zip) ---- */

static const char *LUA_CLASS =
  "local TrackClassInstances = false\n"
  "ClassRegistry = {}\n"
  "local function _is_a(self, klass)\n"
  "  local m = getmetatable(self)\n"
  "  while m do if m == klass then return true end; m = m._base end\n"
  "  return false\n"
  "end\n"
  "local function _is_class(self) return rawget(self, 'is_instance') ~= nil end\n"
  "local function __index(t, k)\n"
  "  local p = rawget(t, '_')[k]\n"
  "  if p ~= nil then return p[1] end\n"
  "  return getmetatable(t)[k]\n"
  "end\n"
  "local function __newindex(t, k, v)\n"
  "  local p = rawget(t, '_')[k]\n"
  "  if p == nil then rawset(t, k, v)\n"
  "  else local old = p[1]; p[1] = v; p[2](t, v, old) end\n"
  "end\n"
  "function Class(base, _ctor, props)\n"
  "  local c = {}\n"
  "  local c_inherited = {}\n"
  "  if not _ctor and type(base) == 'function' then\n"
  "    _ctor = base; base = nil\n"
  "  elseif type(base) == 'table' then\n"
  "    for i, v in pairs(base) do c[i] = v; c_inherited[i] = v end\n"
  "    c._base = base\n"
  "  end\n"
  "  if props ~= nil then c.__index = __index; c.__newindex = __newindex\n"
  "  else c.__index = c end\n"
  "  local mt = {}\n"
  "  mt.__call = function(class_tbl, ...)\n"
  "    local obj = {}\n"
  "    if props ~= nil then\n"
  "      obj._ = {}\n"
  "      for k, v in pairs(props) do obj._[k] = { nil, v } end\n"
  "    end\n"
  "    setmetatable(obj, c)\n"
  "    if c._ctor then c._ctor(obj, ...) end\n"
  "    return obj\n"
  "  end\n"
  "  c._ctor = _ctor\n"
  "  c.is_a = _is_a\n"
  "  c.is_class = _is_class\n"
  "  c.is_instance = function(obj) return type(obj) == 'table' and _is_a(obj, c) end\n"
  "  setmetatable(c, mt)\n"
  "  ClassRegistry[c] = c_inherited\n"
  "  return c\n"
  "end\n";

static const char *LUA_UTIL =
  "function RemoveByValue(t, value)\n"
  "  if t ~= nil then\n"
  "    for i = #t, 1, -1 do\n"
  "      if t[i] == value then table.remove(t, i) end\n"
  "    end\n"
  "  end\n"
  "end\n"
  "function debugstack_oneline(n) return '<stack>' end\n";

static const char *LUA_MAINFUNCTIONS =
  "TheSim = { _tick = 100, _statictick = 50, _ticktime = 1/30 }\n"
  "function TheSim:GetTick() return self._tick end\n"
  "function TheSim:GetStaticTick() return self._statictick end\n"
  "function TheSim:GetTickTime() return self._ticktime end\n"
  "function GetTickTime() return TheSim:GetTickTime() end\n"
  "local ticktime = GetTickTime()\n"
  "function GetTime() return TheSim:GetTick() * ticktime end\n"
  "function GetStaticTime() return TheSim:GetStaticTick() * ticktime end\n"
  "function GetTick() return TheSim:GetTick() end\n"
  "function GetStaticTick() return TheSim:GetStaticTick() end\n";

static const char *LUA_STATEGRAPH =
  "StateGraphWrangler = Class(function(self)\n"
  "  self.instances = {}\n"
  "  self.updaters = {}\n"
  "  self.haveEvents = {}\n"
  "end)\n"
  "SGManager = StateGraphWrangler()\n"
  "function StateGraphWrangler:OnPushEvent(inst)\n"
  "  if self.instances[inst] then\n"
  "    self.haveEvents[inst] = true\n"
  "    return true\n"
  "  end\n"
  "  return false\n"
  "end\n"
  "StateGraphInstance = Class(function(self, sg, inst)\n"
  "  self.sg = sg\n"
  "  self.inst = inst\n"
  "  self.currentstate = sg.states.idle\n"
  "  self.bufferedevents = {}\n"
  "  self.handled_immediate = {}\n"
  "end)\n"
  "function StateGraphInstance:IsListeningForEvent(event)\n"
  "  return self.currentstate.events[event] ~= nil or self.sg.events[event] ~= nil\n"
  "end\n"
  "function StateGraphInstance:PushEvent(event, data)\n"
  "  if data then data.state = self.currentstate.name\n"
  "  else data = { state = self.currentstate.name } end\n"
  "  table.insert(self.bufferedevents, { name = event, data = data })\n"
  "end\n"
  "function StateGraphInstance:HandleEvent(eventname, data)\n"
  "  table.insert(self.handled_immediate, { name = eventname, data = data })\n"
  "end\n";

static const char *LUA_BRAIN =
  "Brain = Class(function(self)\n"
  "  self.events = {}\n"
  "end)\n"
  "function Brain:PushEvent(event, data)\n"
  "  local handler = self.events[event]\n"
  "  if handler then handler(data) end\n"
  "end\n";

static const char *LUA_BEHAVIOURTREE =
  "BehaviourNode = Class(function(self, name, children)\n"
  "  self.name = name or ''\n"
  "  self.children = children\n"
  "end)\n"
  "function BehaviourNode:Stop()\n"
  "  if self.OnStop then self:OnStop() end\n"
  "  if self.children then\n"
  "    for idx, child in ipairs(self.children) do\n"
  "      child:Stop()\n"
  "    end\n"
  "  end\n"
  "end\n"
  "PriorityNode = Class(BehaviourNode, function(self, children)\n"
  "  BehaviourNode._ctor(self, 'Priority', children)\n"
  "end)\n"
  "SequenceNode = Class(BehaviourNode, function(self, children)\n"
  "  BehaviourNode._ctor(self, 'Sequence', children)\n"
  "end)\n"
  "CustomStopNode = Class(BehaviourNode, function(self, name, children)\n"
  "  BehaviourNode._ctor(self, name, children)\n"
  "end)\n"
  "function CustomStopNode:Stop()\n"
  "  table.insert(_G.STOP_LOG, 'CUSTOM:' .. self.name)\n"
  "  if self.children then\n"
  "    for _, c in ipairs(self.children) do c:Stop() end\n"
  "  end\n"
  "end\n";

static const char *LUA_SCHEDULER =
  "local function GetSchedulerTick(isstatic)\n"
  "  return isstatic and GetStaticTick() or GetTick()\n"
  "end\n"
  "local function GetSchedulerTime(isstatic)\n"
  "  return isstatic and GetStaticTime() or GetTime()\n"
  "end\n"
  "Periodic = Class(function(self, fn, period, limit, id, nexttick, ...)\n"
  "  self.fn = fn\n"
  "  self.id = id\n"
  "  self.period = period\n"
  "  self.limit = limit\n"
  "  self.nexttick = nexttick\n"
  "  self.list = nil\n"
  "  self.onfinish = nil\n"
  "  self.arg = toarrayornil(...)\n"
  "end)\n"
  "function Periodic:Cancel()\n"
  "  self.limit = 0\n"
  "  if self.list then\n"
  "    self.list[self] = nil\n"
  "    self.list = nil\n"
  "  end\n"
  "  if self.onfinish then\n"
  "    if self.arg then\n"
  "      self.onfinish(self, false, unpack(self.arg))\n"
  "    else\n"
  "      self.onfinish(self, false)\n"
  "    end\n"
  "    self.onfinish = nil\n"
  "  end\n"
  "  self.fn = nil\n"
  "  self.arg = nil\n"
  "  self.nexttick = nil\n"
  "end\n"
  "local Scheduler = Class(function(self, isstatic)\n"
  "  self.isstatic = isstatic\n"
  "  self.attime = {}\n"
  "end)\n"
  "function Scheduler:ExecuteInTime(timefromnow, fn, id, ...)\n"
  "  return self:ExecutePeriodic(timefromnow, fn, 1, nil, id, ...)\n"
  "end\n"
  "function Scheduler:GetListForTimeFromNow(dt)\n"
  "  local nowtick = GetSchedulerTick(self.isstatic)\n"
  "  local wakeuptick = math.ceil((GetSchedulerTime(self.isstatic) + dt) / GetTickTime() - 0.0001)\n"
  "  if wakeuptick <= nowtick then wakeuptick = nowtick + 1 end\n"
  "  local list = self.attime[wakeuptick]\n"
  "  if not list then list = {}; self.attime[wakeuptick] = list end\n"
  "  return list, wakeuptick\n"
  "end\n"
  "function Scheduler:ExecutePeriodic(period, fn, limit, initialdelay, id, ...)\n"
  "  local list, nexttick = self:GetListForTimeFromNow(initialdelay or period)\n"
  "  local periodic = Periodic(fn, period, limit, id, nexttick, ...)\n"
  "  list[periodic] = true\n"
  "  periodic.list = list\n"
  "  return periodic\n"
  "end\n"
  "scheduler = Scheduler()\n"
  "staticScheduler = Scheduler(true)\n";

static const char *LUA_MODS =
  "local function runmodfn(fn, mod, modtype)\n"
  "  return function(...) return fn(...) end\n"
  "end\n"
  "local ModWrangler = Class(function(self)\n"
  "  self.mods = {}\n"
  "  self.enabledmods = {}\n"
  "end)\n"
  "function ModWrangler:GetMod(modname)\n"
  "  for i, mod in ipairs(self.mods) do\n"
  "    if mod.modname == modname then return mod end\n"
  "  end\n"
  "end\n"
  "function ModWrangler:GetPostInitFns(type, id)\n"
  "  local retfns = {}\n"
  "  for i, modname in ipairs(self.enabledmods) do\n"
  "    local mod = self:GetMod(modname)\n"
  "    if mod.postinitfns[type] then\n"
  "      local modfns = nil\n"
  "      if id then modfns = mod.postinitfns[type][id]\n"
  "      else modfns = mod.postinitfns[type] end\n"
  "      if modfns ~= nil then\n"
  "        for i, modfn in ipairs(modfns) do\n"
  "          table.insert(retfns, runmodfn(modfn, mod, id and type .. ': ' .. id or type))\n"
  "        end\n"
  "      end\n"
  "    end\n"
  "  end\n"
  "  return retfns\n"
  "end\n"
  "ModManager = ModWrangler()\n";

static const char *LUA_ENTITYSCRIPT_BASE =
  "local Components = {}\n"
  "_G._MOCK_COMPONENTS = {}\n"
  "local function LoadComponent(name)\n"
  "  if Components[name] == nil then\n"
  "    Components[name] = _G._MOCK_COMPONENTS[name]\n"
  "  end\n"
  "  return Components[name]\n"
  "end\n"
  "EntityScript = Class(function(self)\n"
  "  self.components = {}\n"
  "  self.lower_components_shadow = {}\n"
  "  self.actioncomponents = {}\n"
  "  self.tags = {}\n"
  "  self.replica = { _ = {} }\n"
  "end)\n"
  "function EntityScript:AddTag(tag) self.tags[tag] = true end\n"
  "function EntityScript:RemoveTag(tag) self.tags[tag] = nil end\n"
  "function EntityScript:HasTag(tag) return self.tags[tag] == true end\n"
  "function EntityScript:AddComponent(name)\n"
  "  local lower_name = string.lower(name)\n"
  "  if self.lower_components_shadow[lower_name] ~= nil then\n"
  "    _G.DUP_COMP_WARN = (_G.DUP_COMP_WARN or 0) + 1\n"
  "    local existingcmp = self.components[lower_name]\n"
  "    if existingcmp == nil then\n"
  "      for k, v in pairs(self.components) do\n"
  "        if string.lower(k) == lower_name then existingcmp = v; break end\n"
  "      end\n"
  "    end\n"
  "    return existingcmp\n"
  "  end\n"
  "  local cmp = LoadComponent(name)\n"
  "  if not cmp then error('component ' .. name .. ' does not exist!') end\n"
  "  self:ReplicateComponent(name)\n"
  "  local loadedcmp = cmp(self)\n"
  "  self.components[name] = loadedcmp\n"
  "  self.lower_components_shadow[lower_name] = true\n"
  "  local postinitfns = ModManager:GetPostInitFns('ComponentPostInit', name)\n"
  "  for _, fn in ipairs(postinitfns) do fn(loadedcmp, self) end\n"
  "  self:RegisterComponentActions(name)\n"
  "  return loadedcmp\n"
  "end\n"
  "local function AddListener(t, event, inst, fn)\n"
  "  local listeners = t[event]\n"
  "  if not listeners then listeners = {}; t[event] = listeners end\n"
  "  local listener_fns = listeners[inst]\n"
  "  if not listener_fns then listener_fns = {}; listeners[inst] = listener_fns end\n"
  "  table.insert(listener_fns, fn)\n"
  "end\n"
  "function EntityScript:ListenForEvent(event, fn, source)\n"
  "  source = source or self\n"
  "  if not source.event_listeners then source.event_listeners = {} end\n"
  "  AddListener(source.event_listeners, event, self, fn)\n"
  "  if not self.event_listening then self.event_listening = {} end\n"
  "  AddListener(self.event_listening, event, source, fn)\n"
  "end\n"
  "local function RemoveListener(t, event, inst, fn)\n"
  "  if not t then return end\n"
  "  local listeners = t[event]\n"
  "  if not listeners then return end\n"
  "  local listener_fns = listeners[inst]\n"
  "  if listener_fns then\n"
  "    RemoveByValue(listener_fns, fn)\n"
  "    if next(listener_fns) == nil then listeners[inst] = nil end\n"
  "  end\n"
  "  if next(listeners) == nil then t[event] = nil end\n"
  "end\n"
  "function EntityScript:RemoveEventCallback(event, fn, source)\n"
  "  assert(type(fn) == 'function')\n"
  "  source = source or self\n"
  "  RemoveListener(source.event_listeners, event, self, fn)\n"
  "  RemoveListener(self.event_listening, event, source, fn)\n"
  "end\n"
  "function EntityScript:PushEvent_Internal(event, data, immediate)\n"
  "  if self.event_listeners then\n"
  "    local listeners = self.event_listeners[event]\n"
  "    if listeners then\n"
  "      local tocall = {}\n"
  "      for entity, fns in pairs(listeners) do\n"
  "        for i, fn in ipairs(fns) do table.insert(tocall, fn) end\n"
  "      end\n"
  "      for i, fn in ipairs(tocall) do fn(self, data) end\n"
  "    end\n"
  "  end\n"
  "  if self.sg then\n"
  "    if immediate then\n"
  "      self.sg:HandleEvent(event, data)\n"
  "    elseif self.sg:IsListeningForEvent(event) and SGManager:OnPushEvent(self.sg) then\n"
  "      self.sg:PushEvent(event, data)\n"
  "    end\n"
  "  end\n"
  "  if self.brain then\n"
  "    self.brain:PushEvent(event, data)\n"
  "  end\n"
  "end\n"
  "function EntityScript:PushEvent(event, data)\n"
  "  self:PushEvent_Internal(event, data, false)\n"
  "end\n"
  "function EntityScript:PushEventImmediate(event, data)\n"
  "  self:PushEvent_Internal(event, data, true)\n"
  "end\n";

static const char *LUA_ENTITYREPLICA =
  "TheWorld = { ismastersim = true }\n"
  "local REPLICATABLE_COMPONENTS = { health = true, inventory = true }\n"
  "local Replicas = {}\n"
  "_G._MOCK_REPLICAS = {}\n"
  "function EntityScript:ReplicateComponent(name)\n"
  "  if not REPLICATABLE_COMPONENTS[name] then return end\n"
  "  if TheWorld.ismastersim then\n"
  "    self:AddTag('_' .. name)\n"
  "    if self:HasTag('__' .. name) then\n"
  "      self:RemoveTag('__' .. name)\n"
  "      return\n"
  "    end\n"
  "  end\n"
  "  if rawget(self.replica, '_')[name] ~= nil then\n"
  "    _G.DUP_REP_WARN = (_G.DUP_REP_WARN or 0) + 1\n"
  "  end\n"
  "  local filename = name .. '_replica'\n"
  "  local cmp = Replicas[filename]\n"
  "  if cmp == nil then\n"
  "    cmp = _G._MOCK_REPLICAS[filename]\n"
  "    Replicas[filename] = cmp\n"
  "  end\n"
  "  assert(cmp ~= nil, 'replica ' .. name .. ' does not exist!')\n"
  "  rawset(self.replica._, name, cmp(self))\n"
  "end\n";

static const char *LUA_COMPONENTACTIONS =
  "local ACTION_COMPONENT_IDS = { health = 1, edible = 2, workable = 3 }\n"
  "local MOD_ACTION_COMPONENT_IDS = {}\n"
  "function _G.AddMockModAction(modname, compname, id)\n"
  "  if MOD_ACTION_COMPONENT_IDS[modname] == nil then\n"
  "    MOD_ACTION_COMPONENT_IDS[modname] = {}\n"
  "  end\n"
  "  MOD_ACTION_COMPONENT_IDS[modname][compname] = id\n"
  "end\n"
  "function _G.ClearMockModActions()\n"
  "  for k in pairs(MOD_ACTION_COMPONENT_IDS) do MOD_ACTION_COMPONENT_IDS[k] = nil end\n"
  "end\n"
  "function EntityScript:RegisterComponentActions(name)\n"
  "  local id = ACTION_COMPONENT_IDS[name]\n"
  "  if id ~= nil then\n"
  "    table.insert(self.actioncomponents, id)\n"
  "    if self.actionreplica ~= nil then\n"
  "      self.actionreplica.actioncomponents:set(self.actioncomponents)\n"
  "    end\n"
  "  end\n"
  "  for modname, idmap in pairs(MOD_ACTION_COMPONENT_IDS) do\n"
  "    id = idmap[name]\n"
  "    if id ~= nil then\n"
  "      if self.modactioncomponents == nil then\n"
  "        self.modactioncomponents = { [modname] = {} }\n"
  "      elseif self.modactioncomponents[modname] == nil then\n"
  "        self.modactioncomponents[modname] = {}\n"
  "      end\n"
  "      table.insert(self.modactioncomponents[modname], id)\n"
  "      if self.actionreplica ~= nil then\n"
  "        self.actionreplica.modactioncomponents[modname]:set(self.modactioncomponents[modname])\n"
  "      end\n"
  "    end\n"
  "  end\n"
  "end\n";

static lua_State *make_dst_vm(int jit_on)
{
  lua_State *L = luaL_newstate();
  CHECK(L != NULL);
  luaL_openlibs(L);
  if (!jit_on)
    luaJIT_setmode(L, 0, LUAJIT_MODE_ENGINE | LUAJIT_MODE_OFF);
  lua_pushcfunction(L, l_dst_toarrayornil);
  lua_setglobal(L, "toarrayornil");

  run_chunk(L, LUA_CLASS, "@scripts/class.lua");
  run_chunk(L, LUA_UTIL, "@scripts/util.lua");
  run_chunk(L, LUA_MAINFUNCTIONS, "@scripts/mainfunctions.lua");
  run_chunk(L, LUA_STATEGRAPH, "@scripts/stategraph.lua");
  run_chunk(L, LUA_BRAIN, "@scripts/brain.lua");
  run_chunk(L, LUA_BEHAVIOURTREE, "@scripts/behaviourtree.lua");
  run_chunk(L, LUA_SCHEDULER, "@scripts/scheduler.lua");
  run_chunk(L, LUA_MODS, "@scripts/mods.lua");
  run_chunk(L, LUA_ENTITYSCRIPT_BASE, "@scripts/entityscript.lua");
  run_chunk(L, LUA_ENTITYREPLICA, "@scripts/entityreplica.lua");
  run_chunk(L, LUA_COMPONENTACTIONS, "@scripts/componentactions.lua");
  return L;
}

/* =========================================================================
 * Test 1: Env var gate, Idempotency, Mod-Override Protection
 * ========================================================================= */
static void set_legacy_option(const char *value)
{
#ifdef _WIN32
  CHECK(_putenv_s("STARVEJIT_DST_OPT_CORE_FAST", value ? value : "") == 0);
#else
  if (value) CHECK(setenv("STARVEJIT_DST_OPT_CORE_FAST", value, 1) == 0);
  else CHECK(unsetenv("STARVEJIT_DST_OPT_CORE_FAST") == 0);
#endif
}

static void test_install_gating_and_identity(void)
{
  int i, n1;
  lua_State *L;
  const char *cases[] = {NULL, "0", "1"};
  for (i = 0; i < 3; ++i) {
    int top;
    set_legacy_option(cases[i]);
    L = make_dst_vm(1);
    run_chunk(L,
      "local function current() return {\n"
      "  EntityScript.ListenForEvent, EntityScript.RemoveEventCallback,\n"
      "  EntityScript.PushEvent_Internal, EntityScript.PushEvent,\n"
      "  EntityScript.PushEventImmediate, EntityScript.ReplicateComponent,\n"
      "  EntityScript.RegisterComponentActions, EntityScript.AddComponent,\n"
      "  Periodic.Cancel, scheduler.ExecutePeriodic, scheduler.ExecuteInTime,\n"
      "  ModManager.GetPostInitFns, BehaviourNode.Stop, PriorityNode.Stop,\n"
      "  SequenceNode.Stop, CustomStopNode.Stop } end\n"
      "local saved=current() assert(#saved==16)\n"
      "local name,helper=debug.getupvalue(saved[1],1) assert(name=='AddListener')\n"
      "function verify_methods()\n"
      "  local live=current()\n"
      "  for i=1,#saved do\n"
      "    assert(rawequal(saved[i],live[i]), 'method replaced '..i)\n"
      "    assert(debug.getinfo(live[i],'S').what=='Lua')\n"
      "  end\n"
      "  local n,v=debug.getupvalue(live[1],1) assert(n==name and v==helper)\n"
      "end\n"
      "verify_methods()\n", "=before_install");
    lua_getglobal(L, "EntityScript");
    lua_getfield(L, -1, "AddComponent");
    top = lua_gettop(L);
    CHECK(starvejit_install_dst_core_fast(L) == 0);
    CHECK(starvejit_is_dst_core_fast_fn(L, -1) == 0);
    CHECK(lua_gettop(L) == top && !lua_iscfunction(L, -1));
    lua_pop(L, 2);
    run_chunk(L,
      "verify_methods()\n"
      "local e=EntityScript() local count=0\n"
      "local function cb() count=count+1 end\n"
      "for i=1,500 do e:ListenForEvent('x',cb) e:PushEvent('x')\n"
      "  e:RemoveEventCallback('x',cb) end\n"
      "assert(count==500) collectgarbage('collect') verify_methods()\n",
      "=after_warmup");
    CHECK(starvejit_install_dst_core_fast(L) == 0);
    run_chunk(L, "verify_methods()", "=repeat_install");
    lua_close(L);
  }
  set_legacy_option(NULL);

  /* 1c. Mod overrides (even with matching basename under mods/) are NOT replaced! */
  L = make_dst_vm(1);
  run_chunk(L,
    "function EntityScript:ListenForEvent(ev, fn, src) _G.MOD_LFE = true end\n",
    "@../mods/workshop-12345/scripts/entityscript.lua");
  run_chunk(L,
    "function BehaviourNode:Stop() _G.MOD_STOP = true end\n",
    "@my_mod.lua");
  n1 = starvejit_install_dst_core_fast(L);
  CHECK(n1 == 0);
  run_chunk(L,
    "assert(debug.getinfo(EntityScript.ListenForEvent, 'S').what == 'Lua')\n"
    "assert(debug.getinfo(BehaviourNode.Stop, 'S').what == 'Lua')\n"
    "local e = EntityScript()\n"
    "e:ListenForEvent('x', function() end)\n"
    "assert(_G.MOD_LFE == true)\n",
    "=test_mod_guard");
  lua_close(L);

  printf("  [OK] Test 1: Lua function identity, warmup and mod overrides\n");
}

/* =========================================================================
 * Compare normal dispatch with calls through the retired installer ABI
 * ========================================================================= */
static const char *LUA_PARITY_SCENARIO =
  "local log = {}\n"
  "local function emit(s) table.insert(log, tostring(s)) end\n"
  "\n"
  "-- === P1 & P2: ListenForEvent / RemoveEventCallback ===\n"
  "do\n"
  "  local a, b = EntityScript(), EntityScript()\n"
  "  local f1 = function(inst, d) emit('f1:' .. tostring(d and d.v)) end\n"
  "  local f2 = function(inst, d) emit('f2:' .. tostring(d and d.v)) end\n"
  "  -- Self listen + duplicate registration\n"
  "  a:ListenForEvent('hit', f1)\n"
  "  a:ListenForEvent('hit', f2)\n"
  "  a:ListenForEvent('hit', f1)\n"
  "  a:PushEvent('hit', { v = 1 })\n"
  "  -- RemoveByValue must remove ALL occurrences of f1!\n"
  "  a:RemoveEventCallback('hit', f1)\n"
  "  a:PushEvent('hit', { v = 2 })\n"
  "  -- Removing last callback cleans listeners[inst] and t[event]\n"
  "  a:RemoveEventCallback('hit', f2)\n"
  "  emit('el_empty=' .. tostring(a.event_listeners.hit == nil))\n"
  "  emit('eg_empty=' .. tostring(a.event_listening.hit == nil))\n"
  "  emit('el_tbl=' .. tostring(type(a.event_listeners)))\n"
  "  -- Cross-entity listen & remove\n"
  "  b:ListenForEvent('ping', f1, a)\n"
  "  a:PushEvent('ping', { v = 99 })\n"
  "  b:RemoveEventCallback('ping', f1, a)\n"
  "  emit('cross_el=' .. tostring(a.event_listeners.ping == nil))\n"
  "  emit('cross_eg=' .. tostring(b.event_listening.ping == nil))\n"
  "  -- Error on non-function fn in RemoveEventCallback\n"
  "  local ok = pcall(function() a:RemoveEventCallback('hit', 123) end)\n"
  "  emit('rm_err=' .. tostring(ok))\n"
  "  -- Error on nil event in ListenForEvent\n"
  "  local ok2 = pcall(function() a:ListenForEvent(nil, f1) end)\n"
  "  emit('lfe_nil_err=' .. tostring(ok2))\n"
  "  -- Metatable __newindex fallback on plain object\n"
  "  local mt_writes = 0\n"
  "  local proxy = setmetatable({}, {\n"
  "    __index = EntityScript,\n"
  "    __newindex = function(t, k, v) mt_writes = mt_writes + 1; rawset(t, k, v) end,\n"
  "  })\n"
  "  proxy:ListenForEvent('mt_ev', f1)\n"
  "  emit('mt_writes=' .. mt_writes)\n"
  "end\n"
  "\n"
  "-- === P3: PushEvent / PushEventImmediate / PushEvent_Internal ===\n"
  "do\n"
  "  local e = EntityScript()\n"
  "  -- Re-entrant remove & add during callback\n"
  "  local cbA, cbB, cbC\n"
  "  cbC = function(inst, d) emit('cbC:' .. d) end\n"
  "  cbB = function(inst, d) emit('cbB:' .. d) end\n"
  "  cbA = function(inst, d)\n"
  "    emit('cbA:' .. d)\n"
  "    inst:RemoveEventCallback('reent', cbB)\n"
  "    inst:ListenForEvent('reent', cbC)\n"
  "  end\n"
  "  e:ListenForEvent('reent', cbA)\n"
  "  e:ListenForEvent('reent', cbB)\n"
  "  e:PushEvent('reent', 1)\n"
  "  e:PushEvent('reent', 2)\n"
  "\n"
  "  -- >64 callbacks + GC during callback #1\n"
  "  local gc_ent = EntityScript()\n"
  "  local gc_fired = 0\n"
  "  gc_ent:ListenForEvent('burst', function(inst, d)\n"
  "    inst.event_listeners = nil\n"
  "    inst.event_listening = nil\n"
  "    collectgarbage('collect')\n"
  "    collectgarbage('collect')\n"
  "    gc_fired = gc_fired + 1\n"
  "  end)\n"
  "  for i = 2, 90 do\n"
  "    local idx = i\n"
  "    gc_ent:ListenForEvent('burst', function(inst, d) gc_fired = gc_fired + idx end)\n"
  "  end\n"
  "  gc_ent:PushEvent('burst', 0)\n"
  "  emit('gc_fired=' .. gc_fired)\n"
  "\n"
  "  -- StateGraphInstance + SGManager + Brain\n"
  "  local sgdef = {\n"
  "    states = { idle = { name = 'idle', events = { state_ev = true } } },\n"
  "    events = { global_ev = true },\n"
  "  }\n"
  "  local se = EntityScript()\n"
  "  local sg = StateGraphInstance(sgdef, se)\n"
  "  se.sg = sg\n"
  "  SGManager.instances[sg] = SGManager.updaters\n"
  "  se:PushEvent('unhandled_ev', { k = 1 })\n"
  "  emit('sg_unhandled=' .. #sg.bufferedevents .. ':' .. tostring(SGManager.haveEvents[sg]))\n"
  "  se:PushEvent('state_ev', { k = 2 })\n"
  "  emit('sg_state=' .. #sg.bufferedevents .. ':' .. sg.bufferedevents[1].name .. ':' .. sg.bufferedevents[1].data.state .. ':' .. tostring(SGManager.haveEvents[sg]))\n"
  "  se:PushEvent('global_ev', nil)\n"
  "  emit('sg_global=' .. #sg.bufferedevents .. ':' .. sg.bufferedevents[2].name)\n"
  "  se:PushEventImmediate('imm_ev', { v = 7 })\n"
  "  emit('sg_imm=' .. #sg.handled_immediate .. ':' .. sg.handled_immediate[1].name .. ':' .. sg.handled_immediate[1].data.v)\n"
  "  -- SG not in SGManager.instances\n"
  "  SGManager.instances[sg] = nil\n"
  "  se:PushEvent('state_ev', { k = 3 })\n"
  "  emit('sg_notin=' .. #sg.bufferedevents)\n"
  "  -- Callback clears self.sg\n"
  "  SGManager.instances[sg] = SGManager.updaters\n"
  "  se:ListenForEvent('clear_sg', function(inst) inst.sg = nil end)\n"
  "  se:PushEvent('clear_sg', {})\n"
  "  emit('sg_cleared=' .. tostring(se.sg))\n"
  "  -- Instance override of sg.IsListeningForEvent\n"
  "  se.sg = sg\n"
  "  sg.IsListeningForEvent = function(self, ev) emit('custom_isl:' .. ev); return ev == 'magic' end\n"
  "  se:PushEvent('magic', {})\n"
  "  emit('sg_magic=' .. #sg.bufferedevents)\n"
  "  -- Override SGManager.OnPushEvent\n"
  "  sg.IsListeningForEvent = nil\n"
  "  local orig_sgm_ope = SGManager.OnPushEvent\n"
  "  SGManager.OnPushEvent = function(self, s) emit('custom_sgm_ope'); return orig_sgm_ope(self, s) end\n"
  "  se:PushEvent('state_ev', {})\n"
  "  SGManager.OnPushEvent = orig_sgm_ope\n"
  "  -- Non-string event keys (number and table)\n"
  "  local ktbl = {}\n"
  "  local ne = EntityScript()\n"
  "  local ncb = function(inst, d) emit('nkey:' .. tostring(d)) end\n"
  "  ne:ListenForEvent(42, ncb)\n"
  "  ne:ListenForEvent(ktbl, ncb)\n"
  "  ne:PushEvent(42, 'num')\n"
  "  ne:PushEvent(ktbl, 'tbl')\n"
  "  ne:RemoveEventCallback(42, ncb)\n"
  "  ne:RemoveEventCallback(ktbl, ncb)\n"
  "  emit('nkey_clean=' .. tostring(ne.event_listeners[42] == nil and ne.event_listeners[ktbl] == nil))\n"
  "\n"
  "  -- Brain & Class(Brain, ...) subclass + Brain override\n"
  "  local SubBrain = Class(Brain, function(self) Brain._ctor(self) end)\n"
  "  local be = EntityScript()\n"
  "  local br = SubBrain()\n"
  "  br.events.gohome = function(d) emit('brain_gohome:' .. d.x) end\n"
  "  be.brain = br\n"
  "  be:PushEvent('ignored', { x = 1 })\n"
  "  be:PushEvent('gohome', { x = 42 })\n"
  "  local CustomBrain = Class(Brain, function(self) Brain._ctor(self) end)\n"
  "  function CustomBrain:PushEvent(ev, d) emit('custom_brain:' .. ev) end\n"
  "  be.brain = CustomBrain()\n"
  "  be:PushEvent('any', {})\n"
  "\n"
  "  -- Instance override of PushEvent_Internal\n"
  "  local oe = EntityScript()\n"
  "  oe.PushEvent_Internal = function(self, ev, d, imm)\n"
  "    emit('override_pei:' .. ev .. ':' .. tostring(imm))\n"
  "  end\n"
  "  oe:PushEvent('a', 1)\n"
  "  oe:PushEventImmediate('b', 2)\n"
  "end\n"
  "\n"
  "-- === P4: BehaviourNode.Stop ===\n"
  "do\n"
  "  _G.STOP_LOG = {}\n"
  "  local leaf1 = BehaviourNode('L1')\n"
  "  leaf1.OnStop = function(self) table.insert(_G.STOP_LOG, 'ON:' .. self.name) end\n"
  "  local leaf2 = BehaviourNode('L2')\n"
  "  local leaf3 = CustomStopNode('L3', { BehaviourNode('L3a') })\n"
  "  leaf3.children[1].OnStop = function(self) table.insert(_G.STOP_LOG, 'ON:' .. self.name) end\n"
  "  -- Node with Class props\n"
  "  local PropNode = Class(BehaviourNode, function(self, name)\n"
  "    BehaviourNode._ctor(self, name)\n"
  "    self.OnStop = function(s) table.insert(_G.STOP_LOG, 'PROP:' .. s.name) end\n"
  "  end, { OnStop = function() end })\n"
  "  local pnode = PropNode('P1')\n"
  "  local seq = SequenceNode({ leaf1, leaf2, pnode })\n"
  "  seq.OnStop = function(self) table.insert(_G.STOP_LOG, 'ON:SEQ') end\n"
  "  local root = PriorityNode({ seq, leaf3 })\n"
  "  root.OnStop = function(self) table.insert(_G.STOP_LOG, 'ON:ROOT') end\n"
  "  root:Stop()\n"
  "  emit('bn_stop=' .. table.concat(_G.STOP_LOG, ','))\n"
  "\n"
  "  -- Deep tree > 64 depth (tests recursion depth fallback!)\n"
  "  local deep_cnt = 0\n"
  "  local cur = BehaviourNode('D80')\n"
  "  cur.OnStop = function() deep_cnt = deep_cnt + 1 end\n"
  "  for i = 79, 1, -1 do\n"
  "    local p = BehaviourNode('D' .. i, { cur })\n"
  "    if i % 10 == 0 then p.OnStop = function() deep_cnt = deep_cnt + 1 end end\n"
  "    cur = p\n"
  "  end\n"
  "  cur:Stop()\n"
  "  emit('bn_deep=' .. deep_cnt)\n"
  "\n"
  "  -- OnStop mutating self.children mid-traversal\n"
  "  local mut_log = {}\n"
  "  local mc1 = BehaviourNode('MC1')\n"
  "  mc1.OnStop = function() table.insert(mut_log, 'MC1') end\n"
  "  local mc2 = BehaviourNode('MC2')\n"
  "  mc2.OnStop = function() table.insert(mut_log, 'MC2') end\n"
  "  local mroot = BehaviourNode('MROOT', { mc1 })\n"
  "  mroot.OnStop = function(self) table.insert(mut_log, 'MROOT'); self.children = { mc2 } end\n"
  "  mroot:Stop()\n"
  "  emit('bn_mut=' .. table.concat(mut_log, ','))\n"
  "  -- Lua looks up OnStop twice and resolves ipairs after the callback.\n"
  "  local log, saved, root = {}, ipairs, {}\n"
  "  local kids = setmetatable({mc1}, {__index = function() error('ipairs is raw') end})\n"
  "  local reads = 0\n"
  "  setmetatable(root, {__index = function(_, k)\n"
  "    if k == 'OnStop' then\n"
  "      reads = reads + 1\n"
  "      local id = reads\n"
  "      return function()\n"
  "        log[#log+1] = 'call' .. id\n"
  "        ipairs = function(t)\n"
  "          log[#log+1] = 'iter'\n"
  "          return saved(t)\n"
  "        end\n"
  "      end\n"
  "    elseif k == 'children' then\n"
  "      log[#log+1] = 'kids'\n"
  "      return kids\n"
  "    end\n"
  "  end})\n"
  "  local ok = pcall(BehaviourNode.Stop, root)\n"
  "  ipairs = saved\n"
  "  assert(ok and table.concat(log, ',') == 'call2,kids,kids,iter')\n"
  "  emit('bn_meta=' .. tostring(ok) .. ':' .. table.concat(log, ','))\n"
  "end\n"
  "\n"
  "-- === P5: Periodic.Cancel + Scheduler.ExecuteInTime / ExecutePeriodic ===\n"
  "do\n"
  "  TheSim._tick = 100\n"
  "  local fn = function() end\n"
  "  local p0 = scheduler:ExecuteInTime(0, fn, 'id0')\n"
  "  emit('p0=' .. p0.nexttick .. ':' .. p0.limit .. ':' .. tostring(p0.arg) .. ':' .. tostring(p0.list[p0]))\n"
  "  local p1 = scheduler:ExecuteInTime(1/30, fn, 'id1', nil, nil)\n"
  "  emit('p1=' .. p1.nexttick .. ':' .. tostring(p1.arg))\n"
  "  local p2 = scheduler:ExecuteInTime(5/30, fn, 'id2', 10, nil, 30, nil, nil)\n"
  "  emit('p2=' .. p2.nexttick .. ':' .. tostring(p2.arg[1]) .. ':' .. tostring(p2.arg[2]) .. ':' .. tostring(p2.arg[3]) .. ':' .. tostring(p2.arg.n))\n"
  "  local p3 = scheduler:ExecutePeriodic(2/30, fn, 5, 0, 'id3', 'a', 'b')\n"
  "  emit('p3=' .. p3.nexttick .. ':' .. p3.period .. ':' .. p3.limit .. ':' .. p3.arg[1] .. ':' .. p3.arg[2])\n"
  "  local p4 = scheduler:ExecutePeriodic(2/30, fn, nil, 4/30, 'id4', 'x')\n"
  "  emit('p4=' .. p4.nexttick .. ':' .. tostring(p4.limit) .. ':' .. p4.arg[1])\n"
  "  -- staticScheduler fallback\n"
  "  local ps = staticScheduler:ExecuteInTime(2/30, fn, 'ids', 'st')\n"
  "  emit('ps=' .. ps.nexttick .. ':' .. ps.arg[1])\n"
  "  -- Fast Cancel (no onfinish)\n"
  "  local old_list = p2.list\n"
  "  p2:Cancel()\n"
  "  emit('c2=' .. p2.limit .. ':' .. tostring(p2.list) .. ':' .. tostring(old_list[p2]) .. ':' .. tostring(p2.fn) .. ':' .. tostring(p2.arg) .. ':' .. tostring(p2.nexttick))\n"
  "  -- Cancel WITH onfinish + args\n"
  "  p3.onfinish = function(self, done, a1, a2)\n"
  "    emit('of3=' .. tostring(done) .. ':' .. tostring(a1) .. ':' .. tostring(a2) .. ':' .. self.limit)\n"
  "  end\n"
  "  p3:Cancel()\n"
  "  emit('c3=' .. tostring(p3.onfinish) .. ':' .. tostring(p3.fn))\n"
  "  -- Cancel WITH onfinish, no args\n"
  "  p0.onfinish = function(self, done, a1) emit('of0=' .. tostring(done) .. ':' .. tostring(a1)) end\n"
  "  p0:Cancel()\n"
  "end\n"
  "\n"
  "-- === P6 & P7: ModManager.GetPostInitFns + AddComponent + ReplicateComponent + RegisterComponentActions ===\n"
  "do\n"
  "  -- Define mock components (plain Class, props Class, recursive Class, custom factory)\n"
  "  local PropChanges = {}\n"
  "  local HealthComp = Class(function(self, inst)\n"
  "    self.inst = inst\n"
  "    self.maxhealth = 100\n"
  "    self.currenthealth = 100\n"
  "    self.f1 = 1; self.f2 = 2; self.f3 = 3; self.f4 = 4\n"
  "    self.f5 = 5; self.f6 = 6; self.f7 = 7; self.f8 = 8\n"
  "  end, nil, {\n"
  "    currenthealth = function(self, val, old)\n"
  "      table.insert(PropChanges, tostring(old) .. '->' .. tostring(val))\n"
  "    end,\n"
  "  })\n"
  "  local HealthReplica = Class(function(self, inst)\n"
  "    self.inst = inst\n"
  "    self.is_replica = true\n"
  "  end)\n"
  "  local EdibleComp = Class(function(self, inst)\n"
  "    self.inst = inst\n"
  "    self.foodvalue = 25\n"
  "  end)\n"
  "  local MixedComp = Class(function(self, inst)\n"
  "    self.inst = inst\n"
  "    self.tag = 'mixed'\n"
  "  end)\n"
  "  local RecComp = Class(function(self, inst)\n"
  "    self.inst = inst\n"
  "    inst:AddComponent('edible')\n"
  "  end)\n"
  "  _G._MOCK_COMPONENTS.health = HealthComp\n"
  "  _G._MOCK_COMPONENTS.edible = EdibleComp\n"
  "  _G._MOCK_COMPONENTS.MyMixed = MixedComp\n"
  "  _G._MOCK_COMPONENTS.reccmp = RecComp\n"
  "  _G._MOCK_COMPONENTS.customfn = function(inst) return { inst = inst, custom = 77 } end\n"
  "  _G._MOCK_REPLICAS.health_replica = HealthReplica\n"
  "\n"
  "  -- 0 enabled mods: GetPostInitFns returns empty\n"
  "  emit('mm0=' .. #ModManager:GetPostInitFns('ComponentPostInit', 'health'))\n"
  "\n"
  "  -- Observe a replaced iterator even for empty lists after warmup.\n"
  "  local ip, sm, pp = ipairs, setmetatable, pairs\n"
  "  local log = {}\n"
  "  local function wrap(name, f)\n"
  "    return function(...)\n"
  "      log[#log+1] = name\n"
  "      return f(...)\n"
  "    end\n"
  "  end\n"
  "  local instance = EntityScript()\n"
  "  ipairs = wrap('ip', ip)\n"
  "  ModManager:GetPostInitFns('ComponentPostInit', 'edible')\n"
  "  instance:AddComponent('edible')\n"
  "  ipairs = ip\n"
  "  emit('iterators=' .. table.concat(log, ','))\n"
  "  instance = EntityScript()\n"
  "  log = {}\n"
  "  setmetatable, pairs = wrap('sm', sm), wrap('pp', pp)\n"
  "  instance:AddComponent('health')\n"
  "  setmetatable, pairs = sm, pp\n"
  "  emit('constructor=' .. table.concat(log, ','))\n"
  "  local mt = getmetatable(EdibleComp)\n"
  "  local ctor, oldidx, calls = EdibleComp._ctor, mt.__index, 0\n"
  "  EdibleComp._ctor = nil\n"
  "  mt.__index = function(_,key)\n"
  "    if key == '_ctor' then calls = calls + 1; return ctor end\n"
  "  end\n"
  "  EntityScript():AddComponent('edible')\n"
  "  mt.__index, EdibleComp._ctor = oldidx, ctor\n"
  "  emit('inherited_ctor=' .. calls)\n"
  "  -- A constructor may change the iterator after AddComponent has begun.\n"
  "  -- It can supply callbacks even for an empty list. A false control is valid.\n"
  "  _G._MOCK_COMPONENTS.switchiter = function(inst)\n"
  "    local item = {id = 117}\n"
  "    ipairs = function(t)\n"
  "      if t == ModManager.enabledmods then return ip(t) end\n"
  "      return function(state, control)\n"
  "        if control == nil then\n"
  "          return false, function(c, e)\n"
  "            assert(c == item and e == inst and state == t)\n"
  "            item.id = item.id + 1\n"
  "          end\n"
  "        end\n"
  "      end, t, nil\n"
  "    end\n"
  "    return item\n"
  "  end\n"
  "  local changed = EntityScript():AddComponent('switchiter')\n"
  "  ipairs = ip\n"
  "  assert(changed.id == 118)\n"
  "  emit('switchiter=' .. changed.id)\n"
  "  local ar_sets = 0\n"
  "  local e1 = EntityScript()\n"
  "  e1.actionreplica = {\n"
  "    actioncomponents = { set = function(self, arr) ar_sets = ar_sets + #arr end },\n"
  "    modactioncomponents = { modA = { set = function(self, arr) ar_sets = ar_sets + 100 * #arr end } },\n"
  "  }\n"
  "  local h1 = e1:AddComponent('health')\n"
  "  h1.currenthealth = 80\n"
  "  emit('h1=' .. h1.currenthealth .. ':' .. h1.maxhealth .. ':' .. tostring(e1.replica._.health.is_replica) .. ':' .. tostring(e1:HasTag('_health')) .. ':' .. ar_sets)\n"
  "  -- Second health component hits cached replica strings + learned hbits!\n"
  "  local e2 = EntityScript()\n"
  "  local h2 = e2:AddComponent('health')\n"
  "  emit('h2=' .. h2.currenthealth .. ':' .. h2.f8 .. ':' .. tostring(e2.replica._.health.is_replica) .. ':' .. #e2.actioncomponents)\n"
  "  -- Stock class.lua builds empty tables. Check order both during growth\n"
  "  -- and on later instances after a larger constructor trained the cache.\n"
  "  local function order(t)\n"
  "    local ks = {}\n"
  "    for k in pairs(t) do ks[#ks+1] = tostring(k) end\n"
  "    return table.concat(ks, ',')\n"
  "  end\n"
  "  local props = {}\n"
  "  for i = 1, 11 do props['prop'..i] = function() end end\n"
  "  _G._MOCK_COMPONENTS.ordered = Class(function(self, inst)\n"
  "    emit('props=' .. order(self._))\n"
  "    for i = 1, inst.n do\n"
  "      self['field'..i] = i\n"
  "      if i == 7 then emit('growing=' .. order(self)) end\n"
  "    end\n"
  "    self.field2 = nil; self.field4 = nil; self.field2 = true\n"
  "    self.extra = 42\n"
  "  end, nil, props)\n"
  "  for _, n in ipairs({27, 7, 14, 5, 27}) do\n"
  "    local owner = EntityScript(); owner.n = n\n"
  "    emit('fields=' .. order(owner:AddComponent('ordered')))\n"
  "  end\n"
  "  -- Pre-replicated entity with __health tag\n"
  "  local e3 = EntityScript()\n"
  "  e3:AddTag('__health')\n"
  "  e3:ReplicateComponent('health')\n"
  "  emit('e3_prerep=' .. tostring(e3:HasTag('_health')) .. ':' .. tostring(e3:HasTag('__health')) .. ':' .. tostring(e3.replica._.health))\n"
  "  -- Mixed case + duplicate detection\n"
  "  local m1 = e1:AddComponent('MyMixed')\n"
  "  local m2 = e1:AddComponent('mymixed')\n"
  "  emit('mixed=' .. tostring(m1 == m2) .. ':' .. tostring(_G.DUP_COMP_WARN))\n"
  "  -- Recursive AddComponent inside _ctor\n"
  "  local r1 = e2:AddComponent('reccmp')\n"
  "  emit('rec=' .. tostring(r1 ~= nil) .. ':' .. tostring(e2.components.edible.foodvalue))\n"
  "  -- Custom non-Class factory\n"
  "  local c1 = e2:AddComponent('customfn')\n"
  "  emit('custom=' .. c1.custom)\n"
  "  -- Non-existent component error\n"
  "  local ok_ne = pcall(function() e2:AddComponent('nope_does_not_exist') end)\n"
  "  emit('ne_err=' .. tostring(ok_ne))\n"
  "  emit('prop_chg=' .. table.concat(PropChanges, ','))\n"
  "\n"
  "  -- Enabled mod with ComponentPostInit + non-matching mod + Mod action!\n"
  "  local post_calls = {}\n"
  "  table.insert(ModManager.mods, {\n"
  "    modname = 'modA',\n"
  "    postinitfns = {\n"
  "      ComponentPostInit = {\n"
  "        edible = { function(cmp, inst) table.insert(post_calls, 'modA:' .. cmp.foodvalue) end },\n"
  "      },\n"
  "    },\n"
  "  })\n"
  "  table.insert(ModManager.enabledmods, 'modA')\n"
  "  local env = ModManager.mods[1]\n"
  "  local inherited, reads = {modname='modA',postinitfns=env.postinitfns}, 0\n"
  "  setmetatable(env, {__index=function(_,k) reads=reads+1; return inherited[k] end})\n"
  "  for i=1,40 do assert(#ModManager:GetPostInitFns('ComponentPostInit','health')==0) end\n"
  "  assert(reads==0)\n"
  "  env.modname = nil; env.postinitfns = nil\n"
  "  emit('inherited=' .. #ModManager:GetPostInitFns('ComponentPostInit','edible') .. ':' .. reads)\n"
  "  env.modname = inherited.modname; env.postinitfns = inherited.postinitfns\n"
  "  -- Probe past a short prefix, then request a name from that prefix.\n"
  "  local mods, enabled = ModManager.mods, ModManager.enabledmods\n"
  "  local list = {{modname='modA', postinitfns={}}, env}\n"
  "  for i=3,25 do list[i]={modname='other'..i, postinitfns={}} end\n"
  "  ModManager.mods, ModManager.enabledmods = list, {'other25', 'modA'}\n"
  "  for i=1,60 do assert(#ModManager:GetPostInitFns('ComponentPostInit','edible')==0) end\n"
  "  list[1].modname='renamed'\n"
  "  assert(#ModManager:GetPostInitFns('ComponentPostInit','edible')==1)\n"
  "  list[1],list[2]=list[2],list[1]\n"
  "  assert(#ModManager:GetPostInitFns('ComponentPostInit','edible')==1)\n"
  "  ModManager.mods, ModManager.enabledmods = mods, enabled\n"
  "  emit('mm_nomatch=' .. #ModManager:GetPostInitFns('ComponentPostInit', 'health'))\n"
  "  emit('mm_match=' .. #ModManager:GetPostInitFns('ComponentPostInit', 'edible'))\n"
  "  emit('mm_sim_none=' .. #ModManager:GetPostInitFns('SimPostInit'))\n"
  "  ModManager.mods[1].postinitfns.SimPostInit = { function() end }\n"
  "  emit('mm_sim_one=' .. #ModManager:GetPostInitFns('SimPostInit'))\n"
  "  -- Duplicate replica warning fallback\n"
  "  e1:ReplicateComponent('health')\n"
  "  emit('dup_rep=' .. tostring(_G.DUP_REP_WARN))\n"
  "  _G.AddMockModAction('modA', 'edible', 7)\n"
  "  local e4 = EntityScript()\n"
  "  e4.actionreplica = {\n"
  "    actioncomponents = { set = function(self, arr) ar_sets = ar_sets + #arr end },\n"
  "    modactioncomponents = { modA = { set = function(self, arr) ar_sets = ar_sets + 1000 * arr[1] end } },\n"
  "  }\n"
  "  e4:AddComponent('edible')\n"
  "  emit('mod_post=' .. table.concat(post_calls, ',') .. ':' .. e4.modactioncomponents.modA[1] .. ':' .. ar_sets)\n"
  "  _G.ClearMockModActions()\n"
  "end\n"
  "\n"
  "_G.PARITY_RESULT = table.concat(log, '\\n')\n";

static char *run_parity_on_vm(int call_legacy, int jit_on)
{
  lua_State *L = make_dst_vm(jit_on);
  const char *res;
  size_t len;
  char *copy;

  if (call_legacy) {
    int n = starvejit_install_dst_core_fast(L);
    CHECK(n == 0);
  }
  run_chunk(L, LUA_PARITY_SCENARIO, "=parity");
  lua_getglobal(L, "PARITY_RESULT");
  res = lua_tolstring(L, -1, &len);
  CHECK(res != NULL && len > 0);
  copy = (char *)malloc(len + 1);
  CHECK(copy != NULL);
  memcpy(copy, res, len + 1);
  lua_close(L);
  return copy;
}

static void test_legacy_parity(void)
{
  char *ref_jit = run_parity_on_vm(0, 1);
  char *legacy_jit = run_parity_on_vm(1, 1);
  char *legacy_interp = run_parity_on_vm(1, 0);

  if (strcmp(ref_jit, legacy_jit) != 0) {
    fprintf(stderr, "PARITY MISMATCH (JIT ON)!\n--- REFERENCE ---\n%s\n--- LEGACY ABI ---\n%s\n",
            ref_jit, legacy_jit);
    exit(1);
  }
  if (strcmp(ref_jit, legacy_interp) != 0) {
    fprintf(stderr, "PARITY MISMATCH (JIT OFF)!\n--- REFERENCE ---\n%s\n--- LEGACY ABI ---\n%s\n",
            ref_jit, legacy_interp);
    exit(1);
  }

  free(ref_jit);
  free(legacy_jit);
  free(legacy_interp);
  printf("  [OK] Test 2: event and component parity across JIT and interpreter\n");
}

/* =========================================================================
 * Test 3: Custom GetTick/GetTime/GetTickTime + Scheduler.ExecutePeriodic override
 * ========================================================================= */
static void test_scheduler_custom_clock_and_overrides(void)
{
  lua_State *L = make_dst_vm(1);
  CHECK(starvejit_install_dst_core_fast(L) == 0);
  run_chunk(L,
    "local t = 200\n"
    "function GetTick() return t end\n"
    "function GetTime() return t * 0.05 end\n"
    "function GetTickTime() return 0.05 end\n"
    "local p = scheduler:ExecuteInTime(0.15, function() end, 'custom_clk', 'v1', 'v2')\n"
    "assert(p.nexttick == 203, 'expected 203 got ' .. tostring(p.nexttick))\n"
    "assert(p.arg[1] == 'v1' and p.arg[2] == 'v2')\n"
    "p:Cancel()\n"
    "assert(p.limit == 0 and p.list == nil and p.fn == nil)\n"
    "-- Override ExecutePeriodic -> ExecuteInTime must respect override!\n"
    "local ep_called = false\n"
    "local S_mt = getmetatable(scheduler)\n"
    "local orig_ep = S_mt.ExecutePeriodic\n"
    "function S_mt:ExecutePeriodic(period, fn, limit, delay, id, ...)\n"
    "  ep_called = true\n"
    "  return orig_ep(self, period, fn, limit, delay, id, ...)\n"
    "end\n"
    "scheduler:ExecuteInTime(0.05, function() end, 'ov')\n"
    "assert(ep_called == true)\n",
    "=test_sched_custom");
  lua_close(L);
  printf("  [OK] Test 3: Scheduler custom clock + ExecutePeriodic override\n");
}

/* =========================================================================
 * Test 4: Heavy GC & Write-Barrier Stress (all 7 primitives under GC churn)
 * ========================================================================= */
static void test_gc_stress(int jit_on)
{
  lua_State *L = make_dst_vm(jit_on);
  CHECK(starvejit_install_dst_core_fast(L) == 0);
  run_chunk(L,
    "local BigComp = Class(function(self, inst)\n"
    "  self.inst = inst\n"
    "  self.a = 1; self.b = 2; self.c = 3; self.d = 4\n"
    "  self.e = 5; self.f = 6; self.g = 7; self.h = 8\n"
    "  self.i = 9; self.j = 10; self.k = 11; self.l = 12\n"
    "end, nil, { a = function() end, b = function() end })\n"
    "_G._MOCK_COMPONENTS.bigcomp = BigComp\n"
    "_G._MOCK_COMPONENTS.health = Class(function(self, inst) self.inst = inst; self.hp = 100 end)\n"
    "_G._MOCK_REPLICAS.health_replica = Class(function(self, inst) self.inst = inst end)\n"
    "\n"
    "local sgdef = {\n"
    "  states = { idle = { name = 'idle', events = { ping = true } } },\n"
    "  events = { pong = true },\n"
    "}\n"
    "local total_hits = 0\n"
    "for iter = 1, 800 do\n"
    "  local e1 = EntityScript()\n"
    "  local e2 = EntityScript()\n"
    "  local c1 = e1:AddComponent('bigcomp')\n"
    "  local c2 = e1:AddComponent('health')\n"
    "  assert(c1.l == 12 and c2.hp == 100 and e1.replica._.health ~= nil)\n"
    "  local cb = function(inst, d) total_hits = total_hits + d end\n"
    "  e1:ListenForEvent('ev', cb, e2)\n"
    "  e2.sg = StateGraphInstance(sgdef, e2)\n"
    "  SGManager.instances[e2.sg] = SGManager.updaters\n"
    "  e2.brain = Brain()\n"
    "  e2:PushEvent('ev', 1)\n"
    "  e2:PushEvent('unhandled', 1)\n"
    "  e2:PushEvent('ping', { x = iter })\n"
    "  assert(#e2.sg.bufferedevents == 1)\n"
    "  e1:RemoveEventCallback('ev', cb, e2)\n"
    "  SGManager.instances[e2.sg] = nil\n"
    "  local p = scheduler:ExecuteInTime(0.1, cb, iter, iter, 'x', nil)\n"
    "  assert(p.arg[1] == iter and p.arg[2] == 'x')\n"
    "  p:Cancel()\n"
    "  local tree = PriorityNode({ SequenceNode({ BehaviourNode('a'), BehaviourNode('b') }) })\n"
    "  tree:Stop()\n"
    "  local pf = ModManager:GetPostInitFns('ComponentPostInit', 'bigcomp')\n"
    "  assert(#pf == 0)\n"
    "  if iter % 5 == 0 then collectgarbage('step', 1) end\n"
    "  if iter % 100 == 0 then collectgarbage('collect') end\n"
    "end\n"
    "assert(total_hits == 800)\n",
    "=test_gc_stress");
  lua_close(L);
  printf("  [OK] Test 4 (%s): 800-iter GC & write-barrier stress passed\n",
         jit_on ? "JIT ON" : "JIT OFF");
}

/* Keep the Lua methods, as a mod loaded before activation can do. */
static void test_component_rebinding(int legacy, int jit_on)
{
  lua_State *L = make_dst_vm(jit_on);
  run_chunk(L, "oldadd = EntityScript.AddComponent; "
               "oldactions = EntityScript.RegisterComponentActions; "
               "oldrep = EntityScript.ReplicateComponent", "=capture");
  if (legacy) CHECK(starvejit_install_dst_core_fast(L) == 0);
  run_chunk(L,
    "local function upvalue(f, name, value)\n"
    "    for i=1,160 do\n"
    "        local k, v = debug.getupvalue(f, i)\n"
    "        if k == name then\n"
    "            if value then assert(debug.setupvalue(f,i,value)==name) end\n"
    "            return v\n"
    "        end\n"
    "    end\n"
    "    error(name)\n"
    "end\n"
    "local function marker(_, name) return {name=name} end\n"
    "local function instance() return EntityScript() end\n"
    "local function add() return instance():AddComponent(\"modtest\") end\n"
    "_MOCK_COMPONENTS.modtest = function() return marker(nil,\"old\") end\n"
    "for i=1,64 do assert(add().name==\"old\") end\n"
    "local old = upvalue(oldadd,\"LoadComponent\",function() return function() return marker(nil,\"new\") end end)\n"
    "assert(add().name==\"new\", \"LoadComponent rebinding\")\n"
    "upvalue(oldadd,\"LoadComponent\",old)\n"
    "local cache = upvalue(old,\"Components\",{modtest=function() return marker(nil,\"changed\") end})\n"
    "assert(add().name==\"changed\", \"Components rebinding\")\n"
    "upvalue(old,\"Components\",cache)\n"
    "local hit=0\n"
    "local lower=string.lower\n"
    "string.lower=function(s) hit=hit+1;return lower(s) end\n"
    "assert(add().name==\"old\")\n"
    "string.lower=lower\n"
    "assert(hit==1,\"overridden lower\")\n"
    "local previous=upvalue(oldactions,\"ACTION_COMPONENT_IDS\",{modtest=8})\n"
    "local t=instance()\n"
    "local insert=table.insert\n"
    "table.insert=function(a,v) hit=hit+1;insert(a,v) end\n"
    "t:RegisterComponentActions(\"modtest\")\n"
    "table.insert=insert\n"
    "assert(hit==2 and t.actioncomponents[1]==8, \"live action and insert\")\n"
    "upvalue(oldactions,\"ACTION_COMPONENT_IDS\",previous)\n"
    "upvalue(oldactions,\"MOD_ACTION_COMPONENT_IDS\",{fake={modtest=7}})\n"
    "t:RegisterComponentActions(\"modtest\")\n"
    "assert(t.modactioncomponents.fake[1]==7, \"updated mod actions\")\n"
    "upvalue(oldactions,\"MOD_ACTION_COMPONENT_IDS\",{})\n"
    "t.actionreplica={actioncomponents={set=function()\n"
    "    upvalue(oldactions,\"MOD_ACTION_COMPONENT_IDS\",{later={edible=73}})\n"
    "end},modactioncomponents={later={set=function() end}}}\n"
    "t:RegisterComponentActions(\"edible\")\n"
    "assert(t.modactioncomponents.later[1]==73, \"actions changed during callback\")\n"
    "local orig=upvalue(oldrep,\"REPLICATABLE_COMPONENTS\",{})\n"
    "instance():ReplicateComponent(\"health\")\n"
    "upvalue(oldrep,\"REPLICATABLE_COMPONENTS\",orig)\n"
    "_MOCK_REPLICAS.health_replica=Class(function(self, owner)\n"
    "    self.visited=true\n"
    "    owner.replica={_={}}\n"
    "end)\n"
    "for i=1,6 do\n"
    "    local owner=instance()\n"
    "    local target=owner.replica._\n"
    "    owner:ReplicateComponent(\"health\")\n"
    "    assert(target.health and target.health.visited and owner.replica._.health==nil, \"wrong replica destination\")\n"
    "end\n"
    "local owner=instance()\n"
    "function owner:AddTag()\n"
    "    hit=hit+1\n"
    "    upvalue(oldrep,\"Replicas\",{health_replica=function() return 37 end})\n"
    "end\n"
    "owner:ReplicateComponent(\"health\")\n"
    "assert(hit==3 and owner.replica._.health==37,\"replica changed in tag callback\")\n",
    "=component_rebinding");
  lua_close(L);
}

/* Run the same mutations with the original functions and both VM modes.
** Capture the original method closures before any native replacement. */
static void test_event_rebinding(int legacy, int jit_on)
{
  lua_State *L = make_dst_vm(jit_on);
  run_chunk(L,
    "oldlisten = EntityScript.ListenForEvent\n"
    "oldremove = EntityScript.RemoveEventCallback\n"
    "oldinternal = EntityScript.PushEvent_Internal\n", "=capture");
  if (legacy) CHECK(starvejit_install_dst_core_fast(L) == 0);
  run_chunk(L,
    "local function replace(f,key,fn)\n"
    "    for i=1,160 do\n"
    "        local k,v=debug.getupvalue(f,i)\n"
    "        if k==key then assert(debug.setupvalue(f,i,fn)==key) return v end\n"
    "    end\n"
    "    error(key)\n"
    "end\n"
    "local fired=0\n"
    "local function cb() fired=fired+1 end\n"
    "local function fresh()\n"
    "    local t=EntityScript()\n"
    "    t:ListenForEvent('test',cb)\n"
    "    t:PushEvent('test')\n"
    "    t:RemoveEventCallback('test',cb)\n"
    "end\n"
    "for _=1,200 do fresh() end\n"
    "assert(fired==200)\n"
    "local cmt=getmetatable(EntityScript)\n"
    "local sink={}\n"
    "local reads=0\n"
    "cmt.__index=function(_,key)\n"
    "    if key=='event_listeners' then reads=reads+1 return sink end\n"
    "end\n"
    "local e=EntityScript()\n"
    "e:ListenForEvent('test',cb)\n"
    "assert(reads==2 and sink.test[e][1]==cb and not rawget(e,'event_listeners'), 'inherited event map')\n"
    "e:PushEvent('test')\n"
    "assert(fired==201 and reads==4)\n"
    "e:RemoveEventCallback('test',cb)\n"
    "assert(reads==5 and sink.test==nil)\n"
    "cmt.__index=nil\n"

    "local insert,remove,rbv=table.insert,table.remove,RemoveByValue\n"
    "local added,removed,byvalue=0,0,0\n"
    "table.insert=function(...) added=added+1 return insert(...) end\n"
    "e:ListenForEvent('test',cb)\n"
    "assert(added==2, 'add listener uses current table.insert')\n"
    "e:PushEventImmediate('test')\n"
    "assert(fired==202 and added==3, 'copy listener uses current table.insert')\n"
    "table.insert=insert\n"
    "table.remove=function(...) removed=removed+1 return remove(...) end\n"
    "RemoveByValue=function(...) byvalue=byvalue+1 return rbv(...) end\n"
    "e:RemoveEventCallback('test',cb)\n"
    "assert(byvalue==2 and removed==2, 'RemoveByValue')\n"
    "RemoveByValue=rbv\n"
    "e:ListenForEvent('test',cb)\n"
    "e:RemoveEventCallback('test',cb)\n"
    "assert(removed==4,'table.remove')\n"
    "table.remove=remove\n"

    "local function swap(f,name)\n"
    "    local n=0\n"
    "    local function track() n=n+1 end\n"
    "    local prev=replace(f,name,track)\n"
    "    if name=='AddListener' then e:ListenForEvent('test',cb)\n"
    "    else e:RemoveEventCallback('test',cb) end\n"
    "    replace(f,name,prev)\n"
    "    assert(n==2,'upvalue '..name)\n"
    "end\n"
    "swap(oldlisten,'AddListener')\n"
    "swap(oldremove,'RemoveListener')\n"
    "local calls=0\n"
    "local b={PushEvent=function() calls=calls+1 end}\n"
    "local sg={HandleEvent=function() calls=calls+1 end}\n"
    "local bReads,sReads=0,0\n"
    "cmt.__index=function(_,key)\n"
    "    if key=='brain' then\n"
    "        bReads=bReads+1\n"
    "        if bReads==1 then return {} end\n"
    "        return b\n"
    "    elseif key=='sg' then\n"
    "        sReads=sReads+1\n"
    "        if sReads==1 then return {} end\n"
    "        return sg\n"
    "    end\n"
    "end\n"
    "e:PushEventImmediate('now')\n"
    "assert(bReads==2 and sReads==2 and calls==2,'dynamic event receiver')\n"
    "cmt.__index=nil\n"

    "local owner=EntityScript()\n"
    "owner.sg={IsListeningForEvent=function() return true end,PushEvent=function() calls=calls+1 end}\n"
    "local env=setmetatable({SGManager={OnPushEvent=function() calls=calls+1 return true end}}, {__index=_G})\n"
    "setfenv(oldinternal,env)\n"
    "owner:PushEvent('ping')\n"
    "assert(calls==4,'original PushEvent_Internal environment')\n",
    "=event_rebinding");
  lua_close(L);
}

int main(void)
{
  printf("=== DST Lua Method Identity Suite ===\n");
  test_install_gating_and_identity();
  test_legacy_parity();
  test_event_rebinding(0, 0);
  test_event_rebinding(0, 1);
  test_event_rebinding(1, 0);
  test_event_rebinding(1, 1);
  test_component_rebinding(0, 1);
  test_component_rebinding(1, 0);
  test_component_rebinding(1, 1);
  test_scheduler_custom_clock_and_overrides();
  test_gc_stress(1);
  test_gc_stress(0);
  printf("R13_CORE_FAST_C_OK\n");
  return 0;
}
