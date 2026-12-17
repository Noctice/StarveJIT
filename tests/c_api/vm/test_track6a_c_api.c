/* Track 6A C-API test:
**   1. Per-frame JIT compile budget (STARVEJIT_JIT_FRAME_BUDGET_US,
**      starvejit_jit_frame_reset, starvejit_frame_elapsed_ns)
**   2. Adaptive heavy-frame GC deferral & 12-frame streak cap
**      (STARVEJIT_GC_DEFER_FRAME_US, starvejit_gc_step_budget)
**   3. Expanded SJ_PROTO_TPL_MAX (2048) & SJ_TNEW_FB_SLOTS (8192) lazy growth
**   4. Generic entity-skip table probes (STARVEJIT_HAS_ENTITY_SKIP_PROBES):
**      starvejit_table_has_any_nonzero_field,
**      starvejit_table_subtable_empty,
**      starvejit_table_nested_has_key
*/
#define _POSIX_C_SOURCE 200809L
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "lua.h"
#include "lauxlib.h"
#include "lualib.h"
#include "luajit.h"

#ifndef STARVEJIT_HAS_JIT_FRAME_BUDGET
#error "STARVEJIT_HAS_JIT_FRAME_BUDGET must be defined in luajit.h"
#endif

#ifndef STARVEJIT_HAS_ENTITY_SKIP_PROBES
#error "STARVEJIT_HAS_ENTITY_SKIP_PROBES must be defined in luajit.h"
#endif

static void sleep_ms(int ms)
{
  struct timespec ts;
  ts.tv_sec = ms / 1000;
  ts.tv_nsec = (long)(ms % 1000) * 1000000L;
  nanosleep(&ts, NULL);
}

static void set_env_var(const char *k, const char *v)
{
  if (v)
    assert(setenv(k, v, 1) == 0);
  else
    assert(unsetenv(k) == 0);
}

/* Helper to read starvejit.profiler summary.jit.compiles / aborts. */
static int get_prof_jit_field(lua_State *L, const char *field)
{
  int val = -1;
  int top0 = lua_gettop(L);
  lua_getfield(L, -1, "jit");
  if (lua_istable(L, -1)) {
    lua_getfield(L, -1, field);
    val = (int)lua_tointeger(L, -1);
    lua_pop(L, 1);
  }
  lua_settop(L, top0);
  return val;
}

/* ------------------------------------------------------------------------ */
/* 1. Per-frame JIT compile budget & frame-elapsed clock                    */
/* ------------------------------------------------------------------------ */
static void test_jit_frame_budget(void)
{
  /* 1A: Standalone (no starvejit_jit_frame_reset): elapsed == 0, unaffected. */
  set_env_var("STARVEJIT_JIT_FRAME_BUDGET_US", "1");
  {
    lua_State *L = luaL_newstate();
    assert(L != NULL);
    luaL_openlibs(L);
    assert(starvejit_frame_elapsed_ns(L) == 0ULL);

    /* Without frame_reset, 40 hot loops all compile in one call. */
    assert(luaL_dostring(L,
      "local prof = starvejit.profiler\n"
      "prof.start({ sample_us = 0, vm = true })\n"
      "local fns = {}\n"
      "for k = 1, 40 do\n"
      "  fns[k] = loadstring('local s=0; for i=1,200 do s=s+i+'..k..' end; return s')\n"
      "end\n"
      "local acc = 0\n"
      "for k = 1, 40 do acc = acc + fns[k]() end\n"
      "assert(acc > 0)\n"
      "return prof.stop()\n"
    ) == 0);
    int compiles = get_prof_jit_field(L, "compiles");
    assert(compiles >= 35);
    lua_pop(L, 1);

    /* Calling frame_reset activates elapsed_ns clock. */
    starvejit_jit_frame_reset(L);
    sleep_ms(3);
    uint64_t elapsed = starvejit_frame_elapsed_ns(L);
    assert(elapsed >= 2000000ULL && elapsed < 500000000ULL);
    lua_close(L);
  }

  /* 1B: Frame-paced with tight 1us budget -> caps compiles per frame, then
  **     deferred root & side traces compile cleanly on subsequent frames
  **     without blacklisting or poisoning snap->count!
  */
  set_env_var("STARVEJIT_JIT_FRAME_BUDGET_US", "1");
  {
    lua_State *L = luaL_newstate();
    assert(L != NULL);
    luaL_openlibs(L);

    assert(luaL_dostring(L,
      "FNS = {}\n"
      "for k = 1, 40 do\n"
      "  FNS[k] = loadstring(\n"
      "    'return function(flag) local s=0; for i=1,120 do '\n"
      "    .. 'if flag then s=s+i+'..k..' else s=s+i*2+'..k..' end '\n"
      "    .. 'end; return s end'\n"
      "  )()\n"
      "end\n"
    ) == 0);

    /* Frame 1: tight 1us budget should allow only a tiny number of compiles
    ** (1-2 traces) out of 40 hot functions!
    */
    assert(luaL_dostring(L, "starvejit.profiler.start({ sample_us = 0, vm = true })") == 0);
    starvejit_jit_frame_reset(L);
    assert(luaL_dostring(L,
      "local acc = 0\n"
      "for k = 1, 40 do acc = acc + FNS[k](true) end\n"
      "assert(acc > 0)\n"
    ) == 0);
    assert(luaL_dostring(L, "return starvejit.profiler.stop()") == 0);
    int frame1_compiles = get_prof_jit_field(L, "compiles");
    lua_pop(L, 1);
    assert(frame1_compiles >= 1 && frame1_compiles <= 6);

    /* Run 45 subsequent frames (each resetting budget) -> all deferred root
    ** traces must eventually compile cleanly across frames!
    */
    int total_root_compiles = frame1_compiles;
    int f;
    for (f = 0; f < 45; f++) {
      assert(luaL_dostring(L, "starvejit.profiler.start({ sample_us = 0, vm = true })") == 0);
      starvejit_jit_frame_reset(L);
      assert(luaL_dostring(L,
        "local acc = 0\n"
        "for k = 1, 40 do acc = acc + FNS[k](true) end\n"
        "assert(acc > 0)\n"
      ) == 0);
      assert(luaL_dostring(L, "return starvejit.profiler.stop()") == 0);
      int c = get_prof_jit_field(L, "compiles");
      lua_pop(L, 1);
      assert(c <= 6); /* Every single frame stays paced! */
      total_root_compiles += c;
      if (total_root_compiles >= 40)
        break;
    }
    assert(total_root_compiles >= 38);

    /* Now flip flag=false to trigger 40 cold side exits in ONE frame!
    ** Frame budget must defer most side traces WITHOUT poisoning snap->count,
    ** and subsequent frames must compile those exact side traces cleanly!
    */
    assert(luaL_dostring(L, "starvejit.profiler.start({ sample_us = 0, vm = true })") == 0);
    starvejit_jit_frame_reset(L);
    assert(luaL_dostring(L,
      "local acc = 0\n"
      "for k = 1, 40 do acc = acc + FNS[k](false) end\n"
      "assert(acc > 0)\n"
    ) == 0);
    assert(luaL_dostring(L, "return starvejit.profiler.stop()") == 0);
    int side_f1 = get_prof_jit_field(L, "compiles");
    lua_pop(L, 1);
    assert(side_f1 >= 1 && side_f1 <= 6);

    int total_side_compiles = side_f1;
    for (f = 0; f < 50; f++) {
      assert(luaL_dostring(L, "starvejit.profiler.start({ sample_us = 0, vm = true })") == 0);
      starvejit_jit_frame_reset(L);
      assert(luaL_dostring(L,
        "local acc = 0\n"
        "for k = 1, 40 do acc = acc + FNS[k](false) end\n"
        "assert(acc > 0)\n"
      ) == 0);
      assert(luaL_dostring(L, "return starvejit.profiler.stop()") == 0);
      int c = get_prof_jit_field(L, "compiles");
      lua_pop(L, 1);
      total_side_compiles += c;
      if (total_side_compiles >= 35)
        break;
    }
    assert(total_side_compiles >= 30);
    lua_close(L);
  }

  /* 1C: Default unset AND STARVEJIT_JIT_FRAME_BUDGET_US=0 disable pacing even when frame-reset. */
  set_env_var("STARVEJIT_JIT_FRAME_BUDGET_US", NULL);
  {
    lua_State *L = luaL_newstate();
    assert(L != NULL);
    luaL_openlibs(L);
    starvejit_jit_frame_reset(L);
    assert(luaL_dostring(L,
      "local prof = starvejit.profiler\n"
      "prof.start({ sample_us = 0, vm = true })\n"
      "local acc = 0\n"
      "for k = 1, 35 do\n"
      "  local f = loadstring('local s=0; for i=1,200 do s=s+i+'..k..' end; return s')\n"
      "  acc = acc + f()\n"
      "end\n"
      "assert(acc > 0)\n"
      "return prof.stop()\n"
    ) == 0);
    int compiles = get_prof_jit_field(L, "compiles");
    lua_pop(L, 1);
    assert(compiles >= 30);
    lua_close(L);
  }

  set_env_var("STARVEJIT_JIT_FRAME_BUDGET_US", "0");
  {
    lua_State *L = luaL_newstate();
    assert(L != NULL);
    luaL_openlibs(L);
    starvejit_jit_frame_reset(L);
    assert(luaL_dostring(L,
      "local prof = starvejit.profiler\n"
      "prof.start({ sample_us = 0, vm = true })\n"
      "local acc = 0\n"
      "for k = 1, 35 do\n"
      "  local f = loadstring('local s=0; for i=1,200 do s=s+i+'..k..' end; return s')\n"
      "  acc = acc + f()\n"
      "end\n"
      "assert(acc > 0)\n"
      "return prof.stop()\n"
    ) == 0);
    int compiles = get_prof_jit_field(L, "compiles");
    lua_pop(L, 1);
    assert(compiles >= 30);
    lua_close(L);
  }

  set_env_var("STARVEJIT_JIT_FRAME_BUDGET_US", NULL);
}

/* ------------------------------------------------------------------------ */
/* 2. Adaptive heavy-frame GC deferral & 12-frame streak cap                */
/* ------------------------------------------------------------------------ */
static void alloc_garbage_mb(lua_State *L, int n_tables)
{
  int top0 = lua_gettop(L);
  assert(luaL_loadstring(L,
    "local n = ...\n"
    "local tmp = {}\n"
    "for i = 1, n do tmp[i] = { a = i, b = i * 2, c = i * 3, d = i * 4 } end\n"
  ) == 0);
  lua_pushinteger(L, n_tables);
  assert(lua_pcall(L, 1, 0, 0) == 0);
  lua_settop(L, top0);
}

static void test_gc_heavy_frame_deferral(void)
{
  /* Set 3ms threshold for fast deterministic test execution. */
  set_env_var("STARVEJIT_GC_DEFER_FRAME_US", "3000");
  {
    lua_State *L = luaL_newstate();
    assert(L != NULL);
    luaL_openlibs(L);

    /* Build a ~2 MB live old baseline, run full GC, disable auto GC (DST mode). */
    assert(luaL_dostring(L,
      "LIVE = {}\n"
      "for i = 1, 10000 do LIVE[i] = { a = i, b = i + 1, c = i + 2, d = i + 3 } end\n"
      "collectgarbage('collect')\n"
    ) == 0);
    starvejit_gc_set_auto(L, 0);
    /* Seed g->gcgen.last_budget_total on an initial idle frame (28aba469 guard). */
    (void)starvejit_gc_step_budget(L, 0.005f);

    /* Allocate ~3 MB of dead young garbage so GC has real work to do. */
    alloc_garbage_mb(L, 18000);
    int kb_before = lua_gc(L, LUA_GCCOUNT, 0);
    assert(kb_before > 4000);

    /* Simulate a heavy frame (> 3ms elapsed): 12 consecutive calls must ALL
    ** defer (zero bytes collected!).
    */
    starvejit_jit_frame_reset(L);
    sleep_ms(5);
    int i;
    for (i = 0; i < 12; i++) {
      int rc = starvejit_gc_step_budget(L, 0.005f);
      assert(rc == 0);
    }
    int kb_after_12 = lua_gc(L, LUA_GCCOUNT, 0);
    assert(kb_after_12 >= kb_before - 16); /* No GC work happened! */

    /* 13th consecutive heavy frame hits streak cap (12) -> MUST run GC! */
    (void)starvejit_gc_step_budget(L, 0.010f);
    int kb_after_13 = lua_gc(L, LUA_GCCOUNT, 0);
    assert(kb_after_13 < kb_after_12 - 512);

    /* Verify that a single fast (idle) frame after heavy deferral resets the
    ** streak and runs GC right away.
    */
    alloc_garbage_mb(L, 18000);
    int kb2_before = lua_gc(L, LUA_GCCOUNT, 0);
    starvejit_jit_frame_reset(L);
    sleep_ms(5);
    assert(starvejit_gc_step_budget(L, 0.010f) == 0);
    assert(lua_gc(L, LUA_GCCOUNT, 0) >= kb2_before - 16); /* Deferred on heavy frame. */

    /* Next frame is fast (0 ms elapsed) -> GC runs and reclaims! */
    for (i = 0; i < 40; i++) {
      starvejit_jit_frame_reset(L);
      if (starvejit_gc_step_budget(L, 0.010f) == 1)
        break;
    }
    int kb2_after = lua_gc(L, LUA_GCCOUNT, 0);
    assert(kb2_after < kb2_before - 1024);

    lua_close(L);
  }

  /* STARVEJIT_GC_DEFER_FRAME_US=0 disables deferral even on >5ms heavy frame. */
  set_env_var("STARVEJIT_GC_DEFER_FRAME_US", "0");
  {
    lua_State *L = luaL_newstate();
    assert(L != NULL);
    luaL_openlibs(L);
    assert(luaL_dostring(L,
      "LIVE = {}\n"
      "for i = 1, 8000 do LIVE[i] = { a = i, b = i + 1 } end\n"
      "collectgarbage('collect')\n"
    ) == 0);
    starvejit_gc_set_auto(L, 0);
    /* Seed g->gcgen.last_budget_total on an initial idle frame (28aba469 guard). */
    (void)starvejit_gc_step_budget(L, 0.005f);
    alloc_garbage_mb(L, 16000);
    int kb_before = lua_gc(L, LUA_GCCOUNT, 0);
    starvejit_jit_frame_reset(L);
    sleep_ms(5);
    int i;
    for (i = 0; i < 40; i++) {
      if (starvejit_gc_step_budget(L, 0.010f) == 1)
        break;
    }
    int kb_after = lua_gc(L, LUA_GCCOUNT, 0);
    assert(kb_after < kb_before - 1024);
    lua_close(L);
  }

  set_env_var("STARVEJIT_GC_DEFER_FRAME_US", NULL);
}

/* ------------------------------------------------------------------------ */
/* 3. Expanded SJ_PROTO_TPL_MAX (2048) & SJ_TNEW_FB_SLOTS (8192) growth     */
/* ------------------------------------------------------------------------ */
static void test_expanded_tnew_templates(void)
{
  lua_State *L = luaL_newstate();
  assert(L != NULL);
  luaL_openlibs(L);
  starvejit_set_tnew_presize(L, 1);

  /* Generate 700 distinct TNEW(0,0) constructor protos (> old 512 cap!)
  ** so sj_tpl_pool grows 64 -> 128 -> 256 -> 512 -> 1024 cleanly.
  */
  assert(luaL_dostring(L,
    "local ctors = {}\n"
    "for k = 1, 700 do\n"
    "  local code = string.format(\n"
    "    'return function(v) local t = {} t.a_%d = v t.b_%d = v+1 t.c_%d = v+2 t.d_%d = v+3 return t end',\n"
    "    k, k, k, k)\n"
    "  ctors[k] = assert(loadstring(code))()\n"
    "end\n"
    "local sum = 0\n"
    "for k = 1, 700 do\n"
    "  local fn = ctors[k]\n"
    "  local ka = 'a_' .. k\n"
    "  local kd = 'd_' .. k\n"
    "  for rep = 1, 28 do\n"
    "    local t = fn(rep)\n"
    "    sum = sum + t[ka] + t[kd]\n"
    "  end\n"
    "end\n"
    "assert(sum > 0)\n"
    "collectgarbage('collect')\n"
  ) == 0);

  lua_close(L);
}

/* ------------------------------------------------------------------------ */
/* 4. Generic table probes (STARVEJIT_HAS_ENTITY_SKIP_PROBES)               */
/* ------------------------------------------------------------------------ */
static void test_entity_skip_probes(void)
{
  lua_State *L = luaL_newstate();
  assert(L != NULL);
  luaL_openlibs(L);
  int top0 = lua_gettop(L);

  assert(luaL_dostring(L,
    "local EntityMT = {\n"
    "  sg = 'inherited_should_be_ignored',\n"
    "  OnEntityWake = function() end,\n"
    "}\n"
    "EntityMT.__index = EntityMT\n"
    "local function make_ent(t) return setmetatable(t, EntityMT) end\n"
    "\n"
    "local cleared_sub = { 10, 20, x = 1, y = 2 }\n"
    "cleared_sub[1] = nil; cleared_sub[2] = nil\n"
    "cleared_sub.x = nil; cleared_sub.y = nil\n"
    "\n"
    "local Ents = {\n"
    "  [1] = make_ent({ GUID = 1, prefab = 'grass', components = {}, event_listeners = {} }),\n"
    "  [2] = make_ent({ GUID = 2, sg = { name = 'SG' }, components = { a = 1 } }),\n"
    "  [3] = make_ent({ GUID = 3, OnEntityWake = function() end }),\n"
    "  [4] = make_ent({ GUID = 4, brain = false }),\n"
    "  [5] = make_ent({ GUID = 5, components = cleared_sub, event_listeners = { onhit = { fn = 1 } } }),\n"
    "  [6] = make_ent({ GUID = 6, components = { 'arr_elem' }, event_listeners = { onwake = false } }),\n"
    "  [7] = make_ent({ GUID = 7, components = 123, event_listeners = 'not_a_table' }),\n"
    "  [8] = make_ent({ GUID = 8, event_listeners = setmetatable({}, { __index = { onhit = 1 } }) }),\n"
    "  [9] = 'not_a_table_entity',\n"
    "  [100001] = make_ent({ GUID = 100001, emitter = true, event_listeners = { ping = {} } }),\n"
    "  [3000000000] = make_ent({ GUID = 3000000000, event_listeners = { hi = 1 } }),\n"
    "}\n"
    "return Ents, 42\n"
  ) == 0);
  assert(lua_gettop(L) == top0 + 2);
  /* -2 = Ents, -1 = 42 (non-table) */

  static const char *const wake_fields[] = {
    "sg", "brain", "emitter", "OnEntityWake"
  };

  /* --- starvejit_table_has_any_nonzero_field --- */
  assert(starvejit_table_has_any_nonzero_field(L, -1, 1, wake_fields, 4) == -1);
  assert(starvejit_table_has_any_nonzero_field(L, -2, 999, wake_fields, 4) == -1);
  assert(starvejit_table_has_any_nonzero_field(L, -2, 9, wake_fields, 4) == -1);
  /* Case 1: only inherited metatable fields, zero raw fields -> 0! */
  assert(starvejit_table_has_any_nonzero_field(L, -2, 1, wake_fields, 4) == 0);
  assert(starvejit_table_has_any_nonzero_field(L, -2, 1, wake_fields, 0) == 0);
  assert(starvejit_table_has_any_nonzero_field(L, -2, 1, NULL, 4) == 0);
  /* Cases 2, 3, 4 (even raw `false`), hash-key 100001 -> 1 */
  assert(starvejit_table_has_any_nonzero_field(L, -2, 2, wake_fields, 4) == 1);
  assert(starvejit_table_has_any_nonzero_field(L, -2, 3, wake_fields, 4) == 1);
  assert(starvejit_table_has_any_nonzero_field(L, -2, 4, wake_fields, 4) == 1);
  assert(starvejit_table_has_any_nonzero_field(L, -2, 100001, wake_fields, 4) == 1);
  /* Positive stack index */
  assert(starvejit_table_has_any_nonzero_field(L, top0 + 1, 1, wake_fields, 4) == 0);
  assert(starvejit_table_has_any_nonzero_field(L, top0 + 1, 3, wake_fields, 4) == 1);

  /* --- starvejit_table_subtable_empty --- */
  assert(starvejit_table_subtable_empty(L, -1, 1, "components") == -1);
  assert(starvejit_table_subtable_empty(L, -2, 999, "components") == -1);
  assert(starvejit_table_subtable_empty(L, -2, 9, "components") == -1);
  /* Empty {} -> 1, missing (nil) -> 1, cleared array+hash -> 1 */
  assert(starvejit_table_subtable_empty(L, -2, 1, "components") == 1);
  assert(starvejit_table_subtable_empty(L, -2, 3, "components") == 1);
  assert(starvejit_table_subtable_empty(L, -2, 5, "components") == 1);
  /* Non-empty hash -> 0, non-empty array -> 0, non-table -> 0 */
  assert(starvejit_table_subtable_empty(L, -2, 2, "components") == 0);
  assert(starvejit_table_subtable_empty(L, -2, 6, "components") == 0);
  assert(starvejit_table_subtable_empty(L, -2, 7, "components") == 0);
  assert(starvejit_table_subtable_empty(L, -2, 6, "event_listeners") == 0);

  /* --- starvejit_table_nested_has_key --- */
  /* Non-table map -> conservative 1 */
  assert(starvejit_table_nested_has_key(L, -1, 1, "event_listeners", "onhit") == 1);
  /* Missing entity / non-table entity -> 0 */
  assert(starvejit_table_nested_has_key(L, -2, 999, "event_listeners", "onhit") == 0);
  assert(starvejit_table_nested_has_key(L, -2, 9, "event_listeners", "onhit") == 0);
  /* Nil subtable -> 0 */
  assert(starvejit_table_nested_has_key(L, -2, 3, "event_listeners", "onhit") == 0);
  /* Plain empty subtable / plain subtable missing key -> 0 */
  assert(starvejit_table_nested_has_key(L, -2, 1, "event_listeners", "onhit") == 0);
  assert(starvejit_table_nested_has_key(L, -2, 5, "event_listeners", "other") == 0);
  /* Plain subtable with key present (table or false) -> 1 */
  assert(starvejit_table_nested_has_key(L, -2, 5, "event_listeners", "onhit") == 1);
  assert(starvejit_table_nested_has_key(L, -2, 6, "event_listeners", "onwake") == 1);
  /* Non-table subtable -> conservative 1 */
  assert(starvejit_table_nested_has_key(L, -2, 7, "event_listeners", "onhit") == 1);
  /* Subtable with metatable -> conservative 1 */
  assert(starvejit_table_nested_has_key(L, -2, 8, "event_listeners", "onhit") == 1);
  assert(starvejit_table_nested_has_key(L, -2, 8, "event_listeners", "absent") == 1);
  /* Hash-part keys including > INT32_MAX */
  assert(starvejit_table_nested_has_key(L, -2, 100001, "event_listeners", "ping") == 1);
  assert(starvejit_table_nested_has_key(L, -2, 100001, "event_listeners", "pong") == 0);
  assert(starvejit_table_nested_has_key(L, -2, 3000000000u, "event_listeners", "hi") == 1);
  assert(starvejit_table_nested_has_key(L, -2, 3000000000u, "event_listeners", "lo") == 0);

  lua_settop(L, top0);
  lua_close(L);
}

int main(void)
{
  test_jit_frame_budget();
  test_gc_heavy_frame_deferral();
  test_expanded_tnew_templates();
  test_entity_skip_probes();
  printf("TRACK6A_C_API_OK\n");
  return 0;
}
