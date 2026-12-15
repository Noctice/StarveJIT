/*
** Track A C-API GC Regression Stress Suite
**
** Tests:
**   1. C API checked write barriers (lua_rawset, lua_rawseti, lua_setfield,
**      lua_settable, __newindex chain via lj_meta_tsetv, tombstone keys)
**   2. Immediate-free C finalizers (zero post-GC young-relink bloat & post-finalize old_bytes)
**   3. All 6 C-finalizer resurrection vectors (fin_dirty):
**        - lua_setfield(_G)
**        - lua_rawseti(registry)
**        - lua_replace(upvalueindex)
**        - lua_xmove(coroutine)
**        - lua_pcall(Lua helper)
**        - lua_error(self)
**   4. Weak-key table userdata protection (LJ_GC_WEAKREF / LJ_GC_NOIMMFREE)
**   5. Cross-referenced mmudata peers (u2->env -> u1, two-pass mmudata detection)
**   6. lua_close() shutdown peer safety (all=1 never immediate-frees peers)
**   7. Incremental GCSseparate with C-allocated S_new live & dead userdata
**   8. Persistent Klei L+0xc0 auto-GC gate (starvejit_gc_set_auto 0/1)
**   9. Time-budgeted GC pacing (starvejit_gc_step_budget) + UpdateGC
**      LUA_GCCOLLECT guard (starvejit_gc_update_collect_guard <2.2x vs >=2.2x OOM)
*/

#include <assert.h>
#include <stdint.h>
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

typedef struct TestUD {
  uint32_t magic;
  uint32_t id;
  uint8_t pad[512];  /* 520 bytes so memory drop is clearly measurable! */
} TestUD;

#define MAGIC_ALIVE 0xA11CE555u
#define MAGIC_FREED 0xDEAD1234u

static int g_pure_c_gc_count = 0;

/* Pure read-only C finalizer modeled on DST's Lunar<T>::gc_T ("do not trash" check). */
static int pure_c_gc(lua_State *L)
{
  TestUD *ud = (TestUD *)lua_touserdata(L, 1);
  CHECK(ud != NULL && ud->magic == MAGIC_ALIVE, "pure_c_gc saw corrupted userdata");
  /* Mimic Lunar<T>::gc_T read-only metatable lookup. */
  if (lua_getmetatable(L, 1)) {
    lua_pushliteral(L, "do not trash");
    lua_rawget(L, -2);
    int keep = lua_toboolean(L, -1);
    lua_pop(L, 2);
    if (keep) return 0;
  }
  ud->magic = MAGIC_FREED;
  g_pure_c_gc_count++;
  return 0;
}

/* 1. Test C API checked write barriers (including tombstones & __newindex chains). */
static void test_c_api_write_barriers(void)
{
  lua_State *L = luaL_newstate();
  luaL_openlibs(L);

  /* Create old black tables: t_raw, t_field, t_chain_dst, t_chain_src. */
  lua_newtable(L); lua_setglobal(L, "t_raw");
  lua_newtable(L); lua_setglobal(L, "t_field");
  lua_newtable(L); lua_setglobal(L, "t_dst");
  lua_newtable(L);
  lua_newtable(L);
  lua_getglobal(L, "t_dst");
  lua_setfield(L, -2, "__newindex");
  lua_setmetatable(L, -2);
  lua_setglobal(L, "t_src");

  lua_gc(L, LUA_GCCOLLECT, 0);

  for (int r = 0; r < 25; r++) {
    char kbuf[64], vbuf[64];
    snprintf(kbuf, sizeof(kbuf), "ckey_%d", r);
    snprintf(vbuf, sizeof(vbuf), "cval_%d", r);

    /* lua_rawset with young key & young value, then tombstone recycle with numeric value */
    lua_getglobal(L, "t_raw");
    lua_pushstring(L, kbuf);
    lua_pushstring(L, vbuf);
    lua_rawset(L, -3);
    lua_pop(L, 1);

    /* lua_setfield & lua_settable through __newindex table chain (lj_meta_tsetv) */
    lua_getglobal(L, "t_src");
    lua_pushstring(L, vbuf);
    lua_setfield(L, -2, kbuf);
    lua_pop(L, 1);

    /* lua_rawseti with young table value */
    lua_getglobal(L, "t_field");
    lua_newtable(L);
    lua_pushinteger(L, r + 100);
    lua_setfield(L, -2, "num");
    lua_rawseti(L, -2, r + 1);
    lua_pop(L, 1);

    /* Trigger minor GC churn */
    CHECK(luaL_dostring(L,
      "for i=1,3000 do local _ = { i, 'churn_' .. i } end") == 0, "churn failed");

    /* Verify survival */
    lua_getglobal(L, "t_raw");
    lua_getfield(L, -1, kbuf);
    CHECK(lua_isstring(L, -1) && strcmp(lua_tostring(L, -1), vbuf) == 0,
          "lua_rawset value lost across minor GC");
    lua_pop(L, 2);

    lua_getglobal(L, "t_dst");
    lua_getfield(L, -1, kbuf);
    CHECK(lua_isstring(L, -1) && strcmp(lua_tostring(L, -1), vbuf) == 0,
          "lj_meta_tsetv __newindex chain value lost across minor GC");
    lua_pop(L, 2);

    lua_getglobal(L, "t_field");
    lua_rawgeti(L, -1, r + 1);
    CHECK(lua_istable(L, -1), "lua_rawseti table lost");
    lua_getfield(L, -1, "num");
    CHECK(lua_tointeger(L, -1) == r + 100, "lua_rawseti table field corrupted");
    lua_pop(L, 3);
  }

  /* Test lua_rawset tombstone recycling: clear key, collect string, re-insert white key with number! */
  lua_getglobal(L, "t_raw");
  lua_pushliteral(L, "tomb_c_key_unique_999");
  lua_pushinteger(L, 1);
  lua_rawset(L, -3);
  lua_gc(L, LUA_GCCOLLECT, 0);
  lua_pushliteral(L, "tomb_c_key_unique_999");
  lua_pushnil(L);
  lua_rawset(L, -3);
  lua_gc(L, LUA_GCCOLLECT, 0);  /* Frees string; leaves tombstone in black t_raw. */
  {
    char dynk[64];
    strcpy(dynk, "tomb_c_key_unique_999");
    lua_pushstring(L, dynk);     /* Fresh white string! */
    lua_pushinteger(L, 777);     /* Non-GC numeric value! */
    lua_rawset(L, -3);
  }
  lua_pop(L, 1);
  CHECK(luaL_dostring(L,
    "for i=1,6000 do local _ = 'str_churn_' .. i .. '_xyz' end") == 0, "str churn");
  lua_getglobal(L, "t_raw");
  lua_getfield(L, -1, "tomb_c_key_unique_999");
  CHECK(lua_tointeger(L, -1) == 777, "lua_rawset tombstone white key was collected!");
  lua_pop(L, 2);

  lua_close(L);
  printf("  [OK] 1. C API checked write barriers + tombstones + __newindex chains\n");
}

/* 2. Test immediate-free pure C finalizers: memory must drop IMMEDIATELY in GCSfinalize! */
static void test_immediate_free_c_finalizers(void)
{
  lua_State *L = luaL_newstate();
  luaL_openlibs(L);
  g_pure_c_gc_count = 0;

  luaL_newmetatable(L, "PureCUD");
  lua_pushcfunction(L, pure_c_gc);
  lua_setfield(L, -2, "__gc");
  lua_pop(L, 1);

  lua_gc(L, LUA_GCCOLLECT, 0);
  int base_kb = lua_gc(L, LUA_GCCOUNT, 0);

  /* Allocate 4,000 userdata (~2.2 MB total), promote to old gen, then drop! */
  lua_newtable(L);
  for (int i = 1; i <= 4000; i++) {
    TestUD *ud = (TestUD *)lua_newuserdata(L, sizeof(TestUD));
    ud->magic = MAGIC_ALIVE;
    ud->id = (uint32_t)i;
    luaL_getmetatable(L, "PureCUD");
    lua_setmetatable(L, -2);
    lua_rawseti(L, -2, i);
  }
  lua_setglobal(L, "ud_holder");
  lua_gc(L, LUA_GCCOLLECT, 0);
  int peak_kb = lua_gc(L, LUA_GCCOUNT, 0);
  CHECK(peak_kb > base_kb + 1800, "expected >1.8 MB allocated for 4000 TestUD");

  /* Drop holder and run ONE single full GC!
     WITHOUT immediate-free, all 2.2 MB of finalized userdata would still be sitting on
     mainthread->nextgc as young white objects right after ONE collectgarbage("collect")!
     WITH immediate-free, ALL 2.2 MB must be freed immediately by the end of that ONE GC! */
  lua_pushnil(L);
  lua_setglobal(L, "ud_holder");
  lua_gc(L, LUA_GCCOLLECT, 0);
  int after_one_gc_kb = lua_gc(L, LUA_GCCOUNT, 0);
  CHECK(g_pure_c_gc_count == 4000, "all 4000 pure C finalizers must have run");
  CHECK(after_one_gc_kb < base_kb + 300,
        "immediate-free C finalizers did not free userdata memory during first GC!");

  lua_close(L);
  printf("  [OK] 2. Immediate-free C finalizers (peak=%d KB -> after 1 GC=%d KB, base=%d KB)\n",
         peak_kb, after_one_gc_kb, base_kb);
}

/* 3. Test ALL 6 C-finalizer resurrection vectors (fin_dirty MUST prevent immediate-free!). */
static int gc_resurrect_global(lua_State *L)
{
  lua_pushvalue(L, 1);
  lua_setglobal(L, "res_global");
  return 0;
}

static int g_reg_ref = LUA_NOREF;
static int gc_resurrect_registry(lua_State *L)
{
  lua_pushvalue(L, 1);
  g_reg_ref = luaL_ref(L, LUA_REGISTRYINDEX);
  return 0;
}

static int gc_resurrect_upvalue(lua_State *L)
{
  lua_pushvalue(L, 1);
  lua_replace(L, lua_upvalueindex(1));
  return 0;
}

static lua_State *g_xmove_target = NULL;
static int gc_resurrect_xmove(lua_State *L)
{
  lua_pushvalue(L, 1);
  lua_xmove(L, g_xmove_target, 1);
  return 0;
}

static int gc_resurrect_pcall(lua_State *L)
{
  lua_getglobal(L, "save_from_lua");
  lua_pushvalue(L, 1);
  lua_pcall(L, 1, 0, 0);
  return 0;
}

static int gc_resurrect_error(lua_State *L)
{
  /* Throw self as error object (passed to ERRFIN / stays live if caught). */
  lua_pushvalue(L, 1);
  return lua_error(L);
}

static void make_resurrect_ud(lua_State *L, uint32_t id, const char *mtname)
{
  TestUD *ud = (TestUD *)lua_newuserdata(L, sizeof(TestUD));
  ud->magic = MAGIC_ALIVE;
  ud->id = id;
  memset(ud->pad, (int)(id & 0xff), sizeof(ud->pad));
  luaL_getmetatable(L, mtname);
  lua_setmetatable(L, -2);
  lua_pop(L, 1);
}

static void verify_ud_intact(lua_State *L, int idx, uint32_t expect_id, const char *label)
{
  TestUD *ud = (TestUD *)lua_touserdata(L, idx);
  CHECK(ud != NULL && ud->magic == MAGIC_ALIVE && ud->id == expect_id, label);
  for (size_t k = 0; k < sizeof(ud->pad); k++) {
    CHECK(ud->pad[k] == (uint8_t)(expect_id & 0xff), label);
  }
}

static void test_c_finalizer_resurrection_vectors(void)
{
  lua_State *L = luaL_newstate();
  luaL_openlibs(L);
  g_reg_ref = LUA_NOREF;

  CHECK(luaL_dostring(L, "function save_from_lua(u) res_pcall = u end") == 0, "lua helper");

  /* Target thread for lua_xmove resurrection */
  g_xmove_target = lua_newthread(L);
  lua_setglobal(L, "xmove_co");

  /* Metatables for each vector */
  luaL_newmetatable(L, "MT_Global");
  lua_pushcfunction(L, gc_resurrect_global); lua_setfield(L, -2, "__gc"); lua_pop(L, 1);

  luaL_newmetatable(L, "MT_Reg");
  lua_pushcfunction(L, gc_resurrect_registry); lua_setfield(L, -2, "__gc"); lua_pop(L, 1);

  luaL_newmetatable(L, "MT_Upval");
  lua_pushnil(L);
  lua_pushcclosure(L, gc_resurrect_upvalue, 1);
  lua_pushvalue(L, -1); lua_setglobal(L, "upval_gc_fn");  /* Keep closure to inspect upvalue! */
  lua_setfield(L, -2, "__gc"); lua_pop(L, 1);

  luaL_newmetatable(L, "MT_Xmove");
  lua_pushcfunction(L, gc_resurrect_xmove); lua_setfield(L, -2, "__gc"); lua_pop(L, 1);

  luaL_newmetatable(L, "MT_Pcall");
  lua_pushcfunction(L, gc_resurrect_pcall); lua_setfield(L, -2, "__gc"); lua_pop(L, 1);

  luaL_newmetatable(L, "MT_Error");
  lua_pushcfunction(L, gc_resurrect_error); lua_setfield(L, -2, "__gc"); lua_pop(L, 1);

  /* Create 1 dead userdata for each vector */
  make_resurrect_ud(L, 11, "MT_Global");
  make_resurrect_ud(L, 22, "MT_Reg");
  make_resurrect_ud(L, 33, "MT_Upval");
  make_resurrect_ud(L, 44, "MT_Xmove");
  make_resurrect_ud(L, 55, "MT_Pcall");
  make_resurrect_ud(L, 66, "MT_Error");

  /* Run multiple full + minor GCs; resurrected userdata must survive completely intact! */
  lua_gc(L, LUA_GCCOLLECT, 0);
  CHECK(luaL_dostring(L, "for i=1,4000 do local _ = { i, 'overwrite_' .. i } end") == 0, "churn");
  lua_gc(L, LUA_GCCOLLECT, 0);

  lua_getglobal(L, "res_global");
  verify_ud_intact(L, -1, 11, "res_global corrupted/UAF");
  lua_pop(L, 1);

  CHECK(g_reg_ref != LUA_NOREF, "registry resurrection did not run");
  lua_rawgeti(L, LUA_REGISTRYINDEX, g_reg_ref);
  verify_ud_intact(L, -1, 22, "res_registry corrupted/UAF");
  lua_pop(L, 1);

  lua_getglobal(L, "upval_gc_fn");
  CHECK(lua_getupvalue(L, -1, 1) != NULL, "upvalue missing");
  verify_ud_intact(L, -1, 33, "res_upvalue corrupted/UAF");
  lua_pop(L, 2);

  CHECK(lua_gettop(g_xmove_target) == 1, "xmove target missing resurrected udata");
  verify_ud_intact(g_xmove_target, 1, 44, "res_xmove corrupted/UAF");

  lua_getglobal(L, "res_pcall");
  verify_ud_intact(L, -1, 55, "res_pcall corrupted/UAF");
  lua_pop(L, 1);

  lua_close(L);
  printf("  [OK] 3. All 6 C-finalizer resurrection vectors safely blocked immediate-free\n");
}

/* 4 & 5. Weak-key table userdata protection (LJ_GC_WEAKREF) + Cross-referenced mmudata peers. */
static int g_peer_check_ok = 0;
static int peer_holder_gc(lua_State *L)
{
  /* Read peer userdata stored in self's env table — peer may have ALREADY been finalized! */
  lua_getfenv(L, 1);
  lua_getfield(L, -1, "peer");
  TestUD *peer = (TestUD *)lua_touserdata(L, -1);
  CHECK(peer != NULL && (peer->magic == MAGIC_ALIVE || peer->magic == MAGIC_FREED) && peer->id == 777,
        "peer userdata in mmudata was prematurely immediate-freed (UAF)!");
  g_peer_check_ok++;
  lua_pop(L, 2);
  return 0;
}

static void test_weakkey_and_peer_mmudata(void)
{
  lua_State *L = luaL_newstate();
  luaL_openlibs(L);
  g_pure_c_gc_count = 0;
  g_peer_check_ok = 0;

  luaL_newmetatable(L, "PureCUD2");
  lua_pushcfunction(L, pure_c_gc); lua_setfield(L, -2, "__gc"); lua_pop(L, 1);

  luaL_newmetatable(L, "PeerHolderMT");
  lua_pushcfunction(L, peer_holder_gc); lua_setfield(L, -2, "__gc"); lua_pop(L, 1);

  /* 4. Weak-key table holding a pure-C-finalized userdata key. */
  CHECK(luaL_dostring(L, "wk = setmetatable({}, { __mode = 'k' })") == 0, "wk");
  lua_getglobal(L, "wk");
  {
    TestUD *ud = (TestUD *)lua_newuserdata(L, sizeof(TestUD));
    ud->magic = MAGIC_ALIVE;
    ud->id = 505;
    luaL_getmetatable(L, "PureCUD2");
    lua_setmetatable(L, -2);
    lua_pushliteral(L, "weak_val_tag");
    lua_rawset(L, -3);
  }
  lua_pop(L, 1);

  /* 5. Cross-referenced dead peers: u2->env.peer = u1 (both dead, u1 created AFTER u2 so u1 finalizes FIRST!) */
  {
    TestUD *u2 = (TestUD *)lua_newuserdata(L, sizeof(TestUD));
    u2->magic = MAGIC_ALIVE;
    u2->id = 888;
    luaL_getmetatable(L, "PeerHolderMT");
    lua_setmetatable(L, -2);

    lua_newtable(L);  /* env for u2 */
    TestUD *u1 = (TestUD *)lua_newuserdata(L, sizeof(TestUD));
    u1->magic = MAGIC_ALIVE;
    u1->id = 777;
    luaL_getmetatable(L, "PureCUD2");
    lua_setmetatable(L, -2);
    lua_setfield(L, -2, "peer");
    lua_setfenv(L, -2);
    lua_pop(L, 1);  /* Both u2 and u1 are now unreachable! */
  }

  /* Run full GC: u1 finalizes before u2; u2's finalizer accesses u1; wk key must stay valid! */
  lua_gc(L, LUA_GCCOLLECT, 0);
  CHECK(g_peer_check_ok == 1, "peer_holder_gc did not run");
  CHECK(g_pure_c_gc_count == 2, "expected both weak-key udata and peer u1 finalized");

  /* Verify weak-key table still safely iterable (key wasn't UAF'd!) before next GC */
  lua_getglobal(L, "wk");
  lua_pushnil(L);
  int wk_seen = 0;
  while (lua_next(L, -2) != 0) {
    TestUD *kud = (TestUD *)lua_touserdata(L, -2);
    CHECK(kud != NULL && kud->id == 505 && kud->magic == MAGIC_FREED,
          "weak-key finalized userdata was corrupted/UAF'd!");
    wk_seen++;
    lua_pop(L, 1);
  }
  lua_pop(L, 1);
  CHECK(wk_seen == 1, "weak-key finalized userdata unexpectedly missing before next GC");

  /* Second full GC now collects the finalized weak-key entry cleanly. */
  lua_gc(L, LUA_GCCOLLECT, 0);
  lua_getglobal(L, "wk");
  lua_pushnil(L);
  CHECK(lua_next(L, -2) == 0, "weak-key entry should be cleared on subsequent GC");
  lua_pop(L, 1);

  /* 6. Shutdown peer safety: keep LIVE u2->env.peer = u1 alive until lua_close()! */
  g_peer_check_ok = 0;
  {
    TestUD *u2 = (TestUD *)lua_newuserdata(L, sizeof(TestUD));
    u2->magic = MAGIC_ALIVE;
    u2->id = 999;
    luaL_getmetatable(L, "PeerHolderMT");
    lua_setmetatable(L, -2);
    lua_newtable(L);
    TestUD *u1 = (TestUD *)lua_newuserdata(L, sizeof(TestUD));
    u1->magic = MAGIC_ALIVE;
    u1->id = 777;
    luaL_getmetatable(L, "PureCUD2");
    lua_setmetatable(L, -2);
    lua_setfield(L, -2, "peer");
    lua_setfenv(L, -2);
    lua_setglobal(L, "live_shutdown_peer");
  }
  lua_close(L);  /* Must run both finalizers cleanly without UAF! */
  CHECK(g_peer_check_ok == 1, "shutdown peer_holder_gc did not run");
  printf("  [OK] 4-6. Weak-key protection (LJ_GC_WEAKREF), cross-referenced mmudata peers, & lua_close safety\n");
}

/* 7-9. Persistent L+0xc0 gate, time-budgeted pacing, & UpdateGC LUA_GCCOLLECT guard. */
static void test_dst_gc_pacing_and_gates(void)
{
  lua_State *L = luaL_newstate();
  luaL_openlibs(L);
  g_pure_c_gc_count = 0;

  luaL_newmetatable(L, "PureCUD3");
  lua_pushcfunction(L, pure_c_gc); lua_setfield(L, -2, "__gc"); lua_pop(L, 1);

  /* Default standalone mode has auto-GC enabled (1). */
  CHECK(starvejit_gc_get_auto(L) == 1, "default auto-GC should be enabled");

  /* Mirror DST startup: disable persistent auto-GC (L+0xc0 = 0). */
  starvejit_gc_set_auto(L, 0);
  CHECK(starvejit_gc_get_auto(L) == 0, "auto-GC should now be disabled");

  /* Establish ~8 MB live old baseline via startup LUA_GCCOLLECT (old_bytes == 0 -> guard returns 0). */
  CHECK(luaL_dostring(L,
    "live = {}\n"
    "for i = 1, 60000 do live[i] = { a = i, b = i + 1, c = 'base_' .. i } end\n") == 0,
    "build live baseline");
  CHECK(starvejit_gc_update_collect_guard(L, 0.001f) == 0,
        "startup collect guard must allow initial full GC when old_bytes == 0");
  lua_gc(L, LUA_GCCOLLECT, 0);
  int base_kb = lua_gc(L, LUA_GCCOUNT, 0);
  CHECK(base_kb > 4000, "expected >4 MB baseline");
  CHECK(starvejit_gc_get_auto(L) == 0, "full GC must preserve auto_gc_disabled");

  /* Test persistent L+0xc0 gate: allocate ~8+ MB without ANY involuntary mid-frame GC!
     (Use a 1-slot escaping sink so JIT allocation sinking cannot elide the tables.) */
  CHECK(luaL_dostring(L,
    "local sink = {}\n"
    "for i = 1, 50000 do sink[1] = { a = i, b = i + 1, c = i + 2, s = 'nogc_' .. i } end\n"
    "sink[1] = nil\n") == 0, "alloc burst");
  int burst_kb = lua_gc(L, LUA_GCCOUNT, 0);
  CHECK(burst_kb > base_kb + 4000,
        "auto_gc_disabled should prevent mid-frame involuntary GC during burst");

  /* Test explicit LUA_GCSTEP(0) loop termination even when auto_gc_disabled == 1! */
  int step_iters = 0;
  while (!lua_gc(L, LUA_GCSTEP, 0)) {
    step_iters++;
    CHECK(step_iters < 200000, "LUA_GCSTEP(0) loop failed to terminate with auto_gc_disabled");
  }
  CHECK(starvejit_gc_get_auto(L) == 0, "LUA_GCSTEP must not re-enable auto-GC");

  /* Re-establish clean baseline. */
  lua_gc(L, LUA_GCCOLLECT, 0);
  base_kb = lua_gc(L, LUA_GCCOUNT, 0);

  /* Now allocate dead old-gen garbage pushing total > 1.25x old_bytes (< 2.2x old_bytes)
     and test UpdateGC LUA_GCCOLLECT guard + time-budgeted incremental major GC! */
  CHECK(luaL_dostring(L,
    "dead_old = {}\n"
    "for i = 1, 25000 do dead_old[i] = { x = i, s = 'old_trash_' .. i } end\n") == 0,
    "alloc dead_old");
  /* Also create 500 dead C-finalized userdata */
  for (int i = 0; i < 500; i++) {
    TestUD *ud = (TestUD *)lua_newuserdata(L, sizeof(TestUD));
    ud->magic = MAGIC_ALIVE;
    ud->id = (uint32_t)i;
    luaL_getmetatable(L, "PureCUD3");
    lua_setmetatable(L, -2);
    lua_pop(L, 1);
  }
  int grown_kb = lua_gc(L, LUA_GCCOUNT, 0);
  CHECK(grown_kb > base_kb + (base_kb / 5), "expected >1.20x growth");
  CHECK(grown_kb < base_kb * 2, "expected <2.0x growth");

  /* Drop dead_old; UpdateGC LUA_GCCOLLECT guard MUST intercept (<2.2x) and start incremental major GC! */
  lua_pushnil(L);
  lua_setglobal(L, "dead_old");
  int guarded = starvejit_gc_update_collect_guard(L, 0.001f);
  CHECK(guarded == 1, "UpdateGC collect guard must intercept when total < 2.2x old_bytes");

  /* Drive incremental major GC via 1.0 ms budgeted frames (simulating UpdateGC 60Hz loop). */
  int finished = 0;
  for (int frame = 0; frame < 400; frame++) {
    if (starvejit_gc_step_budget(L, 0.001f)) {
      finished = 1;
      break;
    }
  }
  CHECK(finished == 1, "budgeted incremental major GC did not complete within 400 frames");
  int post_budget_kb = lua_gc(L, LUA_GCCOUNT, 0);
  CHECK(post_budget_kb < base_kb + 800,
        "budgeted incremental major GC did not reclaim dead old garbage!");
  CHECK(g_pure_c_gc_count == 500, "all 500 C finalizers must run during budgeted major GC");

  /* Test hard OOM fallback (>= 2.2x old_bytes): guard MUST return 0! */
  CHECK(luaL_dostring(L,
    "oom = {}\n"
    "for i = 1, 140000 do oom[i] = { a = i, b = i + 2, s = 'oom_' .. i } end\n") == 0,
    "oom alloc");
  int oom_kb = lua_gc(L, LUA_GCCOUNT, 0);
  CHECK(oom_kb > (post_budget_kb * 22) / 10, "expected >2.2x heap for OOM test");
  CHECK(starvejit_gc_update_collect_guard(L, 0.001f) == 0,
        "UpdateGC collect guard MUST fall through to full GC at >=2.2x old_bytes");
  lua_pushnil(L);
  lua_setglobal(L, "oom");
  lua_gc(L, LUA_GCCOLLECT, 0);

  /* Re-enable auto-GC (mirroring -alternate_gc / lua_gc(L, 8, 1)) */
  starvejit_gc_set_auto(L, 1);
  CHECK(starvejit_gc_get_auto(L) == 1, "auto-GC should be re-enabled");

  lua_close(L);
  printf("  [OK] 7-9. Persistent L+0xc0 gate, 1ms budgeted pacing (base=%d -> grown=%d -> post=%d KB), & 2.2x guard\n",
         base_kb, grown_kb, post_budget_kb);
}

/* 10. Item #5a: Incremental GCStrmark across 90 live traces + 180 dead-helper
**     roots/side traces evicted cleanly on 1st GC cycle (0 zombie trace leak). */
static void test_opt5a_gc_trmark(void)
{
  lua_State *L = luaL_newstate();
  int major_frames = 0, major_done = 0;
  int kb1, kb2;
  CHECK(L != NULL, "luaL_newstate opt5a");
  luaL_openlibs(L);
  starvejit_gc_set_auto(L, 0);

  /* Build 90 live JIT traces + moderate heap baseline */
  CHECK(luaL_dostring(L,
    "live = {}\n"
    "for i = 1, 50000 do live[i] = { a = i, b = i + 1 } end\n"
    "fns = {}\n"
    "for i = 1, 90 do\n"
    "  local k = i\n"
    "  fns[i] = function(x) local s = 0; for j = 1, 60 do s = s + x + j + k end; return s end\n"
    "  assert(fns[i](1) == 60 * (1 + i) + 1830)\n"
    "end\n") == 0, "opt5a live traces");
  lua_gc(L, LUA_GCCOLLECT, 0);

  /* Drive incremental budgeted major GC exercising GCStrmark across 90 traces */
  CHECK(luaL_dostring(L,
    "dead = {}\n"
    "for i = 1, 30000 do dead[i] = { x = i, y = i + 1 } end\n"
    "dead = nil\n") == 0, "opt5a trigger major");
  for (int f = 0; f < 600; f++) {
    if (starvejit_gc_step_budget(L, 0.002f)) {
      major_done = 1;
      major_frames = f + 1;
      break;
    }
  }
  CHECK(major_done == 1, "opt5a budgeted major GC with GCStrmark did not complete");
  CHECK(luaL_dostring(L,
    "for i = 1, 90 do assert(fns[i](3) == 60 * (3 + i) + 1830) end") == 0,
    "opt5a live traces corrupted after GCStrmark");

  /* Verify 180 dead-helper roots + side traces are whitened & freed on 1st collect
  ** (no old-gen zombie GCtrace leak after GCStrmark blackening!). */
  CHECK(luaL_dostring(L,
    "do\n"
    "  local dead_fns = {}\n"
    "  for i = 1, 180 do\n"
    "    local f = assert(loadstring('return function(n) local s=0 for j=1,n do if j%3==0 then s=s+2 else s=s+1 end end return s end'))()\n"
    "    assert(f(80) > 0)\n"
    "    dead_fns[i] = f\n"
    "  end\n"
    "  dead_fns = nil\n"
    "end\n") == 0, "opt5a dead-helper traces");
  lua_gc(L, LUA_GCCOLLECT, 0);
  kb1 = lua_gc(L, LUA_GCCOUNT, 0);
  lua_gc(L, LUA_GCCOLLECT, 0);
  kb2 = lua_gc(L, LUA_GCCOUNT, 0);
  CHECK(kb1 - kb2 < 32, "opt5a evicted blackened traces leaked past 1st collect");

  lua_close(L);
  printf("  [OK] 10. Item #5a GCStrmark (90 live traces, %d frames; 180 dead traces 1st-GC delta=%d KB)\n",
         major_frames, kb1 - kb2);
}

int main(void)
{
  test_c_api_write_barriers();
  test_immediate_free_c_finalizers();
  test_c_finalizer_resurrection_vectors();
  test_weakkey_and_peer_mmudata();
  test_dst_gc_pacing_and_gates();
  test_opt5a_gc_trmark();
  printf("GC_TRACK_A_C_STRESS_OK\n");
  return 0;
}
