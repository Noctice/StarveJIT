/*
** StarveJIT Round 32A C-API unit tests:
**  1. starvejit_prefault_reserve (default state, multi-state close teardown, custom allocf 0-leak)
**  2. SJ_DRET_NUM2 (nwant=0,1,2,3 nil-padding, Tier-1.5 MJIT + Tier-2 JIT + -joff parity, deopt rc<0, invalid reg)
**  3. starvejit_tab_setstr_udata_nothrow (empty hmask==0, colo-array, colo-hash 1kv -> 1024 growth,
**     mixed keys + bloom + pairs parity, in-place overwrite, OOM-safe 0-throw/0-leak, GC barrier survival)
*/
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

#include "lua.h"
#include "lauxlib.h"
#include "lualib.h"
#include "luajit.h"
#include "lj_obj.h"

#ifndef STARVEJIT_HAS_R32_BRIDGE_HELPERS
#error "STARVEJIT_HAS_R32_BRIDGE_HELPERS must be defined"
#endif

#define CHECK(cond, msg) do { \
  if (!(cond)) { \
    fprintf(stderr, "FAIL [%s:%d]: %s\n", __FILE__, __LINE__, (msg)); \
    exit(1); \
  } \
} while (0)

typedef struct TrackAlloc {
  size_t live_bytes;
  size_t fail_after;
  size_t cur_grows;
} TrackAlloc;

static void *track_allocf(void *ud, void *ptr, size_t osize, size_t nsize)
{
  TrackAlloc *ta = (TrackAlloc *)ud;
  if (nsize == 0) {
    if (ptr) {
      ta->live_bytes -= osize;
      free(ptr);
    }
    return NULL;
  }
  if (nsize > osize) {
    ta->cur_grows++;
    if (ta->fail_after && ta->cur_grows >= ta->fail_after)
      return NULL;
  }
  {
    void *np = realloc(ptr, nsize);
    if (!np) return NULL;
    if (ptr) ta->live_bytes -= osize;
    ta->live_bytes += nsize;
    return np;
  }
}

/* ---- Test 1: starvejit_prefault_reserve ---- */
static void test_prefault_reserve(void)
{
  int iter;
  CHECK(starvejit_prefault_reserve(NULL, 4 * 1024 * 1024) == 0, "NULL state returns 0");
  for (iter = 0; iter < 6; iter++) {
    lua_State *L = luaL_newstate();
    size_t got;
    CHECK(L != NULL, "luaL_newstate");
    luaL_openlibs(L);
    got = starvejit_prefault_reserve(L, 8u * 1024u * 1024u);
#if defined(__linux__)
    CHECK(got >= 8u * 1024u * 1024u, "expected >= 8MB Linux prefault reserve");
#else
    (void)got;
#endif
    CHECK(luaL_dostring(L,
      "local t = {}\n"
      "for i = 1, 6000 do t[i] = { a = i, b = i+1, c = i+2, d = i+3 } end\n"
      "t = nil\n"
      "collectgarbage('collect')\n"
      "collectgarbage('collect')\n"
      "local t2 = {}\n"
      "for i = 1, 6000 do t2[i] = { a = i*2, b = i*3, c = i*4, d = i*5 } end\n"
      "assert(t2[6000].d == 30000)\n") == 0, "reserve workload failed");
    lua_close(L);
  }
  /* Custom allocf + explicit reserve: must free superblock tracking cleanly (0 bytes leaked!). */
  {
    TrackAlloc ta;
    lua_State *L;
    memset(&ta, 0, sizeof(ta));
    L = lua_newstate(track_allocf, &ta);
    CHECK(L != NULL, "custom allocf state");
    luaL_openlibs(L);
    (void)starvejit_prefault_reserve(L, 4u * 1024u * 1024u);
    CHECK(luaL_dostring(L,
      "local a = {}; for i = 1, 4000 do a[i] = { x = i, y = i+1 } end; a = nil\n"
      "collectgarbage('collect')\n") == 0, "custom allocf reserve run");
    lua_close(L);
    CHECK(ta.live_bytes == 0, "custom allocf + prefault reserve leaked bytes");
  }
  printf("  [OK] 1. starvejit_prefault_reserve (6x open/close + custom allocf 0-leak)\n");
}

/* ---- Test 2: SJ_DRET_NUM2 ---- */
static const char *const kMapMt = "R32MockMap";
static int g_map_tag = 77;
typedef struct MockMap {
  double scale;
  int fail_neg;
} MockMap;
typedef struct MockMapProxy {
  void *tag;
  MockMap *self;
} MockMapProxy;

static int g_num2_direct_hits = 0;
static int g_num2_lua_hits = 0;

static int32_t nat_get_coords2(void *self_p, double *out3)
{
  MockMap *m = (MockMap *)self_p;
  g_num2_direct_hits++;
  if (m->fail_neg)
    return -1;
  out3[0] = m->scale * 10.5;
  out3[1] = m->scale * -3.25;
  out3[2] = 999999.0; /* Poison slot 2: SJ_DRET_NUM2 MUST return nil for 3rd result! */
  return 0;
}

static int lua_get_coords2(lua_State *L)
{
  MockMapProxy *p = (MockMapProxy *)luaL_checkudata(L, 1, kMapMt);
  g_num2_lua_hits++;
  if (!p->self) return luaL_error(L, "dead map");
  if (p->self->fail_neg) {
    lua_pushnumber(L, -100.0);
    lua_pushnumber(L, -200.0);
    return 2;
  }
  lua_pushnumber(L, p->self->scale * 10.5);
  lua_pushnumber(L, p->self->scale * -3.25);
  return 2;
}

static void run_num2_mode(int jit_off)
{
  lua_State *L = luaL_newstate();
  MockMap m = { 2.0, 0 };
  MockMap m_deopt = { 2.0, 1 };
  MockMapProxy *p;
  SJDirectCFuncDesc desc;

  CHECK(L != NULL, "luaL_newstate num2");
  luaL_openlibs(L);
  if (jit_off)
    luaJIT_setmode(L, 0, LUAJIT_MODE_ENGINE | LUAJIT_MODE_OFF);

  luaL_newmetatable(L, kMapMt);
  lua_pushcfunction(L, lua_get_coords2);
  lua_setfield(L, -2, "GetCoords2");
  lua_pushvalue(L, -1);
  lua_setfield(L, -2, "__index");
  lua_pop(L, 1);

  /* Registration without OUT3_PTR must fail cleanly. */
  memset(&desc, 0, sizeof(desc));
  desc.lua_cfunc = lua_get_coords2;
  desc.native_fn = (void *)nat_get_coords2;
  desc.nlua_args = 1;
  desc.min_lua_args = 1;
  desc.nnative_args = 1;
  desc.arg_kinds[0] = SJ_DARG_SELF_THIS;
  desc.ret_kind = SJ_DRET_NUM2;
  desc.ud_mt_name = kMapMt;
  desc.tag_ofs = (uint16_t)offsetof(MockMapProxy, tag);
  desc.this_ofs = (uint16_t)offsetof(MockMapProxy, self);
  desc.expected_tag = &g_map_tag;
  desc.min_ud_len = (uint16_t)sizeof(MockMapProxy);
  CHECK(starvejit_register_direct_cfunc(L, &desc) == -1,
        "SJ_DRET_NUM2 without OUT3_PTR must be rejected");

  /* Valid registration. */
  desc.nnative_args = 2;
  desc.arg_kinds[1] = SJ_DARG_OUT3_PTR;
  CHECK(starvejit_register_direct_cfunc(L, &desc) == 0,
        "SJ_DRET_NUM2 valid registration failed");

  p = (MockMapProxy *)lua_newuserdata(L, sizeof(MockMapProxy));
  p->tag = &g_map_tag; p->self = &m;
  luaL_getmetatable(L, kMapMt); lua_setmetatable(L, -2);
  lua_setglobal(L, "M");

  p = (MockMapProxy *)lua_newuserdata(L, sizeof(MockMapProxy));
  p->tag = &g_map_tag; p->self = &m_deopt;
  luaL_getmetatable(L, kMapMt); lua_setmetatable(L, -2);
  lua_setglobal(L, "M_DEOPT");

  g_num2_direct_hits = 0;
  g_num2_lua_hits = 0;

  CHECK(luaL_dostring(L,
    "local function f_nwant0(m)\n"
    "  for i = 1, 200 do m:GetCoords2() end\n"
    "  return 1\n"
    "end\n"
    "local function f_nwant1(m)\n"
    "  local s = 0\n"
    "  for i = 1, 200 do local x = m:GetCoords2(); s = s + x end\n"
    "  return s\n"
    "end\n"
    "local function f_nwant2(m)\n"
    "  local sx, sy = 0, 0\n"
    "  for i = 1, 200 do local x, y = m:GetCoords2(); sx = sx + x; sy = sy + y end\n"
    "  return sx, sy\n"
    "end\n"
    "local function f_nwant3(m)\n"
    "  local sx, sy = 0, 0\n"
    "  for i = 1, 200 do\n"
    "    local x, y, z = m:GetCoords2()\n"
    "    assert(z == nil, '3rd result of SJ_DRET_NUM2 MUST be nil, got ' .. tostring(z))\n"
    "    sx = sx + x; sy = sy + y\n"
    "  end\n"
    "  return sx, sy\n"
    "end\n"
    "for k = 1, 10 do\n"
    "  assert(f_nwant0(M) == 1)\n"
    "  assert(f_nwant1(M) == 200 * 21.0)\n"
    "  local sx, sy = f_nwant2(M)\n"
    "  assert(sx == 200 * 21.0 and sy == 200 * -6.5)\n"
    "  local sx3, sy3 = f_nwant3(M)\n"
    "  assert(sx3 == 200 * 21.0 and sy3 == 200 * -6.5)\n"
    "end\n"
    "-- Deopt path (rc < 0) must invoke Lua fallback cleanly with exact result.\n"
    "local dx, dy, dz = M_DEOPT:GetCoords2()\n"
    "assert(dx == -100.0 and dy == -200.0 and dz == nil)\n"
    "local d2x, d2y = f_nwant2(M_DEOPT)\n"
    "assert(d2x == 200 * -100.0 and d2y == 200 * -200.0)\n") == 0,
    lua_tostring(L, -1));

  if (!jit_off) {
    CHECK(g_num2_direct_hits > 1000, "expected direct SJ_DRET_NUM2 hits under JIT/MJIT");
  }
  CHECK(g_num2_lua_hits >= 201, "expected deopt fallback hits");
  lua_close(L);
}

static void test_dret_num2(void)
{
  run_num2_mode(0);
  run_num2_mode(1);
  printf("  [OK] 2. SJ_DRET_NUM2 (nwant=0,1,2,3 nil-pad, deopt rc<0, JIT+MJIT+interp)\n");
}

/* ---- Test 3: starvejit_tab_setstr_udata_nothrow ---- */
static void test_tab_setstr_udata_nothrow(void)
{
  lua_State *L = luaL_newstate();
  int i;
  CHECK(L != NULL, "luaL_newstate nothrow");
  luaL_openlibs(L);

  CHECK(starvejit_tab_setstr_udata_nothrow(NULL, NULL, NULL, NULL) == 0, "NULL args return 0");

  /* 3a. Empty table (hmask == 0) + colocated array + colocated hash -> grow to 1024 keys */
  {
    void *tab_gc;
    lua_newtable(L); /* hmask == 0 */
    lua_pushvalue(L, -1);
    lua_setglobal(L, "T_EMPTY");
    tab_gc = (void *)tabV(L->top - 1);
    lua_pop(L, 1);

    /* Add mixed non-string keys before growing via nothrow rehash */
    CHECK(luaL_dostring(L, "T_EMPTY[1] = 'arr1'; T_EMPTY[true] = 'btrue'; T_EMPTY[999] = 'hnum'") == 0, "seed mixed");

    for (i = 0; i < 600; i++) {
      char kbuf[32];
      void *str_gc, *ud_gc;
      int *ud;
      sprintf(kbuf, "comp_%04d", i);
      lua_pushstring(L, kbuf);
      str_gc = (void *)strV(L->top - 1);
      ud = (int *)lua_newuserdata(L, sizeof(int));
      *ud = i * 7 + 3;
      ud_gc = (void *)udataV(L->top - 1);
      CHECK(starvejit_tab_setstr_udata_nothrow(L, tab_gc, str_gc, ud_gc) == 1,
            "nothrow insert failed");
      lua_pop(L, 2);
    }

    /* Overwrite existing key in-place */
    {
      void *str_gc, *ud_gc;
      int *ud;
      lua_pushstring(L, "comp_0123");
      str_gc = (void *)strV(L->top - 1);
      ud = (int *)lua_newuserdata(L, sizeof(int));
      *ud = 999999;
      ud_gc = (void *)udataV(L->top - 1);
      CHECK(starvejit_tab_setstr_udata_nothrow(L, tab_gc, str_gc, ud_gc) == 1,
            "nothrow overwrite failed");
      lua_pop(L, 2);
    }

    /* Verify via Lua + pairs + GC survival */
    lua_gc(L, LUA_GCCOLLECT, 0);
    lua_gc(L, LUA_GCCOLLECT, 0);
    CHECK(luaL_dostring(L,
      "assert(T_EMPTY[1] == 'arr1' and T_EMPTY[true] == 'btrue' and T_EMPTY[999] == 'hnum')\n"
      "local n = 0\n"
      "for k, v in pairs(T_EMPTY) do n = n + 1 end\n"
      "assert(n == 603, 'expected 603 keys, got ' .. tostring(n))\n"
      "for i = 0, 599 do\n"
      "  local k = string.format('comp_%04d', i)\n"
      "  assert(type(T_EMPTY[k]) == 'userdata', 'missing ' .. k)\n"
      "end\n"
      "assert(T_EMPTY['comp_nonexistent'] == nil)\n") == 0,
      lua_tostring(L, -1));

    /* Verify exact userdata payloads from C */
    lua_getglobal(L, "T_EMPTY");
    lua_getfield(L, -1, "comp_0123");
    CHECK(*(int *)lua_touserdata(L, -1) == 999999, "overwritten payload mismatch");
    lua_pop(L, 1);
    lua_getfield(L, -1, "comp_0599");
    CHECK(*(int *)lua_touserdata(L, -1) == 599 * 7 + 3, "last payload mismatch");
    lua_pop(L, 2);
  }

  /* 3b. Colocated 1kv hash table -> grow via nothrow rehash + old-to-young GC write barrier */
  {
    void *t1, *s0, *u0;
    int *p;
    lua_pushstring(L, "init_k");
    s0 = (void *)strV(L->top - 1);
    p = (int *)lua_newuserdata(L, sizeof(int)); *p = 111;
    u0 = (void *)udataV(L->top - 1);
    t1 = starvejit_tab_new_1kv_nothrow(L, s0, u0);
    CHECK(t1 != NULL, "new_1kv failed");
    settabV(L, L->top++, (GCtab *)t1);
    lua_setglobal(L, "T_COLO");
    lua_pop(L, 2);

    /* Promote T_COLO to old/black generation */
    lua_gc(L, LUA_GCCOLLECT, 0);
    lua_gc(L, LUA_GCCOLLECT, 0);

    for (i = 1; i <= 40; i++) {
      char kbuf[32];
      void *sgc, *ugc;
      int *up;
      sprintf(kbuf, "sub_%d", i);
      lua_pushstring(L, kbuf); sgc = (void *)strV(L->top - 1);
      up = (int *)lua_newuserdata(L, sizeof(int)); *up = i * 13;
      ugc = (void *)udataV(L->top - 1);
      CHECK(starvejit_tab_setstr_udata_nothrow(L, t1, sgc, ugc) == 1,
            "colo-hash growth failed");
      lua_pop(L, 2);
    }

    /* Stress minor + full GC to confirm GC write barrier kept all young udatas alive */
    CHECK(luaL_dostring(L,
      "for w = 1, 2000 do local tmp = { w, w+1 } end\n"
      "collectgarbage('collect')\n"
      "assert(type(T_COLO.init_k) == 'userdata')\n"
      "for i = 1, 40 do assert(type(T_COLO['sub_' .. i]) == 'userdata') end\n") == 0,
      lua_tostring(L, -1));
    lua_getglobal(L, "T_COLO");
    lua_getfield(L, -1, "sub_40");
    CHECK(*(int *)lua_touserdata(L, -1) == 40 * 13, "GC barrier survival payload mismatch");
    lua_pop(L, 2);
  }
  lua_close(L);

  /* 3c. OOM safety: when rehash allocation fails (> SJ_SLAB_MAX_SIZE), returns 0 with ZERO throw & ZERO leak */
  {
    TrackAlloc ta;
    lua_State *Lo;
    void *tab_gc, *s_gc, *u_gc;
    int k;
    memset(&ta, 0, sizeof(ta));
    Lo = lua_newstate(track_allocf, &ta);
    CHECK(Lo != NULL, "OOM state");
    luaL_openlibs(Lo);
    lua_newtable(Lo);
    tab_gc = (void *)tabV(Lo->top - 1);
    /* Fill 64 entries (hsize=64, 1536B); next insert requires hsize=128 (3072B > slab) -> calls allocf! */
    for (k = 0; k < 64; k++) {
      char kb[32];
      sprintf(kb, "pre_%d", k);
      lua_pushstring(Lo, kb);
      s_gc = (void *)strV(Lo->top - 1);
      lua_newuserdata(Lo, 8);
      u_gc = (void *)udataV(Lo->top - 1);
      CHECK(starvejit_tab_setstr_udata_nothrow(Lo, tab_gc, s_gc, u_gc) == 1, "pre-fill");
      lua_pop(Lo, 2);
    }
    lua_pushstring(Lo, "oom_key_65");
    s_gc = (void *)strV(Lo->top - 1);
    lua_newuserdata(Lo, 16);
    u_gc = (void *)udataV(Lo->top - 1);

    /* Inject immediate OOM on next growth allocation */
    ta.cur_grows = 0;
    ta.fail_after = 1;
    CHECK(starvejit_tab_setstr_udata_nothrow(Lo, tab_gc, s_gc, u_gc) == 0,
          "expected nothrow OOM to return 0 cleanly");
    ta.fail_after = 0;
    /* Retry after OOM lifted must succeed */
    CHECK(starvejit_tab_setstr_udata_nothrow(Lo, tab_gc, s_gc, u_gc) == 1,
          "retry after OOM must succeed");
    lua_pop(Lo, 3);
    lua_close(Lo);
    CHECK(ta.live_bytes == 0, "nothrow OOM leaked bytes");
  }
  printf("  [OK] 3. starvejit_tab_setstr_udata_nothrow (rehash 0->600, colo-hash, GC barrier, OOM 0-leak)\n");
}

int main(void)
{
  printf("=== Round 32A VM C-API Tests ===\n");
  test_prefault_reserve();
  test_dret_num2();
  test_tab_setstr_udata_nothrow();
  printf("R32_VM_C_OK\n");
  return 0;
}
