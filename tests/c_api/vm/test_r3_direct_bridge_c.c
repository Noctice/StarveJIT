/*
** Adversarial Stress Test & Benchmark Suite for StarveJIT Round 3B:
** Host-Registered Direct-to-Native C++ JIT Intrinsics (starvejit_register_direct_cfunc).
**
** Tests all arg kinds, all return kinds, LuaLunar-style uv0 dispatch,
** guard/deopt zero-double-exec safety, hot side-trace value flipping,
** CCI_NOFPRCLOBBER 16-XMM accumulator preservation, NUM3 DCE, noconflict
** consecutive XLOAD safety, SINK safety, and direct vs sj_jit_ccall speedup.
*/

#define _POSIX_C_SOURCE 200809L
#include <assert.h>
#include <ctype.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#if defined(__x86_64__) || defined(_M_X64)
#include <emmintrin.h>
#endif

#include "lua.h"
#include "lauxlib.h"
#include "lualib.h"
#include "luajit.h"

#ifndef STARVEJIT_HAS_DIRECT_CFUNC
#error "STARVEJIT_HAS_DIRECT_CFUNC must be defined in luajit.h"
#endif

#ifdef _WIN32
#include <windows.h>
static double now_sec(void)
{
  LARGE_INTEGER freq, ctr;
  QueryPerformanceFrequency(&freq);
  QueryPerformanceCounter(&ctr);
  return (double)ctr.QuadPart / (double)freq.QuadPart;
}
#else
static double now_sec(void)
{
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
}
#endif

/* --- Mock C++ object & LuaLunar-compatible 24-byte userdata proxy --- */

typedef struct MockObj {
  double x, y, z;
  int32_t i32;
  int32_t bool_state;     /* 0=false, 1=true, 2=nil (for opt_bool) */
  int32_t opt_num_valid;  /* 1=number, 0=nil */
  double opt_num_val;
  uint32_t tags[16];
  uint32_t ntags;
  uint32_t last_hash;
  char last_str[64];
  uint32_t last_str_len;
  int32_t bail_on_next;   /* If >0, decrement and return -1 from native wrapper */
  int32_t flip_mode;      /* 1=flip bool every call, 2=cycle opt_bool 0/1/2, 3=flip opt_num */
  int32_t step;
} MockObj;

typedef struct MockProxy {
  MockObj *self;          /* offset 0: mutable C++ this */
  void *tag;              /* offset 8: immutable class tag */
  uint64_t reserved;      /* offset 16: pad to 24 bytes */
} MockProxy;

static const char *g_mock_mt_name = "MockObjMT";
static const char *g_wrong_mt_name = "WrongObjMT";
static const char *g_wrong_tag_var = "WrongTag";

/* Execution counters to prove direct-hit AND zero double-execution. */
static uint64_t g_direct_hits = 0;
static uint64_t g_lua_hits = 0;
static uint64_t g_total_side_effects = 0;

static void reset_counters(void)
{
  g_direct_hits = 0;
  g_lua_hits = 0;
  g_total_side_effects = 0;
}

/* UBSan-clean 64-bit truncating double -> uint32_t matching hardware CVTTSD2SI. */
static uint32_t test_num_to_u32(double d)
{
#if defined(__x86_64__) || defined(_M_X64)
  return (uint32_t)_mm_cvttsd_si64(_mm_set_sd(d));
#else
  if (!(d >= -9223372036854775808.0 && d < 9223372036854775808.0))
    return 0u;
  return (uint32_t)(int64_t)d;
#endif
}

/* SDBM lowercase hash (same algorithm as DST StringHash). */
static uint32_t test_sdbm_hash(const char *s, size_t len)
{
  uint32_t h = 0;
  size_t i;
  for (i = 0; i < len; i++) {
    int c = (int)(signed char)s[i];
    if (c == 0) break;
    c = tolower(c);
    h = (uint32_t)c + (h << 6) + (h << 16) - h;
  }
  return h;
}

/* LuaLunar-style method table with uv0 lightuserdata keys. */
enum {
  M_GET_POS = 0,
  M_SET_POS,
  M_GET_OPT_NUM,
  M_GET_NUM,
  M_ADD_INT32,
  M_SET_BOOL,
  M_SET_STRICT_BOOL,
  M_SET_STR,
  M_HAS_TAG_HASH,
  M_HAS_TAG_NUM_OR_HASH,
  M_CHECK_BOOL,
  M_CHECK_OPT_BOOL,
  M_NOFPR_CHECK,
  M_UNREG_GET_POS,
  M_UNREG_HAS_TAG,
  M__COUNT
};

typedef struct MockReg {
  const char *name;
  int id;
} MockReg;

static MockReg g_regs[M__COUNT] = {
  { "get_pos",            M_GET_POS },
  { "set_pos",            M_SET_POS },
  { "get_opt_num",        M_GET_OPT_NUM },
  { "get_num",            M_GET_NUM },
  { "add_int32",          M_ADD_INT32 },
  { "set_bool",           M_SET_BOOL },
  { "set_strict_bool",    M_SET_STRICT_BOOL },
  { "set_str",            M_SET_STR },
  { "has_tag_hash",       M_HAS_TAG_HASH },
  { "has_tag_num_or_hash",M_HAS_TAG_NUM_OR_HASH },
  { "check_bool",         M_CHECK_BOOL },
  { "check_opt_bool",     M_CHECK_OPT_BOOL },
  { "nofpr_check",        M_NOFPR_CHECK },
  { "unreg_get_pos",      M_UNREG_GET_POS },
  { "unreg_has_tag",      M_UNREG_HAS_TAG },
};

/* --- Native direct C++ implementations --- */

static int32_t nat_get_pos(void *self_p, double *out)
{
  MockObj *o = (MockObj *)self_p;
  if (o->bail_on_next > 0) {
    o->bail_on_next--;
    return -1;
  }
  g_direct_hits++;
  g_total_side_effects++;
  out[0] = o->x;
  out[1] = o->y;
  out[2] = o->z;
  return 0;
}

static int32_t nat_set_pos(void *self_p, double x, double y, double z)
{
  MockObj *o = (MockObj *)self_p;
  if (isnan(x) || isinf(x) || isnan(y) || isinf(y) || isnan(z) || isinf(z))
    return -1;
  if (o->bail_on_next > 0) {
    o->bail_on_next--;
    return -1;
  }
  g_direct_hits++;
  g_total_side_effects++;
  o->x = x;
  o->y = y;
  o->z = z;
  return 0;
}

static int32_t nat_get_opt_num(void *self_p, double *out)
{
  MockObj *o = (MockObj *)self_p;
  if (o->bail_on_next > 0) {
    o->bail_on_next--;
    return -1;
  }
  g_direct_hits++;
  g_total_side_effects++;
  if (o->flip_mode == 3) {
    o->step++;
    if ((o->step & 1) == 0) {
      out[0] = o->opt_num_val + (double)o->step;
      return 1;
    }
    return 0;
  }
  if (!o->opt_num_valid)
    return 0;
  out[0] = o->opt_num_val;
  return 1;
}

static double nat_get_num(void *self_p)
{
  MockObj *o = (MockObj *)self_p;
  g_direct_hits++;
  g_total_side_effects++;
  return o->x + o->y + o->z;
}

static double nat_add_int32(void *self_p, int32_t delta)
{
  MockObj *o = (MockObj *)self_p;
  g_direct_hits++;
  g_total_side_effects++;
  o->i32 += delta;
  return (double)o->i32;
}

static int32_t nat_set_bool(void *self_p, int32_t b)
{
  MockObj *o = (MockObj *)self_p;
  g_direct_hits++;
  g_total_side_effects++;
  o->bool_state = b ? 1 : 0;
  return 0;
}

static int32_t nat_set_str(void *self_p, const char *s, uint32_t len)
{
  MockObj *o = (MockObj *)self_p;
  size_t clen = len < sizeof(o->last_str) - 1 ? len : sizeof(o->last_str) - 1;
  /* Verify NUL termination even on dynamically created SNEW substrings! */
  if (s[len] != '\0')
    return -1;
  g_direct_hits++;
  g_total_side_effects++;
  memcpy(o->last_str, s, clen);
  o->last_str[clen] = '\0';
  o->last_str_len = len;
  return 0;
}

#if defined(__GNUC__) && (defined(__x86_64__) || defined(__i386__))
#define SJ_TEST_NOSSE __attribute__((target("no-sse")))
#else
#define SJ_TEST_NOSSE
#endif

SJ_TEST_NOSSE
static int32_t nat_has_tag(void *self_p, uint32_t hash)
{
  MockObj *o = (MockObj *)self_p;
  uint32_t i;
  g_direct_hits++;
  g_total_side_effects++;
  o->last_hash = hash;
  for (i = 0; i < o->ntags; i++) {
    if (o->tags[i] == hash)
      return 1;
  }
  return 0;
}

SJ_TEST_NOSSE
static int32_t nat_check_bool(void *self_p)
{
  MockObj *o = (MockObj *)self_p;
  if (o->bail_on_next > 0) {
    o->bail_on_next--;
    return -1;
  }
  g_direct_hits++;
  g_total_side_effects++;
  if (o->flip_mode == 1) {
    o->step++;
    return (o->step & 1);
  }
  return o->bool_state ? 1 : 0;
}

SJ_TEST_NOSSE
static int32_t nat_check_opt_bool(void *self_p)
{
  MockObj *o = (MockObj *)self_p;
  if (o->bail_on_next > 0) {
    o->bail_on_next--;
    return -1;
  }
  g_direct_hits++;
  g_total_side_effects++;
  if (o->flip_mode == 2) {
    int32_t v = o->step % 3;
    o->step++;
    return v; /* cycles 0=false, 1=true, 2=nil */
  }
  return o->bool_state; /* 0, 1, or 2 */
}

SJ_TEST_NOSSE
static int32_t nat_nofpr_check(void *self_p, uint32_t hash)
{
  MockObj *o = (MockObj *)self_p;
  uint32_t i;
  g_direct_hits++;
  for (i = 0; i < o->ntags; i++) {
    if (o->tags[i] == hash)
      return 1;
  }
  return 0;
}

/* Standalone 0-arg and non-userdata functions to test match_uv0_lud=0 too. */
static int g_standalone_counter = 0;

static double nat_zero_arg(void)
{
  g_direct_hits++;
  g_total_side_effects++;
  g_standalone_counter++;
  return (double)g_standalone_counter;
}

static int lua_zero_arg(lua_State *L)
{
  g_lua_hits++;
  g_total_side_effects++;
  g_standalone_counter++;
  lua_pushnumber(L, (double)g_standalone_counter);
  return 1;
}

static int32_t nat_standalone_inc(int32_t step)
{
  g_direct_hits++;
  g_total_side_effects++;
  g_standalone_counter += step;
  return (g_standalone_counter & 1);
}

static int lua_standalone_inc(lua_State *L)
{
  int32_t step = (int32_t)luaL_checknumber(L, 1);
  g_lua_hits++;
  g_total_side_effects++;
  g_standalone_counter += step;
  lua_pushboolean(L, (g_standalone_counter & 1));
  return 1;
}

/* --- LuaLunar-style C thunk (fallback / reference implementation) --- */

static int mock_lunar_thunk(lua_State *L)
{
  MockReg *reg = (MockReg *)lua_touserdata(L, lua_upvalueindex(1));
  MockProxy *p = (MockProxy *)lua_touserdata(L, 1);
  MockObj *o;
  int valid_ud = 0;

  /* Verify metatable, len >= 24, tag == &g_mock_mt_name, self != NULL. */
  if (p && lua_objlen(L, 1) >= sizeof(MockProxy) && lua_getmetatable(L, 1)) {
    luaL_getmetatable(L, g_mock_mt_name);
    if (lua_rawequal(L, -1, -2))
      valid_ud = 1;
    lua_pop(L, 2);
  }
  if (!valid_ud || p->tag != (void *)&g_mock_mt_name || p->self == NULL) {
    /* Return sentinel strings/nil instead of erroring so adversarial guard
       tests can verify exact pre-call deopt without killing the test loop! */
    g_lua_hits++;
    g_total_side_effects++;
    if (reg->id == M_GET_POS) {
      lua_pushnumber(L, -999.0);
      lua_pushnumber(L, -998.0);
      lua_pushnumber(L, -997.0);
      return 3;
    }
    if (reg->id == M_SET_POS || reg->id == M_SET_BOOL ||
        reg->id == M_SET_STRICT_BOOL || reg->id == M_SET_STR) {
      return 0;
    }
    lua_pushnil(L);
    return 1;
  }

  o = p->self;
  g_lua_hits++;
  g_total_side_effects++;

  switch (reg->id) {
  case M_GET_POS:
  case M_UNREG_GET_POS:
    lua_pushnumber(L, o->x);
    lua_pushnumber(L, o->y);
    lua_pushnumber(L, o->z);
    return 3;
  case M_SET_POS: {
    double x = luaL_checknumber(L, 2);
    double y = luaL_checknumber(L, 3);
    double z = luaL_checknumber(L, 4);
    if (isnan(x) || isinf(x) || isnan(y) || isinf(y) || isnan(z) || isinf(z)) {
      /* Record NaN/Inf fallback by setting o->i32 = -777 */
      o->i32 = -777;
      return 0;
    }
    o->x = x; o->y = y; o->z = z;
    return 0;
  }
  case M_GET_OPT_NUM:
    if (o->flip_mode == 3) {
      o->step++;
      if ((o->step & 1) == 0) {
        lua_pushnumber(L, o->opt_num_val + (double)o->step);
        return 1;
      }
      lua_pushnil(L);
      return 1;
    }
    if (o->opt_num_valid) lua_pushnumber(L, o->opt_num_val);
    else lua_pushnil(L);
    return 1;
  case M_GET_NUM:
    lua_pushnumber(L, o->x + o->y + o->z);
    return 1;
  case M_ADD_INT32: {
    int32_t d = (int32_t)test_num_to_u32(luaL_checknumber(L, 2));
    o->i32 += d;
    lua_pushnumber(L, (double)o->i32);
    return 1;
  }
  case M_SET_BOOL:
    o->bool_state = lua_toboolean(L, 2) ? 1 : 0;
    return 0;
  case M_SET_STRICT_BOOL:
    if (!lua_isboolean(L, 2))
      return luaL_typerror(L, 2, "boolean");
    o->bool_state = lua_toboolean(L, 2) ? 1 : 0;
    return 0;
  case M_SET_STR: {
    size_t len = 0;
    const char *s = luaL_checklstring(L, 2, &len);
    size_t clen = len < sizeof(o->last_str) - 1 ? len : sizeof(o->last_str) - 1;
    memcpy(o->last_str, s, clen);
    o->last_str[clen] = '\0';
    o->last_str_len = (uint32_t)len;
    return 0;
  }
  case M_HAS_TAG_HASH:
  case M_UNREG_HAS_TAG: {
    size_t len = 0;
    const char *s = luaL_checklstring(L, 2, &len);
    uint32_t h = test_sdbm_hash(s, len);
    uint32_t i;
    int found = 0;
    o->last_hash = h;
    for (i = 0; i < o->ntags; i++) {
      if (o->tags[i] == h) { found = 1; break; }
    }
    lua_pushboolean(L, found);
    return 1;
  }
  case M_HAS_TAG_NUM_OR_HASH:
  case M_NOFPR_CHECK: {
    uint32_t h;
    uint32_t i;
    int found = 0;
    if (lua_type(L, 2) == LUA_TSTRING) {
      size_t len = 0;
      const char *s = lua_tolstring(L, 2, &len);
      h = test_sdbm_hash(s, len);
    } else {
      double d = luaL_checknumber(L, 2);
      h = test_num_to_u32(d);
    }
    o->last_hash = h;
    for (i = 0; i < o->ntags; i++) {
      if (o->tags[i] == h) { found = 1; break; }
    }
    lua_pushboolean(L, found);
    return 1;
  }
  case M_CHECK_BOOL:
    if (o->flip_mode == 1) {
      o->step++;
      lua_pushboolean(L, (o->step & 1));
      return 1;
    }
    lua_pushboolean(L, o->bool_state ? 1 : 0);
    return 1;
  case M_CHECK_OPT_BOOL: {
    int32_t v;
    if (o->flip_mode == 2) {
      v = o->step % 3;
      o->step++;
    } else {
      v = o->bool_state;
    }
    if (v == 2) return 0; /* nil */
    lua_pushboolean(L, v ? 1 : 0);
    return 1;
  }
  default:
    return 0;
  }
}

/* Helper to register all mock direct intrinsics on L. */
static void register_mock_intrinsics(lua_State *L, int pure_predicate)
{
  typedef struct Spec {
    int id;
    void *fn;
    uint8_t nlua;
    uint8_t nnat;
    uint8_t kinds[4];
    uint8_t ret;
    uint32_t flags;
    uint32_t (*hfn)(const char *, size_t);
  } Spec;

  static const Spec specs[] = {
    { M_GET_POS, (void *)nat_get_pos, 1, 2, { SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR }, SJ_DRET_NUM3, SJ_DCALL_PURE_READ, NULL },
    { M_SET_POS, (void *)nat_set_pos, 4, 4, { SJ_DARG_SELF_THIS, SJ_DARG_NUM, SJ_DARG_NUM, SJ_DARG_NUM }, SJ_DRET_VOID, 0, NULL },
    { M_GET_OPT_NUM, (void *)nat_get_opt_num, 1, 2, { SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR }, SJ_DRET_OPT_NUM, 0, NULL },
    { M_GET_NUM, (void *)nat_get_num, 1, 1, { SJ_DARG_SELF_THIS }, SJ_DRET_NUM, SJ_DCALL_PURE_READ, NULL },
    { M_ADD_INT32, (void *)nat_add_int32, 2, 2, { SJ_DARG_SELF_THIS, SJ_DARG_INT32 }, SJ_DRET_NUM, 0, NULL },
    { M_SET_BOOL, (void *)nat_set_bool, 2, 2, { SJ_DARG_SELF_THIS, SJ_DARG_BOOL }, SJ_DRET_VOID, 0, NULL },
    { M_SET_STRICT_BOOL, (void *)nat_set_bool, 2, 2, { SJ_DARG_SELF_THIS, SJ_DARG_STRICT_BOOL }, SJ_DRET_VOID, 0, NULL },
    { M_SET_STR, (void *)nat_set_str, 2, 3, { SJ_DARG_SELF_THIS, SJ_DARG_STR_PTR, SJ_DARG_STR_LEN }, SJ_DRET_VOID, 0, NULL },
    { M_HAS_TAG_HASH, (void *)nat_has_tag, 2, 2, { SJ_DARG_SELF_THIS, SJ_DARG_STR_HASH }, SJ_DRET_BOOL, SJ_DCALL_NOFPRCLOBBER, test_sdbm_hash },
    { M_HAS_TAG_NUM_OR_HASH, (void *)nat_has_tag, 2, 2, { SJ_DARG_SELF_THIS, SJ_DARG_NUM_OR_STRHASH }, SJ_DRET_BOOL, SJ_DCALL_NOFPRCLOBBER, test_sdbm_hash },
    { M_CHECK_BOOL, (void *)nat_check_bool, 1, 1, { SJ_DARG_SELF_THIS }, SJ_DRET_BOOL, SJ_DCALL_NOFPRCLOBBER, NULL },
    { M_CHECK_OPT_BOOL, (void *)nat_check_opt_bool, 1, 1, { SJ_DARG_SELF_THIS }, SJ_DRET_OPT_BOOL, SJ_DCALL_NOFPRCLOBBER, NULL },
    { M_NOFPR_CHECK, (void *)nat_nofpr_check, 2, 2, { SJ_DARG_SELF_THIS, SJ_DARG_NUM_OR_STRHASH }, SJ_DRET_BOOL, SJ_DCALL_NOFPRCLOBBER | SJ_DCALL_PURE_READ, test_sdbm_hash },
  };
  size_t i;
  for (i = 0; i < sizeof(specs) / sizeof(specs[0]); i++) {
    SJDirectCFuncDesc d;
    memset(&d, 0, sizeof(d));
    d.lua_cfunc = mock_lunar_thunk;
    d.match_uv0_lud = 1;
    d.expected_uv0_lud = (void *)&g_regs[specs[i].id];
    d.native_fn = specs[i].fn;
    d.nlua_args = specs[i].nlua;
    d.nnative_args = specs[i].nnat;
    memcpy(d.arg_kinds, specs[i].kinds, sizeof(specs[i].kinds));
    d.ret_kind = specs[i].ret;
    d.flags = specs[i].flags;
    if (pure_predicate && specs[i].id == M_CHECK_BOOL)
      d.flags |= SJ_DCALL_PURE_READ;
    d.ud_mt_name = g_mock_mt_name;
    d.min_ud_len = sizeof(MockProxy);
    d.tag_ofs = (uint16_t)offsetof(MockProxy, tag);
    d.this_ofs = (uint16_t)offsetof(MockProxy, self);
    d.expected_tag = (void *)&g_mock_mt_name;
    d.str_hash_fn = specs[i].hfn;
    assert(starvejit_register_direct_cfunc(L, &d) == 0);
  }

  /* Register standalone non-uv0 functions (1-arg AND 0-arg!) too. */
  {
    SJDirectCFuncDesc d;
    memset(&d, 0, sizeof(d));
    d.lua_cfunc = lua_standalone_inc;
    d.match_uv0_lud = 0;
    d.native_fn = (void *)nat_standalone_inc;
    d.nlua_args = 1;
    d.nnative_args = 1;
    d.arg_kinds[0] = SJ_DARG_INT32;
    d.ret_kind = SJ_DRET_BOOL;
    assert(starvejit_register_direct_cfunc(L, &d) == 0);

    memset(&d, 0, sizeof(d));
    d.lua_cfunc = lua_zero_arg;
    d.match_uv0_lud = 0;
    d.native_fn = (void *)nat_zero_arg;
    d.nlua_args = 0;
    d.nnative_args = 0;
    d.ret_kind = SJ_DRET_NUM;
    assert(starvejit_register_direct_cfunc(L, &d) == 0);
  }
}

static void register_all_mock_intrinsics(lua_State *L)
{
  register_mock_intrinsics(L, 0);
}

static void setup_mock_env(lua_State *L)
{
  int i;
  luaL_openlibs(L);

  luaL_newmetatable(L, g_mock_mt_name);
  lua_newtable(L);
  for (i = 0; i < M__COUNT; i++) {
    lua_pushlightuserdata(L, (void *)&g_regs[i]);
    lua_pushcclosure(L, mock_lunar_thunk, 1);
    lua_setfield(L, -2, g_regs[i].name);
  }
  lua_setfield(L, -2, "__index");
  lua_pop(L, 1);

  luaL_newmetatable(L, g_wrong_mt_name);
  lua_getfield(L, LUA_REGISTRYINDEX, g_mock_mt_name);
  lua_getfield(L, -1, "__index");
  lua_setfield(L, -3, "__index");
  lua_pop(L, 2);

  lua_pushcfunction(L, lua_standalone_inc);
  lua_setglobal(L, "standalone_inc");
  lua_pushcfunction(L, lua_zero_arg);
  lua_setglobal(L, "zero_arg_fn");

  register_all_mock_intrinsics(L);
}

static MockProxy *push_mock_ud(lua_State *L, MockObj *obj, const char *mt, void *tag, size_t sz)
{
  void *mem = lua_newuserdata(L, sz);
  memset(mem, 0, sz);
  if (sz >= sizeof(MockProxy)) {
    MockProxy *p = (MockProxy *)mem;
    p->self = obj;
    p->tag = tag;
  } else if (sz >= sizeof(void *)) {
    *(MockObj **)mem = obj;
  }
  luaL_getmetatable(L, mt);
  lua_setmetatable(L, -2);
  return (MockProxy *)mem;
}

static int is_jit_enabled(lua_State *L)
{
  int res = 0;
  if (luaL_dostring(L, "return starvejit and starvejit.status()") == 0) {
    res = lua_toboolean(L, -1);
    lua_pop(L, 1);
  }
  return res;
}

static void run_lua(lua_State *L, const char *code)
{
  if (luaL_dostring(L, code) != 0) {
    fprintf(stderr, "Lua error: %s\n", lua_tostring(L, -1));
    abort();
  }
}

/* Helper C functions exposed to Lua for mid-loop mutation tests */
static MockProxy *g_mut_proxy = NULL;
static MockObj *g_mut_obj = NULL;

static int l_null_this(lua_State *L)
{
  (void)L;
  if (g_mut_proxy) g_mut_proxy->self = NULL;
  return 0;
}

static int l_restore_this(lua_State *L)
{
  (void)L;
  if (g_mut_proxy) g_mut_proxy->self = g_mut_obj;
  return 0;
}

static int l_trigger_bail(lua_State *L)
{
  if (g_mut_obj) g_mut_obj->bail_on_next = (int32_t)luaL_optinteger(L, 1, 1);
  return 0;
}

/* --- Test 1: Registration API validation & leak-free teardown --- */
static void test_registration_validation(void)
{
  int cycle;
  for (cycle = 0; cycle < 4; cycle++) {
    lua_State *L = luaL_newstate();
    SJDirectCFuncDesc d;
    assert(L != NULL);

    /* Invalid calls must return -1. */
    assert(starvejit_register_direct_cfunc(NULL, &d) == -1);
    assert(starvejit_register_direct_cfunc(L, NULL) == -1);

    memset(&d, 0, sizeof(d));
    assert(starvejit_register_direct_cfunc(L, &d) == -1);

    d.lua_cfunc = mock_lunar_thunk;
    d.native_fn = (void *)nat_get_num;
    d.nlua_args = 9; /* > SJ_CCALL_MAXARGS (8) */
    assert(starvejit_register_direct_cfunc(L, &d) == -1);
    d.nlua_args = 1;
    d.nnative_args = SJ_DIRECT_MAX_NATIVE_ARGS + 1;
    assert(starvejit_register_direct_cfunc(L, &d) == -1);

    d.nlua_args = 1; d.nnative_args = 1;
    d.arg_kinds[0] = SJ_DARG_SELF_THIS;
    d.ud_mt_name = NULL; /* missing MT */
    assert(starvejit_register_direct_cfunc(L, &d) == -1);

    d.ud_mt_name = g_mock_mt_name;
    d.nlua_args = 2; d.nnative_args = 2;
    d.arg_kinds[1] = SJ_DARG_STR_HASH;
    d.str_hash_fn = NULL; /* missing hash fn */
    assert(starvejit_register_direct_cfunc(L, &d) == -1);

    d.nlua_args = 1; d.nnative_args = 1;
    d.ret_kind = SJ_DRET_NUM3; /* missing OUT3_PTR */
    assert(starvejit_register_direct_cfunc(L, &d) == -1);

    /* Valid registration + idempotent re-registration. */
    d.nnative_args = 2;
    d.arg_kinds[1] = SJ_DARG_OUT3_PTR;
    assert(starvejit_register_direct_cfunc(L, &d) == 0);
    assert(starvejit_register_direct_cfunc(L, &d) == 0);

    lua_close(L);
  }
  printf("  [OK] test_registration_validation\n");
}

/* --- Test 2: All arg kinds & return kinds + direct-hit + zero double-exec --- */
static void test_all_kinds(void)
{
  lua_State *L = luaL_newstate();
  MockObj obj, obj2;
  int jit_on;
  setup_mock_env(L);
  jit_on = is_jit_enabled(L);

  memset(&obj, 0, sizeof(obj));
  obj.x = 1.5; obj.y = 2.5; obj.z = 3.5;
  obj.opt_num_valid = 1; obj.opt_num_val = 42.25;
  obj.bool_state = 1;
  obj.tags[0] = test_sdbm_hash("player", 6);
  obj.tags[1] = 0xdeadbeefu; /* > 2^31 unsigned 32-bit hash! */
  obj.ntags = 2;

  memset(&obj2, 0, sizeof(obj2));
  obj2.x = 100.0; obj2.y = 200.0; obj2.z = 300.0;

  push_mock_ud(L, &obj, g_mock_mt_name, (void *)&g_mock_mt_name, sizeof(MockProxy));
  lua_setglobal(L, "obj");
  push_mock_ud(L, &obj2, g_mock_mt_name, (void *)&g_mock_mt_name, sizeof(MockProxy));
  lua_setglobal(L, "obj2");

  /* 2a. NUM3 + VOID (set_pos/get_pos) + consecutive NUM3 noconflict check! */
  reset_counters();
  run_lua(L,
    "local sx, sy, sz = 0, 0, 0\n"
    "for i = 1, 500 do\n"
    "  obj:set_pos(i, i * 2, i * 3)\n"
    "  local x1, y1, z1 = obj:get_pos()\n"
    "  local x2, y2, z2 = obj2:get_pos()\n"
    "  -- x1/y1/z1 MUST NOT be overwritten by obj2:get_pos() via XLOAD fusion!\n"
    "  assert(x1 == i and y1 == i * 2 and z1 == i * 3)\n"
    "  assert(x2 == 100 and y2 == 200 and z2 == 300)\n"
    "  sx = sx + x1 + x2; sy = sy + y1 + y2; sz = sz + z1 + z2\n"
    "end\n"
    "assert(sx == 125250 + 50000 and sy == 250500 + 100000 and sz == 375750 + 150000)\n"
  );
  assert(g_total_side_effects == 1500);
  if (jit_on) assert(g_direct_hits >= 1200);

  /* 2b. NUM3 unused return DCE (x, _, z; _, y; and 0 results). */
  reset_counters();
  run_lua(L,
    "obj:set_pos(7.25, 8.5, 9.75)\n"
    "local s = 0\n"
    "for i = 1, 300 do\n"
    "  local x, _, z = obj:get_pos()\n"
    "  local _, y = obj:get_pos()\n"
    "  obj:get_pos()\n"
    "  s = s + x + y + z\n"
    "end\n"
    "assert(s == 300 * (7.25 + 8.5 + 9.75))\n"
  );
  assert(g_total_side_effects == 1 + 900);
  if (jit_on) assert(g_direct_hits >= 700);

  /* 2c. SJ_DRET_NUM + SJ_DARG_INT32 + standalone match_uv0_lud=0 (1-arg & 0-arg). */
  reset_counters();
  obj.i32 = 0;
  g_standalone_counter = 0;
  run_lua(L,
    "obj:set_pos(1.25, 2.5, 3.75)\n"
    "local sum, zsum, odd = 0, 0, 0\n"
    "for i = 1, 300 do\n"
    "  sum = sum + obj:get_num() + obj:add_int32(3.9)\n"
    "  if standalone_inc(1) then odd = odd + 1 end\n"
    "  zsum = zsum + zero_arg_fn()\n"
    "end\n"
    "assert(odd == 300)\n"
    "assert(zsum == 300 * 301)\n"
    "assert(sum == 300 * 7.5 + 3 * (300 * 301 / 2))\n"
  );
  assert(obj.i32 == 900);
  assert(g_standalone_counter == 600);
  assert(g_total_side_effects == 1 + 1200);
  if (jit_on) assert(g_direct_hits >= 950);

  /* 2d. SJ_DARG_BOOL (truthiness) + SJ_DARG_STRICT_BOOL. */
  reset_counters();
  run_lua(L,
    "for i = 1, 300 do\n"
    "  obj:set_bool(nil); obj:set_bool(false); obj:set_bool(true); obj:set_bool(0); obj:set_bool('')\n"
    "  obj:set_strict_bool(true); obj:set_strict_bool(false)\n"
    "end\n"
    "local ok, err = pcall(function() obj:set_strict_bool(123) end)\n"
    "assert(not ok and type(err) == 'string')\n"
  );
  assert(obj.bool_state == 0);
  assert(g_total_side_effects == 300 * 7 + 1);
  if (jit_on) assert(g_direct_hits >= 1650);

  /* 2e. SJ_DARG_STR_PTR + SJ_DARG_STR_LEN (both const & SNEW substrings!). */
  reset_counters();
  run_lua(L,
    "local base = 'xxHelloWorldyy'\n"
    "for i = 1, 300 do\n"
    "  obj:set_str('const_tag')\n"
    "  local sub = string.sub(base, 3, 7 + (i % 5))\n"
    "  obj:set_str(sub)\n"
    "end\n"
  );
  assert(g_total_side_effects == 600);
  assert(strcmp(obj.last_str, "Hello") == 0 && obj.last_str_len == 5);
  if (jit_on) assert(g_direct_hits >= 450);

  /* 2f. SJ_DARG_STR_HASH & SJ_DARG_NUM_OR_STRHASH (const str, uint32 >2^31, dynamic str fallback). */
  reset_counters();
  run_lua(L,
    "local hits = 0\n"
    "local dyn = {'PlAyEr', 'nope'}\n"
    "for i = 1, 400 do\n"
    "  if obj:has_tag_hash('PLAYER') then hits = hits + 1 end\n"
    "  if obj:has_tag_hash('missing') then hits = hits + 1000 end\n"
    "  if obj:has_tag_num_or_hash('PlAyEr') then hits = hits + 1 end\n"
    "  if obj:has_tag_num_or_hash(3735928559) then hits = hits + 1 end -- 0xdeadbeef!\n"
    "  if obj:has_tag_num_or_hash(123456) then hits = hits + 1000 end\n"
    "  -- Dynamic string must fall back cleanly to sj_jit_ccall (never crash/abort)!\n"
    "  if obj:has_tag_hash(dyn[(i % 2) + 1]) then hits = hits + 1 end\n"
    "end\n"
    "assert(hits == 400 * 3 + 200, 'got hits=' .. hits)\n"
  );
  assert(g_total_side_effects == 400 * 6);
  if (jit_on) assert(g_direct_hits >= 1500);

  lua_close(L);
  printf("  [OK] test_all_kinds\n");
}

/* --- Test 3: Value flipping mid-loop (BOOL / OPT_BOOL / OPT_NUM -> hot side trace, 0 double-exec) --- */
static void test_value_flipping(void)
{
  lua_State *L = luaL_newstate();
  MockObj obj;
  int jit_on;
  setup_mock_env(L);
  jit_on = is_jit_enabled(L);

  memset(&obj, 0, sizeof(obj));
  push_mock_ud(L, &obj, g_mock_mt_name, (void *)&g_mock_mt_name, sizeof(MockProxy));
  lua_setglobal(L, "obj");

  /* 3a. SJ_DRET_BOOL alternating true/false every iteration. */
  reset_counters();
  obj.flip_mode = 1; obj.step = 0;
  run_lua(L,
    "local tr, fa = 0, 0\n"
    "for i = 1, 1000 do\n"
    "  if obj:check_bool() then tr = tr + 1 else fa = fa + 1 end\n"
    "end\n"
    "assert(tr == 500 and fa == 500, 'tr='..tr..' fa='..fa)\n"
  );
  assert(obj.step == 1000);
  assert(g_total_side_effects == 1000);
  if (jit_on) assert(g_direct_hits >= 800);

  /* 3b. SJ_DRET_OPT_BOOL cycling 0(false), 1(true), 2(nil) starting from ALL 3 initial phases! */
  {
    int phase;
    for (phase = 0; phase < 3; phase++) {
      reset_counters();
      obj.flip_mode = 2; obj.step = phase;
      run_lua(L,
        "local nt, nf, nn = 0, 0, 0\n"
        "for i = 1, 900 do\n"
        "  local v = obj:check_opt_bool()\n"
        "  if v == true then nt = nt + 1\n"
        "  elseif v == false then nf = nf + 1\n"
        "  elseif v == nil then nn = nn + 1\n"
        "  else error('bad val') end\n"
        "end\n"
        "assert(nt == 300 and nf == 300 and nn == 300)\n"
      );
      assert(obj.step == phase + 900);
      assert(g_total_side_effects == 900);
      if (jit_on) assert(g_direct_hits >= 700);
    }
  }

  /* 3c. SJ_DRET_OPT_NUM flipping num <-> nil starting from BOTH num-first AND nil-first! */
  {
    int start_step;
    for (start_step = 0; start_step < 2; start_step++) {
      reset_counters();
      obj.flip_mode = 3; obj.step = start_step; obj.opt_num_val = 10.0;
      run_lua(L,
        "local nn, nnum, sum = 0, 0, 0\n"
        "for i = 1, 800 do\n"
        "  local v = obj:get_opt_num()\n"
        "  if v == nil then nn = nn + 1 else nnum = nnum + 1; sum = sum + v end\n"
        "end\n"
        "assert(nn == 400 and nnum == 400)\n"
        "assert(sum > 0)\n"
      );
      assert(obj.step == start_step + 800);
      assert(g_total_side_effects == 800);
      if (jit_on) assert(g_direct_hits >= 600);
    }
  }

  lua_close(L);
  printf("  [OK] test_value_flipping\n");
}

/* --- Test 4: Adversarial guards, NULL this, wrong MT/tag/len, fallible -1 deopt --- */
static void test_guards_and_deopt(void)
{
  lua_State *L = luaL_newstate();
  MockObj obj;
  MockProxy *good_p;
  int jit_on;
  setup_mock_env(L);
  jit_on = is_jit_enabled(L);

  memset(&obj, 0, sizeof(obj));
  obj.x = 5.0; obj.y = 6.0; obj.z = 7.0;
  obj.opt_num_valid = 1; obj.opt_num_val = 99.0;
  obj.bool_state = 1;

  good_p = push_mock_ud(L, &obj, g_mock_mt_name, (void *)&g_mock_mt_name, sizeof(MockProxy));
  lua_setglobal(L, "good_ud");
  push_mock_ud(L, &obj, g_wrong_mt_name, (void *)&g_mock_mt_name, sizeof(MockProxy));
  lua_setglobal(L, "wrong_mt_ud");
  push_mock_ud(L, &obj, g_mock_mt_name, (void *)&g_wrong_tag_var, sizeof(MockProxy));
  lua_setglobal(L, "wrong_tag_ud");
  push_mock_ud(L, &obj, g_mock_mt_name, (void *)&g_mock_mt_name, 8); /* undersized! */
  lua_setglobal(L, "small_ud");

  g_mut_proxy = good_p;
  g_mut_obj = &obj;
  lua_pushcfunction(L, l_null_this);    lua_setglobal(L, "null_this");
  lua_pushcfunction(L, l_restore_this); lua_setglobal(L, "restore_this");
  lua_pushcfunction(L, l_trigger_bail); lua_setglobal(L, "trigger_bail");

  /* 4a. Mid-loop NULL this, wrong MT, wrong tag, undersized ud -> clean pre-call deopt! */
  reset_counters();
  run_lua(L,
    "local objs = {}\n"
    "for i = 1, 400 do objs[i] = good_ud end\n"
    "objs[250] = wrong_mt_ud\n"
    "objs[260] = wrong_tag_ud\n"
    "objs[270] = small_ud\n"
    "local bad_cnt, ok_cnt = 0, 0\n"
    "for i = 1, 400 do\n"
    "  if i == 280 then null_this() end\n"
    "  if i == 285 then restore_this() end\n"
    "  local x, y, z = objs[i]:get_pos()\n"
    "  if x == -999 and y == -998 and z == -997 then bad_cnt = bad_cnt + 1\n"
    "  elseif x == 5 and y == 6 and z == 7 then ok_cnt = ok_cnt + 1\n"
    "  else error('corrupted pos: '..tostring(x)) end\n"
    "end\n"
    "assert(bad_cnt == 8 and ok_cnt == 392, 'bad='..bad_cnt..' ok='..ok_cnt)\n"
  );
  assert(g_total_side_effects == 400);
  if (jit_on) assert(g_direct_hits >= 250);

  /* 4b. Fallible wrapper returning -1 (explicit bail AND NaN in set_pos) -> ZERO double-exec! */
  reset_counters();
  obj.i32 = 0;
  run_lua(L,
    "local nan = 0/0\n"
    "for i = 1, 300 do\n"
    "  if i == 200 then trigger_bail(1) end\n"
    "  local x, y, z = good_ud:get_pos()\n"
    "  assert(x == 5 and y == 6 and z == 7)\n"
    "  if i == 210 then\n"
    "    good_ud:set_pos(nan, 6, 7)\n"
    "  else\n"
    "    good_ud:set_pos(5, 6, 7)\n"
    "  end\n"
    "end\n"
  );
  assert(obj.i32 == -777); /* NaN deopted cleanly to Lua fallback! */
  assert(g_total_side_effects == 600); /* EXACT: zero double-execution on both bail & NaN! */
  if (jit_on) assert(g_direct_hits >= 450);

  /* 4c. Wrong nargs, nwant > 3, and MULTRES fall back cleanly to sj_jit_ccall! */
  reset_counters();
  run_lua(L,
    "for i = 1, 200 do\n"
    "  local a, b, c, d = good_ud:get_pos() -- nwant == 4 (>3)\n"
    "  assert(a == 5 and b == 6 and c == 7 and d == nil)\n"
    "  local t = { good_ud:get_pos() } -- MULTRES\n"
    "  assert(t[1] == 5 and t[2] == 6 and t[3] == 7)\n"
    "  local x, y, z = good_ud:get_pos(123) -- extra arg\n"
    "  assert(x == 5 and y == 6 and z == 7)\n"
    "end\n"
  );
  assert(g_total_side_effects == 600);
  assert(g_direct_hits == 0); /* None of these should take the direct path. */

  /* 4c2. Repeated fallible -1 deopts must compile a BC_FUNCC side trace via
  ** sj_jit_ccall (zero double-exec, zero infinite warming stall). */
  reset_counters();
  run_lua(L,
    "for i = 1, 300 do\n"
    "  if i == 101 then trigger_bail(200) end\n"
    "  local x, y, z = good_ud:get_pos()\n"
    "  assert(x == 5 and y == 6 and z == 7)\n"
    "end\n"
  );
  assert(g_total_side_effects == 300);
  if (jit_on) {
    assert(g_lua_hits >= 200);
    assert(g_direct_hits >= 30 && g_direct_hits <= 100);
    assert(g_direct_hits + g_lua_hits == 300);
  }

  /* Warm the same call site that will observe the replacement. */
  run_lua(L,
    "function read_positions() local n=0; for i=1,500 do "
    "local x=good_ud:get_pos(); if x==5 then n=n+1 end end return n end "
    "assert(read_positions()==500)");
  lua_newtable(L);
  lua_setfield(L, LUA_REGISTRYINDEX, g_mock_mt_name);
  reset_counters();
  run_lua(L, "assert(read_positions()==0)");
  assert(g_direct_hits == 0 && g_lua_hits == 500);

  /* Also test a fresh call site recorded after replacement. */
  lua_newtable(L);
  lua_setfield(L, LUA_REGISTRYINDEX, g_mock_mt_name);
  reset_counters();
  run_lua(L,
    "for i = 1, 200 do\n"
    "  local x, y, z = good_ud:get_pos()\n"
    "  assert(x == -999 and y == -998 and z == -997)\n"
    "end\n"
  );
  assert(g_total_side_effects == 200);
  assert(g_direct_hits == 0); /* Stale MT MUST NOT hit direct path after registry change! */

  lua_close(L);
  printf("  [OK] test_guards_and_deopt\n");
}

/* --- Test 5: CCI_NOFPRCLOBBER 16-XMM live accumulator stress test --- */
static void test_nofprclobber_16xmm(void)
{
  lua_State *L = luaL_newstate();
  MockObj obj;
  int jit_on;
  setup_mock_env(L);
  jit_on = is_jit_enabled(L);

  memset(&obj, 0, sizeof(obj));
  obj.tags[0] = test_sdbm_hash("hot_tag", 7);
  obj.ntags = 1;
  push_mock_ud(L, &obj, g_mock_mt_name, (void *)&g_mock_mt_name, sizeof(MockProxy));
  lua_setglobal(L, "obj");

  reset_counters();
  run_lua(L,
    "local a1,a2,a3,a4 = 1.1, 2.2, 3.3, 4.4\n"
    "local a5,a6,a7,a8 = 5.5, 6.6, 7.7, 8.8\n"
    "local a9,a10,a11,a12 = 9.9, 10.1, 11.2, 12.3\n"
    "local a13,a14,a15,a16 = 13.4, 14.5, 15.6, 16.7\n"
    "local hits = 0\n"
    "for i = 1, 2000 do\n"
    "  if obj:nofpr_check('hot_tag') then hits = hits + 1 end\n"
    "  a1=a1+0.125; a2=a2+0.25; a3=a3+0.375; a4=a4+0.5\n"
    "  a5=a5+0.625; a6=a6+0.75; a7=a7+0.875; a8=a8+1.0\n"
    "  a9=a9+1.125; a10=a10+1.25; a11=a11+1.375; a12=a12+1.5\n"
    "  a13=a13+1.625; a14=a14+1.75; a15=a15+1.875; a16=a16+2.0\n"
    "end\n"
    "assert(hits == 2000)\n"
    "assert(a1 == 1.1 + 2000*0.125 and a2 == 2.2 + 2000*0.25)\n"
    "assert(a3 == 3.3 + 2000*0.375 and a4 == 4.4 + 2000*0.5)\n"
    "assert(a5 == 5.5 + 2000*0.625 and a6 == 6.6 + 2000*0.75)\n"
    "assert(a7 == 7.7 + 2000*0.875 and a8 == 8.8 + 2000*1.0)\n"
    "assert(a9 == 9.9 + 2000*1.125 and a10 == 10.1 + 2000*1.25)\n"
    "assert(a11 == 11.2 + 2000*1.375 and a12 == 12.3 + 2000*1.5)\n"
    "assert(a13 == 13.4 + 2000*1.625 and a14 == 14.5 + 2000*1.75)\n"
    "assert(a15 == 15.6 + 2000*1.875 and a16 == 16.7 + 2000*2.0)\n"
  );
  if (jit_on) assert(g_direct_hits >= 1800);

  lua_close(L);
  printf("  [OK] test_nofprclobber_16xmm\n");
}

/* --- Test 6: SINK safety across void IR_CALLXS + side-exit unsinking --- */
static void test_sink_safety(void)
{
  lua_State *L = luaL_newstate();
  MockObj obj;
  int jit_on;
  setup_mock_env(L);
  jit_on = is_jit_enabled(L);

  memset(&obj, 0, sizeof(obj));
  push_mock_ud(L, &obj, g_mock_mt_name, (void *)&g_mock_mt_name, sizeof(MockProxy));
  lua_setglobal(L, "obj");

  reset_counters();
  run_lua(L,
    "local escaped = nil\n"
    "local acc = 0\n"
    "for i = 1, 500 do\n"
    "  local tmp = { a = i, b = i * 2, c = i * 3 }\n"
    "  obj:set_pos(tmp.a, tmp.b, tmp.c)\n"
    "  if i == 450 then\n"
    "    escaped = tmp -- forces unsinking of tmp on side exit!\n"
    "  end\n"
    "  acc = acc + tmp.a + tmp.b\n"
    "end\n"
    "assert(escaped ~= nil and escaped.a == 450 and escaped.b == 900 and escaped.c == 1350)\n"
    "assert(acc == 3 * (500 * 501 / 2))\n"
  );
  assert(obj.x == 500.0 && obj.y == 1000.0 && obj.z == 1500.0);
  assert(g_total_side_effects == 500);
  if (jit_on) assert(g_direct_hits >= 350);

  lua_close(L);
  printf("  [OK] test_sink_safety\n");
}

/* --- Test 7: Direct Intrinsic vs sj_jit_ccall Benchmark --- */
static void test_benchmark(void)
{
  lua_State *L = luaL_newstate();
  MockObj obj;
  int jit_on;
  setup_mock_env(L);
  jit_on = is_jit_enabled(L);
  if (!jit_on) {
    lua_close(L);
    printf("  [SKIP] test_benchmark (interpreter-only build)\n");
    return;
  }

  memset(&obj, 0, sizeof(obj));
  obj.x = 12.5; obj.y = 0.0; obj.z = -34.25;
  obj.tags[0] = test_sdbm_hash("player", 6);
  obj.tags[1] = test_sdbm_hash("character", 9);
  obj.ntags = 2;
  push_mock_ud(L, &obj, g_mock_mt_name, (void *)&g_mock_mt_name, sizeof(MockProxy));
  lua_setglobal(L, "obj");

  /* Warmup + measure get_pos (NUM3) */
  {
    const char *bench_ccall =
      "local s = 0\n"
      "for i = 1, 2000000 do\n"
      "  local x, y, z = obj:unreg_get_pos()\n"
      "  s = s + x + y + z\n"
      "end\n"
      "assert(s == 2000000 * (12.5 - 34.25))\n";
    const char *bench_direct =
      "local s = 0\n"
      "for i = 1, 2000000 do\n"
      "  local x, y, z = obj:get_pos()\n"
      "  s = s + x + y + z\n"
      "end\n"
      "assert(s == 2000000 * (12.5 - 34.25))\n";
    double t0, t1, dt_ccall, dt_direct;

    t0 = now_sec();
    run_lua(L, bench_ccall);
    t1 = now_sec();
    dt_ccall = t1 - t0;

    reset_counters();
    t0 = now_sec();
    run_lua(L, bench_direct);
    t1 = now_sec();
    dt_direct = t1 - t0;
    assert(g_direct_hits >= 1900000);
    printf("  [BENCH] get_pos (NUM3, 2M): sj_jit_ccall=%.2f ns/op, direct=%.2f ns/op (%.2fx speedup)\n",
           dt_ccall * 500.0, dt_direct * 500.0, dt_ccall / dt_direct);
  }

  /* Warmup + measure has_tag (BOOL + NOFPR + const STR_HASH) */
  {
    const char *bench_ccall =
      "local h = 0\n"
      "for i = 1, 2000000 do\n"
      "  if obj:unreg_has_tag('player') then h = h + 1 end\n"
      "end\n"
      "assert(h == 2000000)\n";
    const char *bench_direct =
      "local h = 0\n"
      "for i = 1, 2000000 do\n"
      "  if obj:has_tag_hash('player') then h = h + 1 end\n"
      "end\n"
      "assert(h == 2000000)\n";
    double t0, t1, dt_ccall, dt_direct;

    t0 = now_sec();
    run_lua(L, bench_ccall);
    t1 = now_sec();
    dt_ccall = t1 - t0;

    reset_counters();
    t0 = now_sec();
    run_lua(L, bench_direct);
    t1 = now_sec();
    dt_direct = t1 - t0;
    assert(g_direct_hits >= 1900000);
    printf("  [BENCH] has_tag (BOOL+STR_HASH, 2M): sj_jit_ccall=%.2f ns/op, direct=%.2f ns/op (%.2fx speedup)\n",
           dt_ccall * 500.0, dt_direct * 500.0, dt_ccall / dt_direct);
  }

  lua_close(L);
}

/* --- Test 8: Tier-1.5 Pure-x64 Per-Site Direct-Bridge IC (SJMjitCallIC) --- */
static void test_mjit_direct_ic(void)
{
  lua_State *L = luaL_newstate();
  MockObj obj;
  setup_mock_env(L);

  memset(&obj, 0, sizeof(obj));
  obj.x = 3.5; obj.y = -2.0; obj.z = 10.25;
  obj.bool_state = 1;
  obj.tags[0] = test_sdbm_hash("player", 6);
  obj.tags[1] = test_sdbm_hash("hero", 4);
  obj.tags[2] = 0xdeadbeefu;
  obj.tags[3] = 0x80000001u;
  obj.tags[4] = 0xffffffffu;
  obj.ntags = 5;
  push_mock_ud(L, &obj, g_mock_mt_name, (void *)&g_mock_mt_name, sizeof(MockProxy));
  lua_setglobal(L, "obj");

  /* Check whether Tier-1 Method JIT is active in this process. */
  const char *mjit_env = getenv("STARVEJIT_MJIT");
  int mjit_on = (mjit_env != NULL && mjit_env[0] == '1');

  /* Use a BC_FNEW closure inside each test function so it stays in Tier-1.5
  ** (never promoted to Tier-2), guaranteeing STUB_CALL_IC executes pure-x64 Direct-Bridge IC! */
  reset_counters();
  run_lua(L,
    "local function mjit_exercise(o, i)\n"
    "  local tag_f = function() return i end\n"  /* forces Tier-1.5! */
    "  o:set_pos(i + 0.5, i * 2, -i)\n"
    "  local x, y, z = o:get_pos()\n"
    "  assert(x == i + 0.5 and y == i * 2 and z == -i)\n"
    "  local sum = o:get_num()\n"
    "  assert(sum == (i + 0.5) + (i * 2) + (-i))\n"
    "  o:set_bool((i % 2) == 1)\n"
    "  assert(o:check_bool() == ((i % 2) == 1))\n"
    "  assert(o:check_opt_bool() == ((i % 2) == 1))\n"
    "  o:set_str('hello_' .. tostring(i))\n"
    "  assert(o:has_tag_hash('player') == true)\n"
    "  assert(o:has_tag_hash('missing') == false)\n"
    "  return tag_f()\n"
    "end\n"
    "for i = 1, 200 do\n"
    "  assert(mjit_exercise(obj, i) == i)\n"
    "end\n"
  );
  if (mjit_on)
    assert(g_direct_hits >= 180 * 7);
  else
    assert(g_lua_hits + g_direct_hits >= 200 * 7);

  /* Test rc < 0 bail-to-C-func fallback from pure-x64 Direct-Bridge IC! */
  obj.bail_on_next = 1;
  obj.bool_state = 1;
  reset_counters();
  run_lua(L,
    "local function mjit_bail(o)\n"
    "  local f = function() return 1 end\n"
    "  return o:check_bool(), f()\n"
    "end\n"
    "for i = 1, 40 do\n"
    "  local b, k = mjit_bail(obj)\n"
    "  assert(b == true and k == 1)\n"
    "end\n"
  );
  assert(g_lua_hits >= 1);
  if (mjit_on)
    assert(g_direct_hits >= 25);

  /* VM P1-1: Verify high-bit uint32_t hashes (>= 0x80000000, e.g. 0xdeadbeef)
  ** pass cleanly through BOTH mjit_try_direct_call AND STUB_CALL_IC
  ** (CIC_ARG_NUM_OR_STRHASH_1) without 32-bit cvttsd2si 0x80000000 saturation! */
  reset_counters();
  obj.last_hash = 0;
  run_lua(L,
    "local function mjit_highbit_hash(o, i)\n"
    "  local keep_t1 = function() return i end\n"
    "  assert(o:has_tag_num_or_hash(0xdeadbeef) == true)\n"
    "  assert(o:has_tag_num_or_hash(0x80000001) == true)\n"
    "  assert(o:has_tag_num_or_hash(0xffffffff) == true)\n"
    "  assert(o:has_tag_num_or_hash(0xdeadbeee) == false)\n"
    "  assert(o:has_tag_num_or_hash('player') == true)\n"
    "  return keep_t1()\n"
    "end\n"
    "for i = 1, 200 do\n"
    "  assert(mjit_highbit_hash(obj, i) == i)\n"
    "end\n"
    "assert(obj:has_tag_num_or_hash(0xdeadbeef) == true)\n"
  );
  assert(obj.last_hash == 0xdeadbeefu);
  if (mjit_on)
    assert(g_direct_hits >= 180 * 5);
  else
    assert(g_lua_hits + g_direct_hits >= 200 * 5);

  /* VM R2 P2-2: Cold (1st-call, un-warmed IC) mjit_try_direct_call with
  ** out-of-range doubles (2^63, +inf, -inf, NaN) on BOTH SJ_DARG_INT32 and
  ** SJ_DARG_NUM_OR_STRHASH must execute cleanly with zero UBSan float-cast traps. */
  obj.i32 = 100;
  run_lua(L,
    "local vals = { 9223372036854775808.0, math.huge, -math.huge, 0/0 }\n"
    "for k = 1, #vals do\n"
    "  local v = vals[k]\n"
    "  -- Fresh closure per value so every site warms into Tier-1 then hits\n"
    "  -- cold mjit_try_direct_call with v on the very first Tier-1 call!\n"
    "  local fn = assert(loadstring(\n"
    "    'return function(o, val, dummy) '\n"
    "    ..'local keep = function() return dummy end '\n"
    "    ..'if dummy then return o:add_int32(val), o:has_tag_num_or_hash(val), keep() end '\n"
    "    ..'return keep() end'))()\n"
    "  for w = 1, 10 do assert(fn(obj, 0, false) == false) end\n"
    "  local r_i32, r_tag, r_k = fn(obj, v, true)\n"
    "  assert(type(r_i32) == 'number' and type(r_tag) == 'boolean' and r_k == true)\n"
    "  -- Second call exercises warmed STUB_CALL_IC with the same extreme value.\n"
    "  local r_i32_2, r_tag_2, r_k2 = fn(obj, v, true)\n"
    "  assert(type(r_i32_2) == 'number' and type(r_tag_2) == 'boolean' and r_k2 == true)\n"
    "end\n"
  );

  /* Measure pure Tier-1.5 Direct-Bridge IC speed (get_pos + has_tag_hash inside Tier-1.5) */
  if (is_jit_enabled(L)) {
    double t0 = now_sec(), t1;
    reset_counters();
    run_lua(L,
      "local function mjit_bench_pos(o)\n"
      "  local f = function() return 0 end\n"
      "  local x, y, z = o:get_pos()\n"
      "  return x + y + z + (f and 0 or 1)\n"
      "end\n"
      "local s = 0\n"
      "for i = 1, 200000 do\n"
      "  s = s + mjit_bench_pos(obj)\n"
      "end\n"
      "assert(s ~= 0)\n"
    );
    t1 = now_sec();
    printf("  [BENCH] Tier-1.5 Direct-Bridge IC get_pos (200k): %.2f ns/call (direct_hits=%llu)\n",
           (t1 - t0) * 5000.0, (unsigned long long)g_direct_hits);
  }

  lua_close(L);
  printf("  [OK] test_mjit_direct_ic\n");
}

/* Exercise the method compiler without inlining the callee into a loop
** trace. A failed check must re-enter CALLT, never repeat a field lookup. */
static void test_mjit_tail_predicate(void)
{
  lua_State *L = luaL_newstate();
  MockObj obj = {0};
  MockProxy *ud;
  const char *env = getenv("STARVEJIT_MJIT");
  setup_mock_env(L);
  register_mock_intrinsics(L, 1);
  ud = push_mock_ud(L, &obj, g_mock_mt_name, (void *)&g_mock_mt_name, sizeof(MockProxy));
  lua_setglobal(L, "ud");
  obj.bool_state = 1;
  reset_counters();
  run_lua(L,
    "seen = 0\n"
    "holder = setmetatable({}, {__index=function(_, k)\n"
    "  assert(k == 'entity') seen = seen+1 return ud\n"
    "end})\n"
    "function predicate(self) return self.entity:check_bool() end\n"
    "local function drive(n)\n"
    "  for i=1,n do assert(predicate(holder)==true) end\n"
    "end\n"
    "starvejit.off(drive)\n"
    "drive(40) assert(seen==40)\n");
  assert(g_total_side_effects == 40);
  if (env && !strcmp(env, "1") && !getenv("STARVEJIT_MJIT_HOTFUNC") &&
      !getenv("STARVEJIT_MJIT_T2_HOTFUNC") && is_jit_enabled(L))
    assert(g_direct_hits > 20);
  obj.bool_state = 0;
  obj.bail_on_next = 1;
  reset_counters();
  run_lua(L,
    "assert(predicate(holder)==false and seen==41)\n"
    "local m=getmetatable(ud).__index local old=m.check_bool\n"
    "m.check_bool=function(o) assert(o==ud) return 4,nil,6 end\n"
    "local a,b,c=predicate(holder) assert(a==4 and b==nil and c==6 and seen==42)\n"
    "m.check_bool=old assert(predicate(holder)==false and seen==43)\n"
    "local r=debug.getregistry() local keep=r.MockObjMT\n"
    "r.MockObjMT={} assert(predicate(holder)==nil and seen==44) r.MockObjMT=keep\n");
  assert(g_total_side_effects == 3 && g_lua_hits >= 2);
  ud->self = NULL;
  run_lua(L, "assert(predicate(holder)==nil and seen==45)");
  ud->self = &obj;
  run_lua(L, "assert(predicate(holder)==false and seen==46)");
  /* Promote the same predicate into a trace, alternate its result from
  ** outside, then replace the binding. Test both exit counts and values. */
  run_lua(L, "holder = {entity=ud}; function query(t) return t.entity:check_bool() end\n"
             "function repeated(n, expected)\n"
             "  local t=holder\n"
             "  for i=1,n do assert(query(t)==expected) end\n"
             "end\n"
             "starvejit.opt.start('hotloop=12', 'hotexit=5')\n"
             "repeated(2000,false)");
  reset_counters();
  run_lua(L, "repeated(4096,false)");
  assert(g_total_side_effects == 4096);
  if (is_jit_enabled(L))
    assert(g_direct_hits > 3500);
  reset_counters();
  obj.bool_state = 1;
  run_lua(L, "repeated(2048,true)");
  obj.bail_on_next = 1;
  run_lua(L, "repeated(2048,true)");
  assert(g_total_side_effects == 4096 && g_lua_hits >= 1);
  run_lua(L,
    "local m=getmetatable(ud).__index local old=m.check_bool\n"
    "m.check_bool=function(o) return 9, nil, 7 end\n"
    "local a,b,c=query(holder) assert(a==9 and b==nil and c==7)\n"
    "repeated(256,9) m.check_bool=old repeated(256,true)\n"
    "local r=debug.getregistry() local keep=r.MockObjMT\n"
    "r.MockObjMT={} repeated(256,nil) r.MockObjMT=keep repeated(256,true)\n");
  lua_close(L);
  printf("  [OK] test_mjit_tail_predicate\n");
}

int main(void)
{
  printf("=== Round 3B Direct-to-Native C++ Intrinsic Bridge Stress Suite ===\n");
  test_registration_validation();
  test_all_kinds();
  test_value_flipping();
  test_guards_and_deopt();
  test_nofprclobber_16xmm();
  test_sink_safety();
  test_benchmark();
  test_mjit_direct_ic();
  test_mjit_tail_predicate();
  printf("R3_DIRECT_BRIDGE_C_OK\n");
  return 0;
}
