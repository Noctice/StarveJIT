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

/* Direct-Bridge native leaf (SJ_DRET_VOID) that unexpectedly re-enters Lua
** via lua_pcall / lua_call / lua_cpcall / lua_resume at iteration g_trigger_at.
*/
static int32_t nat_direct_trigger(int32_t iter)
{
  lua_State *L = g_L;
  g_direct_hits++;
  if (iter != g_trigger_at)
    return 0;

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

int main(void)
{
  printf("Running StarveJIT VM Direct-Reentry & luaSJ_in_jit tests...\n");
  test_setupvalue_in_direct_reentry();
  test_gc_collect_in_direct_reentry();
  test_deferred_flush_on_vm_exit_interp();
  test_unwind_depth_no_leak();
  printf("VM_DIRECT_REENTRY_OK\n");
  return 0;
}
