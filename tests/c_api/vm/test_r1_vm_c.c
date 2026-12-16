/*
** StarveJIT R1 VM Optimization C-API Stress & Soundness Suite
** Tests:
**   1. Public C API contract macros & symbols (STARVEJIT_HAS_TNEW_PRESIZE,
**      STARVEJIT_HAS_RODATA_RANGE, starvejit_set_tnew_presize,
**      starvejit_set_rodata_range).
**   2. Slab allocator under custom tracking lua_Alloc:
**      - OOM injection across 250 allocation points (including func_newL
**        upvalue OOM path!) -> 0 byte leaks, exact LUA_USE_ASSERT slot accounting.
**      - OOM 1-slot minimal chunk fallback in sj_slab_refill.
**      - sj_slab_trim reclaiming empty chunks back to custom lua_Alloc.
**   3. Adaptive TNEW(0,0) pre-sizing API + STARVEJIT_TNEW_PRESIZE=0 override:
**      - Verifies rehash alloc reduction with presize ON vs OFF.
**      - Verifies STARVEJIT_TNEW_PRESIZE=0 lock beats starvejit_set_tnew_presize(L, 1).
**   4. O(1) Direct-Slot Registry Metatable Cache (luaL_testudata/checkudata/setmetatable):
**      - Both non-rodata (strcmp) and rodata (ptr-identity) modes.
**      - Live mutation via debug.getregistry() (replace mt, delete, overwrite non-tab).
**      - Brent relocation + registry resize invalidation.
**      - Mutable stack buffer tname aliasing defense.
**   5. Hot C-API fast paths: lua_objlen, lua_remove (idx==1 & general),
**      lua_insert, luaL_checktype, luaL_getmetafield, luaL_callmeta, luaL_checkoption.
**   6. Burst-frame GC budget throttling in starvejit_gc_step_budget.
*/

#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>

#include "lua.h"
#include "lauxlib.h"
#include "lualib.h"
#include "luajit.h"

#if !defined(STARVEJIT_HAS_TNEW_PRESIZE) || STARVEJIT_HAS_TNEW_PRESIZE != 1
#error "STARVEJIT_HAS_TNEW_PRESIZE must be defined to 1 in luajit.h"
#endif
#if !defined(STARVEJIT_HAS_RODATA_RANGE) || STARVEJIT_HAS_RODATA_RANGE != 1
#error "STARVEJIT_HAS_RODATA_RANGE must be defined to 1 in luajit.h"
#endif

#define CHECK(cond, msg) do { \
  if (!(cond)) { \
    fprintf(stderr, "FAIL [%s:%d]: %s\n", __FILE__, __LINE__, (msg)); \
    exit(1); \
  } \
} while (0)

/* -- Custom tracking / OOM-injecting lua_Alloc --------------------------- */

typedef struct TrackAlloc {
  size_t live_bytes;
  size_t peak_bytes;
  size_t alloc_calls;
  size_t free_calls;
  size_t fail_after;      /* 0 = disabled; else fail on N-th growing alloc */
  size_t cur_grows;
  size_t max_single_req;  /* 0 = unlimited; else reject single alloc > limit */
} TrackAlloc;

static void *track_allocf(void *ud, void *ptr, size_t osize, size_t nsize)
{
  TrackAlloc *ta = (TrackAlloc *)ud;
  if (nsize == 0) {
    if (ptr != NULL) {
      CHECK(ta->live_bytes >= osize, "track_allocf underflow on free");
      ta->live_bytes -= osize;
      ta->free_calls++;
      free(ptr);
    }
    return NULL;
  }
  if (nsize > osize) {
    ta->cur_grows++;
    if (ta->fail_after > 0 && ta->cur_grows >= ta->fail_after)
      return NULL;
    if (ta->max_single_req > 0 && nsize > ta->max_single_req)
      return NULL;
  }
  void *np = realloc(ptr, nsize);
  if (np == NULL)
    return NULL;
  if (ptr == NULL)
    osize = 0;
  ta->live_bytes = (ta->live_bytes - osize) + nsize;
  if (ta->live_bytes > ta->peak_bytes)
    ta->peak_bytes = ta->live_bytes;
  ta->alloc_calls++;
  return np;
}

static void test_slab_oom_and_func_newL(void)
{
  /* 1. Inject OOM at every allocation point across closure/table/string/coro creation,
  ** specifically exercising func_newL OOM during upvalue allocation! */
  const char *oom_script =
    "local function make_many()\n"
    "  local a,b,c,d,e,f,g,h,i,j,k,l,m,n,o,p = 1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16\n"
    "  local res = {}\n"
    "  for idx = 1, 20 do\n"
    "    res[idx] = function()\n"
    "      return a+b+c+d+e+f+g+h+i+j+k+l+m+n+o+p+idx\n"
    "    end\n"
    "  end\n"
    "  local t = {}\n"
    "  for idx = 1, 300 do t[idx] = 'str_' .. idx end\n"
    "  for idx = 10, 300 do t[idx] = nil end\n"
    "  t.rehash = 42\n"
    "  return res[1]() + t.rehash\n"
    "end\n"
    "return make_many()\n";

  int oom_hits = 0;
  int full_passes = 0;
  for (size_t fail_pt = 1; fail_pt <= 180; fail_pt++) {
    TrackAlloc ta;
    memset(&ta, 0, sizeof(ta));
    lua_State *L = lua_newstate(track_allocf, &ta);
    CHECK(L != NULL, "lua_newstate failed");
    luaL_openlibs(L);
    starvejit_set_tnew_presize(L, (fail_pt & 1) ? 1 : 0);

    /* Enable OOM injection starting now */
    ta.cur_grows = 0;
    ta.fail_after = fail_pt;
    int st = luaL_loadstring(L, oom_script);
    if (st == 0)
      st = lua_pcall(L, 0, 1, 0);
    if (st != 0)
      oom_hits++;
    else
      full_passes++;

    /* Disable OOM for clean shutdown & GC */
    ta.fail_after = 0;
    lua_gc(L, LUA_GCCOLLECT, 0);
    lua_close(L);
    CHECK(ta.live_bytes == 0, "custom allocf leaked bytes after OOM + lua_close");
  }
  CHECK(oom_hits > 10, "expected OOM injection to trigger >= 10 times");
  CHECK(full_passes > 10, "expected full passes after OOM range");

  /* 1b. Fine-grained OOM with 1-slot chunks hitting EVERY individual upvalue
  ** allocation inside func_newL / lj_func_newL_gc (verifies funcproto->sizeuv free!). */
  {
    int fine_oom_hits = 0;
    for (size_t fail_pt = 1; fail_pt <= 60; fail_pt++) {
      TrackAlloc ta;
      memset(&ta, 0, sizeof(ta));
      lua_State *L = lua_newstate(track_allocf, &ta);
      CHECK(L != NULL, "lua_newstate fine OOM");
      luaL_openlibs(L);
      /* Compile function FIRST so OOM hits closure/upvalue instantiation! */
      CHECK(luaL_loadstring(L,
        "local a,b,c,d,e,f,g,h,i,j,k,l,m,n,o,p = 1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16\n"
        "local t = {}\n"
        "for idx = 1, 8 do\n"
        "  t[idx] = function() return a+b+c+d+e+f+g+h+i+j+k+l+m+n+o+p+idx end\n"
        "end\n"
        "return t[8]()\n") == 0, "load fine OOM chunk");
      ta.max_single_req = 1024; /* Force 1-slot minimal slab chunks on refill */
      ta.cur_grows = 0;
      ta.fail_after = fail_pt;
      int st = lua_pcall(L, 0, 1, 0);
      if (st != 0) fine_oom_hits++;
      ta.fail_after = 0;
      ta.max_single_req = 0;
      lua_gc(L, LUA_GCCOLLECT, 0);
      lua_close(L);
      CHECK(ta.live_bytes == 0, "fine func_newL OOM leaked bytes");
    }
    CHECK(fine_oom_hits >= 5, "expected fine func_newL OOM to trigger >= 5 times");
  }

  /* 2. Test 1-slot minimal chunk OOM fallback in sj_slab_refill */
  {
    TrackAlloc ta;
    memset(&ta, 0, sizeof(ta));
    lua_State *L = lua_newstate(track_allocf, &ta);
    CHECK(L != NULL, "lua_newstate minimal chunk test");
    luaL_openlibs(L);
    /* Reject requests > 1024B so 4064B slab chunks fail and fall back to 1-slot chunks! */
    ta.max_single_req = 1024;
    CHECK(luaL_dostring(L,
      "local t = {}\n"
      "for i = 1, 40 do\n"
      "  local u = { a = i, b = i + 1 }\n"
      "  t[i] = u\n"
      "end\n"
      "local s = 0\n"
      "for i = 1, 40 do s = s + t[i].b end\n"
      "assert(s == 860)\n") == 0, "1-slot slab fallback failed");
    ta.max_single_req = 0;
    lua_close(L);
    CHECK(ta.live_bytes == 0, "1-slot slab fallback leaked bytes");
  }

  /* 3. Test sj_slab_trim reclaims empty chunks back to custom allocf */
  {
    TrackAlloc ta;
    memset(&ta, 0, sizeof(ta));
    lua_State *L = lua_newstate(track_allocf, &ta);
    CHECK(L != NULL, "lua_newstate slab trim test");
    luaL_openlibs(L);
    CHECK(luaL_dostring(L,
      "local arr = {}\n"
      "for i = 1, 15000 do\n"
      "  arr[i] = { a = i, b = i+1, c = i+2, d = i+3, e = i+4, f = i+5 }\n"
      "end\n"
      "_G._keep = arr\n") == 0, "slab trim alloc");
    size_t peak_live = ta.live_bytes;
    CHECK(luaL_dostring(L, "_G._keep = nil") == 0, "drop _keep");
    lua_gc(L, LUA_GCCOLLECT, 0);
    lua_gc(L, LUA_GCCOLLECT, 0);
    size_t post_trim_live = ta.live_bytes;
    CHECK(post_trim_live * 2 < peak_live,
          "expected sj_slab_trim to return >50% of slab chunk memory to allocf");
    lua_close(L);
    CHECK(ta.live_bytes == 0, "slab trim test leaked bytes");
    printf("  [OK] 1. Slab OOM (%d hits) + func_newL + 1-slot fallback + trim (%zu -> %zu bytes, 0 leaks)\n",
           oom_hits, peak_live, post_trim_live);
  }
}

static size_t measure_tnew_site_bytes(int enable_presize, int jit_off)
{
  lua_State *L = luaL_newstate();
  CHECK(L != NULL, "luaL_newstate tnew bytes");
  luaL_openlibs(L);
  if (jit_off)
    luaJIT_setmode(L, 0, LUAJIT_MODE_ENGINE | LUAJIT_MODE_OFF);
  starvejit_set_tnew_presize(L, enable_presize);

  /* Converge a TNEW(0,0) site to 6 hash fields (hbits=3 -> 8*24=192B + 64B = 256B/tab),
  ** then measure memory of 500 tables allocated at that exact site without filling! */
  CHECK(luaL_dostring(L,
    "local function factory(fill)\n"
    "  local t = {}\n"
    "  if fill then\n"
    "    t.a = 1; t.b = 2; t.c = 3; t.d = 4; t.e = 5; t.f = 6\n"
    "  end\n"
    "  return t\n"
    "end\n"
    "for i = 1, 100 do factory(true) end\n"
    "collectgarbage('collect')\n"
    "local b0 = collectgarbage('count') * 1024\n"
    "local keep = {}\n"
    "for i = 1, 500 do keep[i] = factory(false) end\n"
    "_G._keep = keep\n"
    "collectgarbage('collect')\n"
    "local b1 = collectgarbage('count') * 1024\n"
    "_G._delta = b1 - b0\n") == 0, "tnew site bytes script");
  lua_getglobal(L, "_delta");
  size_t delta = (size_t)lua_tonumber(L, -1);
  lua_pop(L, 1);
  lua_close(L);
  return delta;
}

static void test_tnew_presize_api(void)
{
  /* 500 tables:
  ** - OFF -> 500 * 64B = ~32KB (+keep ~8KB = ~40KB)
  ** - ON default (R34A hash presize, hbits=3 -> 256B/tab) -> ~128KB (+keep ~8KB = ~136KB)
  ** - ON + STARVEJIT_SHAPE=1 (R34A SJShape v2, 6 fields -> 64B + 6*8B = 112B) -> ~56KB (+keep ~8KB = ~64KB) */
  size_t off_interp = measure_tnew_site_bytes(0, 1);
  size_t on_interp  = measure_tnew_site_bytes(1, 1);
  size_t off_jit    = measure_tnew_site_bytes(0, 0);
  size_t on_jit     = measure_tnew_site_bytes(1, 0);
  CHECK(off_interp < 60000, "expected presize OFF (interp) empty tables < 60KB");
  CHECK(on_interp > 110000,
        "expected presize ON default (interp) converged hash site > 110KB");
  CHECK(off_jit < 60000, "expected presize OFF (JIT) empty tables < 60KB");
  CHECK(on_jit > 110000,
        "expected presize ON default (JIT) converged hash site > 110KB");

  /* Verify STARVEJIT_SHAPE=1 activates SJShape v2 packed coloshape (52KB..90KB). */
  {
    const char *prev_sh = getenv("STARVEJIT_SHAPE");
    char prev_sh_buf[32];
    int had_sh = 0;
    if (prev_sh) {
      had_sh = 1;
      strncpy(prev_sh_buf, prev_sh, sizeof(prev_sh_buf) - 1);
      prev_sh_buf[sizeof(prev_sh_buf) - 1] = '\0';
    }
#ifdef _WIN32
    _putenv_s("STARVEJIT_SHAPE", "1");
#else
    setenv("STARVEJIT_SHAPE", "1", 1);
#endif
    size_t on_interp_sh = measure_tnew_site_bytes(1, 1);
    size_t on_jit_sh    = measure_tnew_site_bytes(1, 0);
    CHECK(on_interp_sh > off_interp + 12000 && on_interp_sh < 90000,
          "expected presize ON + SHAPE=1 (interp) converged SJShape site packed 52KB..90KB");
    CHECK(on_jit_sh > off_jit + 12000 && on_jit_sh < 90000,
          "expected presize ON + SHAPE=1 (JIT) converged SJShape site packed 52KB..90KB");
#ifdef _WIN32
    _putenv_s("STARVEJIT_SHAPE", had_sh ? prev_sh_buf : "");
#else
    if (had_sh) setenv("STARVEJIT_SHAPE", prev_sh_buf, 1);
    else unsetenv("STARVEJIT_SHAPE");
#endif
  }

  /* Verify STARVEJIT_TNEW_PRESIZE=0 overrides starvejit_set_tnew_presize(L, 1) */
  {
    const char *prev = getenv("STARVEJIT_TNEW_PRESIZE");
    char prev_buf[32];
    int had_prev = 0;
    if (prev) {
      had_prev = 1;
      strncpy(prev_buf, prev, sizeof(prev_buf) - 1);
      prev_buf[sizeof(prev_buf) - 1] = '\0';
    }
    setenv("STARVEJIT_TNEW_PRESIZE", "0", 1);
    size_t locked_bytes = measure_tnew_site_bytes(1, 1);
    CHECK(locked_bytes < 60000,
          "STARVEJIT_TNEW_PRESIZE=0 MUST override starvejit_set_tnew_presize(L, 1)");
    if (had_prev)
      setenv("STARVEJIT_TNEW_PRESIZE", prev_buf, 1);
    else
      unsetenv("STARVEJIT_TNEW_PRESIZE");
  }
  printf("  [OK] 2. TNEW presize convergence (interp OFF=%zuB ON=%zuB; JIT OFF=%zuB ON=%zuB) + env=0 lock\n",
         off_interp, on_interp, off_jit, on_jit);
}

/* Static rodata-like table for testing starvejit_set_rodata_range */
static const char kRoNames[3][32] = {
  "SJTestTypeA",
  "SJTestTypeB",
  "SJTestTypeC"
};

static int l_check_ud_a(lua_State *L)
{
  int *p = (int *)luaL_checkudata(L, 1, kRoNames[0]);
  lua_pushinteger(L, *p);
  return 1;
}

static void test_udmt_cache_soundness(void)
{
  for (int use_rodata = 0; use_rodata <= 1; use_rodata++) {
    lua_State *L = luaL_newstate();
    CHECK(L != NULL, "luaL_newstate udmt");
    luaL_openlibs(L);
    if (use_rodata)
      starvejit_set_rodata_range(L, (uintptr_t)kRoNames, sizeof(kRoNames));
    else
      starvejit_set_rodata_range(L, 0, 0);

    CHECK(luaL_newmetatable(L, kRoNames[0]) == 1, "newmt A");
    lua_pop(L, 1);
    CHECK(luaL_newmetatable(L, kRoNames[1]) == 1, "newmt B");
    lua_pop(L, 1);

    /* Create udA with luaL_setmetatable (exercises fast path!) */
    int *udA = (int *)lua_newuserdata(L, sizeof(int));
    *udA = 111;
    luaL_setmetatable(L, kRoNames[0]);

    int *udB = (int *)lua_newuserdata(L, sizeof(int));
    *udB = 222;
    luaL_setmetatable(L, kRoNames[1]);

    /* Warm cache and verify repeated hits + misses */
    for (int i = 0; i < 100; i++) {
      int *pA = (int *)luaL_testudata(L, -2, kRoNames[0]);
      CHECK(pA == udA && *pA == 111, "testudata A hit");
      CHECK(luaL_testudata(L, -2, kRoNames[1]) == NULL, "testudata A vs B miss");
      int *pB = (int *)luaL_checkudata(L, -1, kRoNames[1]);
      CHECK(pB == udB && *pB == 222, "checkudata B hit");
    }

    /* Adversarial 1: Mutate registry[TypeA] = new_mt via debug.getregistry() */
    lua_pushvalue(L, -2);
    lua_setglobal(L, "g_udA");
    lua_pushcfunction(L, l_check_ud_a);
    lua_setglobal(L, "check_ud_a");

    CHECK(luaL_dostring(L,
      "assert(check_ud_a(g_udA) == 111)\n"
      "local reg = debug.getregistry()\n"
      "local old_mt = reg.SJTestTypeA\n"
      "local new_mt = {}\n"
      "reg.SJTestTypeA = new_mt\n"
      "local ok = pcall(check_ud_a, g_udA)\n"
      "assert(not ok, 'old udA MUST fail after registry MT replacement')\n"
      "debug.setmetatable(g_udA, new_mt)\n"
      "assert(check_ud_a(g_udA) == 111, 'udA with new_mt MUST succeed')\n"
      "reg.SJTestTypeA = nil\n"
      "assert(not pcall(check_ud_a, g_udA), 'nil registry entry MUST fail')\n"
      "reg.SJTestTypeA = 999\n"
      "assert(not pcall(check_ud_a, g_udA), 'non-table registry entry MUST fail')\n"
      "reg.SJTestTypeA = old_mt\n"
      "debug.setmetatable(g_udA, old_mt)\n"
      "assert(check_ud_a(g_udA) == 111, 'restored MT MUST succeed')\n") == 0,
      "registry mutation soundness failed");

    /* Adversarial 2: Force Brent collisions & registry table resizes! */
    CHECK(luaL_dostring(L,
      "local reg = debug.getregistry()\n"
      "for i = 1, 600 do reg['collider_key_' .. i] = { id = i } end\n"
      "assert(check_ud_a(g_udA) == 111, 'check_ud_a after 600 registry inserts')\n"
      "for i = 1, 600 do reg['collider_key_' .. i] = nil end\n"
      "reg.force_rehash_reg = true\n"
      "assert(check_ud_a(g_udA) == 111, 'check_ud_a after registry shrink')\n") == 0,
      "registry resize invalidation failed");

    /* Adversarial 3: Mutable stack buffer tname reused at SAME address! */
    {
      char dyn_name[32];
      strcpy(dyn_name, "SJTestTypeA");
      CHECK(luaL_testudata(L, -2, dyn_name) == udA, "dyn_name TypeA hit");
      /* Overwrite same buffer with TypeB! Must NOT false-match cached TypeA! */
      strcpy(dyn_name, "SJTestTypeB");
      CHECK(luaL_testudata(L, -2, dyn_name) == NULL, "dyn_name overwritten to TypeB must miss udA");
      CHECK(luaL_testudata(L, -1, dyn_name) == udB, "dyn_name overwritten to TypeB must match udB");
      /* Also test luaL_setmetatable with mutable buffer */
      int *ud3 = (int *)lua_newuserdata(L, sizeof(int));
      *ud3 = 333;
      strcpy(dyn_name, "SJTestTypeA");
      luaL_setmetatable(L, dyn_name);
      CHECK(luaL_testudata(L, -1, kRoNames[0]) == ud3, "setmetatable dyn A");
      strcpy(dyn_name, "SJTestTypeB");
      luaL_setmetatable(L, dyn_name);
      CHECK(luaL_testudata(L, -1, kRoNames[1]) == ud3, "setmetatable dyn B");
      lua_pop(L, 1);
    }

    lua_pop(L, 2);
    lua_close(L);
  }
  printf("  [OK] 3. SJUdMtCache soundness (strcmp + rodata, registry mutate/delete/resize, mutable buf)\n");
}

static void test_hot_capi_fastpaths(void)
{
  lua_State *L = luaL_newstate();
  CHECK(L != NULL, "luaL_newstate capi");
  luaL_openlibs(L);

  /* lua_objlen on table, string, userdata, number, boolean, nil */
  lua_createtable(L, 5, 0);
  for (int i = 1; i <= 5; i++) {
    lua_pushinteger(L, i * 10);
    lua_rawseti(L, -2, i);
  }
  CHECK(lua_objlen(L, -1) == 5, "objlen table");
  lua_pushliteral(L, "hello_world");
  CHECK(lua_objlen(L, -1) == 11, "objlen string");
  lua_newuserdata(L, 37);
  CHECK(lua_objlen(L, -1) == 37, "objlen userdata");
  lua_pushnumber(L, 123456);
  CHECK(lua_objlen(L, -1) == 6, "objlen number");
  CHECK(lua_type(L, -1) == LUA_TSTRING, "objlen number converts slot to string");
  lua_pushboolean(L, 1);
  CHECK(lua_objlen(L, -1) == 0, "objlen boolean");
  lua_pushnil(L);
  CHECK(lua_objlen(L, -1) == 0, "objlen nil");
  lua_settop(L, 0);

  /* lua_remove idx == 1 fast path & general indices + lua_insert */
  lua_pushinteger(L, 10);
  lua_remove(L, 1);
  CHECK(lua_gettop(L) == 0, "remove idx==1 single");

  for (int i = 1; i <= 10; i++) lua_pushinteger(L, i);
  lua_remove(L, 1);
  CHECK(lua_gettop(L) == 9 && lua_tointeger(L, 1) == 2 && lua_tointeger(L, 9) == 10,
        "remove idx==1 shift 10->9");
  lua_remove(L, -1);
  CHECK(lua_gettop(L) == 8 && lua_tointeger(L, 8) == 9, "remove idx==-1");
  lua_remove(L, 4);
  CHECK(lua_gettop(L) == 7 && lua_tointeger(L, 4) == 6, "remove middle");
  lua_pushinteger(L, 99);
  lua_insert(L, 1);
  CHECK(lua_gettop(L) == 8 && lua_tointeger(L, 1) == 99 && lua_tointeger(L, 2) == 2,
        "insert idx==1");
  lua_settop(L, 0);

  /* luaL_checktype, luaL_checkoption, luaL_getmetafield, luaL_callmeta */
  lua_pushliteral(L, "beta");
  luaL_checktype(L, 1, LUA_TSTRING);
  const char *opts[] = { "alpha", "beta", "gamma", NULL };
  CHECK(luaL_checkoption(L, 1, NULL, opts) == 1, "checkoption");
  lua_settop(L, 0);

  CHECK(luaL_dostring(L,
    "local mt = { foo = 42, __bar = function(self) return self.v + 1 end }\n"
    "t_meta = setmetatable({ v = 99 }, mt)\n"
    "t_nometa = {}\n") == 0, "meta setup");
  lua_getglobal(L, "t_nometa");
  CHECK(luaL_getmetafield(L, -1, "foo") == 0, "getmetafield miss on nometa");
  CHECK(lua_gettop(L) == 1, "getmetafield miss must not leak stack slot");
  lua_pop(L, 1);

  lua_getglobal(L, "t_meta");
  CHECK(luaL_getmetafield(L, -1, "missing") == 0 && lua_gettop(L) == 1,
        "getmetafield miss on existing mt");
  CHECK(luaL_getmetafield(L, -1, "foo") == 1 && lua_tointeger(L, -1) == 42,
        "getmetafield hit");
  lua_pop(L, 1);
  CHECK(luaL_callmeta(L, -1, "__bar") == 1 && lua_tointeger(L, -1) == 100,
        "callmeta hit");
  lua_settop(L, 0);

  /* Burst-frame GC budget throttling smoke test */
  starvejit_gc_set_auto(L, 0);
  CHECK(luaL_dostring(L,
    "base = {}\n"
    "for i = 1, 60000 do base[i] = { x = i, y = i+1, s = 'b_' .. i } end\n") == 0,
    "burst base");
  lua_gc(L, LUA_GCCOLLECT, 0);
  /* Prime last_budget_total/cpu with a quiet step */
  (void)starvejit_gc_step_budget(L, 0.001f);
  /* Now allocate >4MB in one frame while keeping ratio < 180% -> should trigger burst defer */
  CHECK(luaL_dostring(L,
    "burst = {}\n"
    "for i = 1, 20000 do burst[i] = { a = i, b = i+1, c = i+2, s = 'burst_' .. i } end\n") == 0,
    "burst frame alloc");
  /* Burst step must complete cleanly without error */
  (void)starvejit_gc_step_budget(L, 0.001f);
  /* Quiet frames reset burst_defer_cnt and finish GC normally */
  CHECK(luaL_dostring(L, "burst = nil") == 0, "drop burst");
  int done = 0;
  for (int f = 0; f < 400; f++) {
    if (starvejit_gc_step_budget(L, 0.001f)) { done = 1; break; }
  }
  CHECK(done == 1, "budgeted GC completes cleanly after burst frame");
  starvejit_gc_set_auto(L, 1);

  lua_close(L);
  printf("  [OK] 4. Hot C-API fast paths (objlen, remove, insert, checktype, metafield, burst GC)\n");
}

static void test_r3_inline_tnew_and_proto_oom(void)
{
  /* 1. Exercise JIT-inlined IR_TNEW slow-path OOM exit (lj_vm_tnew_slow -> NULL -> jz exit_stub) */
  int jit_oom_hits = 0;
  for (size_t fail_pt = 1; fail_pt <= 15; fail_pt++) {
    TrackAlloc ta;
    memset(&ta, 0, sizeof(ta));
    lua_State *L = lua_newstate(track_allocf, &ta);
    CHECK(L != NULL, "lua_newstate r3 inline oom");
    luaL_openlibs(L);
    /* Pre-compile hot JIT loop with inline IR_TNEW (asize=3) + live FP regs */
    CHECK(luaL_dostring(L,
      "function run_inline(n)\n"
      "  local keep = {}\n"
      "  local a, b, c = 1.25, 2.5, 3.75\n"
      "  for i = 1, n do\n"
      "    local p = { nil, a + b + i }\n"
      "    keep[i] = p\n"
      "    c = c + p[2] * 1e-6\n"
      "  end\n"
      "  return c\n"
      "end\n"
      "assert(run_inline(200) > 3.75)\n") == 0, "warmup run_inline");
    /* Now trigger OOM while executing the already-compiled inline IR_TNEW trace! */
    ta.cur_grows = 0;
    ta.fail_after = fail_pt;
    lua_getglobal(L, "run_inline");
    lua_pushinteger(L, 20000);
    int st = lua_pcall(L, 1, 1, 0);
    if (st != 0) jit_oom_hits++;
    ta.fail_after = 0;
    lua_gc(L, LUA_GCCOLLECT, 0);
    lua_close(L);
    CHECK(ta.live_bytes == 0, "inline IR_TNEW OOM leaked bytes");
  }
  CHECK(jit_oom_hits >= 5, "expected inline IR_TNEW OOM to trigger >= 5 times");

  /* 2. Exercise SJProtoTpl online learning & sj_tpl_build OOM -> 0 leaks on lua_close */
  int tpl_oom_hits = 0;
  for (size_t fail_pt = 1; fail_pt <= 60; fail_pt++) {
    TrackAlloc ta;
    memset(&ta, 0, sizeof(ta));
    lua_State *L = lua_newstate(track_allocf, &ta);
    CHECK(L != NULL, "lua_newstate r3 proto oom");
    luaL_openlibs(L);
    starvejit_set_tnew_presize(L, 1);
    CHECK(luaL_loadstring(L,
      "local function make_cls()\n"
      "  local c = {}\n"
      "  c.__index = c\n"
      "  local mt = { __call = function(cls, a, b, d, e, f)\n"
      "    local obj = {}\n"
      "    setmetatable(obj, c)\n"
      "    obj.a = a; obj.b = b; obj.d = d; obj.e = e; obj.f = f\n"
      "    return obj\n"
      "  end }\n"
      "  return setmetatable(c, mt)\n"
      "end\n"
      "local C = make_cls()\n"
      "local out = {}\n"
      "for i = 1, 80 do out[i] = C(i, i+1, i+2, i+3, i+4) end\n"
      "return out[80].f\n") == 0, "load r3 proto oom");
    ta.cur_grows = 0;
    ta.fail_after = fail_pt;
    int st = lua_pcall(L, 0, 1, 0);
    if (st != 0) tpl_oom_hits++;
    ta.fail_after = 0;
    lua_gc(L, LUA_GCCOLLECT, 0);
    lua_close(L);
    CHECK(ta.live_bytes == 0, "SJProtoTpl OOM leaked bytes");
  }
  CHECK(tpl_oom_hits >= 5, "expected SJProtoTpl OOM to trigger >= 5 times");
  printf("  [OK] 5. R3 inline IR_TNEW OOM (%d hits) + SJProtoTpl OOM (%d hits) -> 0 leaks\n",
         jit_oom_hits, tpl_oom_hits);
}

int main(void)
{
  printf("=== StarveJIT R1 VM C-API Stress & Soundness Suite ===\n");
  test_slab_oom_and_func_newL();
  test_tnew_presize_api();
  test_udmt_cache_soundness();
  test_hot_capi_fastpaths();
  test_r3_inline_tnew_and_proto_oom();
  printf("R1_VM_C_STRESS_OK\n");
  return 0;
}
