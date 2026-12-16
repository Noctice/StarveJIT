/*
** Regression test for STARVEJIT-31 VM Defense-in-Depth & luaSJ_in_jit:
**   1. luaSJ_in_jit(L) contract (0 outside JIT, 1 in IR_CALLXS direct leaf,
**      0 inside re-entrant lua_pcall, restored to 1 on return to leaf).
**   2. debug.setupvalue + starvejit_gc_step_budget inside SJ_DRET_VOID
**      Direct-Bridge lua_pcall (defers flush safely while outer trace is on
**      C stack, clears stale sj_active_ccall_fn, flushes after trace exit).
**   3. collectgarbage("collect") inside SJ_DRET_VOID Direct-Bridge lua_pcall
**      with dead IR_KGC pinned only by the active outer trace (zero eviction).
**   4. Deferred flush on LJ_TRLINK_RETURN / vm_exit_interp (trace returning
**      directly to interpreter without going through lj_trace_exit).
**   5. Unwind safety for sj_ccall_depth across lua_pcall / lua_cpcall /
**      lua_resume / lua_call errors (depth must never leak > 0).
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

#ifndef STARVEJIT_HAS_DIRECT_CFUNC
#error "STARVEJIT_HAS_DIRECT_CFUNC must be defined in luajit.h"
#endif

#ifndef STARVEJIT_HAS_IN_JIT
#error "STARVEJIT_HAS_IN_JIT must be defined in luajit.h"
#endif

#ifndef STARVEJIT_HAS_DIRECT_REENTRY_CB
#error "STARVEJIT_HAS_DIRECT_REENTRY_CB must be defined in luajit.h"
#endif

/* Global harness state for Direct-Bridge callbacks */
static lua_State *g_L = NULL;
static int g_mode = 0;
static int g_trigger_at = -1;
static int g_direct_hits = 0;
static int g_reentry_fired = 0;
static int g_in_jit_before_pcall = -1;
static int g_in_jit_inside_pcall = -1;
static int g_in_jit_after_pcall = -1;
static uint32_t g_live_traces_inside_cb = 0;
static uint64_t g_flushes_inside_cb = 0;
static int g_reg_ref_6s = LUA_NOREF;
static int g_err_hits_6s = 0;
static int g_cb_hits_6s = 0;
static lua_State *g_cb_L_6s = NULL;
static void *g_cb_ra_6s = NULL;

static void on_direct_reentry_cb_6s(lua_State *L, void *retaddr)
{
  g_cb_hits_6s++;
  g_cb_L_6s = L;
  g_cb_ra_6s = retaddr;
}

static int l_errhandler_6s(lua_State *L)
{
  const char *msg = lua_tostring(L, 1);
  g_err_hits_6s++;
  lua_pushfstring(L, "HANDLED_6S:%s", msg ? msg : "(nil)");
  return 1;
}

static int l_grow_chain_r2(lua_State *L)
{
  int rem = (int)lua_tointeger(L, 1);
  assert(lua_checkstack(L, 6000));
  for (int k = 0; k < 5000; k++)
    lua_pushnil(L);
  if (rem > 1) {
    lua_pushcfunction(L, l_grow_chain_r2);
    lua_pushinteger(L, rem - 1);
    lua_call(L, 1, 0);
  }
  return 0;
}

static void reset_state(lua_State *L, int mode, int trigger_at)
{
  g_L = L;
  g_mode = mode;
  g_trigger_at = trigger_at;
  g_direct_hits = 0;
  g_reentry_fired = 0;
  g_in_jit_before_pcall = -1;
  g_in_jit_inside_pcall = -1;
  g_in_jit_after_pcall = -1;
  g_live_traces_inside_cb = 0;
  g_flushes_inside_cb = 0;
  g_reg_ref_6s = LUA_NOREF;
  g_err_hits_6s = 0;
  g_cb_hits_6s = 0;
  g_cb_L_6s = NULL;
  g_cb_ra_6s = NULL;
}

/* Non-direct C function run beforehand to populate g->sj_active_ccall_fn. */
static int l_normal_ccall(lua_State *L)
{
  lua_Number x = luaL_checknumber(L, 1);
  lua_pushnumber(L, x + 1.0);
  return 1;
}

/* Lua-callable probe for luaSJ_in_jit + runtime snapshot + gc_step_budget. */
static int l_probe_inside_cb(lua_State *L)
{
  SJRuntimeSnapshot snap;
  g_in_jit_inside_pcall = luaSJ_in_jit(L);
  memset(&snap, 0, sizeof(snap));
  assert(starvejit_get_runtime_snapshot(L, &snap) == 1);
  g_live_traces_inside_cb = snap.live_traces;
  g_flushes_inside_cb = snap.traces_flushed;
  /* Must be a safe no-op while sj_ccall_depth > 0. */
  assert(starvejit_gc_step_budget(L, 0.01f) == 0);
  return 0;
}

static int l_cpcall_throw(lua_State *L)
{
  (void)lua_touserdata(L, 1);
  return luaL_error(L, "cpcall_boom");
}

static int l_read_uv1_p24(lua_State *L)
{
  lua_pushvalue(L, lua_upvalueindex(1));
  return 1;
}

/* Direct-Bridge native leaf (SJ_DRET_VOID) that unexpectedly re-enters Lua
** via lua_pcall / lua_call / lua_cpcall / lua_resume at iteration g_trigger_at.
*/
static int32_t nat_direct_trigger(int32_t iter)
{
  lua_State *L = g_L;
  g_direct_hits++;
  if (g_mode == 6) {
    if (iter != g_trigger_at && iter != g_trigger_at + 1)
      return 0;
  } else if (iter != g_trigger_at) {
    return 0;
  }

  g_reentry_fired++;
  g_in_jit_before_pcall = luaSJ_in_jit(L);

  if (g_mode == 1 || g_mode == 2 || g_mode == 3) {
    /* Invoke global Lua callback __sj_cb() via lua_pcall. */
    lua_getglobal(L, "__sj_cb");
    assert(lua_isfunction(L, -1));
    int status = lua_pcall(L, 0, 0, 0);
    assert(status == 0);
  } else if (g_mode == 4) {
    /* Mode 4a: lua_pcall error + lua_cpcall error + lua_resume error/yield. */
    lua_getglobal(L, "__sj_err_cb");
    assert(lua_pcall(L, 0, 0, 0) == LUA_ERRRUN);
    lua_pop(L, 1);

    assert(lua_cpcall(L, l_cpcall_throw, NULL) == LUA_ERRRUN);
    lua_pop(L, 1);

    lua_State *co = lua_newthread(L);
    lua_getglobal(co, "__sj_co_cb");
    assert(lua_resume(co, 0) == LUA_YIELD);
    assert(lua_resume(co, 0) == LUA_ERRRUN);
    lua_pop(L, 1);
  } else if (g_mode == 5) {
    /* Mode 5: uncaught lua_call error unwinding out of IR_CALLXS! */
    lua_getglobal(L, "__sj_err_cb");
    lua_call(L, 0, 0);
    /* Unreachable */
  } else if (g_mode == 6) {
    /* Mode 6 (STARVEJIT-6S): exact cSimulation::CallLuaFunction pattern while
    ** L->top sits low inside outer ITERN frame (BASE_OnTick + 2). */
    lua_rawgeti(L, LUA_REGISTRYINDEX, g_reg_ref_6s);
    assert(lua_isfunction(L, -1));
    lua_pushinteger(L, iter);
    lua_pushstring(L, "tick_6s");
    int st = lua_pcall(L, 2, 1, 0);
    assert(st == 0);
    assert(lua_tonumber(L, -1) == (double)(iter * 2 + 7));
    lua_pop(L, 1);

    /* Also verify lua_gettop + positive errfunc index + lua_settop contract! */
    int saved_top = lua_gettop(L);
    lua_pushcfunction(L, l_errhandler_6s);
    lua_rawgeti(L, LUA_REGISTRYINDEX, g_reg_ref_6s);
    lua_pushinteger(L, -1);
    lua_pushstring(L, "err_6s");
    int st2 = lua_pcall(L, 2, 1, saved_top + 1);
    assert(st2 == LUA_ERRRUN);
    assert(lua_isstring(L, -1) && strstr(lua_tostring(L, -1), "HANDLED_6S:") != NULL);
    lua_settop(L, saved_top);
  } else if (g_mode == 7) {
    /* Mode 7 (VM P0-3): force multiple resizestack() relocations while
    ** was_direct == 1 (suspended trace still holds REF_BASE into oldst). */
    int saved_top = lua_gettop(L);
    assert(lua_checkstack(L, 1500));
    assert(lua_checkstack(L, 4000));
    assert(lua_checkstack(L, 7500));
    lua_rawgeti(L, LUA_REGISTRYINDEX, g_reg_ref_6s);
    assert(lua_isfunction(L, -1));
    lua_pushinteger(L, iter);
    lua_pushstring(L, "grow_p03");
    int st = lua_pcall(L, 2, 1, 0);
    assert(st == 0);
    assert(lua_tonumber(L, -1) == (double)(iter * 2 + 7));
    lua_settop(L, saved_top);
  } else if (g_mode == 8) {
    /* Mode 8 (VM P0-3): lua_loadx() directly during was_direct == 1 with low L->top
    ** BEFORE any lua_pcall. Must guard L->top, bump depth, arm flush, fire cb! */
    int saved_top = lua_gettop(L);
    int st = luaL_loadstring(L, "local x = 12340; return x + 5");
    assert(st == 0);
    assert(lua_isfunction(L, -1));
    assert(lua_pcall(L, 0, 1, 0) == 0);
    assert(lua_tonumber(L, -1) == 12345.0);
    lua_settop(L, saved_top);
  } else if (g_mode == 9) {
    /* Mode 9 (VM R2 P0-1 Case A & Case B): >8 chained deferred resizestack()
    ** calls (filling inline sj_def_stacks[0..7] AND overflow FIFO list) during
    ** a compiled trace without unwinding, so asm_tail_link writes into oldst!
    ** Each checkstack stays <= LUAI_MAXCSTACK (8000); recursive frames push
    ** total stack size past 13k -> 26k -> 52k -> 104k to trigger overflow nodes. */
    int saved_top = lua_gettop(L);
    static const int grows[8] = { 60, 130, 270, 550, 1120, 2260, 4540, 6800 };
    for (int gi = 0; gi < 8; gi++) {
      assert(lua_checkstack(L, grows[gi]));
    }
    lua_pushcfunction(L, l_grow_chain_r2);
    lua_pushinteger(L, 12);
    assert(lua_pcall(L, 1, 0, 0) == 0);
    lua_getglobal(L, "__sj_r2_cb");
    if (lua_isfunction(L, -1)) {
      lua_pushinteger(L, iter);
      assert(lua_pcall(L, 1, 1, 0) == 0);
      assert(lua_tonumber(L, -1) == (double)(iter + 1000));
      lua_pop(L, 1);
    } else {
      lua_pop(L, 1);
    }
    lua_settop(L, saved_top);
  } else if (g_mode == 10) {
    /* Mode 10 (VM R2 P2-4): lua_pushvalue(L, -1) while L->top < safe_top. */
    lua_pushvalue(L, -1);
    assert(lua_isnumber(L, -1) && lua_tonumber(L, -1) == 0.25);
    assert(lua_gettop(L) >= 16);
    lua_pop(L, 1);
  } else if (g_mode == 11) {
    /* Mode 11 (VM R2 P2-4): lua_getfield(L, -1, "magic") while L->top < safe_top. */
    lua_getfield(L, -1, "magic");
    assert(lua_isnumber(L, -1) && lua_tonumber(L, -1) == 777.0);
    assert(lua_gettop(L) >= 16);
    lua_pop(L, 1);
  } else if (g_mode == 12) {
    /* Mode 12 (VM R2 P2-4): lua_rawgeti(L, -1, 1) while L->top < safe_top. */
    lua_rawgeti(L, -1, 1);
    assert(lua_isnumber(L, -1) && lua_tonumber(L, -1) == 888.0);
    assert(lua_gettop(L) >= 16);
    lua_pop(L, 1);
  } else if (g_mode == 13) {
    /* Mode 13 (VM R2 P2-4): lua_pushcclosure(L, fn, 1) while L->top < safe_top
    ** must pop the upvalue from the original L->top - 1 (NOT safe_top - 1). */
    int arg2_slot = 0;
    lua_pushcclosure(L, l_read_uv1_p24, 1);
    lua_pushvalue(L, -1);
    assert(lua_pcall(L, 0, 1, 0) == 0);
    assert(lua_isnumber(L, -1) && lua_tonumber(L, -1) == 12345.0);
    lua_pop(L, 1);
    /* Locate the original arg2 slot where pushcclosure placed l_read_uv1_p24
    ** (below safe_top) and restore 12345.0 so on_tick returns 12345.0 on exit. */
    for (int idx = 1; idx <= lua_gettop(L); idx++) {
      if (lua_tocfunction(L, idx) == l_read_uv1_p24) {
        arg2_slot = idx;
        break;
      }
    }
    assert(arg2_slot > 0 && arg2_slot < lua_gettop(L));
    lua_pushnumber(L, 12345.0);
    lua_replace(L, arg2_slot);
  } else if (g_mode == 14) {
    /* Mode 14 (VM R2 P2-4): lua_equal(L, -2, -1) with __eq while L->top < safe_top. */
    int eq = lua_equal(L, -2, -1);
    assert(eq == 1);
    assert(lua_gettop(L) >= 16);
  } else if (g_mode == 15) {
    /* Mode 15 (VM R2 P2-4): lua_lessthan(L, -2, -1) with __lt while L->top < safe_top. */
    int lt = lua_lessthan(L, -2, -1);
    assert(lt == 1);
    assert(lua_gettop(L) >= 16);
  }

  g_in_jit_after_pcall = luaSJ_in_jit(L);
  return 0;
}

static int l_direct_trigger(lua_State *L)
{
  int32_t iter = (int32_t)luaL_checknumber(L, 1);
  (void)nat_direct_trigger(iter);
  return 0;
}

static lua_State *make_vm(void)
{
  lua_State *L = luaL_newstate();
  assert(L != NULL);
  luaL_openlibs(L);
  lua_pushcfunction(L, l_normal_ccall);
  lua_setglobal(L, "normal_ccall");
  lua_pushcfunction(L, l_probe_inside_cb);
  lua_setglobal(L, "probe_inside_cb");
  lua_pushcfunction(L, l_direct_trigger);
  lua_setglobal(L, "direct_trigger");

  SJDirectCFuncDesc d;
  memset(&d, 0, sizeof(d));
  d.lua_cfunc = l_direct_trigger;
  d.match_uv0_lud = 0;
  d.native_fn = (void *)nat_direct_trigger;
  d.nlua_args = 1;
  d.nnative_args = 1;
  d.arg_kinds[0] = SJ_DARG_INT32;
  d.ret_kind = SJ_DRET_VOID;
  d.flags = 0;
  assert(starvejit_register_direct_cfunc(L, &d) == 0);
  return L;
}

static void assert_can_still_compile_and_flush(lua_State *L, const char *tag)
{
  SJRuntimeSnapshot s0, s1, s2;
  assert(luaSJ_in_jit(L) == 0);
  memset(&s0, 0, sizeof(s0));
  assert(starvejit_get_runtime_snapshot(L, &s0) == 1);

  /* Run a fresh hot loop to verify trace compilation & eviction still work
  ** (would stall if sj_ccall_depth leaked > 0).
  */
  const char *code =
    "local acc = 0\n"
    "for i = 1, 500 do acc = acc + i end\n"
    "local u = 1\n"
    "local function f() return u end\n"
    "debug.setupvalue(f, 1, 2)\n"
    "assert(f() == 2)\n"
    "return acc\n";
  assert(luaL_dostring(L, code) == 0);
  assert(lua_tonumber(L, -1) == 125250.0);
  lua_pop(L, 1);

  memset(&s1, 0, sizeof(s1));
  assert(starvejit_get_runtime_snapshot(L, &s1) == 1);
  if (s1.traces_compiled <= s0.traces_compiled) {
    fprintf(stderr, "FAIL [%s]: traces_compiled did not advance (%llu -> %llu) -- sj_ccall_depth leaked?\n",
            tag, (unsigned long long)s0.traces_compiled,
            (unsigned long long)s1.traces_compiled);
    abort();
  }
  if (s1.traces_flushed <= s0.traces_flushed) {
    fprintf(stderr, "FAIL [%s]: debug.setupvalue did not flush (%llu -> %llu) -- sj_ccall_depth leaked?\n",
            tag, (unsigned long long)s0.traces_flushed,
            (unsigned long long)s1.traces_flushed);
    abort();
  }

  /* Verify GC budget step executes cleanly (returns >= 0 and doesn't crash). */
  (void)starvejit_gc_step_budget(L, 0.005f);
  memset(&s2, 0, sizeof(s2));
  assert(starvejit_get_runtime_snapshot(L, &s2) == 1);
}

/* Test 1 & 2: luaSJ_in_jit + debug.setupvalue inside SJ_DRET_VOID lua_pcall */
static void test_setupvalue_in_direct_reentry(void)
{
  lua_State *L = make_vm();
  SJRuntimeSnapshot s_before, s_after;

  assert(luaSJ_in_jit(NULL) == 0);
  assert(luaSJ_in_jit(L) == 0);

  reset_state(L, 1, 200);
  memset(&s_before, 0, sizeof(s_before));
  assert(starvejit_get_runtime_snapshot(L, &s_before) == 1);

  const char *script =
    "-- First exercise a normal sj_jit_ccall to leave sj_active_ccall_fn non-NULL.\n"
    "local nsum = 0\n"
    "for i = 1, 200 do nsum = nsum + normal_ccall(i) end\n"
    "assert(nsum == 20300)\n"
    "local secret = 10\n"
    "local function get_secret() return secret end\n"
    "function __sj_cb()\n"
    "  probe_inside_cb()\n"
    "  debug.setupvalue(get_secret, 1, 999)\n"
    "end\n"
    "local total = 0\n"
    "for i = 1, 400 do\n"
    "  direct_trigger(i)\n"
    "  total = total + get_secret()\n"
    "end\n"
    "assert(get_secret() == 999)\n"
    "return total\n";

  if (luaL_dostring(L, script) != 0) {
    fprintf(stderr, "FAIL test_setupvalue_in_direct_reentry: %s\n", lua_tostring(L, -1));
    abort();
  }
  double total = lua_tonumber(L, -1);
  lua_pop(L, 1);

  /* Immutable upvalue `secret` may be constant-folded by the active loop trace
  ** until the loop exits (total=4000), or reloaded (199*10+201*999); either way,
  ** the outer trace must finish without crashing, flush on exit, and observe 999
  ** immediately after the loop!
  */
  assert(g_reentry_fired == 1);
  assert(g_in_jit_before_pcall == 1);
  assert(g_in_jit_inside_pcall == 0);
  assert(g_in_jit_after_pcall == 1);
  assert(g_live_traces_inside_cb > 0);
  assert(g_flushes_inside_cb == s_before.traces_flushed);
  assert(total == 400.0 * 10.0 || total == 199.0 * 10.0 + 201.0 * 999.0);

  memset(&s_after, 0, sizeof(s_after));
  assert(starvejit_get_runtime_snapshot(L, &s_after) == 1);
  assert(s_after.traces_flushed > s_before.traces_flushed);

  assert_can_still_compile_and_flush(L, "setupvalue_reentry");
  lua_close(L);
  printf("  [PASS] test_setupvalue_in_direct_reentry (total=%.0f, flushes %llu->%llu)\n",
         total, (unsigned long long)s_before.traces_flushed,
         (unsigned long long)s_after.traces_flushed);
}

/* Test 3: collectgarbage("collect") inside SJ_DRET_VOID lua_pcall with dead IR_KGC */
static void test_gc_collect_in_direct_reentry(void)
{
  lua_State *L = make_vm();
  reset_state(L, 2, 200);

  const char *script =
    "local function make_pin()\n"
    "  local box = { val = 7 }\n"
    "  local function inner() return box.val end\n"
    "  return inner\n"
    "end\n"
    "local holder = { fn = make_pin() }\n"
    "function __sj_cb()\n"
    "  probe_inside_cb()\n"
    "  holder.fn = nil\n"
    "  collectgarbage('collect')\n"
    "  collectgarbage('collect')\n"
    "  collectgarbage('step', 100)\n"
    "end\n"
    "local pin = holder.fn\n"
    "local sum = 0\n"
    "for i = 1, 400 do\n"
    "  direct_trigger(i)\n"
    "  if i == 199 then holder.fn = nil end\n"
    "  sum = sum + pin()\n"
    "end\n"
    "return sum\n";

  if (luaL_dostring(L, script) != 0) {
    fprintf(stderr, "FAIL test_gc_collect_in_direct_reentry: %s\n", lua_tostring(L, -1));
    abort();
  }
  double sum = lua_tonumber(L, -1);
  lua_pop(L, 1);

  assert(g_reentry_fired == 1);
  assert(g_in_jit_before_pcall == 1);
  assert(g_in_jit_inside_pcall == 0);
  assert(g_in_jit_after_pcall == 1);
  assert(sum == 400.0 * 7.0);

  assert_can_still_compile_and_flush(L, "gc_collect_reentry");
  lua_close(L);
  printf("  [PASS] test_gc_collect_in_direct_reentry (sum=%.0f)\n", sum);
}

/* Test 4: Deferred flush executed on LJ_TRLINK_RETURN / vm_exit_interp
** WITH an active TRACE vmevent listener (starvejit.attach) that exercises
** Lua stack allocation, debug.traceback(), and GC while preserving all live
** caller locals and multiple returning values!
*/
static void test_deferred_flush_on_vm_exit_interp(void)
{
  lua_State *L = make_vm();
  SJRuntimeSnapshot s_mid, s_after;
  reset_state(L, 3, 250);

  /* straight() is a non-looping function trace (BC_JFUNCF + LJ_TRLINK_RETURN)
  ** warmed from C via lua_pcall so no outer Lua loop can inline it. On exit it
  ** jumps straight to vm_exit_interp WITHOUT hitting lj_trace_exit!
  */
  const char *script =
    "local uv = 11\n"
    "local function read_uv() return uv end\n"
    "__sj_vmev_flushes = 0\n"
    "local function vmev_cb(what)\n"
    "  if what == 'flush' then\n"
    "    __sj_vmev_flushes = __sj_vmev_flushes + 1\n"
    "    local tb = debug.traceback('vmev')\n"
    "    assert(type(tb) == 'string' and #tb > 0)\n"
    "    -- Use stack slots & allocate/collect to catch any stale L->top corruption.\n"
    "    local a,b,c,d,e,f,g,h = 1,2,3,4,5,6,7,8\n"
    "    local tmp = { a,b,c,d,e,f,g,h }\n"
    "    assert(tmp[8] == 8)\n"
    "    collectgarbage('collect')\n"
    "  end\n"
    "end\n"
    "local sj = rawget(_G, 'starvejit') or rawget(_G, 'jit')\n"
    "assert(sj and sj.attach, 'starvejit.attach unavailable')\n"
    "function __sj_attach_vmev() sj.attach(vmev_cb, 'trace') end\n"
    "function __sj_detach_vmev() sj.attach(vmev_cb) end\n"
    "function __sj_cb()\n"
    "  probe_inside_cb()\n"
    "  debug.setupvalue(read_uv, 1, 777)\n"
    "end\n"
    "local function straight(i)\n"
    "  local live_tbl = { tag = 'alive', n = i }\n"
    "  local live_keep = i * 3 + 7\n"
    "  direct_trigger(i)\n"
    "  return read_uv(), live_tbl, live_keep\n"
    "end\n"
    "return straight, read_uv\n";

  if (luaL_dostring(L, script) != 0) {
    fprintf(stderr, "FAIL test_deferred_flush_on_vm_exit_interp setup: %s\n", lua_tostring(L, -1));
    abort();
  }
  /* Stack: straight (-2), read_uv (-1). Warm straight() from C via lua_pcall
  ** so BC_FUNCF hotcall promotes it to a compiled LJ_TRLINK_RETURN root trace.
  */
  for (int i = 1; i <= 249; i++) {
    lua_pushvalue(L, -2);
    lua_pushinteger(L, i);
    if (lua_pcall(L, 1, 3, 0) != 0) {
      fprintf(stderr, "FAIL straight(%d): %s\n", i, lua_tostring(L, -1));
      abort();
    }
    assert(lua_tonumber(L, -3) == 11.0);
    assert(lua_istable(L, -2));
    assert(lua_tonumber(L, -1) == (double)(i * 3 + 7));
    lua_pop(L, 3);
  }
  memset(&s_mid, 0, sizeof(s_mid));
  assert(starvejit_get_runtime_snapshot(L, &s_mid) == 1);
  assert(s_mid.traces_compiled > 0);

  /* Attach TRACE vmevent listener right before the vm_exit_interp deferred flush! */
  lua_getglobal(L, "__sj_attach_vmev");
  assert(lua_pcall(L, 0, 0, 0) == 0);

  /* Call straight(250): runs compiled LJ_TRLINK_RETURN trace, triggers setupvalue
  ** inside direct_trigger(250), exits via vm_exit_interp -> sj_trace_flush_deferred
  ** -> lj_trace_flushall -> vmev_cb('flush')! All 3 return values MUST survive intact.
  */
  lua_pushvalue(L, -2);
  lua_pushinteger(L, 250);
  if (lua_pcall(L, 1, 3, 0) != 0) {
    fprintf(stderr, "FAIL straight(250): %s\n", lua_tostring(L, -1));
    abort();
  }
  double v250 = lua_tonumber(L, -3);
  assert(lua_istable(L, -2));
  lua_getfield(L, -2, "tag");
  assert(lua_isstring(L, -1) && strcmp(lua_tostring(L, -1), "alive") == 0);
  lua_pop(L, 1);
  lua_getfield(L, -2, "n");
  assert(lua_tonumber(L, -1) == 250.0);
  lua_pop(L, 1);
  assert(lua_tonumber(L, -1) == (double)(250 * 3 + 7));
  lua_pop(L, 3);

  lua_getglobal(L, "__sj_detach_vmev");
  assert(lua_pcall(L, 0, 0, 0) == 0);

  lua_getglobal(L, "__sj_vmev_flushes");
  int vmev_flushes = (int)lua_tointeger(L, -1);
  lua_pop(L, 1);
  assert(vmev_flushes >= 1);

  memset(&s_after, 0, sizeof(s_after));
  assert(starvejit_get_runtime_snapshot(L, &s_after) == 1);

  /* Immediately call read_uv() and straight(251): MUST observe 777! */
  lua_pushvalue(L, -1);
  assert(lua_pcall(L, 0, 1, 0) == 0);
  assert(lua_tonumber(L, -1) == 777.0);
  lua_pop(L, 1);

  lua_pushvalue(L, -2);
  lua_pushinteger(L, 251);
  assert(lua_pcall(L, 1, 3, 0) == 0);
  assert(lua_tonumber(L, -3) == 777.0);
  assert(lua_istable(L, -2));
  assert(lua_tonumber(L, -1) == (double)(251 * 3 + 7));
  lua_pop(L, 5);

  assert(g_reentry_fired == 1);
  assert(g_in_jit_before_pcall == 1);
  assert(g_in_jit_inside_pcall == 0);
  assert(g_in_jit_after_pcall == 1);
  assert(v250 == 11.0 || v250 == 777.0);
  assert(s_after.traces_flushed > s_mid.traces_flushed);

  assert_can_still_compile_and_flush(L, "vm_exit_interp_defer");
  lua_close(L);
  printf("  [PASS] test_deferred_flush_on_vm_exit_interp (flushes %llu->%llu, vmev=%d)\n",
         (unsigned long long)s_mid.traces_flushed,
         (unsigned long long)s_after.traces_flushed, vmev_flushes);
}

/* Test 5: Unwind safety across lua_pcall / lua_cpcall / lua_resume / lua_call errors */
static void test_unwind_depth_no_leak(void)
{
  lua_State *L = make_vm();

  /* 5a: lua_pcall + lua_cpcall + lua_resume errors inside IR_CALLXS */
  reset_state(L, 4, 200);
  const char *script_a =
    "function __sj_err_cb() error('inner_pcall_boom') end\n"
    "function __sj_co_cb() coroutine.yield('hi'); error('inner_co_boom') end\n"
    "local sum = 0\n"
    "for i = 1, 300 do\n"
    "  direct_trigger(i)\n"
    "  sum = sum + i\n"
    "end\n"
    "return sum\n";
  if (luaL_dostring(L, script_a) != 0) {
    fprintf(stderr, "FAIL test_unwind_depth_no_leak(5a): %s\n", lua_tostring(L, -1));
    abort();
  }
  assert(lua_tonumber(L, -1) == 45150.0);
  lua_pop(L, 1);
  assert(g_reentry_fired == 1);
  assert(g_in_jit_before_pcall == 1);
  assert(g_in_jit_after_pcall == 1);
  assert_can_still_compile_and_flush(L, "unwind_pcall_cpcall_resume");

  /* 5b: uncaught lua_call error unwinding out of IR_CALLXS into outer pcall */
  reset_state(L, 5, 200);
  const char *script_b =
    "local ok, err = pcall(function()\n"
    "  local s = 0\n"
    "  for i = 1, 300 do\n"
    "    direct_trigger(i)\n"
    "    s = s + i\n"
    "  end\n"
    "  return s\n"
    "end)\n"
    "assert(not ok and tostring(err):find('inner_pcall_boom', 1, true))\n";
  if (luaL_dostring(L, script_b) != 0) {
    fprintf(stderr, "FAIL test_unwind_depth_no_leak(5b): %s\n", lua_tostring(L, -1));
    abort();
  }
  assert(g_reentry_fired == 1);
  assert(g_in_jit_before_pcall == 1);
  assert_can_still_compile_and_flush(L, "unwind_lua_call");

  lua_close(L);
  printf("  [PASS] test_unwind_depth_no_leak (pcall/cpcall/resume/lua_call)\n");
}

/* Test 6 (STARVEJIT-3C): BC_FUNCC / BC_FUNCF side traces must load unmodified
** non-inherited SLOAD argument slots (J->base[i] == 0 after lj_snap_replay)
** before recff_c / sj_direct_check_pre / recff_stitch / lj_ffrecord_mjitcall.
*/
typedef struct {
  void *tag;
  void *self_ptr;
  double x, y, z;
  int calls;
} FakeTransform3C;

static int g_tag_3c = 0x3c;
static int g_deopt_3c = 0;

static int32_t nat_set_pos_3c(void *self_ptr, double x, double y, double z)
{
  FakeTransform3C *tr = (FakeTransform3C *)self_ptr;
  if (g_deopt_3c)
    return -1; /* Force Direct-Bridge deopt to BC_FUNCC pre-call snapshot. */
  tr->x = x; tr->y = y; tr->z = z;
  tr->calls++;
  return 0;
}

static int l_set_pos_3c(lua_State *L)
{
  FakeTransform3C *tr = (FakeTransform3C *)luaL_checkudata(L, 1, "FakeTransform3C");
  double x = luaL_checknumber(L, 2);
  double y = luaL_checknumber(L, 3);
  double z = luaL_checknumber(L, 4);
  tr->x = x; tr->y = y; tr->z = z;
  tr->calls++;
  return 0;
}

static int32_t nat_set_pos_multi_3c(void *self_ptr, const char *label, double x, double y)
{
  FakeTransform3C *tr = (FakeTransform3C *)self_ptr;
  if (g_deopt_3c)
    return -1;
  assert(label != NULL && strcmp(label, "ok_lbl") == 0);
  tr->x = x; tr->y = y;
  tr->calls++;
  return 0;
}

static int l_set_pos_multi_3c(lua_State *L)
{
  /* Also exercises 2nd unmodified non-inherited arg (tag string) + re-entry blacklist -> recff_stitch. */
  FakeTransform3C *tr = (FakeTransform3C *)luaL_checkudata(L, 1, "FakeTransform3C");
  const char *label = luaL_checkstring(L, 2);
  double x = luaL_checknumber(L, 3);
  double y = luaL_checknumber(L, 4);
  assert(strcmp(label, "ok_lbl") == 0);
  tr->x = x; tr->y = y;
  tr->calls++;
  if (g_deopt_3c == 2) {
    /* Trigger re-entry once so sj_ccall blacklists this fn -> forces recff_stitch path! */
    lua_getglobal(L, "__sj_3c_noop");
    lua_call(L, 0, 0);
  }
  return 0;
}

static int l_new_transform_3c(lua_State *L)
{
  FakeTransform3C *tr = (FakeTransform3C *)lua_newuserdata(L, sizeof(FakeTransform3C));
  tr->tag = &g_tag_3c;
  tr->self_ptr = tr;
  tr->x = tr->y = tr->z = 0.0;
  tr->calls = 0;
  luaL_getmetatable(L, "FakeTransform3C");
  lua_setmetatable(L, -2);
  return 1;
}

static int l_get_transform_3c(lua_State *L)
{
  FakeTransform3C *tr = (FakeTransform3C *)luaL_checkudata(L, 1, "FakeTransform3C");
  lua_pushnumber(L, tr->x);
  lua_pushnumber(L, tr->y);
  lua_pushnumber(L, tr->z);
  lua_pushinteger(L, tr->calls);
  return 4;
}

static int l_set_deopt_3c(lua_State *L)
{
  g_deopt_3c = (int)luaL_checkinteger(L, 1);
  return 0;
}

static void test_side_trace_unloaded_call_args_3c(void)
{
  lua_State *L = luaL_newstate();
  assert(L != NULL);
  luaL_openlibs(L);

  luaL_newmetatable(L, "FakeTransform3C");
  lua_pushvalue(L, -1);
  lua_setfield(L, -2, "__index");
  lua_pushcfunction(L, l_set_pos_3c);
  lua_setfield(L, -2, "SetPosition");
  lua_pushcfunction(L, l_set_pos_multi_3c);
  lua_setfield(L, -2, "SetPosMulti");
  lua_pushcfunction(L, l_get_transform_3c);
  lua_setfield(L, -2, "GetStats");
  lua_pop(L, 1);

  lua_pushcfunction(L, l_new_transform_3c);
  lua_setglobal(L, "NewTransform3C");
  lua_pushcfunction(L, l_set_deopt_3c);
  lua_setglobal(L, "SetDeopt3C");

  SJDirectCFuncDesc d;
  memset(&d, 0, sizeof(d));
  d.lua_cfunc = l_set_pos_3c;
  d.native_fn = (void *)nat_set_pos_3c;
  d.ud_mt_name = "FakeTransform3C";
  d.min_ud_len = (uint32_t)sizeof(FakeTransform3C);
  d.tag_ofs = 0;
  d.this_ofs = (uint32_t)sizeof(void *);
  d.expected_tag = &g_tag_3c;
  d.nlua_args = 4;
  d.min_lua_args = 4;
  d.nnative_args = 4;
  d.arg_kinds[0] = SJ_DARG_SELF_THIS; d.arg_lua_pos[0] = 1;
  d.arg_kinds[1] = SJ_DARG_NUM;       d.arg_lua_pos[1] = 2;
  d.arg_kinds[2] = SJ_DARG_NUM;       d.arg_lua_pos[2] = 3;
  d.arg_kinds[3] = SJ_DARG_NUM;       d.arg_lua_pos[3] = 4;
  d.ret_kind = SJ_DRET_VOID;
  d.flags = 0;
  assert(starvejit_register_direct_cfunc(L, &d) == 0);

  /* Register SetPosMulti as Direct-Bridge too so deopt -> BC_FUNCC side trace -> recff_stitch is exercised. */
  SJDirectCFuncDesc d2;
  memset(&d2, 0, sizeof(d2));
  d2.lua_cfunc = l_set_pos_multi_3c;
  d2.native_fn = (void *)nat_set_pos_multi_3c;
  d2.ud_mt_name = "FakeTransform3C";
  d2.min_ud_len = (uint32_t)sizeof(FakeTransform3C);
  d2.tag_ofs = 0;
  d2.this_ofs = (uint32_t)sizeof(void *);
  d2.expected_tag = &g_tag_3c;
  d2.nlua_args = 4;
  d2.min_lua_args = 4;
  d2.nnative_args = 4;
  d2.arg_kinds[0] = SJ_DARG_SELF_THIS; d2.arg_lua_pos[0] = 1;
  d2.arg_kinds[1] = SJ_DARG_STR_PTR;   d2.arg_lua_pos[1] = 2;
  d2.arg_kinds[2] = SJ_DARG_NUM;       d2.arg_lua_pos[2] = 3;
  d2.arg_kinds[3] = SJ_DARG_NUM;       d2.arg_lua_pos[3] = 4;
  d2.ret_kind = SJ_DRET_VOID;
  d2.flags = 0;
  assert(starvejit_register_direct_cfunc(L, &d2) == 0);

  const char *script =
    "function __sj_3c_noop() end\n"
    "-- 6a: Exact STARVEJIT-3C repro (dychealthbar.lua CALLM + stitch/IR_RETF + Direct-Bridge -1 deopt)\n"
    "local function get_xyz(i)\n"
    "  local _ = string.gsub('a', 'a', 'b')\n"
    "  return i, i + 1, i + 2\n"
    "end\n"
    "local function spawn_and_pos(ent, i)\n"
    "  ent.Transform:SetPosition(get_xyz(i))\n"
    "end\n"
    "local ent = { Transform = NewTransform3C() }\n"
    "SetDeopt3C(0)\n"
    "for i = 1, 150 do spawn_and_pos(ent, i) end\n"
    "SetDeopt3C(1)\n"
    "for i = 151, 300 do spawn_and_pos(ent, i) end\n"
    "local x, y, z, calls = ent.Transform:GetStats()\n"
    "assert(x == 300 and y == 301 and z == 302 and calls == 300,\n"
    "       string.format('6a stats mismatch: %s %s %s %s', tostring(x), tostring(y), tostring(z), tostring(calls)))\n"
    "\n"
    "-- 6b: Multiple unmodified non-inherited SLOAD args + blacklisted recff_c -> recff_stitch path\n"
    "local function get_xy(i)\n"
    "  local _ = string.gsub('a', 'a', 'b')\n"
    "  return i, i + 10\n"
    "end\n"
    "local function call_multi(ent2, lbl, i)\n"
    "  ent2.Transform:SetPosMulti(lbl, get_xy(i))\n"
    "end\n"
    "local ent2 = { Transform = NewTransform3C() }\n"
    "SetDeopt3C(0)\n"
    "for i = 1, 120 do call_multi(ent2, 'ok_lbl', i) end\n"
    "SetDeopt3C(2)\n"
    "for i = 121, 240 do call_multi(ent2, 'ok_lbl', i) end\n"
    "local x2, y2, _z2, calls2 = ent2.Transform:GetStats()\n"
    "assert(x2 == 240 and y2 == 250 and calls2 == 240,\n"
    "       string.format('6b stats mismatch: %s %s %s', tostring(x2), tostring(y2), tostring(calls2)))\n"
    "\n"
    "-- 6c: BC_FUNCF MJIT bridge sibling (lj_ffrecord_mjitcall) with stitched CALLM args\n"
    "local fa, fb\n"
    "function fa(self, a, b, c)\n"
    "  assert(self ~= nil and type(self) == 'table', '6c MJIT self became nil')\n"
    "  if a < 0 then return fb(self, a + 1, b, c) + 1 end\n"
    "  return self.v + a + b + c\n"
    "end\n"
    "function fb(self, a, b, c) return fa(self, a, b, c) + 1 end\n"
    "local obj = setmetatable({ v = 10 }, { __index = { calc = fa } })\n"
    "for i = 1, 150 do fa(obj, -12, 1, 2) end\n"
    "local function mjit_loop(o, n)\n"
    "  local acc = 0\n"
    "  for i = 1, n do acc = acc + o:calc(get_xyz(i)) end\n"
    "  return acc\n"
    "end\n"
    "local sum1 = mjit_loop(obj, 120)\n"
    "assert(sum1 > 0)\n"
    "for co_i = 1, 50 do\n"
    "  local co = coroutine.create(function() return mjit_loop(obj, 2) end)\n"
    "  local ok, res = coroutine.resume(co)\n"
    "  assert(ok and res == 35, '6c coroutine mismatch: ' .. tostring(res))\n"
    "end\n";

  if (luaL_dostring(L, script) != 0) {
    fprintf(stderr, "FAIL test_side_trace_unloaded_call_args_3c: %s\n", lua_tostring(L, -1));
    abort();
  }
  lua_close(L);
  printf("  [PASS] test_side_trace_unloaded_call_args_3c (BC_FUNCC Direct-Bridge/recff_stitch + BC_FUNCF MJIT)\n");
}

/* Test 7 (STARVEJIT-63 Live Bug #2): Unexpected C-API re-entry from an
** IR_CALLXS direct leaf (was_direct == 1) MUST unconditionally arm deferred
** trace flush on exit even when the callback itself does NOT call
** debug.setupvalue or trigger any explicit flush.
*/
static void test_direct_reentry_always_arms_flush(void)
{
  lua_State *L = make_vm();
  SJRuntimeSnapshot s_before, s_after;

  reset_state(L, 1, 200);
  memset(&s_before, 0, sizeof(s_before));
  assert(starvejit_get_runtime_snapshot(L, &s_before) == 1);

  const char *script =
    "function __sj_cb()\n"
    "  probe_inside_cb()\n"
    "end\n"
    "local sum = 0\n"
    "for i = 1, 400 do\n"
    "  direct_trigger(i)\n"
    "  sum = sum + i\n"
    "end\n"
    "return sum\n";

  if (luaL_dostring(L, script) != 0) {
    fprintf(stderr, "FAIL test_direct_reentry_always_arms_flush: %s\n", lua_tostring(L, -1));
    abort();
  }
  double sum = lua_tonumber(L, -1);
  lua_pop(L, 1);

  assert(sum == 80200.0);
  assert(g_reentry_fired == 1);
  assert(g_in_jit_before_pcall == 1);
  assert(g_in_jit_inside_pcall == 0);
  assert(g_in_jit_after_pcall == 1);
  assert(g_live_traces_inside_cb > 0);
  assert(g_flushes_inside_cb == s_before.traces_flushed);

  memset(&s_after, 0, sizeof(s_after));
  assert(starvejit_get_runtime_snapshot(L, &s_after) == 1);
  assert(s_after.traces_flushed > s_before.traces_flushed);

  assert_can_still_compile_and_flush(L, "direct_reentry_always_flushes");
  lua_close(L);
  printf("  [PASS] test_direct_reentry_always_arms_flush (flushes %llu->%llu)\n",
         (unsigned long long)s_before.traces_flushed,
         (unsigned long long)s_after.traces_flushed);
}

/* Test 8 (STARVEJIT-6S): Outer ITERN pairs() loop invoked via lua_pcall(2,3,0)
** so L->top sits LOW inside the active frame (BASE_on_tick + 2), right on top
** of live unmodified SNAP_NORESTORE locals and ITERN's (for state) table slot.
** Unexpected Direct-Bridge C-API re-entry doing lua_rawgeti + lua_push* +
** lua_pcall (and lua_gettop + errfunc + lua_settop) MUST protect BASE[0..fsz-1]
** with 0 slot corruption, invoke the registered diagnostic callback exactly
** once with non-NULL caller return address, flush traces on exit, and complete
** the pairs() loop cleanly!
*/
static void test_direct_reentry_low_top_itern_6s(void)
{
  lua_State *L = make_vm();
  SJRuntimeSnapshot s_before, s_after;

  reset_state(L, 6, 150);
  starvejit_set_direct_reentry_cb(L, on_direct_reentry_cb_6s);

  const char *script =
    "local ents = {}\n"
    "for i = 1, 300 do ents[i] = i * 10 end\n"
    "local function cb_6s(iter, tag)\n"
    "  probe_inside_cb()\n"
    "  if iter < 0 then error('boom_' .. tostring(tag)) end\n"
    "  assert(tag == 'tick_6s')\n"
    "  return iter * 2 + 7\n"
    "end\n"
    "-- Exact STARVEJIT-6S frame layout: BASE[0]=self, BASE[1]=dt,\n"
    "-- BASE[2]=(for gen: next), BASE[3]=(for state: ents), BASE[4]=(for ctl: k).\n"
    "local function on_tick(self, dt)\n"
    "  for k, v in pairs(ents) do\n"
    "    direct_trigger(k)\n"
    "    self.acc = self.acc + v\n"
    "    self.count = self.count + 1\n"
    "  end\n"
    "  assert(self.id == 99 and dt == 0.25)\n"
    "  assert(type(self.keep) == 'table' and self.keep.magic == 4242)\n"
    "  return self.acc, self.keep.magic, self.count\n"
    "end\n"
    "return cb_6s, on_tick, { id = 99, acc = 0, count = 0, keep = { magic = 4242 } }\n";

  if (luaL_dostring(L, script) != 0) {
    fprintf(stderr, "FAIL test_direct_reentry_low_top_itern_6s setup: %s\n",
            lua_tostring(L, -1));
    abort();
  }
  /* Stack: cb_6s (-3), on_tick (-2), self_obj (-1). Pin cb_6s in registry. */
  lua_pushvalue(L, -3);
  g_reg_ref_6s = luaL_ref(L, LUA_REGISTRYINDEX);
  assert(g_reg_ref_6s != LUA_NOREF);

  memset(&s_before, 0, sizeof(s_before));
  assert(starvejit_get_runtime_snapshot(L, &s_before) == 1);

  /* Invoke on_tick(self_obj, 0.25) with 2 args -> L->top = BASE_on_tick + 2! */
  lua_pushvalue(L, -2);
  lua_pushvalue(L, -2);
  lua_pushnumber(L, 0.25);
  if (lua_pcall(L, 2, 3, 0) != 0) {
    fprintf(stderr, "FAIL test_direct_reentry_low_top_itern_6s on_tick: %s\n",
            lua_tostring(L, -1));
    abort();
  }

  double acc = lua_tonumber(L, -3);
  double magic = lua_tonumber(L, -2);
  double count = lua_tonumber(L, -1);
  lua_pop(L, 3);

  /* Expected sum: 10 * (300 * 301 / 2) = 451500 */
  assert(acc == 451500.0);
  assert(magic == 4242.0);
  assert(count == 300.0);
  assert(g_reentry_fired == 2);
  assert(g_in_jit_before_pcall == 1);
  assert(g_in_jit_inside_pcall == 0);
  assert(g_in_jit_after_pcall == 1);
  assert(g_err_hits_6s == 2);
  assert(g_cb_hits_6s == 1);
  assert(g_cb_L_6s == L);
  assert(g_cb_ra_6s != NULL);

  memset(&s_after, 0, sizeof(s_after));
  assert(starvejit_get_runtime_snapshot(L, &s_after) == 1);
  assert(s_after.traces_flushed > s_before.traces_flushed);

  /* Clear cb & registry ref cleanly. */
  starvejit_set_direct_reentry_cb(L, NULL);
  luaL_unref(L, LUA_REGISTRYINDEX, g_reg_ref_6s);
  lua_pop(L, 3);

  assert_can_still_compile_and_flush(L, "direct_reentry_low_top_itern_6s");
  lua_close(L);
  printf("  [PASS] test_direct_reentry_low_top_itern_6s (acc=%.0f, cb_hits=%d, ra=%p, flushes %llu->%llu)\n",
         acc, g_cb_hits_6s, g_cb_ra_6s,
         (unsigned long long)s_before.traces_flushed,
         (unsigned long long)s_after.traces_flushed);
}

/* Test 9 (VM P0-3a): resizestack() during was_direct == 1 must defer freeing
** oldst so the suspended trace's REF_BASE (rbp) stays valid without UAF, then
** drain cleanly on trace exit (zero leak at lua_close). */
static void test_direct_reentry_resizestack_deferred_p03(void)
{
  lua_State *L = make_vm();
  SJRuntimeSnapshot s_before, s_after;

  reset_state(L, 7, 150);
  starvejit_set_direct_reentry_cb(L, on_direct_reentry_cb_6s);

  const char *script =
    "local ents = {}\n"
    "for i = 1, 300 do ents[i] = i * 10 end\n"
    "local function recurse(d)\n"
    "  if d <= 0 then return 0 end\n"
    "  return recurse(d - 1) + 1\n"
    "end\n"
    "local function cb_grow(iter, tag)\n"
    "  probe_inside_cb()\n"
    "  assert(tag == 'grow_p03')\n"
    "  assert(recurse(60) == 60)\n"
    "  return iter * 2 + 7\n"
    "end\n"
    "local function on_tick(self, dt)\n"
    "  for k, v in pairs(ents) do\n"
    "    direct_trigger(k)\n"
    "    self.acc = self.acc + v\n"
    "    self.count = self.count + 1\n"
    "  end\n"
    "  assert(self.id == 77 and dt == 0.5)\n"
    "  return self.acc, self.count\n"
    "end\n"
    "return cb_grow, on_tick, { id = 77, acc = 0, count = 0 }\n";

  assert(luaL_dostring(L, script) == 0);
  lua_pushvalue(L, -3);
  g_reg_ref_6s = luaL_ref(L, LUA_REGISTRYINDEX);
  assert(g_reg_ref_6s != LUA_NOREF);

  memset(&s_before, 0, sizeof(s_before));
  assert(starvejit_get_runtime_snapshot(L, &s_before) == 1);

  lua_pushvalue(L, -2);
  lua_pushvalue(L, -2);
  lua_pushnumber(L, 0.5);
  assert(lua_pcall(L, 2, 2, 0) == 0);
  assert(lua_tonumber(L, -2) == 451500.0);
  assert(lua_tonumber(L, -1) == 300.0);
  lua_pop(L, 2);

  assert(g_reentry_fired == 1);
  assert(g_in_jit_before_pcall == 1);
  assert(g_in_jit_inside_pcall == 0);
  assert(g_in_jit_after_pcall == 1);
  assert(g_cb_hits_6s == 1 && g_cb_ra_6s != NULL);

  memset(&s_after, 0, sizeof(s_after));
  assert(starvejit_get_runtime_snapshot(L, &s_after) == 1);
  assert(s_after.traces_flushed > s_before.traces_flushed);

  starvejit_set_direct_reentry_cb(L, NULL);
  luaL_unref(L, LUA_REGISTRYINDEX, g_reg_ref_6s);
  lua_pop(L, 3);
  assert_can_still_compile_and_flush(L, "direct_reentry_resizestack_p03");
  lua_close(L);
  printf("  [PASS] test_direct_reentry_resizestack_deferred_p03\n");
}

/* Test 10 (VM P0-3b): lua_loadx() directly during was_direct == 1 with low L->top
** must protect live trace slots, fire reentry cb with non-NULL ra, and arm flush. */
static void test_direct_reentry_loadx_low_top_p03(void)
{
  lua_State *L = make_vm();
  SJRuntimeSnapshot s_before, s_after;

  reset_state(L, 8, 150);
  starvejit_set_direct_reentry_cb(L, on_direct_reentry_cb_6s);

  const char *script =
    "local ents = {}\n"
    "for i = 1, 300 do ents[i] = i * 10 end\n"
    "local function on_tick(self, dt)\n"
    "  for k, v in pairs(ents) do\n"
    "    direct_trigger(k)\n"
    "    self.acc = self.acc + v\n"
    "    self.count = self.count + 1\n"
    "  end\n"
    "  assert(self.id == 88 and dt == 0.125)\n"
    "  assert(type(self.keep) == 'table' and self.keep.magic == 8888)\n"
    "  return self.acc, self.keep.magic, self.count\n"
    "end\n"
    "return on_tick, { id = 88, acc = 0, count = 0, keep = { magic = 8888 } }\n";

  assert(luaL_dostring(L, script) == 0);
  memset(&s_before, 0, sizeof(s_before));
  assert(starvejit_get_runtime_snapshot(L, &s_before) == 1);

  lua_pushvalue(L, -2);
  lua_pushvalue(L, -2);
  lua_pushnumber(L, 0.125);
  assert(lua_pcall(L, 2, 3, 0) == 0);
  assert(lua_tonumber(L, -3) == 451500.0);
  assert(lua_tonumber(L, -2) == 8888.0);
  assert(lua_tonumber(L, -1) == 300.0);
  lua_pop(L, 3);

  assert(g_reentry_fired == 1);
  assert(g_in_jit_before_pcall == 1);
  assert(g_in_jit_after_pcall == 1);
  assert(g_cb_hits_6s == 1 && g_cb_L_6s == L && g_cb_ra_6s != NULL);

  memset(&s_after, 0, sizeof(s_after));
  assert(starvejit_get_runtime_snapshot(L, &s_after) == 1);
  assert(s_after.traces_flushed > s_before.traces_flushed);

  starvejit_set_direct_reentry_cb(L, NULL);
  lua_pop(L, 2);
  assert_can_still_compile_and_flush(L, "direct_reentry_loadx_p03");
  lua_close(L);
  printf("  [PASS] test_direct_reentry_loadx_low_top_p03\n");
}

/* Test 11 (VM R2 P0-1 Case A + P2-3 overflow list): Deferred resizestack()
** inside a compiled LJ_TRLINK_RETURN function trace (T->link == 0) must sync
** asm_stack_restore writes from oldst into L->stack before draining oldst,
** preserving all freshly computed return values across >8 chained resizes! */
static void test_r2_p01_case_a_return_sync(void)
{
  lua_State *L = make_vm();
  SJRuntimeSnapshot s_mid, s_after;

  reset_state(L, 9, 250);
  const char *script =
    "function __sj_r2_cb(x) return x + 1000 end\n"
    "local function ret_after_grow(i)\n"
    "  direct_trigger(i)\n"
    "  local r1 = i * 11 + 3\n"
    "  local r2 = i * 17 + 5\n"
    "  local r3 = { tag = 'synced_a', v = i * 2 }\n"
    "  return r1, r2, r3\n"
    "end\n"
    "return ret_after_grow\n";
  assert(luaL_dostring(L, script) == 0);

  /* Warm from C via lua_pcall so ret_after_grow compiles as LJ_TRLINK_RETURN (T->link == 0). */
  for (int i = 1; i <= 249; i++) {
    lua_pushvalue(L, -1);
    lua_pushinteger(L, i);
    assert(lua_pcall(L, 1, 3, 0) == 0);
    assert(lua_tonumber(L, -3) == (double)(i * 11 + 3));
    assert(lua_tonumber(L, -2) == (double)(i * 17 + 5));
    assert(lua_istable(L, -1));
    lua_pop(L, 3);
  }
  memset(&s_mid, 0, sizeof(s_mid));
  assert(starvejit_get_runtime_snapshot(L, &s_mid) == 1);
  assert(s_mid.traces_compiled > 0);

  /* Call #250: triggers 10 chained deferred resizestack() calls inside trace,
  ** then asm_tail_link writes r1, r2, r3 into oldst and exits via vm_exit_interp! */
  lua_pushvalue(L, -1);
  lua_pushinteger(L, 250);
  assert(lua_pcall(L, 1, 3, 0) == 0);
  assert(lua_tonumber(L, -3) == (double)(250 * 11 + 3));
  assert(lua_tonumber(L, -2) == (double)(250 * 17 + 5));
  assert(lua_istable(L, -1));
  lua_getfield(L, -1, "tag");
  assert(lua_isstring(L, -1) && strcmp(lua_tostring(L, -1), "synced_a") == 0);
  lua_pop(L, 1);
  lua_getfield(L, -1, "v");
  assert(lua_tonumber(L, -1) == 500.0);
  lua_pop(L, 4);

  assert(g_reentry_fired == 1);
  assert(g_in_jit_before_pcall == 1);
  assert(g_in_jit_after_pcall == 1);

  memset(&s_after, 0, sizeof(s_after));
  assert(starvejit_get_runtime_snapshot(L, &s_after) == 1);
  assert(s_after.traces_flushed > s_mid.traces_flushed);

  lua_pop(L, 1);
  assert_can_still_compile_and_flush(L, "r2_p01_case_a");
  lua_close(L);
  printf("  [PASS] test_r2_p01_case_a_return_sync\n");
}

/* Test 12 (VM R2 P0-1 Case B): Deferred resizestack() inside a trace-to-trace
** linked T1 -> T2 (baseslot != 0) where T1's asm_tail_link writes inner frame
** slots into oldst and overwrites g->jit_base back into oldst, then T2 exits
** via vm_exit_handler -> lj_trace_exit! Must sync slots, relocate L->base
** BEFORE lj_snap_restore, and exit with 0 UAF and exact return values! */
static void test_r2_p01_case_b_linked_trace_uaf(void)
{
  lua_State *L = make_vm();
  SJRuntimeSnapshot s_mid, s_after;

  reset_state(L, 9, 250);
  const char *script =
    "function __sj_r2_cb(x) return x + 1000 end\n"
    "local function inner_loop(base_v, n)\n"
    "  local s = 0\n"
    "  for j = 1, n do\n"
    "    s = s + base_v + j\n"
    "  end\n"
    "  return s\n"
    "end\n"
    "-- First compile inner_loop's loop trace T2.\n"
    "assert(inner_loop(1, 200) == 200 + 20100)\n"
    "local function outer_link(i, n)\n"
    "  local pad1 = i + 1\n"
    "  local pad2 = i + 2\n"
    "  direct_trigger(i)\n"
    "  local a = i * 7 + 3\n"
    "  local sub = inner_loop(a, n)\n"
    "  return sub + pad1 + pad2\n"
    "end\n"
    "return outer_link\n";
  assert(luaL_dostring(L, script) == 0);

  /* Warm outer_link from C via lua_pcall so T1 links into T2 with baseslot > 0! */
  for (int i = 1; i <= 249; i++) {
    double a = (double)(i * 7 + 3);
    double exp = (a * 5.0 + 15.0) + (double)(i + 1) + (double)(i + 2);
    lua_pushvalue(L, -1);
    lua_pushinteger(L, i);
    lua_pushinteger(L, 5);
    assert(lua_pcall(L, 2, 1, 0) == 0);
    assert(lua_tonumber(L, -1) == exp);
    lua_pop(L, 1);
  }
  memset(&s_mid, 0, sizeof(s_mid));
  assert(starvejit_get_runtime_snapshot(L, &s_mid) == 1);
  assert(s_mid.traces_compiled >= 2);

  /* Call #250: triggers 10 chained deferred resizestack() calls inside T1,
  ** T1 tail-links into T2 (baseslot != 0) writing inner_loop's frame & args
  ** into oldst and overwriting g->jit_base into oldst, then T2 exits to
  ** lj_trace_exit! */
  {
    double a = (double)(250 * 7 + 3);
    double exp = (a * 5.0 + 15.0) + 251.0 + 252.0;
    lua_pushvalue(L, -1);
    lua_pushinteger(L, 250);
    lua_pushinteger(L, 5);
    assert(lua_pcall(L, 2, 1, 0) == 0);
    assert(lua_tonumber(L, -1) == exp);
    lua_pop(L, 1);
  }

  assert(g_reentry_fired == 1);
  assert(g_in_jit_before_pcall == 1);
  assert(g_in_jit_after_pcall == 1);

  memset(&s_after, 0, sizeof(s_after));
  assert(starvejit_get_runtime_snapshot(L, &s_after) == 1);
  assert(s_after.traces_flushed > s_mid.traces_flushed);

  lua_pop(L, 1);
  assert_can_still_compile_and_flush(L, "r2_p01_case_b");
  lua_close(L);
  printf("  [PASS] test_r2_p01_case_b_linked_trace_uaf\n");
}

/* Test 13 (VM R2 P2-4): Negative-index normalization BEFORE advancing L->top
** in sj_direct_reentry_guard_top_idx / idx2 AND lua_pushcclosure(L, fn, 1)
** during unexpected direct re-entry when L->top == BASE + 2 < safe_top. */
static void test_r2_p24_negative_index_and_cclosure(void)
{
  static const int modes[6] = { 10, 11, 12, 13, 14, 15 };
  for (int mi = 0; mi < 6; mi++) {
    int mode = modes[mi];
    lua_State *L = make_vm();
    reset_state(L, mode, 250);

    const char *script =
      "local cmp_mt = {\n"
      "  __eq = function(a, b) return a.eq_id == b.eq_id end,\n"
      "  __lt = function(a, b) return a.ord < b.ord end,\n"
      "}\n"
      "local iter = 0\n"
      "local function on_tick(arg1, arg2)\n"
      "  iter = iter + 1\n"
      "  local a = iter + 1\n"
      "  local b = iter + 2\n"
      "  local c = iter + 3\n"
      "  local d = iter + 4\n"
      "  local e = iter + 5\n"
      "  local f = iter + 6\n"
      "  direct_trigger(iter)\n"
      "  arg1.acc = arg1.acc + a + b + c + d + e + f\n"
      "  arg1.count = arg1.count + 1\n"
      "  return arg1.acc, arg1.count, arg2\n"
      "end\n"
      "local objA = setmetatable({ acc = 0, count = 0, eq_id = 42, ord = 1 }, cmp_mt)\n"
      "local objB = setmetatable({ eq_id = 42, ord = 2 }, cmp_mt)\n"
      "local box2 = { magic = 777, [1] = 888 }\n"
      "return on_tick, objA, objB, box2\n";
    assert(luaL_dostring(L, script) == 0);
    /* Stack: on_tick (-4), objA (-3), objB (-2), box2 (-1).
    ** Warm on_tick as a BC_JFUNCF Tier-2 function trace from C via lua_pcall(2, 3),
    ** so call #250 enters the compiled trace directly with L->base == BASE and
    ** L->top == BASE + 2 (< safe_top, with live locals a..f above L->top)! */
    double exp_acc = 0.0;
    for (int i = 1; i <= 250; i++) {
      exp_acc += (double)(6 * i + 21);
      lua_pushvalue(L, -4); /* on_tick */
      lua_pushvalue(L, -4); /* arg1 = objA */
      if (mode == 10) {
        lua_pushnumber(L, 0.25);
      } else if (mode == 11 || mode == 12) {
        lua_pushvalue(L, -3); /* arg2 = box2 */
      } else if (mode == 13) {
        lua_pushnumber(L, 12345.0);
      } else {
        lua_pushvalue(L, -4); /* arg2 = objB */
      }
      assert(lua_pcall(L, 2, 3, 0) == 0);
      assert(lua_tonumber(L, -3) == exp_acc);
      assert(lua_tonumber(L, -2) == (double)i);
      if (mode == 10)
        assert(lua_tonumber(L, -1) == 0.25);
      else if (mode == 13)
        assert(lua_tonumber(L, -1) == 12345.0);
      lua_pop(L, 3);
    }
    lua_pop(L, 4);

    assert(g_reentry_fired == 1);
    assert(g_in_jit_before_pcall == 1);
    assert(g_in_jit_after_pcall == 1);
    assert_can_still_compile_and_flush(L, "r2_p24_neg_idx");
    lua_close(L);
  }
  printf("  [PASS] test_r2_p24_negative_index_and_cclosure (6 modes)\n");
}

int main(void)
{
  printf("Running StarveJIT VM Direct-Reentry & luaSJ_in_jit tests...\n");
  test_setupvalue_in_direct_reentry();
  test_gc_collect_in_direct_reentry();
  test_deferred_flush_on_vm_exit_interp();
  test_unwind_depth_no_leak();
  test_side_trace_unloaded_call_args_3c();
  test_direct_reentry_always_arms_flush();
  test_direct_reentry_low_top_itern_6s();
  test_direct_reentry_resizestack_deferred_p03();
  test_direct_reentry_loadx_low_top_p03();
  test_r2_p01_case_a_return_sync();
  test_r2_p01_case_b_linked_trace_uaf();
  test_r2_p24_negative_index_and_cclosure();
  printf("VM_DIRECT_REENTRY_OK\n");
  return 0;
}
