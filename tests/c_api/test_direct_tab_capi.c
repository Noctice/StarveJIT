/*
** StarveJIT Items #9a & #9b C-API regression tests:
**  1. #9a: lua_rawseti / lua_rawgeti fast array paths (white & black GC tables,
**          positive/negative/pseudo stack indices, out-of-bounds hash fallback,
**          GC64 memset clearapart nil initialization)
**  2. #9b: starvejit_tab_new_array_nothrow (colocated, slab, heap, overflow, GC)
**  3. #9b: SJ_DRET_TAB + SJ_DARG_OPT_TAB_PTR + 7-arg & 9-arg Direct-Bridge calls
**          (optional nil/false/absent/table args, non-table fallback, NULL pre-call
**          deopt with zero double-exec, GC stress under traces)
**  4. #9b: starvejit_register_direct_cfunc boundary checks (max 8 Lua / 10 native)
*/
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>

#include "lua.h"
#include "lauxlib.h"
#include "lualib.h"
#include "luajit.h"
#include "lj_obj.h"
#include "lj_tab.h"

#ifndef STARVEJIT_HAS_DIRECT_TAB_RET
#error "STARVEJIT_HAS_DIRECT_TAB_RET must be defined"
#endif

static const char *const kSimMt = "Test9bSim";
static int g_sim_tag = 0x51a9;

typedef struct MockSim {
  int base_id;
  int fail_next_direct;
} MockSim;

typedef struct MockSimProxy {
  void *self;
  void *tag;
} MockSimProxy;

static int g_fe_direct_hits = 0;
static int g_fe_lua_hits = 0;
static int g_fereg_direct_hits = 0;
static int g_fereg_lua_hits = 0;

static void push_gctab(lua_State *L, void *tab_ptr)
{
  assert(lua_checkstack(L, 1));
  settabV(L, L->top, (GCtab *)tab_ptr);
  L->top++;
}

/* 1. Test #9a: lua_rawseti / lua_rawgeti fast array & GC barrier paths */
static void test_9a_rawseti_rawgeti(void)
{
  lua_State *L = luaL_newstate();
  int i, sizes[5] = { 0, 1, 16, 17, 1024 };
  int s;
  assert(L != NULL);
  luaL_openlibs(L);

  /* Fresh white tables across colocated (<=16) and heap (>16) sizes */
  for (s = 0; s < 5; s++) {
    int n = sizes[s];
    lua_createtable(L, n, 0);
    /* Verify clearapart nil-initialized all slots */
    for (i = 1; i <= n + 2; i++) {
      lua_rawgeti(L, -1, i);
      assert(lua_isnil(L, -1));
      lua_pop(L, 1);
    }
    /* Sequential fill via negative index (-2) */
    for (i = 1; i <= n; i++) {
      lua_pushinteger(L, i * 10 + s);
      lua_rawseti(L, -2, i);
    }
    /* Read back via positive index (1) and negative index (-1) */
    for (i = 1; i <= n; i++) {
      lua_rawgeti(L, 1, i);
      assert(lua_tointeger(L, -1) == i * 10 + s);
      lua_pop(L, 1);
      lua_rawgeti(L, -1, i);
      assert(lua_tointeger(L, -1) == i * 10 + s);
      lua_pop(L, 1);
    }
    /* Out-of-bounds / non-positive keys (hash fallback) */
    lua_pushstring(L, "zero_slot");
    lua_rawseti(L, -2, 0);
    lua_pushstring(L, "neg_slot");
    lua_rawseti(L, -2, -7);
    lua_pushstring(L, "far_slot");
    lua_rawseti(L, -2, n + 5000);

    lua_rawgeti(L, -1, 0);
    assert(strcmp(lua_tostring(L, -1), "zero_slot") == 0);
    lua_pop(L, 1);
    lua_rawgeti(L, -1, -7);
    assert(strcmp(lua_tostring(L, -1), "neg_slot") == 0);
    lua_pop(L, 1);
    lua_rawgeti(L, -1, n + 5000);
    assert(strcmp(lua_tostring(L, -1), "far_slot") == 0);
    lua_pop(L, 1);
    lua_pop(L, 1);
  }

  /* Registry pseudo-index round-trip */
  lua_pushstring(L, "reg_val_9a");
  lua_rawseti(L, LUA_REGISTRYINDEX, 987654);
  lua_rawgeti(L, LUA_REGISTRYINDEX, 987654);
  assert(strcmp(lua_tostring(L, -1), "reg_val_9a") == 0);
  lua_pop(L, 1);
  lua_pushnil(L);
  lua_rawseti(L, LUA_REGISTRYINDEX, 987654);

  /* Black-table write barrier test: make table survive full GC -> black,
     then rawseti newly-allocated white strings & subtables into array & hash */
  lua_createtable(L, 64, 0);
  lua_setglobal(L, "black_arr");
  lua_gc(L, LUA_GCCOLLECT, 0);
  lua_gc(L, LUA_GCSTOP, 0);
  /* Drive incremental mark phase so black_arr turns black */
  lua_gc(L, LUA_GCSTEP, 10);
  lua_getglobal(L, "black_arr");
  for (i = 1; i <= 64; i++) {
    char buf[32];
    snprintf(buf, sizeof(buf), "white_str_%d", i);
    lua_pushstring(L, buf);
    lua_rawseti(L, -2, i);
  }
  lua_newtable(L);
  lua_pushinteger(L, 4242);
  lua_rawseti(L, -2, 1);
  lua_rawseti(L, -2, 9999); /* hash slot on black table */
  lua_pop(L, 1);
  lua_gc(L, LUA_GCRESTART, 0);
  lua_gc(L, LUA_GCCOLLECT, 0);
  lua_gc(L, LUA_GCCOLLECT, 0);

  lua_getglobal(L, "black_arr");
  for (i = 1; i <= 64; i++) {
    char buf[32];
    snprintf(buf, sizeof(buf), "white_str_%d", i);
    lua_rawgeti(L, -1, i);
    assert(lua_isstring(L, -1) && strcmp(lua_tostring(L, -1), buf) == 0);
    lua_pop(L, 1);
  }
  lua_rawgeti(L, -1, 9999);
  assert(lua_istable(L, -1));
  lua_rawgeti(L, -1, 1);
  assert(lua_tointeger(L, -1) == 4242);
  lua_pop(L, 3);

  lua_close(L);
  printf("  [PASS] #9a lua_rawseti / lua_rawgeti fast array & GC barriers\n");
}

/* 2. Test #9b: starvejit_tab_new_array_nothrow across all allocation tiers */
static void test_9b_tab_new_array_nothrow(void)
{
  lua_State *L = luaL_newstate();
  uint32_t sizes[8] = { 0, 1, 4, 15, 16, 17, 256, 2048 };
  int s;
  assert(L != NULL);
  luaL_openlibs(L);

  /* Overflow / invalid inputs return NULL without throwing */
  assert(starvejit_tab_new_array_nothrow(NULL, 4) == NULL);
  assert(starvejit_tab_new_array_nothrow(L, 0x7fffffffu) == NULL);

  for (s = 0; s < 8; s++) {
    uint32_t n = sizes[s], i;
    GCtab *t = (GCtab *)starvejit_tab_new_array_nothrow(L, n);
    assert(t != NULL);
    if (n == 0) {
      assert(t->asize == 0);
    } else {
      TValue *arr;
      assert(t->asize >= n + 1u);
      arr = tvref(t->array);
      for (i = 0; i <= n; i++)
        assert(tvisnil(&arr[i]));
      for (i = 1; i <= n; i++)
        setnumV(&arr[i], (lua_Number)(i * 3u));
    }
    push_gctab(L, t);
    lua_setglobal(L, "ntab");
    lua_gc(L, LUA_GCCOLLECT, 0);
    lua_getglobal(L, "ntab");
    assert(lua_objlen(L, -1) == n);
    if (n > 0) {
      lua_rawgeti(L, -1, 1);
      assert(lua_tonumber(L, -1) == 3.0);
      lua_pop(L, 1);
      lua_rawgeti(L, -1, (int)n);
      assert(lua_tonumber(L, -1) == (lua_Number)(n * 3u));
      lua_pop(L, 1);
    }
    lua_pop(L, 1);
    lua_pushnil(L);
    lua_setglobal(L, "ntab");
    lua_gc(L, LUA_GCCOLLECT, 0);
  }

  lua_close(L);
  printf("  [PASS] #9b starvejit_tab_new_array_nothrow (colocated/slab/heap/GC)\n");
}

static uint32_t tab_array_len_u32(const void *p)
{
  const GCtab *t = (const GCtab *)p;
  uint32_t cnt = 0, i;
  if (!t) return 0;
  for (i = 1u; i < t->asize; i++) {
    if (tvisnil(arrayslot(t, i))) break;
    cnt++;
  }
  return cnt;
}

/* Native 9-arg SJ_DRET_TAB leaf modeling Sim:FindEntities */
static void *nat_find_entities(void *self_p, lua_State *L,
                               double x, double y, double z, double r,
                               void *must_tab, void *cant_tab, void *oneof_tab)
{
  MockSim *sim = (MockSim *)self_p;
  GCtab *res;
  TValue *arr;
  uint32_t nm = tab_array_len_u32(must_tab);
  uint32_t nc = tab_array_len_u32(cant_tab);
  uint32_t no = tab_array_len_u32(oneof_tab);
  uint32_t n = 4u;

  g_fe_direct_hits++;
  if (sim->fail_next_direct) {
    sim->fail_next_direct = 0;
    return NULL; /* Trigger pre-call deopt to lua_find_entities */
  }
  if (r < 0.0)
    return NULL;

  res = (GCtab *)starvejit_tab_new_array_nothrow(L, n);
  if (!res || res->asize <= n)
    return NULL;
  arr = tvref(res->array);
  setnumV(&arr[1], (lua_Number)sim->base_id + x + y + z + r);
  setnumV(&arr[2], (lua_Number)nm);
  setnumV(&arr[3], (lua_Number)nc);
  setnumV(&arr[4], (lua_Number)no);
  return (void *)res;
}

static int lua_find_entities(lua_State *L)
{
  MockSimProxy *p = (MockSimProxy *)luaL_checkudata(L, 1, kSimMt);
  MockSim *sim = (MockSim *)p->self;
  double x = luaL_checknumber(L, 2);
  double y = luaL_checknumber(L, 3);
  double z = luaL_checknumber(L, 4);
  double r = luaL_checknumber(L, 5);
  int nm = lua_istable(L, 6) ? (int)lua_objlen(L, 6) : 0;
  int nc = lua_istable(L, 7) ? (int)lua_objlen(L, 7) : 0;
  int no = lua_istable(L, 8) ? (int)lua_objlen(L, 8) : 0;
  g_fe_lua_hits++;
  lua_createtable(L, 4, 0);
  lua_pushnumber(L, (lua_Number)sim->base_id + x + y + z + r);
  lua_rawseti(L, -2, 1);
  lua_pushinteger(L, nm);
  lua_rawseti(L, -2, 2);
  lua_pushinteger(L, nc);
  lua_rawseti(L, -2, 3);
  lua_pushinteger(L, no);
  lua_rawseti(L, -2, 4);
  return 1;
}

/* Native 7-arg SJ_DRET_TAB leaf modeling Sim:FindEntities_Registered */
static void *nat_find_entities_reg(void *self_p, lua_State *L,
                                   double x, double y, double z,
                                   double r, double reg_id)
{
  MockSim *sim = (MockSim *)self_p;
  GCtab *res;
  TValue *arr;
  g_fereg_direct_hits++;
  if (reg_id < 0.0)
    return NULL;
  res = (GCtab *)starvejit_tab_new_array_nothrow(L, 2u);
  if (!res || res->asize <= 2u)
    return NULL;
  arr = tvref(res->array);
  setnumV(&arr[1], (lua_Number)sim->base_id + x + y + z + r);
  setnumV(&arr[2], reg_id);
  return (void *)res;
}

static int lua_find_entities_reg(lua_State *L)
{
  MockSimProxy *p = (MockSimProxy *)luaL_checkudata(L, 1, kSimMt);
  MockSim *sim = (MockSim *)p->self;
  double x = luaL_checknumber(L, 2);
  double y = luaL_checknumber(L, 3);
  double z = luaL_checknumber(L, 4);
  double r = luaL_checknumber(L, 5);
  double reg = luaL_checknumber(L, 6);
  g_fereg_lua_hits++;
  lua_createtable(L, 2, 0);
  lua_pushnumber(L, (lua_Number)sim->base_id + x + y + z + r);
  lua_rawseti(L, -2, 1);
  lua_pushnumber(L, reg);
  lua_rawseti(L, -2, 2);
  return 1;
}

/* 3. Test #9b: 9-arg & 7-arg SJ_DRET_TAB + SJ_DARG_OPT_TAB_PTR Direct-Bridge */
static void test_9b_direct_tab_ret(void)
{
  lua_State *L = luaL_newstate();
  MockSim sim = { 1000, 0 };
  MockSimProxy *up;
  SJDirectCFuncDesc d;
  int rc;
  assert(L != NULL);
  luaL_openlibs(L);

  /* Registration boundary checks */
  memset(&d, 0, sizeof(d));
  d.lua_cfunc = lua_find_entities;
  d.native_fn = (void *)nat_find_entities;
  d.nlua_args = 9; /* > SJ_CCALL_MAXARGS (8) -> must reject */
  d.nnative_args = 1;
  d.arg_kinds[0] = SJ_DARG_NUM;
  d.ret_kind = SJ_DRET_TAB;
  assert(starvejit_register_direct_cfunc(L, &d) == -1);

  d.nlua_args = 8;
  d.nnative_args = 11; /* > SJ_DIRECT_MAX_NATIVE_ARGS (10) -> must reject */
  assert(starvejit_register_direct_cfunc(L, &d) == -1);

  d.nnative_args = 1;
  d.ret_kind = (uint8_t)(SJ_DRET_TAB + 1); /* invalid ret_kind -> must reject */
  assert(starvejit_register_direct_cfunc(L, &d) == -1);

  /* Metatable + methods */
  luaL_newmetatable(L, kSimMt);
  lua_pushvalue(L, -1);
  lua_setfield(L, -2, "__index");
  lua_pushcfunction(L, lua_find_entities);
  lua_setfield(L, -2, "FindEntities");
  lua_pushcfunction(L, lua_find_entities_reg);
  lua_setfield(L, -2, "FindEntities_Registered");
  lua_pop(L, 1);

  /* Register 9-arg FindEntities */
  memset(&d, 0, sizeof(d));
  d.lua_cfunc = lua_find_entities;
  d.native_fn = (void *)nat_find_entities;
  d.nlua_args = 8;
  d.min_lua_args = 5;
  d.nnative_args = 9;
  d.arg_kinds[0] = SJ_DARG_SELF_THIS;   d.arg_lua_pos[0] = 1;
  d.arg_kinds[1] = SJ_DARG_LUA_STATE;   d.arg_lua_pos[1] = 0;
  d.arg_kinds[2] = SJ_DARG_NUM;         d.arg_lua_pos[2] = 2;
  d.arg_kinds[3] = SJ_DARG_NUM;         d.arg_lua_pos[3] = 3;
  d.arg_kinds[4] = SJ_DARG_NUM;         d.arg_lua_pos[4] = 4;
  d.arg_kinds[5] = SJ_DARG_NUM;         d.arg_lua_pos[5] = 5;
  d.arg_kinds[6] = SJ_DARG_OPT_TAB_PTR; d.arg_lua_pos[6] = 6;
  d.arg_kinds[7] = SJ_DARG_OPT_TAB_PTR; d.arg_lua_pos[7] = 7;
  d.arg_kinds[8] = SJ_DARG_OPT_TAB_PTR; d.arg_lua_pos[8] = 8;
  d.ret_kind = SJ_DRET_TAB;
  d.flags = SJ_DCALL_NO_TAB_MUT;
  d.ud_mt_name = kSimMt;
  d.min_ud_len = (uint32_t)sizeof(MockSimProxy);
  d.tag_ofs = (uint16_t)offsetof(MockSimProxy, tag);
  d.this_ofs = (uint16_t)offsetof(MockSimProxy, self);
  d.expected_tag = &g_sim_tag;
  assert(starvejit_register_direct_cfunc(L, &d) == 0);

  /* Register 7-arg FindEntities_Registered */
  memset(&d, 0, sizeof(d));
  d.lua_cfunc = lua_find_entities_reg;
  d.native_fn = (void *)nat_find_entities_reg;
  d.nlua_args = 6;
  d.min_lua_args = 6;
  d.nnative_args = 7;
  d.arg_kinds[0] = SJ_DARG_SELF_THIS; d.arg_lua_pos[0] = 1;
  d.arg_kinds[1] = SJ_DARG_LUA_STATE; d.arg_lua_pos[1] = 0;
  d.arg_kinds[2] = SJ_DARG_NUM;       d.arg_lua_pos[2] = 2;
  d.arg_kinds[3] = SJ_DARG_NUM;       d.arg_lua_pos[3] = 3;
  d.arg_kinds[4] = SJ_DARG_NUM;       d.arg_lua_pos[4] = 4;
  d.arg_kinds[5] = SJ_DARG_NUM;       d.arg_lua_pos[5] = 5;
  d.arg_kinds[6] = SJ_DARG_NUM;       d.arg_lua_pos[6] = 6;
  d.ret_kind = SJ_DRET_TAB;
  d.flags = SJ_DCALL_NO_TAB_MUT;
  d.ud_mt_name = kSimMt;
  d.min_ud_len = (uint32_t)sizeof(MockSimProxy);
  d.tag_ofs = (uint16_t)offsetof(MockSimProxy, tag);
  d.this_ofs = (uint16_t)offsetof(MockSimProxy, self);
  d.expected_tag = &g_sim_tag;
  assert(starvejit_register_direct_cfunc(L, &d) == 0);

  up = (MockSimProxy *)lua_newuserdata(L, sizeof(MockSimProxy));
  up->self = &sim;
  up->tag = &g_sim_tag;
  luaL_getmetatable(L, kSimMt);
  lua_setmetatable(L, -2);
  lua_setglobal(L, "TheSim");

  /* Test A: 8-arg FindEntities with all 3 tag tables + GC pacing over 3000 iters */
  g_fe_direct_hits = 0; g_fe_lua_hits = 0;
  rc = luaL_dostring(L,
    "local must = {'a', 'b'}\n"
    "local cant = {'c', 'd', 'e'}\n"
    "local oneof = {'f'}\n"
    "local s = 0\n"
    "for i = 1, 3000 do\n"
    "  local t = TheSim:FindEntities(1, 2, 3, 4, must, cant, oneof)\n"
    "  assert(type(t) == 'table' and #t == 4)\n"
    "  assert(t[1] == 1010 and t[2] == 2 and t[3] == 3 and t[4] == 1)\n"
    "  s = s + t[1]\n"
    "end\n"
    "assert(s == 3000 * 1010)\n");
  assert(rc == 0);
  assert(g_fe_direct_hits > 2500);

  /* Test B: 5-arg (absent optional tables) & nil/false optional tables */
  g_fe_direct_hits = 0; g_fe_lua_hits = 0;
  rc = luaL_dostring(L,
    "local cant = {'x', 'y'}\n"
    "for i = 1, 600 do\n"
    "  local t1 = TheSim:FindEntities(10, 20, 30, 5)\n"
    "  assert(t1[1] == 1065 and t1[2] == 0 and t1[3] == 0 and t1[4] == 0)\n"
    "  local t2 = TheSim:FindEntities(1, 1, 1, 1, nil, cant, false)\n"
    "  assert(t2[1] == 1004 and t2[2] == 0 and t2[3] == 2 and t2[4] == 0)\n"
    "end\n");
  assert(rc == 0);
  assert(g_fe_direct_hits > 800);

  /* Test C: NULL pre-call deopt (r < 0) + non-table optional arg fallback */
  g_fe_direct_hits = 0; g_fe_lua_hits = 0;
  rc = luaL_dostring(L,
    "local function query(r, m)\n"
    "  local res = TheSim:FindEntities(1, 2, 3, r, m)\n"
    "  return res\n"
    "end\n"
    "for i = 1, 300 do\n"
    "  local t = query(4, nil)\n"
    "  assert(t[1] == 1010 and t[2] == 0)\n"
    "end\n"
    "local t_neg = query(-5, nil)\n"
    "assert(t_neg[1] == 1001 and t_neg[2] == 0)\n"
    "local t_bad = query(4, 'not_a_table')\n"
    "assert(t_bad[1] == 1010 and t_bad[2] == 0)\n");
  assert(rc == 0);
  assert(g_fe_direct_hits > 200);
  /* t_neg + t_bad each hit lua_find_entities cleanly (no crash, exact results) */
  assert(g_fe_lua_hits >= 2);

  /* Test D: 7-arg FindEntities_Registered + NULL deopt on reg_id < 0 */
  g_fereg_direct_hits = 0; g_fereg_lua_hits = 0;
  rc = luaL_dostring(L,
    "local function qreg(id)\n"
    "  local res = TheSim:FindEntities_Registered(2, 3, 4, 5, id)\n"
    "  return res\n"
    "end\n"
    "for i = 1, 1000 do\n"
    "  local t = qreg(42)\n"
    "  assert(type(t) == 'table' and #t == 2 and t[1] == 1014 and t[2] == 42)\n"
    "end\n"
    "local tf = qreg(-1)\n"
    "assert(type(tf) == 'table' and tf[1] == 1014 and tf[2] == -1)\n");
  assert(rc == 0);
  assert(g_fereg_direct_hits > 800);
  assert(g_fereg_lua_hits >= 1);

  /* Test E: Tail-call BC_CALLT still works cleanly via fallback without crash */
  rc = luaL_dostring(L,
    "local function tail_fe(r) return TheSim:FindEntities(1, 2, 3, r) end\n"
    "for i = 1, 200 do\n"
    "  local t = tail_fe(4)\n"
    "  assert(type(t) == 'table' and t[1] == 1010)\n"
    "end\n");
  assert(rc == 0);

  /* Test F: Regression for #318 HIGH #2 (gcstep_barrier must include IR_CALLXS):
  ** Loop whose SOLE GC allocator is IR_CALLXS(SJ_DRET_TAB), storing the fresh
  ** white returned table into both an old-gen BLACK table (IR_TBAR) and an
  ** old-gen BLACK upvalue (IR_OBAR) across GC cycles + slab-reuse poison! */
  g_fereg_direct_hits = 0;
  rc = luaL_dostring(L,
    "local holder = { false }\n"
    "local up_holder = false\n"
    "local function run_callxs_only(n, base)\n"
    "  for i = 1, n do\n"
    "    local t = TheSim:FindEntities_Registered(1, 2, 3, 4, base + i)\n"
    "    holder[1] = t\n"
    "    up_holder = t\n"
    "  end\n"
    "end\n"
    "run_callxs_only(200, 0)\n"
    "collectgarbage('collect')\n"
    "collectgarbage('collect')\n"
    "for round = 1, 20 do\n"
    "  collectgarbage('stop')\n"
    "  collectgarbage('step', 4)\n"
    "  run_callxs_only(600, round * 1000)\n"
    "  collectgarbage('restart')\n"
    "  collectgarbage('collect')\n"
    "  local poison = {}\n"
    "  for p = 1, 256 do poison[p] = { 999999, 999999 } end\n"
    "  local expected = round * 1000 + 600\n"
    "  assert(type(holder[1]) == 'table' and holder[1][1] == 1010 and holder[1][2] == expected,\n"
    "         'CALLXS TBAR UAF: ' .. tostring(holder[1] and holder[1][2]))\n"
    "  assert(type(up_holder) == 'table' and up_holder[1] == 1010 and up_holder[2] == expected,\n"
    "         'CALLXS OBAR UAF: ' .. tostring(up_holder and up_holder[2]))\n"
    "end\n");
  assert(rc == 0);
  assert(g_fereg_direct_hits > 10000);

  lua_close(L);
  printf("  [PASS] #9b SJ_DRET_TAB + SJ_DARG_OPT_TAB_PTR + 7/9-arg Direct-Bridge + CALLXS gcstep_barrier\n");
}

/* Host C-API helpers for #318 MEDIUM #3 & CRITICAL #1c regressions */
static int c_host_setfenv(lua_State *L)
{
  luaL_checktype(L, 1, LUA_TFUNCTION);
  luaL_checktype(L, 2, LUA_TTABLE);
  lua_pushvalue(L, 2);
  assert(lua_setfenv(L, 1) == 1);
  return 0;
}

static int c_host_gc_step(lua_State *L)
{
  int step = (int)luaL_optinteger(L, 1, 4);
  lua_gc(L, LUA_GCSTEP, step);
  return 0;
}

/* 4. Regression for #318 MEDIUM #3 (sj_jit_ccall lua_setfenv vs closure SINK &
**    IRFL_FUNC_ENV forwarding) and #318 CRITICAL #1c (local upval OBAR across
**    intervening IR_CALLS(sj_jit_ccall) GC step). */
static void test_7c_ccall_setfenv_and_gc_obar(void)
{
  lua_State *L = luaL_newstate();
  int rc;
  assert(L != NULL);
  luaL_openlibs(L);

  lua_pushcfunction(L, c_host_setfenv);
  lua_setglobal(L, "host_setfenv");
  lua_pushcfunction(L, c_host_gc_step);
  lua_setglobal(L, "host_gc_step");

  /* (a) Bridged host C call mutating parent_fn's env AFTER BC_FNEW:
  **     closure created before host_setfenv MUST keep its original env on both
  **     in-trace calls and mid-trace side-exit materialization! */
  rc = luaL_dostring(L,
    "local host_setfenv, assert, tostring = host_setfenv, assert, tostring\n"
    "local env_a = { TAG = 111 }\n"
    "local env_b = { TAG = 222 }\n"
    "local function make_runner()\n"
    "  local runner\n"
    "  runner = function(n, trigger_at)\n"
    "    local sum = 0\n"
    "    for i = 1, n do\n"
    "      host_setfenv(runner, env_a)\n"
    "      local child = function() return TAG end\n"
    "      host_setfenv(runner, env_b)\n"
    "      if i == trigger_at then\n"
    "        -- Side exit after host_setfenv(runner, env_b): child must still see env_a!\n"
    "        assert(child() == 111, 'sunk closure env corrupted on exit: ' .. tostring(child()))\n"
    "      end\n"
    "      sum = sum + child()\n"
    "    end\n"
    "    return sum\n"
    "  end\n"
    "  return runner\n"
    "end\n"
    "local r = make_runner()\n"
    "assert(r(300, 0) == 300 * 111)\n"
    "assert(r(300, 250) == 300 * 111)\n");
  assert(rc == 0);

  /* (b) Intervening IR_CALLS(sj_jit_ccall) running lua_gc(LUA_GCSTEP) between
  **     sj_func_newL_imm and writing a fresh white table into its LOCAL
  **     preclosed upvalue: barrier_tab MUST keep IR_OBAR! */
  rc = luaL_dostring(L,
    "local saved = {}\n"
    "local function run_local_obar(n)\n"
    "  for i = 1, n do\n"
    "    local box = nil\n"
    "    local fn = function(v)\n"
    "      if v then box = v else return box end\n"
    "    end\n"
    "    saved[1] = fn\n"
    "    host_gc_step(6)\n"
    "    fn({ tag = 'ok', id = i })\n"
    "  end\n"
    "end\n"
    "run_local_obar(200)\n"
    "for round = 1, 15 do\n"
    "  collectgarbage('collect')\n"
    "  run_local_obar(120)\n"
    "  collectgarbage('collect')\n"
    "  local poison = {}\n"
    "  for p = 1, 256 do poison[p] = { tag = 'POISON', id = 777777 } end\n"
    "  local b = saved[1]()\n"
    "  assert(type(b) == 'table' and b.tag == 'ok' and b.id == 120,\n"
    "         'local OBAR across IR_CALLS UAF: ' .. tostring(b and b.tag))\n"
    "end\n");
  assert(rc == 0);

  lua_close(L);
  printf("  [PASS] #7c host_setfenv closure-sink & IR_CALLS local-upval OBAR regressions\n");
}

int main(void)
{
  printf("=== StarveJIT #9a/#9b C-API & SJ_DRET_TAB Suite ===\n");
  test_9a_rawseti_rawgeti();
  test_9b_tab_new_array_nothrow();
  test_9b_direct_tab_ret();
  test_7c_ccall_setfenv_and_gc_obar();
  printf("DIRECT_TAB_CAPI_OK\n");
  return 0;
}
