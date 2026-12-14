/*
** Round 35 (SJShape Parity) unit tests for Linux server C++ engine opts.
** Compiled by `make test-dst-opt` with -DSTARVEJIT=1 -DSTARVEJIT_OPT_UNIT_TEST=1
** and linked against sj_dst_opt_linux.c + libstarvejit.a.
*/

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "lua.h"
#include "lauxlib.h"
#include "lualib.h"
#include "luajit.h"
#include "lj_obj.h"
#include "sj_dst_opt_linux.h"

/* Unit-test shims exported by sj_dst_opt_linux.c under STARVEJIT_OPT_UNIT_TEST */
cTValue *sj_opt_ut_tab_getstr_fast(const GCtab *t, const GCstr *key);
int      sj_opt_ut_tab_is_empty_fast(const GCtab *t);
int      sj_opt_ut_pf_parse_flags_tab(const GCtab *ot, uint8_t flags[6]);

static int g_fail = 0;

#define CHECK(cond, msg) do { \
  if (!(cond)) { \
    fprintf(stderr, "FAIL [%s:%d]: %s\n", __FILE__, __LINE__, (msg)); \
    g_fail++; \
  } \
} while (0)

static void test_sjshape_linux_table_helpers(void)
{
  lua_State *L;
  setenv("STARVEJIT_TNEW_PRESIZE", "1", 1);
  setenv("STARVEJIT_SHAPE", "1", 1);
  setenv("STARVEJIT_NO_SHAPE", "0", 1);
  L = luaL_newstate();
  unsetenv("STARVEJIT_TNEW_PRESIZE");
  unsetenv("STARVEJIT_SHAPE");
  unsetenv("STARVEJIT_NO_SHAPE");
  CHECK(L != NULL, "luaL_newstate succeeded");
  luaL_openlibs(L);

  CHECK(luaL_dostring(L,
    "local function mk_comp(has_wake)\n"
    "  local t = {}; t.a = 1; t.b = 2\n"
    "  if has_wake then t.OnPhysicsWake = function() end end\n"
    "  return t\n"
    "end\n"
    "local function mk_pf(iw, ao, ic)\n"
    "  local t = {}; t.ignorewalls = iw; t.allowocean = ao; t.ignorecreep = ic\n"
    "  return t\n"
    "end\n"
    "local function mk_pf_bad()\n"
    "  local t = {}; t.ignorewalls = 42; return t\n"
    "end\n"
    "for i = 1, 16 do\n"
    "  mk_comp(false); mk_comp(true)\n"
    "  mk_pf(true, true, false); mk_pf_bad()\n"
    "end\n"
    "SH_NONEMPTY = mk_comp(true)\n"
    "SH_CLEARED  = mk_comp(false)\n"
    "SH_CLEARED.a = nil; SH_CLEARED.b = nil\n"
    "SH_PF_OK    = mk_pf(true, true, false)\n"
    "SH_PF_DEL   = mk_pf(true, true, true); SH_PF_DEL.allowocean = nil\n"
    "SH_PF_BAD   = mk_pf_bad()\n"
    "UNSHAPED_EMPTY = {}\n"
    "UNSHAPED_HASH  = { [1] = 'arr_forces_unshape', ignorewalls = true }\n"
    "UNSHAPED_HASH[1] = nil\n"
    "UNSHAPED_PF    = {}; for i = 1, 1 do UNSHAPED_PF[1] = nil end\n") == 0,
    "created real SJShape and unshaped test tables");

#if defined(STARVEJIT) && LJ_GC64
  {
    const GCtab *t_ne, *t_cl, *t_pf, *t_pf_del, *t_pf_bad, *t_ue, *t_uh;
    const GCstr *k_a, *k_wake, *k_miss, *k_iw;
    cTValue *v;
    uint8_t flags[6];

    lua_getglobal(L, "SH_NONEMPTY"); t_ne = tabV(L->top - 1);
    lua_getglobal(L, "SH_CLEARED");  t_cl = tabV(L->top - 1);
    lua_getglobal(L, "SH_PF_OK");    t_pf = tabV(L->top - 1);
    lua_getglobal(L, "SH_PF_DEL");   t_pf_del = tabV(L->top - 1);
    lua_getglobal(L, "SH_PF_BAD");   t_pf_bad = tabV(L->top - 1);
    lua_getglobal(L, "UNSHAPED_EMPTY"); t_ue = tabV(L->top - 1);
    lua_getglobal(L, "UNSHAPED_HASH");  t_uh = tabV(L->top - 1);

    /* Confirm tables really are SJShape-backed! */
    CHECK(sj_tab_is_shaped(t_ne) != 0, "SH_NONEMPTY is genuinely SJShape");
    CHECK(sj_tab_is_shaped(t_cl) != 0, "SH_CLEARED is genuinely SJShape");
    CHECK(sj_tab_is_shaped(t_pf) != 0, "SH_PF_OK is genuinely SJShape");
    CHECK(sj_tab_is_shaped(t_pf_del) != 0, "SH_PF_DEL is genuinely SJShape");
    CHECK(sj_tab_is_shaped(t_pf_bad) != 0, "SH_PF_BAD is genuinely SJShape");
    CHECK(sj_tab_is_shaped(t_uh) == 0, "UNSHAPED_HASH is genuinely unshaped");

    lua_pushliteral(L, "a");             k_a    = strV(L->top - 1);
    lua_pushliteral(L, "OnPhysicsWake"); k_wake = strV(L->top - 1);
    lua_pushliteral(L, "does_not_exist");k_miss = strV(L->top - 1);
    lua_pushliteral(L, "ignorewalls");   k_iw   = strV(L->top - 1);

    /* 1. sj_lj_tab_getstr_fast on shaped & unshaped tables */
    v = sj_opt_ut_tab_getstr_fast(t_ne, k_a);
    CHECK(v != NULL && tvisnum(v) && numV(v) == 1.0,
          "getstr_fast finds numeric field on shaped table");
    v = sj_opt_ut_tab_getstr_fast(t_ne, k_wake);
    CHECK(v != NULL && tvisfunc(v),
          "getstr_fast finds OnPhysicsWake function on shaped component table");
    v = sj_opt_ut_tab_getstr_fast(t_ne, k_miss);
    CHECK(v == NULL, "getstr_fast returns NULL for absent key on shaped table");
    v = sj_opt_ut_tab_getstr_fast(t_cl, k_a);
    CHECK(v != NULL && tvisnil(v), "getstr_fast sees nil-deleted slot on shaped table");
    v = sj_opt_ut_tab_getstr_fast(t_uh, k_iw);
    CHECK(v != NULL && tvistrue(v), "getstr_fast still works on unshaped hash table");

    /* 2. sj_lj_tab_is_empty_fast on shaped & unshaped tables */
    CHECK(sj_opt_ut_tab_is_empty_fast(t_ne) == 0,
          "is_empty_fast returns 0 for non-empty shaped table");
    CHECK(sj_opt_ut_tab_is_empty_fast(t_cl) == 1,
          "is_empty_fast returns 1 for all-nil cleared shaped table");
    CHECK(sj_opt_ut_tab_is_empty_fast(t_ue) == 1,
          "is_empty_fast returns 1 for unshaped empty table");
    CHECK(sj_opt_ut_tab_is_empty_fast(t_uh) == 0,
          "is_empty_fast returns 0 for non-empty unshaped hash table");

    /* 3. Pathfinder:IsClear flags table parser on shaped tables */
    memset(flags, 0, sizeof(flags));
    CHECK(sj_opt_ut_pf_parse_flags_tab(t_pf, flags) == 1,
          "pf_parse_flags_tab accepts shaped flags table");
    CHECK(flags[0] == 0u && flags[1] == 1u && flags[2] == 1u &&
          flags[3] == 0u && flags[4] == 0u && flags[5] == 0u,
          "pf_parse_flags_tab extracts ignorewalls=1, allowocean=1, ignorecreep=0");

    memset(flags, 0, sizeof(flags));
    CHECK(sj_opt_ut_pf_parse_flags_tab(t_pf_del, flags) == 1,
          "pf_parse_flags_tab handles nil-deleted slot on shaped table");
    CHECK(flags[0] == 1u && flags[1] == 1u && flags[2] == 0u,
          "nil-deleted allowocean stays 0 while ignorecreep=1, ignorewalls=1");

    memset(flags, 0, sizeof(flags));
    CHECK(sj_opt_ut_pf_parse_flags_tab(t_pf_bad, flags) == 0,
          "pf_parse_flags_tab rejects non-bool shaped flag (falls back to stock)");

    lua_pop(L, 11);
  }
#endif

  lua_close(L);
}

int main(void)
{
  test_sjshape_linux_table_helpers();
  if (g_fail) {
    fprintf(stderr, "FAILED: %d assertion(s)\n", g_fail);
    return 1;
  }
  printf("[PASS] test_dst_opt_linux_r35 (SJShape table helpers & PF flags)\n");
  return 0;
}
