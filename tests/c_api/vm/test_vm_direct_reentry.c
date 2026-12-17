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

/* --- Round-3 VM Regression Tests (Carbon HD-1/HD-2/HD-4 + VM P0-1/P1-1/P1-5) --- */

static int g_r3_gc_hits = 0;
static int g_r3_gc_mode = 0;

static int32_t nat_r3_direct_gc(int32_t iter)
{
  lua_State *L = g_L;
  if (iter != 160)
    return 0;
  g_r3_gc_hits++;
  assert(luaSJ_in_jit(L) == 1);
  if (g_r3_gc_mode == 0) {
    assert(lua_gc(L, LUA_GCCOLLECT, 0) == 0);
    assert(lua_gc(L, LUA_GCSTEP, 64) == 0);
  } else {
    assert(lua_gc(L, LUA_GCSTOP, 0) == 0);
    assert(lua_gc(L, LUA_GCSTEP, 4096) == 0);
    assert(lua_gc(L, LUA_GCCOLLECT, 0) == 0);
    assert(lua_gc(L, LUA_GCRESTART, -1) == 0);
  }
  assert(luaSJ_in_jit(L) == 1);
  return 0;
}

static int l_r3_direct_gc(lua_State *L)
{
  nat_r3_direct_gc((int32_t)luaL_checknumber(L, 1));
  return 0;
}

/* Carbon HD-2: Direct-Bridge leaf calling lua_gc(LUA_GCCOLLECT / LUA_GCSTEP)
** directly from C (including under starvejit_gc_set_auto(L, 0)) must NOT spin
** forever in lj_gc_fullgc / lj_gc_step, must not blacklist a stale
** sj_active_ccall_fn, and must arm deferred flush cleanly. */
static void test_r3_hd2_direct_leaf_lua_gc_no_hang(void)
{
  for (int m = 0; m < 2; m++) {
    lua_State *L = make_vm();
    SJRuntimeSnapshot s0, s1;
    SJDirectCFuncDesc d;
    g_L = L;
    g_r3_gc_hits = 0;
    g_r3_gc_mode = m;

    lua_pushcfunction(L, l_r3_direct_gc);
    lua_setglobal(L, "r3_direct_gc");
    memset(&d, 0, sizeof(d));
    d.lua_cfunc = l_r3_direct_gc;
    d.native_fn = (void *)nat_r3_direct_gc;
    d.nlua_args = 1;
    d.nnative_args = 1;
    d.arg_kinds[0] = SJ_DARG_INT32;
    d.ret_kind = SJ_DRET_VOID;
    assert(starvejit_register_direct_cfunc(L, &d) == 0);

    if (m == 1)
      starvejit_gc_set_auto(L, 0);

    const char *script =
      "-- Populate sj_active_ccall_fn first to ensure direct lua_gc doesn't touch it.\n"
      "local csum = 0\n"
      "for i = 1, 120 do csum = csum + normal_ccall(i) end\n"
      "assert(csum == 7380)\n"
      "-- Allocate garbage so GC is active/mid-cycle when leaf fires.\n"
      "local bag = {}\n"
      "for i = 1, 300 do bag[i] = 'str_' .. tostring(i) end\n"
      "bag = nil\n"
      "local acc = 0\n"
      "for i = 1, 300 do\n"
      "  r3_direct_gc(i)\n"
      "  acc = acc + i\n"
      "end\n"
      "return acc\n";

    memset(&s0, 0, sizeof(s0));
    assert(starvejit_get_runtime_snapshot(L, &s0) == 1);
    assert(luaL_dostring(L, script) == 0);
    assert(lua_tonumber(L, -1) == 45150.0);
    lua_pop(L, 1);

    assert(g_r3_gc_hits == 1);
    memset(&s1, 0, sizeof(s1));
    assert(starvejit_get_runtime_snapshot(L, &s1) == 1);
    assert(s1.traces_flushed > s0.traces_flushed);

    if (m == 1) {
      assert(starvejit_gc_get_auto(L) == 0);
      starvejit_gc_set_auto(L, 1);
    }
    assert_can_still_compile_and_flush(L, "r3_hd2_lua_gc");
    lua_close(L);
  }
  printf("  [PASS] test_r3_hd2_direct_leaf_lua_gc_no_hang (auto_gc=1 & auto_gc=0)\n");
}

/* VM P1-1: Growing another coroutine's stack (L != cur_L) while g->jit_base != NULL
** must NEVER shift cur_L's g->jit_base even when cur_L's stack sits immediately
** above oldst_co in heap memory (within [oldst_co + origsize, oldst_co + realsize)). */
static lua_State *g_r3_cos[32];
static int g_r3_co_hits = 0;

static int32_t nat_r3_cross_co_grow(int32_t iter)
{
  if (iter != 150)
    return 0;
  g_r3_co_hits++;
  for (int i = 0; i < 32; i++) {
    lua_State *co = g_r3_cos[i];
    assert(lua_checkstack(co, 80) == 1);
    lua_pushinteger(co, iter + i);
    lua_pop(co, 1);
    assert(lua_checkstack(co, 200) == 1);
  }
  return 0;
}

static int l_r3_cross_co_grow(lua_State *L)
{
  nat_r3_cross_co_grow((int32_t)luaL_checknumber(L, 1));
  return 0;
}

static void test_r3_p11_cross_coroutine_resizestack(void)
{
  lua_State *L = make_vm();
  SJDirectCFuncDesc d;
  g_L = L;
  g_r3_co_hits = 0;

  lua_pushcfunction(L, l_r3_cross_co_grow);
  lua_setglobal(L, "r3_cross_co_grow");
  memset(&d, 0, sizeof(d));
  d.lua_cfunc = l_r3_cross_co_grow;
  d.native_fn = (void *)nat_r3_cross_co_grow;
  d.nlua_args = 1;
  d.nnative_args = 1;
  d.arg_kinds[0] = SJ_DARG_INT32;
  d.ret_kind = SJ_DRET_VOID;
  assert(starvejit_register_direct_cfunc(L, &d) == 0);

  /* Interleave coroutine creations and main-thread stack growth so several
  ** coroutines' stack buffers sit directly adjacent to main L->stack on heap. */
  for (int i = 0; i < 16; i++)
    g_r3_cos[i] = lua_newthread(L);
  assert(lua_checkstack(L, 64) == 1);
  for (int i = 16; i < 32; i++)
    g_r3_cos[i] = lua_newthread(L);

  const char *script =
    "local function run_loop(a, b, c)\n"
    "  local sum = 0\n"
    "  for i = 1, 250 do\n"
    "    r3_cross_co_grow(i)\n"
    "    sum = sum + i + a + b + c\n"
    "  end\n"
    "  return sum, a, b, c\n"
    "end\n"
    "local s, r1, r2, r3 = run_loop(10, 20, 30)\n"
    "assert(s == 31375 + 250 * 60 and r1 == 10 and r2 == 20 and r3 == 30)\n";
  assert(luaL_dostring(L, script) == 0);
  assert(g_r3_co_hits == 1);
  lua_settop(L, 0);
  assert_can_still_compile_and_flush(L, "r3_p11_cross_co");
  lua_close(L);
  printf("  [PASS] test_r3_p11_cross_coroutine_resizestack\n");
}

/* VM P1-5: Protected stack growth in lua_checkstack (including oversized
** size > LUAI_MAXCSTACK and OOM during guard growth) & lua_cpcall during
** direct re-entry when safe_top >= L->maxstack! */
typedef struct R3OomAlloc {
  int fail_next;
  int failed_cnt;
} R3OomAlloc;

static void *r3_oom_allocf(void *ud, void *ptr, size_t osize, size_t nsize)
{
  R3OomAlloc *st = (R3OomAlloc *)ud;
  (void)osize;
  if (nsize == 0) {
    free(ptr);
    return NULL;
  }
  if (st->fail_next && nsize >= 256) {
    st->failed_cnt++;
    return NULL;
  }
  return realloc(ptr, nsize);
}

static R3OomAlloc *g_r3_oom_ptr = NULL;
static int g_r3_p15_hits = 0;

static int l_r3_cpcall_ok(lua_State *L)
{
  int *p = (int *)lua_touserdata(L, 1);
  if (p) (*p)++;
  return 0;
}

static int32_t nat_r3_p15_leaf(int32_t iter)
{
  lua_State *L = g_L;
  int cp_ran = 0;
  if (iter != 180)
    return 0;
  g_r3_p15_hits++;
  /* 1. Oversized lua_checkstack(L, 999999) > LUAI_MAXCSTACK must return 0 cleanly! */
  assert(lua_checkstack(L, 999999) == 0);
  assert(lua_checkstack(L, 100000) == 0);

  /* 2. Inject OOM during protected guard / checkstack growth: must return 0 /
  ** LUA_ERRMEM instead of panicking or unwinding the outer trace! */
  if (g_r3_oom_ptr) {
    g_r3_oom_ptr->fail_next = 1;
    assert(lua_checkstack(L, 4000) == 0);
    int st_oom = lua_cpcall(L, l_r3_cpcall_ok, &cp_ran);
    g_r3_oom_ptr->fail_next = 0;
    if (st_oom != 0) {
      assert(st_oom == LUA_ERRMEM);
      lua_pop(L, 1);
    }
    assert(g_r3_oom_ptr->failed_cnt >= 1);
  }

  /* 3. With allocator healthy, lua_cpcall & lua_checkstack succeed cleanly! */
  assert(lua_checkstack(L, 256) == 1);
  assert(lua_cpcall(L, l_r3_cpcall_ok, &cp_ran) == 0);
  assert(cp_ran >= 1);
  return 0;
}

static int l_r3_p15_leaf(lua_State *L)
{
  nat_r3_p15_leaf((int32_t)luaL_checknumber(L, 1));
  return 0;
}

static void test_r3_p15_protected_checkstack_and_cpcall(void)
{
  R3OomAlloc oom = { 0, 0 };
  lua_State *L = lua_newstate(r3_oom_allocf, &oom);
  SJDirectCFuncDesc d;
  assert(L != NULL);
  luaL_openlibs(L);
  g_L = L;
  g_r3_oom_ptr = &oom;
  g_r3_p15_hits = 0;

  lua_pushcfunction(L, l_r3_p15_leaf);
  lua_setglobal(L, "r3_p15_leaf");
  memset(&d, 0, sizeof(d));
  d.lua_cfunc = l_r3_p15_leaf;
  d.native_fn = (void *)nat_r3_p15_leaf;
  d.nlua_args = 1;
  d.nnative_args = 1;
  d.arg_kinds[0] = SJ_DARG_INT32;
  d.ret_kind = SJ_DRET_VOID;
  assert(starvejit_register_direct_cfunc(L, &d) == 0);

  /* Use a deep frame with ~42 live locals so safe_top >= initial L->maxstack! */
  const char *script =
    "local function big_frame_loop()\n"
    "  local l01,l02,l03,l04,l05,l06,l07,l08,l09,l10 = 1,2,3,4,5,6,7,8,9,10\n"
    "  local l11,l12,l13,l14,l15,l16,l17,l18,l19,l20 = 11,12,13,14,15,16,17,18,19,20\n"
    "  local l21,l22,l23,l24,l25,l26,l27,l28,l29,l30 = 21,22,23,24,25,26,27,28,29,30\n"
    "  local l31,l32,l33,l34,l35,l36 = 31,32,33,34,35,36\n"
    "  local sum = 0\n"
    "  for i = 1, 240 do\n"
    "    r3_p15_leaf(i)\n"
    "    sum = sum + i + l01 + l20 + l36\n"
    "  end\n"
    "  assert(l05 == 5 and l15 == 15 and l25 == 25 and l35 == 35)\n"
    "  return sum\n"
    "end\n"
    "local res = big_frame_loop()\n"
    "assert(res == 28920 + 240 * 57)\n";
  assert(luaL_dostring(L, script) == 0);
  assert(g_r3_p15_hits == 1);
  assert(oom.failed_cnt >= 2);
  g_r3_oom_ptr = NULL;
  lua_close(L);
  printf("  [PASS] test_r3_p15_protected_checkstack_and_cpcall (failed_allocs=%d)\n",
         oom.failed_cnt);
}

/* VM P0-1 + Carbon HD-1 + HD-4:
**   1. Patched side-trace unpatch on deferred resizestack (T_loop -> T_side with
**      high topslot = 32 unpatched cleanly on 0->1 transition, zero oldst OOB!).
**   2. Baseline-nil overwrite after lua_pcall pollutes S1 slots with non-nil
**      values and resumed trace (+ IR_RETF) writes nil!
**   3. SJ_DARG_INT32 64-bit truncation parity for uint32_t >= 0x80000000! */
static int g_r3_p01_hits = 0;
static uint32_t g_r3_last_u32 = 0;

static int32_t nat_r3_p01_pollute(int32_t iter)
{
  lua_State *L = g_L;
  if (iter != 250)
    return 0;
  g_r3_p01_hits++;
  int saved = lua_gettop(L);
  assert(lua_checkstack(L, 256) == 1);
  lua_getglobal(L, "__r3_pollute_cb");
  assert(lua_isfunction(L, -1));
  assert(lua_pcall(L, 0, 0, 0) == 0);
  /* Also push & pop direct non-nil values above saved_top without pcall. */
  for (int k = 0; k < 48; k++)
    lua_pushinteger(L, 777000 + k);
  lua_settop(L, saved);
  return 0;
}

static int l_r3_p01_pollute(lua_State *L)
{
  (void)nat_r3_p01_pollute((int32_t)luaL_checknumber(L, 1));
  return 0;
}

static int32_t nat_r3_u32_sink(int32_t v)
{
  g_r3_last_u32 = (uint32_t)v;
  return 0;
}

static int l_r3_u32_sink(lua_State *L)
{
  double d = luaL_checknumber(L, 1);
  g_r3_last_u32 = (uint32_t)(int64_t)d;
  return 0;
}

static void test_r3_p01_hd1_unpatch_side_and_baseline_nil(void)
{
  lua_State *L = make_vm();
  SJDirectCFuncDesc d1, d2;
  g_L = L;
  g_r3_p01_hits = 0;

  lua_pushcfunction(L, l_r3_p01_pollute);
  lua_setglobal(L, "r3_p01_pollute");
  memset(&d1, 0, sizeof(d1));
  d1.lua_cfunc = l_r3_p01_pollute;
  d1.native_fn = (void *)nat_r3_p01_pollute;
  d1.nlua_args = 1;
  d1.nnative_args = 1;
  d1.arg_kinds[0] = SJ_DARG_INT32;
  d1.ret_kind = SJ_DRET_VOID;
  assert(starvejit_register_direct_cfunc(L, &d1) == 0);

  lua_pushcfunction(L, l_r3_u32_sink);
  lua_setglobal(L, "r3_u32_sink");
  memset(&d2, 0, sizeof(d2));
  d2.lua_cfunc = l_r3_u32_sink;
  d2.native_fn = (void *)nat_r3_u32_sink;
  d2.nlua_args = 1;
  d2.nnative_args = 1;
  d2.arg_kinds[0] = SJ_DARG_INT32;
  d2.ret_kind = SJ_DRET_VOID;
  assert(starvejit_register_direct_cfunc(L, &d2) == 0);

  const char *script =
    "function __r3_pollute_cb()\n"
    "  local a1,a2,a3,a4,a5,a6,a7,a8,a9,a10 = 'g1','g2','g3','g4','g5','g6','g7','g8','g9','g10'\n"
    "  local b1,b2,b3,b4,b5,b6,b7,b8,b9,b10 = 'h1','h2','h3','h4','h5','h6','h7','h8','h9','h10'\n"
    "  local function deep(n)\n"
    "    if n <= 0 then return a1 .. b10 end\n"
    "    local x1,x2,x3,x4 = 'x', 'y', 'z', 'w'\n"
    "    return deep(n - 1)\n"
    "  end\n"
    "  assert(deep(12) == 'g1h10')\n"
    "end\n"
    "\n"
    "-- Part A: Loop trace T_loop with already-patched high-topslot side trace T_side.\n"
    "local function side_heavy(x)\n"
    "  local s1,s2,s3,s4,s5,s6,s7,s8,s9,s10 = x+1,x+2,x+3,x+4,x+5,x+6,x+7,x+8,x+9,x+10\n"
    "  local s11,s12,s13,s14,s15,s16,s17,s18,s19,s20 = x+11,x+12,x+13,x+14,x+15,x+16,x+17,x+18,x+19,x+20\n"
    "  local s21,s22,s23,s24,s25,s26 = x+21,x+22,x+23,x+24,x+25,x+26\n"
    "  return s1 + s10 + s20 + s26\n"
    "end\n"
    "local function run_loop_with_side()\n"
    "  local total = 0\n"
    "  for i = 1, 300 do\n"
    "    r3_p01_pollute(i)\n"
    "    -- Compile T_loop on i<=120, then compile & patch T_side on i=121..200,\n"
    "    -- then on i=250 r3_p01_pollute triggers deferred resizestack AND takes T_side branch!\n"
    "    if i > 120 then\n"
    "      total = total + side_heavy(i)\n"
    "    else\n"
    "      total = total + i\n"
    "    end\n"
    "  end\n"
    "  return total\n"
    "end\n"
    "local got_total = run_loop_with_side()\n"
    "local exp_total = (120 * 121 / 2)\n"
    "for i = 121, 300 do exp_total = exp_total + (4 * i + 57) end\n"
    "assert(got_total == exp_total, 'Part A total mismatch: ' .. tostring(got_total))\n"
    "\n"
    "-- Part B: Root trace with inlined frame + IR_RETF + nil return slots after pcall pollution.\n"
    "local function inner_retf(i)\n"
    "  r3_p01_pollute(i)\n"
    "  return i * 3, nil, nil, i * 5, nil\n"
    "end\n"
    "local function outer_retf(i)\n"
    "  local a, b, c, d, e = inner_retf(i)\n"
    "  return a, b, c, d, e\n"
    "end\n"
    "return outer_retf\n";

  assert(luaL_dostring(L, script) == 0);
  assert(g_r3_p01_hits == 1);

  /* Reset hit counter and warm outer_retf from C so it compiles with inlined
  ** inner_retf + IR_RETF + asm_tail_link returning nil slots! */
  g_r3_p01_hits = 0;
  for (int i = 1; i <= 250; i++) {
    lua_pushvalue(L, -1);
    lua_pushinteger(L, i);
    assert(lua_pcall(L, 1, 5, 0) == 0);
    assert(lua_tonumber(L, -5) == (double)(i * 3));
    assert(lua_isnil(L, -4));
    assert(lua_isnil(L, -3));
    assert(lua_tonumber(L, -2) == (double)(i * 5));
    assert(lua_isnil(L, -1));
    lua_pop(L, 5);
  }
  assert(g_r3_p01_hits == 1);
  lua_pop(L, 1);

  /* Part C (Carbon HD-4 / VM P2-2): SJ_DARG_INT32 uint32_t >= 0x80000000 parity! */
  const char *u32_script =
    "local vals = { 2147483648.0, 3000000000.0, 4294967295.0 }\n"
    "for i = 1, 200 do\n"
    "  r3_u32_sink(vals[(i % 3) + 1])\n"
    "end\n"
    "r3_u32_sink(4294967295.0)\n";
  assert(luaL_dostring(L, u32_script) == 0);
  assert(g_r3_last_u32 == 0xffffffffu);

  const char *u32_const_script =
    "for i = 1, 200 do r3_u32_sink(3000000005.0) end\n";
  assert(luaL_dostring(L, u32_const_script) == 0);
  assert(g_r3_last_u32 == 3000000005u);

  assert_can_still_compile_and_flush(L, "r3_p01_hd1_hd4");
  lua_close(L);
  printf("  [PASS] test_r3_p01_hd1_unpatch_side_and_baseline_nil (+ HD-4 SJ_DARG_INT32 u32)\n");
}

/* =========================================================================
** Round-4 VM Core Regression Suite:
**   1. [Carbon-R4 P0-1] lj_err_mem trace_exit_cp snap_unsink OOM with low
**      L->top == inner_base - 1 + trace_state recording OOM + post-IR_RETF
**      cpgrowstack OOM.
**   2. [VM-R4-P1-1] Cross-coroutine (lua_cpcall/lua_pcall/lua_resume/lua_call)
**      and lowered-top (lua_settop(cur_L, 0)) direct-reentry nil sweep in
**      sj_ccall_reenter_end + overflow deferred stacks + protected cur_L prep OOM.
**   3. [R4-DST P1-2] starvejit_has_child_field_ex & starvejit_check_components_no_field
**      MM_metatable (__metatable) guard on Class(props) metatables.
** ========================================================================= */

typedef struct R4OomAlloc {
  int fail_countdown; /* >0: decrement on alloc >= min_sz, fail when reaching 0; -1: fail all >= min_sz */
  size_t min_sz;
  int failed_cnt;
} R4OomAlloc;

static void *r4_oom_allocf(void *ud, void *ptr, size_t osize, size_t nsize)
{
  R4OomAlloc *st = (R4OomAlloc *)ud;
  if (nsize == 0) {
    free(ptr);
    return NULL;
  }
  if (nsize > osize && nsize >= st->min_sz) {
    if (st->fail_countdown < 0) {
      st->failed_cnt++;
      return NULL;
    } else if (st->fail_countdown > 0) {
      st->fail_countdown--;
      if (st->fail_countdown == 0) {
        st->fail_countdown = -1; /* keep failing until cleared */
        st->failed_cnt++;
        return NULL;
      }
    }
  }
  return realloc(ptr, nsize);
}

static R4OomAlloc *g_r4_oom = NULL;

static int32_t nat_r4_arm_oom(int32_t cur_i, int32_t trig)
{
  if (g_r4_oom && cur_i == trig) {
    g_r4_oom->min_sz = 1;
    g_r4_oom->fail_countdown = -1;
  }
  return 0;
}

static int l_r4_arm_oom(lua_State *L)
{
  (void)nat_r4_arm_oom((int32_t)luaL_checknumber(L, 1),
                       (int32_t)luaL_checknumber(L, 2));
  return 0;
}

static int32_t nat_r4_retf_cpgrow_oom(int32_t iter)
{
  lua_State *L = g_L;
  int cp_ran = 0;
  if (iter != 220 || !g_r4_oom)
    return 0;
  g_r4_oom->min_sz = 256;
  g_r4_oom->fail_countdown = -1;
  assert(lua_checkstack(L, 4096) == 0);
  int st = lua_cpcall(L, l_r3_cpcall_ok, &cp_ran);
  g_r4_oom->fail_countdown = 0;
  if (st != 0) {
    assert(st == LUA_ERRMEM);
    lua_pop(L, 1);
    assert(cp_ran == 0);
  }
  return 0;
}

static int l_r4_retf_cpgrow_oom(lua_State *L)
{
  (void)nat_r4_retf_cpgrow_oom((int32_t)luaL_checknumber(L, 1));
  return 0;
}

static void test_r4_p01_snap_unsink_and_cpcall_oom(void)
{
  R4OomAlloc oom = { 0, 1, 0 };
  lua_State *L = lua_newstate(r4_oom_allocf, &oom);
  SJDirectCFuncDesc d1, d2;
  assert(L != NULL);
  luaL_openlibs(L);
  g_L = L;
  g_r4_oom = &oom;

  lua_pushcfunction(L, l_r4_arm_oom);
  lua_setglobal(L, "r4_arm_oom");
  memset(&d1, 0, sizeof(d1));
  d1.lua_cfunc = l_r4_arm_oom;
  d1.native_fn = (void *)nat_r4_arm_oom;
  d1.nlua_args = 2;
  d1.nnative_args = 2;
  d1.arg_kinds[0] = SJ_DARG_INT32;
  d1.arg_kinds[1] = SJ_DARG_INT32;
  d1.ret_kind = SJ_DRET_VOID;
  assert(starvejit_register_direct_cfunc(L, &d1) == 0);

  lua_pushcfunction(L, l_r4_retf_cpgrow_oom);
  lua_setglobal(L, "r4_retf_cpgrow_oom");
  memset(&d2, 0, sizeof(d2));
  d2.lua_cfunc = l_r4_retf_cpgrow_oom;
  d2.native_fn = (void *)nat_r4_retf_cpgrow_oom;
  d2.nlua_args = 1;
  d2.nnative_args = 1;
  d2.arg_kinds[0] = SJ_DARG_INT32;
  d2.ret_kind = SJ_DRET_VOID;
  assert(starvejit_register_direct_cfunc(L, &d2) == 0);

  /* Part A: trace_exit_cp snap_unsink OOM when stale L->top == inner_base - 1
  ** (5 args passed to 4-param entry calling inner at slot 4 -> inner_base = entry_base + 6,
  ** while L->top == entry_base + 5 == inner_base - 1 == FRAME_LUA return-PC slot!),
  ** plus 6 args (L->top == inner_base) and 7 args (L->top == inner_base + 1). */
  const char *unsink_script =
    "local src = 'local function inner(n, trig)\\n' ..\n"
    "  '  local acc = 0\\n' ..\n"
    "  '  for i = 1, n do\\n' ..\n"
    "  '    local t = { i, i + 1, ' .. string.rep('0,', 210) .. ' i + 2 }\\n' ..\n"
    "  '    local s = t[1] + t[2]\\n' ..\n"
    "  '    r4_arm_oom(i, trig)\\n' ..\n"
    "  '    if i == trig then return acc + s + t[213], t end\\n' ..\n"
    "  '    acc = acc + s\\n' ..\n"
    "  '  end\\n' ..\n"
    "  '  return acc\\n' ..\n"
    "  'end\\n' ..\n"
    "  'function r4_entry(n, trig, a2, a3)\\n' ..\n"
    "  '  local r = inner(n, trig)\\n' ..\n"
    "  '  return r + a2 + a3\\n' ..\n"
    "  'end\\n'\n"
    "assert(loadstring(src))()\n";
  assert(luaL_dostring(L, unsink_script) == 0);

  /* Warm inner's BC_FORL loop so Tier-2 JIT compiles with SUNK table t on the i == trig exit
  ** under BOTH STARVEJIT_MJIT=1 and STARVEJIT_MJIT=0! */
  lua_getglobal(L, "r4_entry");
  lua_pushinteger(L, 300);
  lua_pushinteger(L, 9999);
  lua_pushinteger(L, 10);
  lua_pushinteger(L, 20);
  lua_pushinteger(L, 999);
  assert(lua_pcall(L, 5, 1, 0) == 0);
  assert(lua_tonumber(L, -1) == (double)(300 * 301 + 300 + 30));
  lua_pop(L, 1);

  /* Trigger snap_unsink OOM across nargs = 5 (L->top == inner_base - 1),
  ** nargs = 6 (L->top == inner_base), and nargs = 7 (L->top == inner_base + 1). */
  for (int extra = 1; extra <= 3; extra++) {
    oom.failed_cnt = 0;
    oom.fail_countdown = 0;
    lua_getglobal(L, "r4_entry");
    lua_pushinteger(L, 20);
    lua_pushinteger(L, 5);
    lua_pushinteger(L, 10);
    lua_pushinteger(L, 20);
    for (int e = 0; e < extra; e++)
      lua_pushinteger(L, 900 + e);
    int st = lua_pcall(L, 4 + extra, 1, 0);
    oom.fail_countdown = 0;
    assert(st == LUA_ERRMEM);
    assert(oom.failed_cnt >= 1);
    assert(lua_isstring(L, -1));
    lua_pop(L, 1);
  }

  /* Verify VM & frame links remain 100% healthy after snap_unsink OOM unwinds! */
  lua_getglobal(L, "r4_entry");
  lua_pushinteger(L, 20);
  lua_pushinteger(L, 5); /* healthy allocator: unsinks cleanly! */
  lua_pushinteger(L, 10);
  lua_pushinteger(L, 20);
  lua_pushinteger(L, 999);
  g_r4_oom = NULL;
  assert(lua_pcall(L, 5, 1, 0) == 0);
  /* i=1..4: sum(2*i+1) = 3+5+7+9 = 24; i=5: + (5+6+7) = 42; + 10 + 20 = 72 */
  assert(lua_tonumber(L, -1) == 72.0);
  lua_pop(L, 1);
  g_r4_oom = &oom;

  /* Part B: OOM inside interpreter trace_state recording with live locals in frame
  ** must abort recording cleanly without corrupting any live Lua local slot! */
  const char *rec_oom_script =
    "function r4_rec_oom_test()\n"
    "  local k1, k2, k3, k4, k5 = 'alpha', 'beta', 'gamma', 'delta', 'eps'\n"
    "  local s = 0\n"
    "  for i = 1, 160 do\n"
    "    s = s + i\n"
    "  end\n"
    "  assert(k1 == 'alpha' and k2 == 'beta' and k3 == 'gamma' and k4 == 'delta' and k5 == 'eps')\n"
    "  return s\n"
    "end\n";
  assert(luaL_dostring(L, rec_oom_script) == 0);
  for (int cd = 1; cd <= 6; cd++) {
    lua_getglobal(L, "r4_rec_oom_test");
    oom.min_sz = 1;
    oom.fail_countdown = cd;
    int st = lua_pcall(L, 0, 1, 0);
    oom.fail_countdown = 0;
    if (st == 0) {
      assert(lua_tonumber(L, -1) == 12880.0);
    } else {
      assert(st == LUA_ERRMEM);
    }
    lua_pop(L, 1);
  }

  g_r4_oom = NULL;
  lua_close(L);

  /* Part C: Fresh state (initial stacksize=55) post-IR_RETF trace where outer
  ** overwrites inner's old frame slots with non-GC numbers and triggers
  ** cpgrowstack OOM (safe_top >= maxstack) inside Direct-Bridge leaf! */
  {
    R4OomAlloc oom2 = { 0, 256, 0 };
    lua_State *L2 = lua_newstate(r4_oom_allocf, &oom2);
    assert(L2 != NULL);
    luaL_openlibs(L2);
    g_L = L2;
    g_r4_oom = &oom2;
    lua_pushcfunction(L2, l_r4_retf_cpgrow_oom);
    lua_setglobal(L2, "r4_retf_cpgrow_oom");
    assert(starvejit_register_direct_cfunc(L2, &d2) == 0);
    const char *retf_oom_script =
      "local function retf_inner(i)\n"
      "  return i + 0.5, i + 1.5\n"
      "end\n"
      "local function retf_outer(i)\n"
      "  local l01,l02,l03,l04,l05,l06,l07,l08,l09,l10 = 1,2,3,4,5,6,7,8,9,10\n"
      "  local l11,l12,l13,l14,l15,l16,l17,l18,l19,l20 = 11,12,13,14,15,16,17,18,19,20\n"
      "  local l21,l22,l23,l24,l25,l26,l27,l28,l29,l30 = 21,22,23,24,25,26,27,28,29,30\n"
      "  local l31,l32,l33,l34,l35,l36 = 31,32,33,34,35,36\n"
      "  local x, y = retf_inner(i)\n"
      "  local z1, z2, z3, z4 = x * 1.25, y * 1.75, 3.14159, 2.71828\n"
      "  r4_retf_cpgrow_oom(i)\n"
      "  return l01 + l36 + x + y + z1 + z2 + z3 + z4\n"
      "end\n"
      "local acc = 0\n"
      "for i = 1, 240 do acc = acc + retf_outer(i) end\n"
      "assert(acc > 100000)\n";
    assert(luaL_dostring(L2, retf_oom_script) == 0);
    assert(oom2.failed_cnt >= 2);
    g_r4_oom = NULL;
    lua_close(L2);
  }
  printf("  [PASS] test_r4_p01_snap_unsink_and_cpcall_oom\n");
}

/* [VM-R4-P1-1] Cross-coroutine & lowered-top direct-reentry nil sweep +
** overflow deferred stacks + protected cur_L preparation OOM on foreign thread. */
static lua_State *g_r4_co_cp = NULL;
static lua_State *g_r4_co_pc = NULL;
static lua_State *g_r4_co_res = NULL;
static lua_State *g_r4_co_call = NULL;
static int g_r4_xco_events = 0;

static int l_r4_co_grow_cp(lua_State *co)
{
  int *mode = (int *)lua_touserdata(co, 1);
  assert(lua_checkstack(co, 512) == 1);
  for (int i = 0; i < 200; i++)
    lua_pushinteger(co, 1000 + i);
  lua_pop(co, 200);
  if (mode && *mode == 2) {
    /* Also lower cur_L->top while jit_base == NULL inside cross-coroutine cpcall! */
    lua_settop(g_L, 0);
  } else if (mode && *mode == 3) {
    /* Overflow deferred stacks (> 8 growths -> 10 entries) owned solely by foreign coroutines! */
    static const int steps[5] = { 80, 220, 600, 1500, 3500 };
    for (int s = 0; s < 5; s++) {
      assert(lua_checkstack(co, steps[s]) == 1);
      assert(lua_checkstack(g_r4_co_call, steps[s]) == 1);
    }
  } else if (mode && *mode == 4) {
    /* Overflow deferred stacks (> 8 growths on foreign coroutines) + 11th growth on cur_L + lowered top! */
    static const int steps[5] = { 90, 250, 650, 1600, 3800 };
    lua_State *tmp1 = lua_newthread(co);
    lua_State *tmp2 = lua_newthread(co);
    for (int s = 0; s < 5; s++) {
      assert(lua_checkstack(tmp1, steps[s]) == 1);
      assert(lua_checkstack(tmp2, steps[s]) == 1);
    }
    lua_settop(g_L, 0);
    assert(lua_checkstack(g_L, 1200) == 1);
    lua_settop(g_L, 0);
  }
  return 0;
}

static int32_t nat_r4_xco_itern_leaf(int32_t step)
{
  if (step == 160) {
    /* 1. Cross-coroutine lua_cpcall growing co->stack ONLY (repros dbf7b13 SIGBUS!). */
    int m = 1;
    assert(lua_cpcall(g_r4_co_cp, l_r4_co_grow_cp, &m) == 0);
    g_r4_xco_events |= 1;
  } else if (step == 161) {
    /* 2. Cross-coroutine lua_pcall growing co->stack ONLY. */
    lua_getglobal(g_r4_co_pc, "__r4_co_deep");
    lua_pushinteger(g_r4_co_pc, 35);
    assert(lua_pcall(g_r4_co_pc, 1, 1, 0) == 0);
    assert(lua_tointeger(g_r4_co_pc, -1) == 630);
    lua_pop(g_r4_co_pc, 1);
    g_r4_xco_events |= 2;
  } else if (step == 162) {
    /* 3. Cross-coroutine lua_resume growing co->stack, yielding, and resuming to completion. */
    lua_getglobal(g_r4_co_res, "__r4_co_yield_deep");
    lua_pushinteger(g_r4_co_res, 30);
    assert(lua_resume(g_r4_co_res, 1) == LUA_YIELD);
    assert(lua_tointeger(g_r4_co_res, -1) == 30);
    lua_pop(g_r4_co_res, 1);
    lua_pushinteger(g_r4_co_res, 7);
    assert(lua_resume(g_r4_co_res, 1) == 0);
    assert(lua_tointeger(g_r4_co_res, -1) == 472);
    lua_pop(g_r4_co_res, 1);
    g_r4_xco_events |= 4;
  } else if (step == 163) {
    /* 4. Cross-coroutine unprotected lua_call growing co->stack. */
    lua_getglobal(g_r4_co_call, "__r4_co_deep");
    lua_pushinteger(g_r4_co_call, 28);
    lua_call(g_r4_co_call, 1, 1);
    assert(lua_tointeger(g_r4_co_call, -1) == 406);
    lua_pop(g_r4_co_call, 1);
    g_r4_xco_events |= 8;
  } else if (step == 164) {
    /* 5. Same-thread deferred growth + lua_settop(cur_L, 0) before & inside cross-co cpcall
    ** + non-suspended lua_resume(cur_L, 0) guard! */
    int m = 2;
    assert(lua_checkstack(g_L, 256) == 1);
    lua_settop(g_L, 0);
    assert(lua_cpcall(g_r4_co_cp, l_r4_co_grow_cp, &m) == 0);
    assert(lua_resume(g_L, 0) == LUA_ERRRUN);
    lua_pop(g_L, 1);
    g_r4_xco_events |= 16;
  } else if (step == 165) {
    /* 6. Overflow deferred list (> 8 stack growths) owned solely by co. */
    int m = 3;
    assert(lua_cpcall(g_r4_co_pc, l_r4_co_grow_cp, &m) == 0);
    g_r4_xco_events |= 32;
  } else if (step == 166) {
    /* 7. Overflow deferred list (> 8 stack growths on co) + 10th growth on cur_L + lowered top! */
    int m = 4;
    assert(lua_cpcall(g_r4_co_call, l_r4_co_grow_cp, &m) == 0);
    g_r4_xco_events |= 64;
  }
  return 0;
}

static int l_r4_xco_itern_leaf(lua_State *L)
{
  (void)nat_r4_xco_itern_leaf((int32_t)luaL_checknumber(L, 1));
  return 0;
}

static int32_t nat_r4_foreign_prep_oom_leaf(int32_t iter, int32_t trig)
{
  int ran = 0;
  if (iter != trig || trig <= 0 || !g_r4_oom)
    return 0;

  /* 1. Foreign-thread lua_cpcall(co, ...) when cur_L guard growth hits OOM:
  ** must push error on co (top +1), leave cur_L intact, return LUA_ERRMEM. */
  int top0 = lua_gettop(g_r4_co_cp);
  g_r4_oom->min_sz = 256;
  g_r4_oom->fail_countdown = -1;
  int st1 = lua_cpcall(g_r4_co_cp, l_r3_cpcall_ok, &ran);
  g_r4_oom->fail_countdown = 0;
  assert(st1 == LUA_ERRMEM);
  assert(ran == 0);
  assert(lua_gettop(g_r4_co_cp) == top0 + 1);
  assert(lua_isstring(g_r4_co_cp, -1));
  lua_pop(g_r4_co_cp, 1);

  /* 2. Foreign-thread lua_pcall(co, 2, 1, 0) with sentinel at slot 1 and
  ** [fn, arg1, arg2] at slots 2..4: must replace slots 2..4 with error at slot 2! */
  lua_settop(g_r4_co_pc, 0);
  lua_pushliteral(g_r4_co_pc, "keep_below");
  lua_getglobal(g_r4_co_pc, "__r4_co_deep");
  lua_pushinteger(g_r4_co_pc, 1);
  lua_pushinteger(g_r4_co_pc, 2);
  assert(lua_gettop(g_r4_co_pc) == 4);
  g_r4_oom->fail_countdown = -1;
  int st2 = lua_pcall(g_r4_co_pc, 2, 1, 0);
  g_r4_oom->fail_countdown = 0;
  assert(st2 == LUA_ERRMEM);
  assert(lua_gettop(g_r4_co_pc) == 2);
  assert(strcmp(lua_tostring(g_r4_co_pc, 1), "keep_below") == 0);
  assert(lua_isstring(g_r4_co_pc, 2));
  lua_settop(g_r4_co_pc, 0);

  /* 3. Foreign-thread lua_resume(co, 1) when cur_L guard growth hits OOM:
  ** must mark co->status = LUA_ERRMEM, push error on co, return LUA_ERRMEM! */
  lua_settop(g_r4_co_res, 0);
  lua_getglobal(g_r4_co_res, "__r4_co_deep");
  lua_pushinteger(g_r4_co_res, 3);
  int rtop0 = lua_gettop(g_r4_co_res);
  g_r4_oom->fail_countdown = -1;
  int st3 = lua_resume(g_r4_co_res, 1);
  g_r4_oom->fail_countdown = 0;
  assert(st3 == LUA_ERRMEM);
  assert(lua_status(g_r4_co_res) == LUA_ERRMEM);
  assert(lua_gettop(g_r4_co_res) == rtop0 + 1);
  assert(lua_isstring(g_r4_co_res, -1));

  g_r4_xco_events |= 128;
  return 0;
}

static int l_r4_foreign_prep_oom_leaf(lua_State *L)
{
  (void)nat_r4_foreign_prep_oom_leaf((int32_t)luaL_checknumber(L, 1),
                                     (int32_t)luaL_checknumber(L, 2));
  return 0;
}

static void test_r4_p11_cross_coroutine_and_lowered_top_reentry(void)
{
  /* Part A & B: BC_JFUNCF root trace with BC_ITERN entered via lua_pcall(L, 2, 2, 0)
  ** so cur_L->top == cur_L->base + 2 (< live BC_ITERN slots at BASE[3..4]). */
  {
    lua_State *L = make_vm();
    SJDirectCFuncDesc d;
    g_L = L;
    g_r4_xco_events = 0;

    g_r4_co_cp = lua_newthread(L);
    g_r4_co_pc = lua_newthread(L);
    g_r4_co_res = lua_newthread(L);
    g_r4_co_call = lua_newthread(L);
    /* Root all 4 coroutines in registry so GC never collects them. */
    int ref_call = luaL_ref(L, LUA_REGISTRYINDEX);
    int ref_res = luaL_ref(L, LUA_REGISTRYINDEX);
    int ref_pc = luaL_ref(L, LUA_REGISTRYINDEX);
    int ref_cp = luaL_ref(L, LUA_REGISTRYINDEX);
    (void)ref_call; (void)ref_res; (void)ref_pc; (void)ref_cp;

    lua_pushcfunction(L, l_r4_xco_itern_leaf);
    lua_setglobal(L, "r4_xco_itern_leaf");
    memset(&d, 0, sizeof(d));
    d.lua_cfunc = l_r4_xco_itern_leaf;
    d.native_fn = (void *)nat_r4_xco_itern_leaf;
    d.nlua_args = 1;
    d.nnative_args = 1;
    d.arg_kinds[0] = SJ_DARG_INT32;
    d.ret_kind = SJ_DRET_VOID;
    assert(starvejit_register_direct_cfunc(L, &d) == 0);

    const char *script =
      "function __r4_co_deep(n)\n"
      "  if n <= 0 then return 0 end\n"
      "  local a,b,c,d,e,f = 1,2,3,4,5,6\n"
      "  return n + (a - 1) + (f - 6) + __r4_co_deep(n - 1)\n"
      "end\n"
      "function __r4_co_yield_deep(n)\n"
      "  local s = __r4_co_deep(n)\n"
      "  local bonus = coroutine.yield(n)\n"
      "  return s + bonus\n"
      "end\n"
      "local self_obj = { items = { a = 10, b = 20, c = 30, d = 40, e = 50, f = 60 } }\n"
      "local function on_update(self, dt)\n"
      "  local sum = 0\n"
      "  for k, v in pairs(self.items) do\n"
      "    r4_xco_itern_leaf(dt)\n"
      "    sum = sum + v\n"
      "  end\n"
      "  return sum, dt\n"
      "end\n"
      "return on_update, self_obj\n";
    assert(luaL_dostring(L, script) == 0);
    int self_idx = lua_gettop(L);
    int fn_idx = self_idx - 1;

    for (int step = 1; step <= 180; step++) {
      /* Reset yielded/finished g_r4_co_res if dead before step 162 */
      lua_pushvalue(L, fn_idx);
      lua_pushvalue(L, self_idx);
      lua_pushinteger(L, step);
      assert(lua_pcall(L, 2, 2, 0) == 0);
      assert(lua_tonumber(L, -2) == 210.0);
      assert(lua_tonumber(L, -1) == (double)step);
      lua_pop(L, 2);
    }
    assert(g_r4_xco_events == (1 | 2 | 4 | 8 | 16 | 32 | 64));
    lua_close(L);
  }

  /* Part C: Protected cur_L preparation OOM failure when api_L == co != cur_L! */
  {
    R4OomAlloc oom = { 0, 256, 0 };
    lua_State *L = lua_newstate(r4_oom_allocf, &oom);
    SJDirectCFuncDesc d;
    assert(L != NULL);
    luaL_openlibs(L);
    g_L = L;
    g_r4_oom = &oom;
    g_r4_xco_events = 0;

    g_r4_co_cp = lua_newthread(L);
    g_r4_co_pc = lua_newthread(L);
    g_r4_co_res = lua_newthread(L);
    int r1 = luaL_ref(L, LUA_REGISTRYINDEX);
    int r2 = luaL_ref(L, LUA_REGISTRYINDEX);
    int r3 = luaL_ref(L, LUA_REGISTRYINDEX);
    (void)r1; (void)r2; (void)r3;

    lua_pushcfunction(L, l_r4_foreign_prep_oom_leaf);
    lua_setglobal(L, "r4_foreign_prep_oom_leaf");
    memset(&d, 0, sizeof(d));
    d.lua_cfunc = l_r4_foreign_prep_oom_leaf;
    d.native_fn = (void *)nat_r4_foreign_prep_oom_leaf;
    d.nlua_args = 2;
    d.nnative_args = 2;
    d.arg_kinds[0] = SJ_DARG_INT32;
    d.arg_kinds[1] = SJ_DARG_INT32;
    d.ret_kind = SJ_DRET_VOID;
    assert(starvejit_register_direct_cfunc(L, &d) == 0);

    const char *script =
      "function __r4_co_deep(n) return n * 2 end\n"
      "local function big_frame_loop(n, trig)\n"
      "  local keep1, keep2 = 111, 222\n"
      "  local sum = 0\n"
      "  for i = 1, n do\n"
      "    r4_foreign_prep_oom_leaf(i, trig)\n"
      "    sum = sum + i + keep1\n"
      "    if i < 0 then\n"
      "      local l01,l02,l03,l04,l05,l06,l07,l08,l09,l10 = 1,2,3,4,5,6,7,8,9,10\n"
      "      local l11,l12,l13,l14,l15,l16,l17,l18,l19,l20 = 11,12,13,14,15,16,17,18,19,20\n"
      "      local l21,l22,l23,l24,l25,l26,l27,l28,l29,l30 = 21,22,23,24,25,26,27,28,29,30\n"
      "      sum = sum + l01 + l30\n"
      "    end\n"
      "  end\n"
      "  assert(keep1 == 111 and keep2 == 222)\n"
      "  return sum\n"
      "end\n"
      "assert(big_frame_loop(200, 0) == 20100 + 200 * 111)\n"
      "return big_frame_loop\n";
    assert(luaL_dostring(L, script) == 0);
    /* Warmup compiled BC_JFORL at low base without growing L->stack (maxstack=96).
    ** Now push 48 nils so base=53: 53+framesize(40)=93 < 96, while safe_top=97 >= 96! */
    for (int pad = 0; pad < 48; pad++)
      lua_pushnil(L);
    lua_pushvalue(L, 1);
    lua_pushinteger(L, 10);
    lua_pushinteger(L, 5);
    assert(lua_pcall(L, 2, 1, 0) == 0);
    assert(lua_tonumber(L, -1) == 55.0 + 10.0 * 111.0);
    assert(g_r4_xco_events == 128);
    assert(oom.failed_cnt >= 3);
    g_r4_oom = NULL;
    lua_close(L);
  }
  printf("  [PASS] test_r4_p11_cross_coroutine_and_lowered_top_reentry\n");
}

/* [R4-DST P1-2] Verify starvejit_has_child_field_ex and
** starvejit_check_components_no_field guard MM_metatable (__metatable)
** on Class(props) component & entity metatables. */
static void test_r4_dst_p12_class_props_metatable_guard(void)
{
  lua_State *L = make_vm();
  const void *mt_ptrs[64];
  uint8_t mt_states[64];
  const char *setup =
    "function r4_class_prop_index(t, k)\n"
    "  local p = rawget(t, '_')[k]\n"
    "  if p then return p[1] end\n"
    "  return getmetatable(t)[k]\n"
    "end\n"
    "mt_clean = { __index = r4_class_prop_index }\n"
    "mt_redir = {\n"
    "  __index = r4_class_prop_index,\n"
    "  __metatable = {\n"
    "    OnPhysicsWake = function() return 'pw' end,\n"
    "    OnEntityWake = function() return 'ew' end,\n"
    "    OnEntitySleep = function() return 'es' end,\n"
    "  }\n"
    "}\n"
    "mt_locked = {\n"
    "  __index = r4_class_prop_index,\n"
    "  __metatable = false,\n"
    "}\n"
    "local c_clean = setmetatable({ _ = {} }, mt_clean)\n"
    "local c_redir = setmetatable({ _ = {} }, mt_redir)\n"
    "local c_locked = setmetatable({ _ = {} }, mt_locked)\n"
    "assert(c_clean.OnPhysicsWake == nil and c_clean.OnEntityWake == nil)\n"
    "assert(type(c_redir.OnPhysicsWake) == 'function')\n"
    "assert(type(c_redir.OnEntityWake) == 'function')\n"
    "local ok_lock = pcall(function() return c_locked.OnEntityWake end)\n"
    "assert(not ok_lock)\n"
    "local comps_hash_redir = { [1] = c_clean, custom = c_redir }\n"
    "Ents = {\n"
    "  [101] = { components = { clean = c_clean } },\n"
    "  [102] = { components = { clean = c_clean, redir = c_redir } },\n"
    "  [103] = { components = { locked = c_locked } },\n"
    "  [104] = setmetatable({ _ = {}, components = { clean = c_clean } }, mt_redir),\n"
    "  [105] = { components = comps_hash_redir },\n"
    "}\n";
  assert(luaL_dostring(L, setup) == 0);

  lua_getglobal(L, "Ents");
  int ents_idx = lua_gettop(L);
  lua_getglobal(L, "r4_class_prop_index");
  int fn_idx = lua_gettop(L);
  const void *class_idx_fn = lua_topointer(L, fn_idx);
  assert(class_idx_fn != NULL);

  /* 1. starvejit_has_child_field_ex */
  assert(starvejit_has_child_field_ex(L, ents_idx, 101, "OnPhysicsWake",
                                      "components", fn_idx, "_") == 0);
  assert(starvejit_has_child_field_ex(L, ents_idx, 102, "OnPhysicsWake",
                                      "components", fn_idx, "_") == 1);
  assert(starvejit_has_child_field_ex(L, ents_idx, 103, "OnPhysicsWake",
                                      "components", fn_idx, "_") == 1);
  assert(starvejit_has_child_field_ex(L, ents_idx, 104, "OnPhysicsWake",
                                      "components", fn_idx, "_") == 1);
  assert(starvejit_has_child_field_ex(L, ents_idx, 105, "OnPhysicsWake",
                                      "components", fn_idx, "_") == 1);

  /* 2. starvejit_check_components_no_field (uncached + cached) */
  memset(mt_ptrs, 0, sizeof(mt_ptrs));
  memset(mt_states, 0, sizeof(mt_states));
  assert(starvejit_check_components_no_field(L, ents_idx, 101, "OnEntityWake", 12,
                                             class_idx_fn, mt_ptrs, mt_states, 63u) == 1);
  assert(starvejit_check_components_no_field(L, ents_idx, 101, "OnEntityWake", 12,
                                             class_idx_fn, mt_ptrs, mt_states, 63u) == 1);
  assert(starvejit_check_components_no_field(L, ents_idx, 102, "OnEntityWake", 12,
                                             class_idx_fn, mt_ptrs, mt_states, 63u) == 0);
  assert(starvejit_check_components_no_field(L, ents_idx, 103, "OnEntityWake", 12,
                                             class_idx_fn, mt_ptrs, mt_states, 63u) == 0);
  assert(starvejit_check_components_no_field(L, ents_idx, 105, "OnEntityWake", 12,
                                             class_idx_fn, mt_ptrs, mt_states, 63u) == 0);
  assert(starvejit_check_components_no_field(L, ents_idx, 102, "OnEntityWake", 12,
                                             class_idx_fn, NULL, NULL, 0u) == 0);
  assert(starvejit_check_components_no_field(L, ents_idx, 103, "OnEntityWake", 12,
                                             class_idx_fn, NULL, NULL, 0u) == 0);

  /* Verify mt_clean cached as SJ_COMP_MT_PROP (3) while mt_redir & mt_locked cached as SJ_COMP_MT_UNSAFE (2). */
  lua_getglobal(L, "mt_clean");
  const void *p_clean = lua_topointer(L, -1);
  lua_getglobal(L, "mt_redir");
  const void *p_redir = lua_topointer(L, -1);
  lua_getglobal(L, "mt_locked");
  const void *p_locked = lua_topointer(L, -1);
  uint32_t s_clean = (uint32_t)((((uintptr_t)p_clean >> 4) ^ ((uintptr_t)p_clean >> 12)) & 63u);
  uint32_t s_redir = (uint32_t)((((uintptr_t)p_redir >> 4) ^ ((uintptr_t)p_redir >> 12)) & 63u);
  uint32_t s_locked = (uint32_t)((((uintptr_t)p_locked >> 4) ^ ((uintptr_t)p_locked >> 12)) & 63u);
  if (mt_ptrs[s_clean] == p_clean)
    assert(mt_states[s_clean] == SJ_COMP_MT_PROP);
  if (mt_ptrs[s_redir] == p_redir)
    assert(mt_states[s_redir] == SJ_COMP_MT_UNSAFE);
  if (mt_ptrs[s_locked] == p_locked)
    assert(mt_states[s_locked] == SJ_COMP_MT_UNSAFE);

  lua_close(L);
  printf("  [PASS] test_r4_dst_p12_class_props_metatable_guard\n");
}

/* =========================================================================
** Round-5 P1 Regression Suite (Strictly Bounded Memory Allocator):
**   1. [R5-VM-1] lj_state_cpgrowstack preserves active FRAME_C when
**      g->sj_in_jit_ccall == 1 across both OOM and LJ_STACK_MAX overflow.
**   2. [R5-VM-2] Shared bounded frameless-cpcall L->top guard in lj_err_mem
**      (never clamping downward when L->top > maxst) and lj_state_growstack
**      n >= LJ_STACK_MAX overflow branch (never truncating API/trace slots).
**   3. [R5-VM-3] lua_resume(cur_L) checks sj_direct_reentry_guard_top_cp_slow
**      LUA_ERRMEM return and pre-pins LJ_ERR_COSUSP in cpluaopen (0 throw).
** ========================================================================= */
#define R5_OOM_CAP_BYTES   (16u * 1024u * 1024u)
#define R5_STKOV_CAP_BYTES (38u * 1024u * 1024u)

typedef struct R5BoundedAlloc {
  size_t cur_bytes;
  size_t cap_bytes;
  size_t fail_min_sz; /* 0 = disabled, >0 = fail growth >= fail_min_sz */
  int failed_cnt;
} R5BoundedAlloc;

static void *r5_bounded_allocf(void *ud, void *ptr, size_t osize, size_t nsize)
{
  R5BoundedAlloc *st = (R5BoundedAlloc *)ud;
  if (nsize == 0) {
    if (ptr && osize <= st->cur_bytes)
      st->cur_bytes -= osize;
    free(ptr);
    return NULL;
  }
  if (!ptr)
    osize = 0;
  if (nsize > osize) {
    size_t add = nsize - osize;
    if ((st->fail_min_sz > 0 && nsize >= st->fail_min_sz) ||
        st->cur_bytes + add > st->cap_bytes) {
      st->failed_cnt++;
      return NULL;
    }
    void *np = realloc(ptr, nsize);
    if (!np) {
      st->failed_cnt++;
      return NULL;
    }
    st->cur_bytes += add;
    return np;
  } else {
    void *np = realloc(ptr, nsize);
    if (np && (osize - nsize) <= st->cur_bytes)
      st->cur_bytes -= (osize - nsize);
    return np ? np : ptr;
  }
}

static R5BoundedAlloc *g_r5_oom = NULL;
static lua_State *g_r5_dead_co = NULL;
static int g_r5_events = 0;

static int l_r5_jit_ccall_probe(lua_State *L)
{
  int step = (int)lua_tointeger(L, 1);
  int tag = (int)lua_tointeger(L, 2);
  int mode = (int)lua_tointeger(L, 3);
  assert(tag == 987654);
  if (mode == 1 && step == 5 && g_r5_oom) {
    /* [R5-VM-1] OOM inside Tier-2 vm_jit_ccall lua_checkstack */
    lua_pushinteger(L, 424242);
    assert(lua_gettop(L) == 4);
    g_r5_oom->fail_min_sz = 256;
    assert(lua_checkstack(L, 2048) == 0);
    g_r5_oom->fail_min_sz = 0;
    assert(lua_gettop(L) == 4);
    assert(lua_tointeger(L, 1) == 5 && lua_tointeger(L, 2) == 987654);
    assert(lua_tointeger(L, 4) == 424242);
    lua_pop(L, 1);
    g_r5_events |= 1;
  } else if (mode == 2 && step == 5) {
    /* [R5-VM-1] LJ_STACK_MAX overflow inside Tier-2 vm_jit_ccall lua_checkstack */
    lua_pushinteger(L, 535353);
    assert(lua_gettop(L) == 4);
    assert(lua_checkstack(L, 4000) == 0);
    assert(lua_gettop(L) == 4);
    assert(lua_tointeger(L, 1) == 5 && lua_tointeger(L, 2) == 987654);
    assert(lua_tointeger(L, 4) == 535353);
    lua_pop(L, 1);
    g_r5_events |= 2;
  }
  lua_pushinteger(L, step + 1);
  return 1;
}

static int32_t nat_r5_direct_leaf(int32_t step, int32_t mode)
{
  lua_State *L = g_L;
  if (mode == 10 && step == 5) {
    /* [R5-VM-2] LJ_STACK_MAX overflow inside Direct-Bridge lua_checkstack */
    int t0 = lua_gettop(L);
    lua_pushinteger(L, 701);
    lua_pushinteger(L, 702);
    lua_pushinteger(L, 703);
    assert(lua_gettop(L) == t0 + 3);
    assert(lua_checkstack(L, 4000) == 0);
    assert(lua_gettop(L) == t0 + 3);
    assert(lua_tointeger(L, -3) == 701);
    assert(lua_tointeger(L, -2) == 702);
    assert(lua_tointeger(L, -1) == 703);
    lua_settop(L, t0);
    g_r5_events |= 4;
  } else if (mode == 20 && step == 5 && g_r5_oom) {
    /* [R5-VM-3(a)] lua_resume(cur_L) when safe_top >= maxstack fails with LUA_ERRMEM
    ** (do NOT call lua_gettop(L) before arming OOM, or lua_gettop grows L->stack first!) */
    g_r5_oom->fail_min_sz = 256;
    int st = lua_resume(L, 0);
    g_r5_oom->fail_min_sz = 0;
    assert(st == LUA_ERRMEM);
    assert(lua_isstring(L, -1) && strstr(lua_tostring(L, -1), "not enough memory") != NULL);
    lua_pop(L, 1);
    assert(!lua_isstring(L, -1)); /* verify LJ_ERR_COSUSP was NOT also pushed! */
    g_r5_events |= 8;
  } else if (mode == 30 && step == 5 && g_r5_oom) {
    /* [R5-VM-3(b)] lua_resume(cur_L) & lua_resume(dead_co) under total OOM (fail_min_sz=1)
    ** on a fresh VM that has never called lua_resume before (verifies pre-pinned LJ_ERR_COSUSP). */
    g_r5_oom->fail_min_sz = 1;
    int st1 = lua_resume(L, 0);
    int st2 = g_r5_dead_co ? lua_resume(g_r5_dead_co, 0) : -1;
    g_r5_oom->fail_min_sz = 0;
    assert(st1 == LUA_ERRRUN);
    assert(lua_isstring(L, -1) &&
           strcmp(lua_tostring(L, -1), "cannot resume non-suspended coroutine") == 0);
    lua_pop(L, 1);
    assert(st2 == LUA_ERRRUN);
    assert(lua_isstring(g_r5_dead_co, -1) &&
           strcmp(lua_tostring(g_r5_dead_co, -1), "cannot resume non-suspended coroutine") == 0);
    lua_pop(g_r5_dead_co, 1);
    g_r5_events |= 16;
  }
  return 0;
}

static int l_r5_direct_leaf(lua_State *L)
{
  (void)nat_r5_direct_leaf((int32_t)luaL_checknumber(L, 1),
                           (int32_t)luaL_checknumber(L, 2));
  return 0;
}

static void r5_lua_frame_stkov_hook(lua_State *L, lua_Debug *ar)
{
  (void)ar;
  lua_sethook(L, NULL, 0, 0);
  int t0 = lua_gettop(L);
  lua_pushinteger(L, 811);
  lua_pushinteger(L, 812);
  lua_pushinteger(L, 813);
  lua_pushinteger(L, 814);
  assert(lua_gettop(L) == t0 + 4);
  assert(lua_checkstack(L, 4000) == 0);
  assert(lua_gettop(L) == t0 + 4);
  assert(lua_tointeger(L, -4) == 811 && lua_tointeger(L, -3) == 812 &&
         lua_tointeger(L, -2) == 813 && lua_tointeger(L, -1) == 814);
  lua_settop(L, t0);
  g_r5_events |= 32;
}

static int l_r5_fill_near_maxstack(lua_State *L)
{
  /* Invoked at ~2,094,700 slots used out of LUAI_MAXSTACK=2,097,152 (~2,450 avail)
  ** via pure-Lua vararg recursion (staying well under LUAI_MAXCCALLS=200 C frames):
  ** 1) Tier-2 vm_jit_ccall probe (mode=2) hitting LJ_STACK_MAX overflow.
  ** 2) Direct-Bridge probe (mode=10) hitting LJ_STACK_MAX overflow.
  ** 3) Pure Lua frame (curr_funcisL==1, jit_base==NULL) via LUA_MASKCALL hook. */
  lua_getglobal(L, "r5_ccall_loop");
  lua_pushinteger(L, 10);
  lua_pushinteger(L, 2);
  lua_call(L, 2, 1);
  assert(lua_tointeger(L, -1) == 65);
  lua_pop(L, 1);

  lua_getglobal(L, "r5_direct_loop");
  lua_pushinteger(L, 10);
  lua_pushinteger(L, 10);
  lua_call(L, 2, 1);
  assert(lua_tointeger(L, -1) == 55 + 10 * 111);
  lua_pop(L, 1);

  lua_sethook(L, r5_lua_frame_stkov_hook, LUA_MASKCALL, 0);
  lua_getglobal(L, "r5_hook_target");
  lua_call(L, 0, 1);
  assert(lua_tointeger(L, -1) == 77);
  lua_pop(L, 1);
  return 0;
}

static void r5_lua_frame_oom_hook(lua_State *L, lua_Debug *ar)
{
  int cp_ran = 0, avail = 0;
  (void)ar;
  lua_sethook(L, NULL, 0, 0);
  assert(g_r5_oom != NULL);
  g_r5_oom->fail_min_sz = 1;
  while (avail < 4096 && lua_checkstack(L, avail + 1) == 1)
    avail++;
  assert(avail >= 4 && avail < 4096);
  for (int i = 0; i < avail - 3; i++)
    lua_pushinteger(L, 1000 + i);
  lua_pushinteger(L, 777888);
  lua_pushinteger(L, 999111); /* L->top == maxst - 1 (no incr_top growth!) */
  int top_before = lua_gettop(L);
  assert(lua_cpcall(L, l_r3_cpcall_ok, &cp_ran) == LUA_ERRMEM && cp_ran == 0); /* L->top == maxst */
  assert(lua_cpcall(L, l_r3_cpcall_ok, &cp_ran) == LUA_ERRMEM && cp_ran == 0); /* L->top == maxst + 1 > maxst! */
  int top_over_max = lua_gettop(L);
  assert(top_over_max == top_before + 2);
  /* Critical [R5-VM-2] check: lua_checkstack with L->top == maxst + 1 > maxst! */
  assert(lua_checkstack(L, 64) == 0);
  assert(lua_gettop(L) == top_over_max);
  assert(lua_isstring(L, -1) && lua_isstring(L, -2));
  assert(lua_tointeger(L, -3) == 999111 && lua_tointeger(L, -4) == 777888);
  /* Consecutive OOM lua_cpcall at L->top == maxst + 1 must also push +1 without clobbering! */
  assert(lua_cpcall(L, l_r3_cpcall_ok, &cp_ran) == LUA_ERRMEM && cp_ran == 0);
  assert(lua_gettop(L) == top_over_max + 1);
  assert(lua_isstring(L, -1) && lua_isstring(L, -2) && lua_isstring(L, -3));
  assert(lua_tointeger(L, -4) == 999111);
  g_r5_oom->fail_min_sz = 0;
  lua_settop(L, 0);
  g_r5_events |= 64;
}

static void test_r5_vm_cpgrowstack_cpcall_and_resume(void)
{
  /* Part A: [R5-VM-2] lj_err_mem frameless-cpcall when L->top > maxst (strict 16 MiB cap)
  ** inside an active LUA_OK Lua frame (curr_funcisL(L)==1 via LUA_MASKCALL hook). */
  {
    R5BoundedAlloc oom = { 0, R5_OOM_CAP_BYTES, 0, 0 };
    lua_State *L = lua_newstate(r5_bounded_allocf, &oom);
    assert(L != NULL);
    luaL_openlibs(L);
    g_r5_oom = &oom;
    g_r5_events = 0;
    assert(luaL_dostring(L, "function r5_fn_a() local a,b,c = 10,20,30; return a+b+c end") == 0);
    lua_sethook(L, r5_lua_frame_oom_hook, LUA_MASKCALL, 0);
    lua_getglobal(L, "r5_fn_a");
    assert(lua_pcall(L, 0, 1, 0) == 0);
    assert(lua_tointeger(L, -1) == 60);
    assert((g_r5_events & 64) != 0);
    g_r5_oom = NULL;
    lua_close(L);
    assert(oom.cur_bytes == 0);
  }

  /* Part B: [R5-VM-3(a)] lua_resume(cur_L) OOM check when safe_top >= maxstack &
  ** [R5-VM-3(b)] pre-pinned LJ_ERR_COSUSP under fail_min_sz=1 on a fresh VM (strict 16 MiB cap). */
  {
    R5BoundedAlloc oom = { 0, R5_OOM_CAP_BYTES, 0, 0 };
    lua_State *L = lua_newstate(r5_bounded_allocf, &oom);
    SJDirectCFuncDesc d;
    assert(L != NULL);
    luaL_openlibs(L);
    g_L = L;
    g_r5_oom = &oom;
    g_r5_events = 0;

    lua_pushcfunction(L, l_r5_direct_leaf);
    lua_setglobal(L, "r5_direct_leaf");
    memset(&d, 0, sizeof(d));
    d.lua_cfunc = l_r5_direct_leaf;
    d.native_fn = (void *)nat_r5_direct_leaf;
    d.nlua_args = 2;
    d.nnative_args = 2;
    d.arg_kinds[0] = SJ_DARG_INT32;
    d.arg_kinds[1] = SJ_DARG_INT32;
    d.ret_kind = SJ_DRET_VOID;
    assert(starvejit_register_direct_cfunc(L, &d) == 0);

    const char *script =
      "local function big_frame_loop(n, mode)\n"
      "  local keep1, keep2 = 111, 222\n"
      "  local sum = 0\n"
      "  for i = 1, n do\n"
      "    r5_direct_leaf(i, mode)\n"
      "    sum = sum + i + keep1\n"
      "    if i < 0 then\n"
      "      local l01,l02,l03,l04,l05,l06,l07,l08,l09,l10 = 1,2,3,4,5,6,7,8,9,10\n"
      "      local l11,l12,l13,l14,l15,l16,l17,l18,l19,l20 = 11,12,13,14,15,16,17,18,19,20\n"
      "      local l21,l22,l23,l24,l25,l26,l27,l28,l29,l30 = 21,22,23,24,25,26,27,28,29,30\n"
      "      sum = sum + l01 + l30\n"
      "    end\n"
      "  end\n"
      "  assert(keep1 == 111 and keep2 == 222)\n"
      "  return sum\n"
      "end\n"
      "assert(big_frame_loop(200, 0) == 20100 + 200 * 111)\n"
      "return big_frame_loop\n";
    assert(luaL_dostring(L, script) == 0);
    /* First pad 48 nils while BC_JFORL is already compiled at maxstack=96 (53+40=93 < 96,
    ** safe_top=97 >= 96) -> mode=20 hits sj_direct_reentry_guard_top_cp_slow OOM! */
    for (int pad = 0; pad < 48; pad++)
      lua_pushnil(L);
    lua_pushvalue(L, 1);
    lua_pushinteger(L, 10);
    lua_pushinteger(L, 20);
    assert(lua_pcall(L, 2, 1, 0) == 0);
    assert(lua_tointeger(L, -1) == 55 + 10 * 111);
    assert((g_r5_events & 8) != 0);
    g_r5_oom = NULL;
    lua_close(L);
    assert(oom.cur_bytes == 0);
  }

  /* Part B2: [R5-VM-3(b)] Brand-new VM where lua_resume has NEVER run yet: verify
  ** pre-pinned LJ_ERR_COSUSP succeeds under total OOM (fail_min_sz=1) with 0 throws! */
  {
    R5BoundedAlloc oom = { 0, R5_OOM_CAP_BYTES, 0, 0 };
    lua_State *L = lua_newstate(r5_bounded_allocf, &oom);
    SJDirectCFuncDesc d;
    assert(L != NULL);
    luaL_openlibs(L);
    g_L = L;
    g_r5_oom = &oom;
    g_r5_events = 0;

    assert(luaL_dostring(L,
      "r5_dead_co = coroutine.create(function() error('boom') end)\n"
      "assert(coroutine.resume(r5_dead_co) == false)\n") == 0);
    lua_getglobal(L, "r5_dead_co");
    g_r5_dead_co = lua_tothread(L, -1);
    assert(g_r5_dead_co != NULL);
    int dead_ref = luaL_ref(L, LUA_REGISTRYINDEX);
    (void)dead_ref;

    lua_pushcfunction(L, l_r5_direct_leaf);
    lua_setglobal(L, "r5_direct_leaf");
    memset(&d, 0, sizeof(d));
    d.lua_cfunc = l_r5_direct_leaf;
    d.native_fn = (void *)nat_r5_direct_leaf;
    d.nlua_args = 2;
    d.nnative_args = 2;
    d.arg_kinds[0] = SJ_DARG_INT32;
    d.arg_kinds[1] = SJ_DARG_INT32;
    d.ret_kind = SJ_DRET_VOID;
    assert(starvejit_register_direct_cfunc(L, &d) == 0);

    assert(luaL_dostring(L,
      "local function loop30(n, mode)\n"
      "  local s = 0\n"
      "  for i = 1, n do r5_direct_leaf(i, mode); s = s + i end\n"
      "  return s\n"
      "end\n"
      "assert(loop30(200, 0) == 20100)\n"
      "assert(loop30(10, 30) == 55)\n") == 0);
    assert((g_r5_events & 16) != 0);

    g_r5_dead_co = NULL;
    g_r5_oom = NULL;
    lua_close(L);
    assert(oom.cur_bytes == 0);
  }

  /* Part C: [R5-VM-1] & [R5-VM-2] Tier-2 vm_jit_ccall FRAME_C preservation (OOM + LJ_STACK_MAX
  ** overflow) and curr_funcisL frameless-cpcall LJ_STACK_MAX overflow slot preservation. */
  {
    R5BoundedAlloc oom = { 0, R5_STKOV_CAP_BYTES, 0, 0 };
    lua_State *L = lua_newstate(r5_bounded_allocf, &oom);
    SJDirectCFuncDesc d;
    assert(L != NULL);
    luaL_openlibs(L);
    g_L = L;
    g_r5_oom = &oom;
    g_r5_events = 0;

    lua_pushcfunction(L, l_r5_jit_ccall_probe);
    lua_setglobal(L, "r5_jit_ccall_probe");
    lua_pushcfunction(L, l_r5_direct_leaf);
    lua_setglobal(L, "r5_direct_leaf");
    memset(&d, 0, sizeof(d));
    d.lua_cfunc = l_r5_direct_leaf;
    d.native_fn = (void *)nat_r5_direct_leaf;
    d.nlua_args = 2;
    d.nnative_args = 2;
    d.arg_kinds[0] = SJ_DARG_INT32;
    d.arg_kinds[1] = SJ_DARG_INT32;
    d.ret_kind = SJ_DRET_VOID;
    assert(starvejit_register_direct_cfunc(L, &d) == 0);

    const char *script =
      "function r5_ccall_loop(n, mode)\n"
      "  local s = 0\n"
      "  for i = 1, n do\n"
      "    s = s + r5_jit_ccall_probe(i, 987654, mode)\n"
      "  end\n"
      "  return s\n"
      "end\n"
      "function r5_direct_loop(n, mode)\n"
      "  local keep1, keep2 = 111, 222\n"
      "  local s = 0\n"
      "  for i = 1, n do\n"
      "    r5_direct_leaf(i, mode)\n"
      "    s = s + i + keep1\n"
      "  end\n"
      "  assert(keep1 == 111 and keep2 == 222)\n"
      "  return s\n"
      "end\n"
      "function r5_hook_target()\n"
      "  local a, b = 33, 44\n"
      "  return a + b\n"
      "end\n"
      "assert(r5_ccall_loop(200, 0) == 20300)\n"
      "assert(r5_direct_loop(200, 0) == 20100 + 200 * 111)\n"
      "assert(r5_ccall_loop(10, 1) == 65)\n";
    assert(luaL_dostring(L, script) == 0);
    assert((g_r5_events & 1) != 0);

    /* Fill L near LUAI_MAXSTACK (300 * ~6,982 = ~2,094,600 slots, within LUAI_MAXCCALLS=200)
    ** via pure-Lua vararg frames and trigger LJ_STACK_MAX overflow via lua_checkstack(L, 4000)
    ** in vm_jit_ccall (mode=2), Direct-Bridge (mode=10), and pure-Lua hook frame (bit 32)! */
    lua_pushcfunction(L, l_r5_fill_near_maxstack);
    lua_setglobal(L, "r5_probe_near_maxstack");
    assert(luaL_dostring(L,
      "local pad = {}\n"
      "for i = 1, 6980 do pad[i] = false end\n"
      "local function fill_lua(rem, ...)\n"
      "  if rem > 1 then\n"
      "    local r = fill_lua(rem - 1, unpack(pad))\n"
      "    return r\n"
      "  end\n"
      "  r5_probe_near_maxstack()\n"
      "  return 0\n"
      "end\n"
      "assert(fill_lua(300, unpack(pad)) == 0)\n") == 0);
    assert((g_r5_events & (2 | 4 | 32)) == (2 | 4 | 32));

    g_r5_oom = NULL;
    lua_close(L);
    assert(oom.cur_bytes == 0);
  }
  printf("  [PASS] test_r5_vm_cpgrowstack_cpcall_and_resume\n");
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
  test_r3_hd2_direct_leaf_lua_gc_no_hang();
  test_r3_p11_cross_coroutine_resizestack();
  test_r3_p15_protected_checkstack_and_cpcall();
  test_r3_p01_hd1_unpatch_side_and_baseline_nil();
  test_r4_p01_snap_unsink_and_cpcall_oom();
  test_r4_p11_cross_coroutine_and_lowered_top_reentry();
  test_r4_dst_p12_class_props_metatable_guard();
  test_r5_vm_cpgrowstack_cpcall_and_resume();
  printf("VM_DIRECT_REENTRY_OK\n");
  return 0;
}
