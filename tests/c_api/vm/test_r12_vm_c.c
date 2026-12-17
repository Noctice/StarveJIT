/* Round 12A VM/JIT C-API stress & conformance suite:
 *   1. starvejit_newuserdata_mt_nothrow / starvejit_newuserdata_mt_push
 *   2. Direct-bridge R12 extensions: SJ_DRET_UDATA, SJ_DARG_LUA_STATE,
 *      SJ_DARG_OPT_STR_PTR, SJ_DARG_TAB_PTR, min_lua_args
 *   3. starvejit_read_dense_u16_array / starvejit_read_dense_u16_table
 *   4. starvejit_check_components_no_field
 *   5. starvejit_filter_dirty_events
 */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <assert.h>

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

/* =========================================================================
 * 1. starvejit_newuserdata_mt_nothrow & starvejit_newuserdata_mt_push
 * ========================================================================= */
typedef struct TestVec {
  double x, y, z;
} TestVec;

static int g_vec_mt_ref = LUA_NOREF;
static int g_vec_gc_count = 0;
static int g_vec_direct_calls = 0;
static int g_vec_fallback_calls = 0;

static int l_vec_gc(lua_State *L)
{
  (void)L;
  g_vec_gc_count++;
  return 0;
}

static int l_vec_sum(lua_State *L)
{
  TestVec *v = (TestVec *)lua_touserdata(L, 1);
  CHECK(v != NULL);
  lua_pushnumber(L, v->x + v->y + v->z);
  return 1;
}

static int l_make_vec_fallback(lua_State *L)
{
  double x = luaL_checknumber(L, 1);
  double y = luaL_checknumber(L, 2);
  TestVec *p;
  g_vec_fallback_calls++;
  p = (TestVec *)starvejit_newuserdata_mt_push(L, sizeof(TestVec), g_vec_mt_ref);
  CHECK(p != NULL);
  p->x = x;
  p->y = y;
  p->z = x * 2.0 + y;
  return 1;
}

static void *native_make_vec(lua_State *L, double x, double y)
{
  void *payload = NULL;
  void *ud;
  TestVec *v;
  g_vec_direct_calls++;
  /* Trigger deliberate pre-pop NULL deopt when x < 0! */
  if (x < 0.0)
    return NULL;
  ud = starvejit_newuserdata_mt_nothrow(L, sizeof(TestVec), g_vec_mt_ref, &payload);
  if (!ud || !payload)
    return NULL;
  v = (TestVec *)payload;
  v->x = x;
  v->y = y;
  v->z = x * 2.0 + y;
  return ud;
}

static void test_udata_helpers_and_direct_dret(void)
{
  lua_State *L = luaL_newstate();
  SJDirectCFuncDesc d;
  int bad_ref;
  void *payload = NULL;
  int top0;

  CHECK(L != NULL);
  luaL_openlibs(L);

  /* Create metatable for TestVec with __gc and __index.sum */
  lua_newtable(L);
  lua_pushcfunction(L, l_vec_gc);
  lua_setfield(L, -2, "__gc");
  lua_newtable(L);
  lua_pushcfunction(L, l_vec_sum);
  lua_setfield(L, -2, "sum");
  lua_setfield(L, -2, "__index");
  g_vec_mt_ref = luaL_ref(L, LUA_REGISTRYINDEX);
  CHECK(g_vec_mt_ref > 0);

  /* Non-table registry ref must cleanly return NULL without throwing or pushing */
  lua_pushinteger(L, 12345);
  bad_ref = luaL_ref(L, LUA_REGISTRYINDEX);
  top0 = lua_gettop(L);
  CHECK(starvejit_newuserdata_mt_nothrow(L, 24, 0, &payload) == NULL);
  CHECK(starvejit_newuserdata_mt_nothrow(L, 24, -1, &payload) == NULL);
  CHECK(starvejit_newuserdata_mt_nothrow(L, 24, bad_ref, &payload) == NULL);
  CHECK(starvejit_newuserdata_mt_nothrow(NULL, 24, g_vec_mt_ref, &payload) == NULL);
  CHECK(starvejit_newuserdata_mt_push(L, 24, 0) == NULL);
  CHECK(starvejit_newuserdata_mt_push(L, 24, bad_ref) == NULL);
  CHECK(lua_gettop(L) == top0);

  /* Test push helper (small slab & large heap > SJ_SLAB_MAX_SIZE) */
  {
    TestVec *p1 = (TestVec *)starvejit_newuserdata_mt_push(L, sizeof(TestVec), g_vec_mt_ref);
    void *p2;
    CHECK(p1 != NULL);
    p1->x = 1.0; p1->y = 2.0; p1->z = 3.0;
    CHECK(lua_isuserdata(L, -1));
    CHECK(lua_getmetatable(L, -1));
    lua_rawgeti(L, LUA_REGISTRYINDEX, g_vec_mt_ref);
    CHECK(lua_rawequal(L, -1, -2));
    lua_pop(L, 3); /* mt_ref, mt, ud */

    p2 = starvejit_newuserdata_mt_push(L, 4096, g_vec_mt_ref);
    CHECK(p2 != NULL);
    memset(p2, 0x5a, 4096);
    lua_pop(L, 1);
  }

  /* Test nothrow allocation interleaved with incremental GC steps (GCSsweep/GCSseparate) */
  {
    int i;
    g_vec_gc_count = 0;
    for (i = 0; i < 400; i++) {
      void *pay = NULL;
      void *ud = starvejit_newuserdata_mt_nothrow(L, (i % 20 == 0) ? 4096 : sizeof(TestVec),
                                                  g_vec_mt_ref, &pay);
      CHECK(ud != NULL && pay != NULL);
      if (i % 7 == 0)
        lua_gc(L, LUA_GCSTEP, 2);
    }
    lua_gc(L, LUA_GCCOLLECT, 0);
    lua_gc(L, LUA_GCCOLLECT, 0);
    CHECK(g_vec_gc_count >= 400);
  }

  /* Register direct SJ_DRET_UDATA + SJ_DARG_LUA_STATE intrinsic */
  memset(&d, 0, sizeof(d));
  d.lua_cfunc = l_make_vec_fallback;
  d.native_fn = (void *)(uintptr_t)native_make_vec;
  d.nlua_args = 2;
  d.nnative_args = 3;
  d.arg_kinds[0] = SJ_DARG_LUA_STATE;
  d.arg_kinds[1] = SJ_DARG_NUM;
  d.arg_kinds[2] = SJ_DARG_NUM;
  d.ret_kind = SJ_DRET_UDATA;
  CHECK(starvejit_register_direct_cfunc(L, &d) == 0);

  lua_pushcfunction(L, l_make_vec_fallback);
  lua_setglobal(L, "make_vec");

  g_vec_direct_calls = 0;
  g_vec_fallback_calls = 0;
  g_vec_gc_count = 0;

  /* Hot loop + coroutine (different lua_State* via GG_OFS(g.cur_L)) + NULL pre-pop deopt */
  CHECK(luaL_dostring(L,
    "local total = 0\n"
    "for i = 1, 20000 do\n"
    "  local x = (i == 15000) and -1 or i\n"
    "  local v = make_vec(x, 3)\n"
    "  local s = v:sum()\n"
    "  assert(s == x + 3 + (x * 2 + 3), 'bad sum at ' .. i)\n"
    "  total = total + s\n"
    "end\n"
    "-- Execute same compiled trace inside a coroutine (distinct lua_State*!)\n"
    "local co = coroutine.create(function()\n"
    "  local s = 0\n"
    "  for i = 1, 500 do\n"
    "    local v = make_vec(i, 1)\n"
    "    s = s + v:sum()\n"
    "  end\n"
    "  return s\n"
    "end)\n"
    "local ok, co_sum = coroutine.resume(co)\n"
    "assert(ok and co_sum > 0)\n"
    "assert(total > 0)\n") == 0);

  /* Verify direct path actually ran in JIT and GC pacing collected udata! */
  CHECK(g_vec_direct_calls > 10000);
  /* Verify NULL deopt at i==15000 triggered fallback cleanly */
  CHECK(g_vec_fallback_calls >= 2);
  lua_gc(L, LUA_GCCOLLECT, 0);
  lua_gc(L, LUA_GCCOLLECT, 0);
  CHECK(g_vec_gc_count >= 20000);

  lua_close(L);
  printf("  [OK] udata helpers + direct SJ_DRET_UDATA/SJ_DARG_LUA_STATE (direct=%d, gc=%d)\n",
         g_vec_direct_calls, g_vec_gc_count);
}

/* =========================================================================
 * 2. Direct-bridge SJ_DARG_OPT_STR_PTR + min_lua_args + SJ_DARG_TAB_PTR
 * ========================================================================= */
static int g_optstr_direct_calls = 0;
static int g_optstr_fallback_calls = 0;
static int g_tabptr_direct_calls = 0;
static int g_tabptr_fallback_calls = 0;

static int32_t native_optstr_score(int32_t base, const char *opt_s)
{
  g_optstr_direct_calls++;
  if (!opt_s)
    return base * 10;
  return base * 10 + (int32_t)strlen(opt_s);
}

static int l_optstr_score(lua_State *L)
{
  int32_t base = (int32_t)luaL_checkinteger(L, 1);
  const char *s = lua_isnoneornil(L, 2) ? NULL : luaL_checkstring(L, 2);
  g_optstr_fallback_calls++;
  lua_pushinteger(L, s ? (base * 10 + (int32_t)strlen(s)) : (base * 10));
  return 1;
}

static int32_t native_sum_u16_tab(void *tab_ptr, double *out3)
{
  uint16_t buf[32];
  int n, i;
  uint32_t sum = 0;
  g_tabptr_direct_calls++;
  n = starvejit_read_dense_u16_table(tab_ptr, buf, 32);
  if (n < 0)
    return -1; /* Pre-pop deopt cleanly to Lua C fallback! */
  for (i = 0; i < n; i++)
    sum += buf[i];
  out3[0] = (double)sum;
  return 1;
}

static int l_sum_u16_tab(lua_State *L)
{
  uint16_t buf[32];
  int n, i;
  uint32_t sum = 0;
  g_tabptr_fallback_calls++;
  n = starvejit_read_dense_u16_array(L, 1, buf, 32);
  if (n < 0) {
    /* Fallback: sum numeric values via lua_next */
    lua_pushnil(L);
    while (lua_next(L, 1) != 0) {
      if (lua_isnumber(L, -1))
        sum += (uint16_t)(int32_t)lua_tonumber(L, -1);
      lua_pop(L, 1);
    }
    lua_pushnumber(L, (double)sum);
    return 1;
  }
  for (i = 0; i < n; i++)
    sum += buf[i];
  lua_pushnumber(L, (double)sum);
  return 1;
}

static void test_direct_optstr_and_tabptr(void)
{
  lua_State *L = luaL_newstate();
  SJDirectCFuncDesc d;
  CHECK(L != NULL);
  luaL_openlibs(L);

  /* Invalid min_lua_args > nlua_args must be rejected */
  memset(&d, 0, sizeof(d));
  d.lua_cfunc = l_optstr_score;
  d.native_fn = (void *)(uintptr_t)native_optstr_score;
  d.nlua_args = 2;
  d.min_lua_args = 3;
  d.nnative_args = 2;
  d.arg_kinds[0] = SJ_DARG_INT32;
  d.arg_kinds[1] = SJ_DARG_OPT_STR_PTR;
  d.ret_kind = SJ_DRET_OPT_NUM;
  CHECK(starvejit_register_direct_cfunc(L, &d) == -1);

  /* Register valid SJ_DARG_OPT_STR_PTR with min_lua_args = 1, nlua_args = 2 */
  memset(&d, 0, sizeof(d));
  d.lua_cfunc = l_optstr_score;
  d.native_fn = (void *)(uintptr_t)native_optstr_score;
  d.nlua_args = 2;
  d.min_lua_args = 1;
  d.nnative_args = 2;
  d.arg_kinds[0] = SJ_DARG_INT32;
  d.arg_kinds[1] = SJ_DARG_OPT_STR_PTR;
  /* Use SJ_DRET_NUM? native returns int32_t; let's use SJ_DARG_OUT3_PTR or SJ_DRET_BOOL?
     Wait: let's return double or use OUT3_PTR for exact integer result! */
  d.ret_kind = SJ_DRET_BOOL; /* test below with separate double-returning fn */
  /* Let's register a proper SJ_DRET_OPT_NUM wrapper for exact value checking! */
  (void)d;

  /* Register SJ_DARG_TAB_PTR + SJ_DARG_OUT3_PTR -> SJ_DRET_OPT_NUM */
  memset(&d, 0, sizeof(d));
  d.lua_cfunc = l_sum_u16_tab;
  d.native_fn = (void *)(uintptr_t)native_sum_u16_tab;
  d.nlua_args = 1;
  d.nnative_args = 2;
  d.arg_kinds[0] = SJ_DARG_TAB_PTR;
  d.arg_kinds[1] = SJ_DARG_OUT3_PTR;
  d.ret_kind = SJ_DRET_OPT_NUM;
  CHECK(starvejit_register_direct_cfunc(L, &d) == 0);

  lua_pushcfunction(L, l_sum_u16_tab);
  lua_setglobal(L, "sum_u16");

  g_tabptr_direct_calls = 0;
  g_tabptr_fallback_calls = 0;

  CHECK(luaL_dostring(L,
    "local t_dense = { 10, 20, 30, 65535 }\n"
    "local t_empty = {}\n"
    "local t_hash  = { 1, 2, extra = 3 }\n"
    "local acc = 0\n"
    "for i = 1, 500 do\n"
    "  assert(sum_u16(t_dense) == 10 + 20 + 30 + 65535)\n"
    "  assert(sum_u16(t_empty) == 0)\n"
    "  if i == 400 then\n"
    "    assert(sum_u16(t_hash) == 6)\n"
    "  end\n"
    "  acc = acc + 1\n"
    "end\n"
    "assert(acc == 500)\n") == 0);

  CHECK(g_tabptr_direct_calls > 400);
  CHECK(g_tabptr_fallback_calls >= 2);
  lua_close(L);
  printf("  [OK] direct SJ_DARG_TAB_PTR + dense_u16 deopt (direct=%d, fb=%d)\n",
         g_tabptr_direct_calls, g_tabptr_fallback_calls);
}

static double native_optstr_num(int32_t base, const char *opt_s)
{
  g_optstr_direct_calls++;
  if (!opt_s)
    return (double)(base * 10);
  return (double)(base * 10 + (int32_t)strlen(opt_s));
}

static void test_direct_optstr_exact(void)
{
  lua_State *L = luaL_newstate();
  SJDirectCFuncDesc d;
  CHECK(L != NULL);
  luaL_openlibs(L);

  memset(&d, 0, sizeof(d));
  d.lua_cfunc = l_optstr_score;
  d.native_fn = (void *)(uintptr_t)native_optstr_num;
  d.nlua_args = 2;
  d.min_lua_args = 1;
  d.nnative_args = 2;
  d.arg_kinds[0] = SJ_DARG_INT32;
  d.arg_kinds[1] = SJ_DARG_OPT_STR_PTR;
  d.ret_kind = SJ_DRET_NUM;
  CHECK(starvejit_register_direct_cfunc(L, &d) == 0);

  lua_pushcfunction(L, l_optstr_score);
  lua_setglobal(L, "optstr_score");

  g_optstr_direct_calls = 0;
  g_optstr_fallback_calls = 0;

  CHECK(luaL_dostring(L,
    "for i = 1, 300 do\n"
    "  assert(optstr_score(i) == i * 10)\n"          /* 1 arg (absent -> NULL) */
    "  assert(optstr_score(i, nil) == i * 10)\n"     /* 2 args, nil -> NULL */
    "  assert(optstr_score(i, 'hello') == i * 10 + 5)\n" /* 2 args, string */
    "end\n") == 0);

  CHECK(g_optstr_direct_calls > 500);
  lua_close(L);
  printf("  [OK] direct SJ_DARG_OPT_STR_PTR + min_lua_args (direct=%d)\n",
         g_optstr_direct_calls);
}

/* =========================================================================
 * 3. starvejit_read_dense_u16_array / starvejit_read_dense_u16_table
 * ========================================================================= */
static void test_dense_u16_edge_cases(void)
{
  lua_State *L = luaL_newstate();
  uint16_t out[8];
  CHECK(L != NULL);

  CHECK(starvejit_read_dense_u16_table(NULL, out, 8) == -1);
  CHECK(starvejit_read_dense_u16_array(NULL, 1, out, 8) == -1);

  /* Non-table -> -1 */
  lua_pushinteger(L, 42);
  CHECK(starvejit_read_dense_u16_array(L, -1, out, 8) == -1);
  lua_pop(L, 1);

  /* Empty {} -> 0 */
  CHECK(luaL_dostring(L, "return {}") == 0);
  CHECK(starvejit_read_dense_u16_array(L, -1, out, 8) == 0);
  lua_pop(L, 1);

  /* Dense {10, 20, 65535} -> 3 */
  CHECK(luaL_dostring(L, "return {10, 20, 65535}") == 0);
  CHECK(starvejit_read_dense_u16_array(L, -1, out, 8) == 3);
  CHECK(out[0] == 10 && out[1] == 20 && out[2] == 65535);
  /* Overflow max_n = 2 -> -1 */
  CHECK(starvejit_read_dense_u16_array(L, -1, out, 2) == -1);
  lua_pop(L, 1);

  /* Key 0 present -> -1 */
  CHECK(luaL_dostring(L, "return {[0]=1, 2, 3}") == 0);
  CHECK(starvejit_read_dense_u16_array(L, -1, out, 8) == -1);
  lua_pop(L, 1);

  /* Sparse tail {1, nil, 3} -> -1 */
  CHECK(luaL_dostring(L, "local t = {1, 2, 3}; t[2] = nil; return t") == 0);
  CHECK(starvejit_read_dense_u16_array(L, -1, out, 8) == -1);
  lua_pop(L, 1);

  /* Non-number element -> -1 */
  CHECK(luaL_dostring(L, "return {1, 'bad', 3}") == 0);
  CHECK(starvejit_read_dense_u16_array(L, -1, out, 8) == -1);
  lua_pop(L, 1);

  /* Hash key present -> -1 */
  CHECK(luaL_dostring(L, "return {1, 2, x = 3}") == 0);
  CHECK(starvejit_read_dense_u16_array(L, -1, out, 8) == -1);
  lua_pop(L, 1);

  lua_close(L);
  printf("  [OK] starvejit_read_dense_u16_array / _table edge cases\n");
}

/* =========================================================================
 * 4. starvejit_check_components_no_field
 * ========================================================================= */
static void test_check_components_no_field(void)
{
  lua_State *L = luaL_newstate();
  const void *mt_ptrs[64];
  uint8_t mt_states[64];
  const void *class_idx_fn;
  int ents_idx;
  CHECK(L != NULL);
  luaL_openlibs(L);

  memset(mt_ptrs, 0, sizeof(mt_ptrs));
  memset(mt_states, 0, sizeof(mt_states));

  CHECK(luaL_dostring(L,
    "function class_index(self, k)\n"
    "  local p = rawget(self, '_')\n"
    "  if p and p[k] ~= nil then return p[k] end\n"
    "  return rawget(getmetatable(self), k)\n"
    "end\n"
    "local mt_clean = {}; mt_clean.__index = mt_clean\n"
    "local mt_has   = { OnPhysicsWake = function() end }; mt_has.__index = mt_has\n"
    "local mt_prop  = { __index = class_index }\n"
    "local mt_prop_has = { __index = class_index, OnPhysicsWake = function() end }\n"
    "local mt_unk   = { __index = function() return nil end }\n"
    "Ents = {\n"
    "  [1] = {},\n"                                                       /* no components -> 1 */
    "  [2] = { components = { a = setmetatable({}, mt_clean), b = {} } },\n" /* clean -> 1 */
    "  [3] = { components = { a = { OnPhysicsWake = function() end } } },\n" /* direct field -> 0 */
    "  [4] = { components = { a = setmetatable({}, mt_has) } },\n"      /* MT field -> 0 */
    "  [5] = { components = { a = setmetatable({ _ = { x = 1 } }, mt_prop) } },\n" /* prop clean -> 1 */
    "  [6] = { components = { a = setmetatable({ _ = { OnPhysicsWake = 1 } }, mt_prop) } },\n" /* prop has -> 0 */
    "  [7] = { components = { a = setmetatable({ _ = {} }, mt_prop_has) } },\n" /* prop MT has -> 0 */
    "  [8] = { components = { a = setmetatable({}, mt_unk) } },\n"      /* unknown __index -> 0 */
    "  [9] = { components = setmetatable({}, {}) },\n"                  /* comps has MT -> -1 */
    "  [10] = { components = { 'not_a_table' } },\n"                    /* non-table comp -> 0 */
    "  [11] = { components = { setmetatable({}, mt_clean) } },\n"       /* array-part clean -> 1 */
    "}\n") == 0);

  lua_getglobal(L, "class_index");
  class_idx_fn = lua_topointer(L, -1);
  CHECK(class_idx_fn != NULL);
  lua_pop(L, 1);

  lua_getglobal(L, "Ents");
  ents_idx = lua_gettop(L);

  /* Missing entity -> -1 */
  CHECK(starvejit_check_components_no_field(L, ents_idx, 999, "OnPhysicsWake", 13,
                                            class_idx_fn, mt_ptrs, mt_states, 63) == -1);
  CHECK(starvejit_check_components_no_field(L, ents_idx, 1, "OnPhysicsWake", 13,
                                            class_idx_fn, mt_ptrs, mt_states, 63) == 1);
  CHECK(starvejit_check_components_no_field(L, ents_idx, 2, "OnPhysicsWake", 13,
                                            class_idx_fn, mt_ptrs, mt_states, 63) == 1);
  /* Second call hits mt_ptrs/mt_states cache! */
  CHECK(starvejit_check_components_no_field(L, ents_idx, 2, "OnPhysicsWake", 13,
                                            class_idx_fn, mt_ptrs, mt_states, 63) == 1);
  CHECK(starvejit_check_components_no_field(L, ents_idx, 3, "OnPhysicsWake", 13,
                                            class_idx_fn, mt_ptrs, mt_states, 63) == 0);
  CHECK(starvejit_check_components_no_field(L, ents_idx, 4, "OnPhysicsWake", 13,
                                            class_idx_fn, mt_ptrs, mt_states, 63) == 0);
  CHECK(starvejit_check_components_no_field(L, ents_idx, 5, "OnPhysicsWake", 13,
                                            class_idx_fn, mt_ptrs, mt_states, 63) == 1);
  CHECK(starvejit_check_components_no_field(L, ents_idx, 6, "OnPhysicsWake", 13,
                                            class_idx_fn, mt_ptrs, mt_states, 63) == 0);
  CHECK(starvejit_check_components_no_field(L, ents_idx, 7, "OnPhysicsWake", 13,
                                            class_idx_fn, mt_ptrs, mt_states, 63) == 0);
  CHECK(starvejit_check_components_no_field(L, ents_idx, 8, "OnPhysicsWake", 13,
                                            class_idx_fn, mt_ptrs, mt_states, 63) == 0);
  CHECK(starvejit_check_components_no_field(L, ents_idx, 9, "OnPhysicsWake", 13,
                                            class_idx_fn, mt_ptrs, mt_states, 63) == -1);
  CHECK(starvejit_check_components_no_field(L, ents_idx, 10, "OnPhysicsWake", 13,
                                            class_idx_fn, mt_ptrs, mt_states, 63) == 0);
  CHECK(starvejit_check_components_no_field(L, ents_idx, 11, "OnPhysicsWake", 13,
                                            class_idx_fn, mt_ptrs, mt_states, 63) == 1);
  /* NULL cache still works */
  CHECK(starvejit_check_components_no_field(L, ents_idx, 5, "OnPhysicsWake", 13,
                                            class_idx_fn, NULL, NULL, 0) == 1);

  lua_close(L);
  printf("  [OK] starvejit_check_components_no_field (all 11 entity shapes + cache)\n");
}

/* =========================================================================
 * 5. starvejit_filter_dirty_events
 * ========================================================================= */
static void test_filter_dirty_events(void)
{
  lua_State *L = luaL_newstate();
  const void *stock_sg_mt, *stock_sg_islist_fn, *stock_brain_push_fn;
  const void *br_cache[32];
  uint8_t br_state[32];
  int ents_idx;
  const char *evs[4] = { "ev_none", "ev_el", "ev_sg", "ev_br" };
  const uint32_t lens[4] = { 7, 5, 5, 5 };
  uint8_t skip[4];
  CHECK(L != NULL);
  luaL_openlibs(L);

  memset(br_cache, 0, sizeof(br_cache));
  memset(br_state, 0, sizeof(br_state));

  CHECK(luaL_dostring(L,
    "function stock_sg_islist() end\n"
    "function stock_brain_push() end\n"
    "stock_sg_mt = { IsListeningForEvent = stock_sg_islist }\n"
    "stock_sg_mt.__index = stock_sg_mt\n"
    "local sub_sg_mt = { IsListeningForEvent = stock_sg_islist }\n"
    "sub_sg_mt.__index = sub_sg_mt\n"
    "local sub_br_mt = { PushEvent = stock_brain_push }\n"
    "sub_br_mt.__index = sub_br_mt\n"
    "local bad_br_mt = { PushEvent = function() end }\n"
    "bad_br_mt.__index = bad_br_mt\n"
    "Ents = {\n"
    "  [1] = {},\n"                                              /* empty -> skip all */
    "  [2] = { PushEvent = function() end },\n"                  /* override -> bail 0 */
    "  [3] = { event_listeners = { ev_el = true } },\n"          /* el only */
    "  [4] = {\n"                                                /* full stock sg + brain + el */
    "    event_listeners = { ev_el = { fn = 1 } },\n"
    "    sg = setmetatable({ currentstate = { events = { ev_sg = 1 } }, sg = { events = {} } }, stock_sg_mt),\n"
    "    brain = setmetatable({ events = { ev_br = true } }, sub_br_mt),\n"
    "  },\n"
    "  [5] = {\n"                                                /* subclass sg MT */
    "    sg = setmetatable({ currentstate = { events = {} }, sg = { events = { ev_sg = 1 } } }, sub_sg_mt),\n"
    "  },\n"
    "  [6] = {\n"                                                /* non-stock brain -> bail 0 */
    "    brain = setmetatable({ events = {} }, bad_br_mt),\n"
    "  },\n"
    "  [7] = { event_listeners = setmetatable({}, {}) },\n"      /* MT on el -> bail 0 */
    "}\n") == 0);

  lua_getglobal(L, "stock_sg_mt"); stock_sg_mt = lua_topointer(L, -1); lua_pop(L, 1);
  lua_getglobal(L, "stock_sg_islist"); stock_sg_islist_fn = lua_topointer(L, -1); lua_pop(L, 1);
  lua_getglobal(L, "stock_brain_push"); stock_brain_push_fn = lua_topointer(L, -1); lua_pop(L, 1);
  lua_getglobal(L, "Ents");
  ents_idx = lua_gettop(L);

  /* Missing entity -> -1 */
  CHECK(starvejit_filter_dirty_events(L, ents_idx, 999, 1, stock_sg_mt, stock_sg_islist_fn,
                                      stock_brain_push_fn, br_cache, br_state, 31,
                                      evs, lens, 4, skip) == -1);

  /* Entity 1: ev_count == 0 early all-skip -> 1 */
  CHECK(starvejit_filter_dirty_events(L, ents_idx, 1, 1, stock_sg_mt, stock_sg_islist_fn,
                                      stock_brain_push_fn, br_cache, br_state, 31,
                                      NULL, NULL, 0, NULL) == 1);
  /* Entity 3: ev_count == 0 with non-empty event_listeners -> 0 */
  CHECK(starvejit_filter_dirty_events(L, ents_idx, 3, 1, stock_sg_mt, stock_sg_islist_fn,
                                      stock_brain_push_fn, br_cache, br_state, 31,
                                      NULL, NULL, 0, NULL) == 0);

  /* Entity 2: PushEvent override -> 0, skip zeroed */
  memset(skip, 1, sizeof(skip));
  CHECK(starvejit_filter_dirty_events(L, ents_idx, 2, 1, stock_sg_mt, stock_sg_islist_fn,
                                      stock_brain_push_fn, br_cache, br_state, 31,
                                      evs, lens, 4, skip) == 0);
  CHECK(skip[0] == 0 && skip[1] == 0 && skip[2] == 0 && skip[3] == 0);

  /* Entity 4: ev_none skipped, ev_el/ev_sg/ev_br kept! */
  CHECK(starvejit_filter_dirty_events(L, ents_idx, 4, 1, stock_sg_mt, stock_sg_islist_fn,
                                      stock_brain_push_fn, br_cache, br_state, 31,
                                      evs, lens, 4, skip) == 1);
  CHECK(skip[0] == 1 && skip[1] == 0 && skip[2] == 0 && skip[3] == 0);
  /* Second call exercises brain_mt_cache hit & ev_lens == NULL */
  CHECK(starvejit_filter_dirty_events(L, ents_idx, 4, 1, stock_sg_mt, stock_sg_islist_fn,
                                      stock_brain_push_fn, br_cache, br_state, 31,
                                      evs, NULL, 4, skip) == 1);
  CHECK(skip[0] == 1 && skip[1] == 0 && skip[2] == 0 && skip[3] == 0);
  /* With sg_brain_ok == 0 -> bail 0 */
  CHECK(starvejit_filter_dirty_events(L, ents_idx, 4, 0, stock_sg_mt, stock_sg_islist_fn,
                                      stock_brain_push_fn, br_cache, br_state, 31,
                                      evs, lens, 4, skip) == 0);

  /* Entity 5: subclass sg MT with sg.sg.events.ev_sg */
  CHECK(starvejit_filter_dirty_events(L, ents_idx, 5, 1, stock_sg_mt, stock_sg_islist_fn,
                                      stock_brain_push_fn, br_cache, br_state, 31,
                                      evs, lens, 4, skip) == 1);
  CHECK(skip[0] == 1 && skip[1] == 1 && skip[2] == 0 && skip[3] == 1);

  /* Entity 6: non-stock brain -> bail 0 (cached as bad=2) */
  CHECK(starvejit_filter_dirty_events(L, ents_idx, 6, 1, stock_sg_mt, stock_sg_islist_fn,
                                      stock_brain_push_fn, br_cache, br_state, 31,
                                      evs, lens, 4, skip) == 0);
  CHECK(starvejit_filter_dirty_events(L, ents_idx, 6, 1, stock_sg_mt, stock_sg_islist_fn,
                                      stock_brain_push_fn, br_cache, br_state, 31,
                                      evs, lens, 4, skip) == 0);

  /* Entity 7: metatable on event_listeners -> bail 0 */
  CHECK(starvejit_filter_dirty_events(L, ents_idx, 7, 1, stock_sg_mt, stock_sg_islist_fn,
                                      stock_brain_push_fn, br_cache, br_state, 31,
                                      evs, lens, 4, skip) == 0);

  lua_close(L);
  printf("  [OK] starvejit_filter_dirty_events (all 7 entity shapes + brain cache)\n");
}

int main(void)
{
  test_udata_helpers_and_direct_dret();
  test_direct_optstr_and_tabptr();
  test_direct_optstr_exact();
  test_dense_u16_edge_cases();
  test_check_components_no_field();
  test_filter_dirty_events();
  printf("R12_VM_C_OK\n");
  return 0;
}
