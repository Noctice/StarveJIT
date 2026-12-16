/*
** StarveJIT Round 28A Part 0 C-API unit tests:
**  1. SJ_DARG_OPT_UDATA_THIS (valid udata, nil, absent, wrong MT, destroyed NULL this)
**  2. starvejit_tab_can_setstr_norehash / starvejit_tab_setstr_udata_norehash
**  3. starvejit_tab_new_1kv_nothrow
**  4. starvejit_tab_can_setint_norehash / starvejit_tab_setint_tab_norehash
**  5. GC write-barrier survival under forced full GC cycles.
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

#ifndef STARVEJIT_HAS_R28_BRIDGE_HELPERS
#error "STARVEJIT_HAS_R28_BRIDGE_HELPERS must be defined"
#endif

static const char *const kMtName = "R28MockEnt";
static const char *const kOtherMtName = "R28OtherUD";
static int g_tag_sentinel = 42;

typedef struct MockEnt {
  int id;
  struct MockEnt *parent;
} MockEnt;

typedef struct MockProxy {
  void *tag;
  MockEnt *self;
} MockProxy;

static int g_direct_hits = 0;
static int g_lua_hits = 0;

static int32_t nat_set_parent(void *self_p, void *parent_p)
{
  MockEnt *e = (MockEnt *)self_p;
  MockEnt *p = (MockEnt *)parent_p;
  g_direct_hits++;
  e->parent = p;
  return 0;
}

static int lua_set_parent(lua_State *L)
{
  MockProxy *self = (MockProxy *)luaL_checkudata(L, 1, kMtName);
  MockEnt *parent = NULL;
  g_lua_hits++;
  if (!self->self) {
    lua_pushstring(L, "destroyed_self");
    return 1;
  }
  if (!lua_isnoneornil(L, 2)) {
    MockProxy *pp = (MockProxy *)lua_touserdata(L, 2);
    int ok = 0;
    if (pp && lua_objlen(L, 2) >= sizeof(MockProxy) && lua_getmetatable(L, 2)) {
      luaL_getmetatable(L, kMtName);
      ok = lua_rawequal(L, -1, -2);
      lua_pop(L, 2);
    }
    if (!ok || pp->tag != &g_tag_sentinel || pp->self == NULL) {
      lua_pushstring(L, "bad_parent");
      return 1;
    }
    parent = pp->self;
  }
  self->self->parent = parent;
  return 0;
}

static void push_mock_ent(lua_State *L, MockEnt *e)
{
  MockProxy *p = (MockProxy *)lua_newuserdata(L, sizeof(MockProxy));
  p->tag = &g_tag_sentinel;
  p->self = e;
  luaL_getmetatable(L, kMtName);
  lua_setmetatable(L, -2);
}

static void test_opt_udata_this(void)
{
  lua_State *L = luaL_newstate();
  MockEnt e1 = { 1, NULL }, e2 = { 2, NULL }, e3 = { 3, NULL };
  SJDirectCFuncDesc desc;
  int rc;
  assert(L != NULL);
  luaL_openlibs(L);

  luaL_newmetatable(L, kMtName);
  lua_pushvalue(L, -1);
  lua_setfield(L, -2, "__index");
  lua_pushcfunction(L, lua_set_parent);
  lua_setfield(L, -2, "SetParent");
  lua_pop(L, 1);

  luaL_newmetatable(L, kOtherMtName);
  lua_pop(L, 1);

  memset(&desc, 0, sizeof(desc));
  desc.lua_cfunc = lua_set_parent;
  desc.native_fn = (void *)nat_set_parent;
  desc.min_lua_args = 1;
  desc.nlua_args = 2;
  desc.nnative_args = 2;
  desc.arg_kinds[0] = SJ_DARG_SELF_THIS;
  desc.arg_kinds[1] = SJ_DARG_OPT_UDATA_THIS;
  desc.ret_kind = SJ_DRET_VOID;
  desc.flags = SJ_DCALL_NOFPRCLOBBER;
  desc.ud_mt_name = kMtName;
  desc.min_ud_len = (uint32_t)sizeof(MockProxy);
  desc.tag_ofs = 0;
  desc.this_ofs = (uint16_t)offsetof(MockProxy, self);
  desc.expected_tag = &g_tag_sentinel;
  rc = starvejit_register_direct_cfunc(L, &desc);
  assert(rc == 0);

  push_mock_ent(L, &e1); lua_setglobal(L, "e1");
  push_mock_ent(L, &e2); lua_setglobal(L, "e2");
  push_mock_ent(L, &e3); lua_setglobal(L, "e3");

  {
    MockProxy *p = (MockProxy *)lua_newuserdata(L, sizeof(MockProxy));
    p->tag = &g_tag_sentinel;
    p->self = NULL;
    luaL_getmetatable(L, kMtName);
    lua_setmetatable(L, -2);
    lua_setglobal(L, "dead");
  }
  {
    MockProxy *p = (MockProxy *)lua_newuserdata(L, sizeof(MockProxy));
    p->tag = &g_tag_sentinel;
    p->self = &e3;
    luaL_getmetatable(L, kOtherMtName);
    lua_setmetatable(L, -2);
    lua_setglobal(L, "other");
  }

  /* 1. Valid parent userdata */
  g_direct_hits = 0; g_lua_hits = 0;
  rc = luaL_dostring(L, "for i = 1, 500 do e1:SetParent(e2) end");
  assert(rc == 0);
  assert(e1.parent == &e2);
  assert(g_direct_hits > 300);

  /* 2. Explicit nil parent */
  g_direct_hits = 0; g_lua_hits = 0;
  rc = luaL_dostring(L, "for i = 1, 500 do e1:SetParent(nil) end");
  assert(rc == 0);
  assert(e1.parent == NULL);
  assert(g_direct_hits > 300);

  /* 3. Absent parent arg (1-arg call) */
  e1.parent = &e2;
  g_direct_hits = 0; g_lua_hits = 0;
  rc = luaL_dostring(L, "for i = 1, 500 do e1:SetParent() end");
  assert(rc == 0);
  assert(e1.parent == NULL);
  assert(g_direct_hits > 300);

  /* 4. Side-exit on wrong MT / destroyed parent / number -> clean deopt */
  e1.parent = &e2;
  rc = luaL_dostring(L,
    "local function run(x) return e1:SetParent(x) end\n"
    "for i = 1, 300 do assert(run(e3) == nil) end\n"
    "assert(run(other) == 'bad_parent')\n"
    "assert(run(dead) == 'bad_parent')\n"
    "assert(run(123) == 'bad_parent')\n"
    "assert(run(nil) == nil)\n");
  assert(rc == 0);
  assert(e1.parent == NULL);

  lua_close(L);
  printf("  [PASS] SJ_DARG_OPT_UDATA_THIS\n");
}

static void push_gctab(lua_State *L, void *tab_ptr)
{
  assert(lua_checkstack(L, 1));
  settabV(L, L->top, (GCtab *)tab_ptr);
  L->top++;
}

static GCstr *intern_and_root(lua_State *L, int tbl_idx, int slot, const char *s)
{
  GCstr *gs;
  lua_pushstring(L, s);
  gs = strV(L->top - 1);
  lua_rawseti(L, tbl_idx, slot);
  return gs;
}

static void test_norehash_table_helpers(void)
{
  lua_State *L = luaL_newstate();
  int mt_ref, i, rc;
  void *pay1 = NULL, *pay2 = NULL, *pay3 = NULL;
  void *ud1, *ud2, *ud3;
  GCstr *s_ent, *s_k1, *s_k2, *s_k3, *s_k4, *s_k5;
  void *t1kv, *t_empty, *t_hash4, *t_ents;

  assert(L != NULL);
  luaL_openlibs(L);

  luaL_newmetatable(L, "R28UD");
  mt_ref = luaL_ref(L, LUA_REGISTRYINDEX);

  /* Keep strings rooted in a global table so GC won't collect them before insertion */
  lua_newtable(L);
  s_ent = intern_and_root(L, -2, 1, "entity");
  s_k1  = intern_and_root(L, -2, 2, "k_alpha");
  s_k2  = intern_and_root(L, -2, 3, "k_beta");
  s_k3  = intern_and_root(L, -2, 4, "k_gamma");
  s_k4  = intern_and_root(L, -2, 5, "k_delta");
  s_k5  = intern_and_root(L, -2, 6, "k_eps");
  lua_setglobal(L, "_str_roots");

  /* 1. starvejit_tab_new_1kv_nothrow */
  ud1 = starvejit_newuserdata_mt_nothrow(L, 16, mt_ref, &pay1);
  assert(ud1 && pay1);
  *(uint64_t *)pay1 = 0x1111222233334444ULL;
  t1kv = starvejit_tab_new_1kv_nothrow(L, (void *)s_ent, ud1);
  assert(t1kv != NULL);
  push_gctab(L, t1kv);
  lua_setglobal(L, "t1kv");

  /* Force full GC to verify t1kv + ud1 + s_ent are properly reachable & intact */
  lua_gc(L, LUA_GCCOLLECT, 0);
  lua_gc(L, LUA_GCCOLLECT, 0);
  rc = luaL_dostring(L,
    "assert(type(t1kv) == 'table')\n"
    "assert(type(t1kv.entity) == 'userdata')\n"
    "t1kv.extra = 99\n"
    "assert(t1kv.extra == 99 and type(t1kv.entity) == 'userdata')\n");
  assert(rc == 0);

  /* 2. Empty table -> can_setstr == 0 and setstr == 0 without mutating */
  lua_newtable(L);
  t_empty = (void *)lua_topointer(L, -1);
  assert(starvejit_tab_can_setstr_norehash(t_empty, (void *)s_k1) == 0);
  assert(starvejit_tab_setstr_udata_norehash(L, t_empty, (void *)s_k1, ud1) == 0);
  lua_setglobal(L, "t_empty");
  rc = luaL_dostring(L, "assert(next(t_empty) == nil)");
  assert(rc == 0);

  /* 3. Pre-sized hash table (4 hash slots): fill 4 keys (with collisions), overwrite, then bail on 5th */
  lua_createtable(L, 0, 4);
  t_hash4 = (void *)lua_topointer(L, -1);
  lua_setglobal(L, "t_hash4");
  /* Force GC so t_hash4 turns black/old, testing write barriers on subsequent white ud inserts! */
  lua_gc(L, LUA_GCCOLLECT, 0);
  lua_gc(L, LUA_GCCOLLECT, 0);

  ud2 = starvejit_newuserdata_mt_nothrow(L, 16, mt_ref, &pay2);
  ud3 = starvejit_newuserdata_mt_nothrow(L, 16, mt_ref, &pay3);
  assert(ud2 && pay2 && ud3 && pay3);
  *(uint64_t *)pay2 = 0x5555666677778888ULL;
  *(uint64_t *)pay3 = 0x9999aaaabbbbccccULL;

  assert(starvejit_tab_can_setstr_norehash(t_hash4, (void *)s_k1) == 1);
  assert(starvejit_tab_setstr_udata_norehash(L, t_hash4, (void *)s_k1, ud1) == 1);
  assert(starvejit_tab_can_setstr_norehash(t_hash4, (void *)s_k2) == 1);
  assert(starvejit_tab_setstr_udata_norehash(L, t_hash4, (void *)s_k2, ud2) == 1);
  assert(starvejit_tab_can_setstr_norehash(t_hash4, (void *)s_k3) == 1);
  assert(starvejit_tab_setstr_udata_norehash(L, t_hash4, (void *)s_k3, ud3) == 1);
  assert(starvejit_tab_can_setstr_norehash(t_hash4, (void *)s_k4) == 1);
  assert(starvejit_tab_setstr_udata_norehash(L, t_hash4, (void *)s_k4, ud2) == 1);
  /* Overwrite existing key when full must still succeed! */
  assert(starvejit_tab_can_setstr_norehash(t_hash4, (void *)s_k2) == 1);
  assert(starvejit_tab_setstr_udata_norehash(L, t_hash4, (void *)s_k2, ud3) == 1);
  /* 5th distinct key in 4-slot hash MUST fail without mutating */
  assert(starvejit_tab_can_setstr_norehash(t_hash4, (void *)s_k5) == 0);
  assert(starvejit_tab_setstr_udata_norehash(L, t_hash4, (void *)s_k5, ud1) == 0);

  lua_gc(L, LUA_GCCOLLECT, 0);
  lua_gc(L, LUA_GCCOLLECT, 0);
  rc = luaL_dostring(L,
    "assert(type(t_hash4.k_alpha) == 'userdata')\n"
    "assert(t_hash4.k_beta == t_hash4.k_gamma)\n"
    "assert(type(t_hash4.k_delta) == 'userdata')\n"
    "assert(t_hash4.k_eps == nil)\n");
  assert(rc == 0);

  /* 4. starvejit_tab_can_setint_norehash & starvejit_tab_setint_tab_norehash */
  lua_createtable(L, 8, 4);
  t_ents = (void *)lua_topointer(L, -1);
  lua_setglobal(L, "Ents");
  lua_gc(L, LUA_GCCOLLECT, 0);
  lua_gc(L, LUA_GCCOLLECT, 0);

  /* Array-part slots 1..4 */
  for (i = 1; i <= 4; i++) {
    void *val_t = starvejit_tab_new_1kv_nothrow(L, (void *)s_ent, ud1);
    assert(val_t != NULL);
    assert(starvejit_tab_can_setint_norehash(t_ents, i) == 1);
    assert(starvejit_tab_setint_tab_norehash(L, t_ents, i, val_t) == 1);
  }
  /* Hash-part integer keys (beyond asize=8): 4 keys fit, 5th bails */
  for (i = 0; i < 4; i++) {
    int32_t k = 10000 + i;
    void *val_t = starvejit_tab_new_1kv_nothrow(L, (void *)s_ent, ud2);
    assert(val_t != NULL);
    assert(starvejit_tab_can_setint_norehash(t_ents, k) == 1);
    assert(starvejit_tab_setint_tab_norehash(L, t_ents, k, val_t) == 1);
  }
  /* Overwrite existing hash int key when full */
  {
    void *val_t = starvejit_tab_new_1kv_nothrow(L, (void *)s_ent, ud3);
    assert(starvejit_tab_can_setint_norehash(t_ents, 10002) == 1);
    assert(starvejit_tab_setint_tab_norehash(L, t_ents, 10002, val_t) == 1);
  }
  /* 5th hash int key must bail pre-mutation */
  {
    void *val_t = starvejit_tab_new_1kv_nothrow(L, (void *)s_ent, ud3);
    assert(starvejit_tab_can_setint_norehash(t_ents, 10099) == 0);
    assert(starvejit_tab_setint_tab_norehash(L, t_ents, 10099, val_t) == 0);
  }

  lua_gc(L, LUA_GCCOLLECT, 0);
  lua_gc(L, LUA_GCCOLLECT, 0);
  rc = luaL_dostring(L,
    "for i = 1, 4 do assert(type(Ents[i]) == 'table' and type(Ents[i].entity) == 'userdata') end\n"
    "for i = 0, 3 do assert(type(Ents[10000+i]) == 'table' and type(Ents[10000+i].entity) == 'userdata') end\n"
    "assert(Ents[10099] == nil)\n");
  assert(rc == 0);

  lua_close(L);
  printf("  [PASS] Zero-throw table helpers (str/1kv/int + GC barriers)\n");
}

/* --- Part 3: SJ_DRET_UDATA NULL-deopt guard regression (lj_opt_fold.c CALLXS KNULL) --- */
static int g_ud_ret_mt_ref = LUA_NOREF;
static int g_ud_ret_native_ok = 0;
static int g_ud_ret_native_bail = 0;
static int g_ud_ret_fallback_calls = 0;

static int cf_make_udata_fallback(lua_State *L)
{
  int32_t k = (int32_t)luaL_checkinteger(L, 1);
  uint32_t *pay = (uint32_t *)lua_newuserdata(L, 16);
  g_ud_ret_fallback_calls++;
  pay[0] = (uint32_t)k;
  pay[1] = 0xfb000001u;
  lua_rawgeti(L, LUA_REGISTRYINDEX, g_ud_ret_mt_ref);
  lua_setmetatable(L, -2);
  return 1;
}

static void *dir_make_udata_or_bail(lua_State *L, int32_t k)
{
  void *pay = NULL;
  void *ud;
  /* Return NULL on k == 100 and k == 150 inside hot compiled trace to test
     IRTG(IR_NE, IRT_UDATA), CALLXS, KNULL deopt guard (must NOT be folded away!). */
  if (k == 100 || k == 150) {
    g_ud_ret_native_bail++;
    return NULL;
  }
  ud = starvejit_newuserdata_mt_nothrow(L, 16, g_ud_ret_mt_ref, &pay);
  if (!ud || !pay)
    return NULL;
  ((uint32_t *)pay)[0] = (uint32_t)k;
  ((uint32_t *)pay)[1] = 0xda7a0001u;
  g_ud_ret_native_ok++;
  return ud;
}

static int cf_udata_get_id(lua_State *L)
{
  uint32_t *pay = (uint32_t *)lua_touserdata(L, 1);
  assert(pay != NULL);
  lua_pushinteger(L, (lua_Integer)pay[0]);
  return 1;
}

static void test_dret_udata_null_deopt(void)
{
  lua_State *L = luaL_newstate();
  SJDirectCFuncDesc d;
  int rc;
  assert(L != NULL);
  luaL_openlibs(L);

  g_ud_ret_native_ok = 0;
  g_ud_ret_native_bail = 0;
  g_ud_ret_fallback_calls = 0;

  luaL_newmetatable(L, "SJTestUdataRetMT");
  lua_newtable(L);
  lua_pushcfunction(L, cf_udata_get_id);
  lua_setfield(L, -2, "GetId");
  lua_setfield(L, -2, "__index");
  g_ud_ret_mt_ref = luaL_ref(L, LUA_REGISTRYINDEX);

  memset(&d, 0, sizeof(d));
  d.lua_cfunc = cf_make_udata_fallback;
  d.match_uv0_lud = 0;
  d.native_fn = (void *)dir_make_udata_or_bail;
  d.nlua_args = 1;
  d.nnative_args = 2;
  d.arg_kinds[0] = SJ_DARG_LUA_STATE; d.arg_lua_pos[0] = 0;
  d.arg_kinds[1] = SJ_DARG_INT32;     d.arg_lua_pos[1] = 1;
  d.ret_kind = SJ_DRET_UDATA;
  assert(starvejit_register_direct_cfunc(L, &d) == 0);

  lua_pushcfunction(L, cf_make_udata_fallback);
  lua_setglobal(L, "make_udata");

  /* Hot loop dereferences returned userdata's metatable via u:GetId() on EVERY iter.
     Without LJFOLD(NE CALLXS KNULL), iter 100 would SIGSEGV dereferencing NULL->metatable! */
  rc = luaL_dostring(L,
    "local sum = 0\n"
    "for i = 1, 200 do\n"
    "  local u = make_udata(i)\n"
    "  assert(type(u) == 'userdata')\n"
    "  sum = sum + u:GetId()\n"
    "end\n"
    "assert(sum == 20100, 'bad sum: ' .. tostring(sum))\n");
  if (rc != 0) {
    fprintf(stderr, "test_dret_udata_null_deopt Lua error: %s\n", lua_tostring(L, -1));
    assert(0);
  }
  assert(g_ud_ret_native_ok > 50);
  assert(g_ud_ret_native_bail >= 2);
  assert(g_ud_ret_fallback_calls >= 2);

  lua_close(L);
  g_ud_ret_mt_ref = LUA_NOREF;
  printf("  [PASS] SJ_DRET_UDATA NULL-deopt guard (native_ok=%d, native_bail=%d, fallback=%d)\n",
         g_ud_ret_native_ok, g_ud_ret_native_bail, g_ud_ret_fallback_calls);
}

int main(void)
{
  test_opt_udata_this();
  test_norehash_table_helpers();
  test_dret_udata_null_deopt();
  printf("test_r28_bridge_c: PASS\n");
  return 0;
}
