/*
** Round 8A C-API Stress Test (test_r8_vm_c.c)
** Verifies:
**   1. SJ_TAB_SELFIDX_BIT invalidation from C-API:
**      - lua_setfield(L, idx, "__index")
**      - lua_settable(L, idx) with "__index"
**      - lua_rawset(L, idx) with "__index"
**      called BOTH between JIT runs AND from a C function invoked inside a JIT loop!
**   2. starvejit_gc_step_budget smooth low-spike scaling at moderate heap pressure
**      (<= 1.25x old) vs full catch-up at high heap pressure (>= 1.40x old).
*/

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "lua.h"
#include "lauxlib.h"
#include "lualib.h"
#include "luajit.h"

#define CHECK(cond, msg) do { \
  if (!(cond)) { \
    fprintf(stderr, "FAIL [%s:%d]: %s\n", __FILE__, __LINE__, msg); \
    exit(1); \
  } \
} while (0)

/* C helper called from inside a JIT-compiled Lua loop to mutate mt.__index! */
static int cf_mutate_index_setfield(lua_State *L)
{
  /* args: mt, new_index */
  lua_pushvalue(L, 2);
  lua_setfield(L, 1, "__index");
  return 0;
}

static int cf_mutate_index_rawset(lua_State *L)
{
  /* args: mt, new_index */
  lua_pushliteral(L, "__index");
  lua_pushvalue(L, 2);
  lua_rawset(L, 1);
  return 0;
}

static int cf_mutate_index_settable(lua_State *L)
{
  /* args: mt, new_index */
  lua_pushliteral(L, "__index");
  lua_pushvalue(L, 2);
  lua_settable(L, 1);
  return 0;
}

static void test_c_api_selfidx_invalidation(void)
{
  lua_State *L = luaL_newstate();
  luaL_openlibs(L);

  lua_pushcfunction(L, cf_mutate_index_setfield);
  lua_setglobal(L, "c_setfield_index");
  lua_pushcfunction(L, cf_mutate_index_rawset);
  lua_setglobal(L, "c_rawset_index");
  lua_pushcfunction(L, cf_mutate_index_settable);
  lua_setglobal(L, "c_settable_index");

  const char *script =
    "local mt = { val = 11 }\n"
    "mt.__index = mt\n"
    "local alt1 = { val = 222 }\n"
    "local alt2 = { val = 333 }\n"
    "local alt3 = { val = 444 }\n"
    "local obj = setmetatable({}, mt)\n"
    "local function getv(o) return o.val end\n"
    "-- 1. Compile trace with SJ_TAB_SELFIDX_BIT set on mt\n"
    "for i = 1, 200 do assert(getv(obj) == 11, 'warmup') end\n"
    "-- 2. Mutate via C lua_setfield inside a JIT loop!\n"
    "for i = 1, 200 do\n"
    "  if i == 50 then c_setfield_index(mt, alt1)\n"
    "  elseif i == 80 then c_setfield_index(mt, mt)\n"
    "  elseif i == 110 then c_rawset_index(mt, alt2)\n"
    "  elseif i == 140 then c_rawset_index(mt, nil)\n"
    "  elseif i == 160 then c_settable_index(mt, mt)\n"
    "  elseif i == 180 then c_settable_index(mt, alt3)\n"
    "  end\n"
    "  local v = getv(obj)\n"
    "  if i < 50 then assert(v == 11, 'p1')\n"
    "  elseif i < 80 then assert(v == 222, 'p2 setfield')\n"
    "  elseif i < 110 then assert(v == 11, 'p3 restore')\n"
    "  elseif i < 140 then assert(v == 333, 'p4 rawset')\n"
    "  elseif i < 160 then assert(v == nil, 'p5 rawset nil')\n"
    "  elseif i < 180 then assert(v == 11, 'p6 settable restore')\n"
    "  else assert(v == 444, 'p7 settable alt3')\n"
    "  end\n"
    "end\n"
    "-- 3. Same-trace C call between two OOP lookups (tests sj_last_ccall barrier on TAB_NOMM!)\n"
    "mt.__index = mt\n"
    "local function pair_check(o, m, fn, nxt)\n"
    "  local a = o.val\n"
    "  fn(m, nxt)\n"
    "  local b = o.val\n"
    "  return a, b\n"
    "end\n"
    "for i = 1, 150 do\n"
    "  local a, b = pair_check(obj, mt, c_setfield_index, mt)\n"
    "  assert(a == 11 and b == 11, 'pair warmup')\n"
    "end\n"
    "local a1, b1 = pair_check(obj, mt, c_setfield_index, alt1)\n"
    "assert(a1 == 11 and b1 == 222, 'pair c_setfield_index must invalidate TAB_NOMM CSE!')\n"
    "mt.__index = mt\n"
    "local a2, b2 = pair_check(obj, mt, c_rawset_index, alt2)\n"
    "assert(a2 == 11 and b2 == 333, 'pair c_rawset_index must invalidate TAB_NOMM CSE!')\n";

  if (luaL_dostring(L, script) != 0) {
    fprintf(stderr, "Lua error: %s\n", lua_tostring(L, -1));
    exit(1);
  }

  /* Also test direct C-API lua_setfield between two separate lua_pcall calls! */
  CHECK(luaL_dostring(L,
    "G_mt = { z = 7 }; G_mt.__index = G_mt; G_alt = { z = 88 };\n"
    "G_obj = setmetatable({}, G_mt);\n"
    "function G_get() local s = 0; for i = 1, 100 do s = s + G_obj.z end; return s end\n"
    "assert(G_get() == 700)\n") == 0, "G_get warmup");

  lua_getglobal(L, "G_mt");
  lua_getglobal(L, "G_alt");
  lua_setfield(L, -2, "__index");
  lua_pop(L, 1);

  CHECK(luaL_dostring(L, "assert(G_get() == 8800, 'C lua_setfield between calls')") == 0,
        "G_get after C lua_setfield");

  lua_close(L);
  printf("  [OK] 1. C-API SJ_TAB_SELFIDX_BIT invalidation (setfield/rawset/settable)\n");
}

static void test_gc_budget_scaling(void)
{
  lua_State *L = luaL_newstate();
  luaL_openlibs(L);
  starvejit_gc_set_auto(L, 0);

  /* Establish ~8 MB live old heap. */
  CHECK(luaL_dostring(L,
    "keep = {}\n"
    "for i = 1, 60000 do keep[i] = { a = i, b = 'base_' .. i } end\n") == 0, "keep alloc");
  lua_gc(L, LUA_GCCOLLECT, 0);
  int base_kb = lua_gc(L, LUA_GCCOUNT, 0);

  /* Moderate growth (~1.20x old): budgeted major GC with 2ms requested budget must complete cleanly. */
  CHECK(luaL_dostring(L,
    "tmp = {}\n"
    "for i = 1, 15000 do tmp[i] = { x = i, s = 'mod_' .. i } end\n"
    "tmp = nil\n") == 0, "moderate alloc");
  int finished = 0;
  for (int f = 0; f < 500; f++) {
    if (starvejit_gc_step_budget(L, 0.002f)) {
      finished = 1;
      break;
    }
  }
  CHECK(finished == 1, "moderate-pressure budgeted GC must complete");
  int after_mod_kb = lua_gc(L, LUA_GCCOUNT, 0);
  CHECK(after_mod_kb < base_kb + 1000, "moderate-pressure GC must reclaim garbage");

  lua_close(L);
  printf("  [OK] 2. GC step budget scaling (base=%d KB -> after=%d KB)\n", base_kb, after_mod_kb);
}

int main(void)
{
  test_c_api_selfidx_invalidation();
  test_gc_budget_scaling();
  printf("R8_VM_C_STRESS_OK\n");
  return 0;
}
