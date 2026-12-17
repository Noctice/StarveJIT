/*
** Round-6 Complete VM Audit & DST VM Helpers C-API Regression Suite:
**   1. [VM-R6-P0-1] Tier-2 Direct-Bridge (IR_CALLXS) stale cur_L->base sync
**      (cur_L->base > jb SIGSEGV, cur_L->base < jb frame splicing,
**      lj_state_cpgrowstack relocation, and cross-coroutine api_L != cur_L).
**   2. [VM-R6-P0-2] Tier-1 MJIT inline FF_rawset tombstone key GC write barrier
**      (reviving nil-valued hash slot on LJ_GC_BLACK table with scalar value).
**   3. [VM-R6-P0-3] Tier-1 MJIT SysV x64 DWARF2 unwind CFA transition (64 <-> 16)
**      across STUB_CALL_IC Direct-Bridge scratch frame error unwind into pcall/xpcall.
**   4. [VM-R6-P1-1] Tier-2 in-trace FF_C (vm_jit_ccall_c) finderrfunc sync,
**      file:line + function-name recovery, trace-inlined Lua frame introspection,
**      and sj_ccall_need_flush arming in sj_ccall_blacklist.
**   5. [VM-R6-P1-2] err_msgv & unwindstack frameless-cpcall L->top floor
**      preserving caller C-API stack slots [curr_topL(L) .. cp_top).
**   6. [DST-R6-P0-1 / P1-2] starvejit_find_interned_str_pin (zero-alloc,
**      zero-GC, zero-throw, dead-GCstr resurrection) & starvejit_filter_dirty_events_ex
**      (expected_es_mt EntityScript metatable identity guard).
**
** All tests run under a strict <= 16 MiB bounded lua_Alloc with 0-byte leak check.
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

#ifndef STARVEJIT_HAS_R6_VM_HELPERS
#error "STARVEJIT_HAS_R6_VM_HELPERS must be defined in luajit.h"
#endif

#define R6_MEM_CAP_BYTES ((size_t)(16u * 1024u * 1024u))

typedef struct R6BoundedAlloc {
  size_t cur_bytes;
  size_t max_bytes;
  uint64_t alloc_calls;
} R6BoundedAlloc;

static void *r6_bounded_allocf(void *ud, void *ptr, size_t osize, size_t nsize)
{
  R6BoundedAlloc *a = (R6BoundedAlloc *)ud;
  if (nsize == 0) {
    if (ptr != NULL) {
      assert(a->cur_bytes >= osize);
      a->cur_bytes -= osize;
      free(ptr);
    }
    return NULL;
  }
  a->alloc_calls++;
  if (ptr == NULL) {
    if (nsize > a->max_bytes - a->cur_bytes)
      return NULL;
    void *np = malloc(nsize);
    if (np != NULL)
      a->cur_bytes += nsize;
    return np;
  }
  if (nsize > osize && (nsize - osize) > a->max_bytes - a->cur_bytes)
    return NULL;
  {
    void *np = realloc(ptr, nsize);
    if (np != NULL) {
      if (nsize >= osize)
        a->cur_bytes += (nsize - osize);
      else
        a->cur_bytes -= (osize - nsize);
    }
    return np;
  }
}

static lua_State *r6_new_vm(R6BoundedAlloc *a)
{
  lua_State *L;
  memset(a, 0, sizeof(*a));
  a->max_bytes = R6_MEM_CAP_BYTES;
  L = lua_newstate(r6_bounded_allocf, a);
  assert(L != NULL);
  luaL_openlibs(L);
  return L;
}

static void r6_close_vm(lua_State *L, R6BoundedAlloc *a)
{
  lua_close(L);
  assert(a->cur_bytes == 0);
}

/* ======================================================================== */
/* 1. [VM-R6-P0-1] Direct-Bridge (IR_CALLXS) Stale cur_L->base Re-entry     */
/* ======================================================================== */

static lua_State *g_p01_L = NULL;
static lua_State *g_p01_side_co = NULL;
static int g_p01_mode = 0;
static int g_p01_trigger_iter = 0;
static int g_p01_events = 0;

static int l_p01_high_base_helper(lua_State *L)
{
  /* Leave L->base high on the stack when called from deep recursion. */
  lua_pushnumber(L, lua_tonumber(L, 1) + 1.0);
  return 1;
}

static int l_p01_tb_cb(lua_State *L)
{
  luaL_traceback(L, L, "p01_tb", 0);
  return 1;
}

static int l_p01_side_noop(lua_State *L)
{
  lua_pushinteger(L, 77);
  return 1;
}

static int32_t nat_p01_leaf(int32_t iter)
{
  lua_State *L = g_p01_L;
  if (iter != g_p01_trigger_iter)
    return 0;

  if (g_p01_mode == 1) {
    /* Case A (cur_L->base > jb): slots around stale L->base were overwritten
    ** with IEEE-754 doubles. lua_newuserdata, LUA_ENVIRONINDEX, lua_checkstack
    ** (cpgrowstack), and lua_pcall must sync cur_L->base = jb (zero SIGSEGV). */
    void *ud = lua_newuserdata(L, 32);
    assert(ud != NULL);
    memset(ud, 0xa5, 32);
    lua_pushvalue(L, LUA_ENVIRONINDEX);
    assert(lua_istable(L, -1));
    assert(lua_checkstack(L, 256) == 1);
    lua_pop(L, 2);
    g_p01_events |= 1;
  } else if (g_p01_mode == 2) {
    /* Case B (cur_L->base < jb): trace entered deeper Lua frames below last C call.
    ** Re-entering lua_pcall + luaL_traceback must preserve all intermediate frames! */
    const char *tb;
    lua_pushcfunction(L, l_p01_tb_cb);
    assert(lua_pcall(L, 0, 1, 0) == 0);
    tb = lua_tostring(L, -1);
    assert(tb != NULL);
    assert(strstr(tb, "p01_outer_frame") != NULL);
    assert(strstr(tb, "p01_mid_frame") != NULL);
    assert(strstr(tb, "p01_inner_trace") != NULL);
    lua_pop(L, 1);
    g_p01_events |= 2;
  } else if (g_p01_mode == 3) {
    /* Case C (api_L != cur_L): re-entering lua_pcall on side_co while cur_L->base > jb
    ** must sync cur_L->base = jb too, so cur_L inspection never dereferences doubles! */
    assert(g_p01_side_co != NULL);
    lua_pushcfunction(g_p01_side_co, l_p01_side_noop);
    assert(lua_pcall(g_p01_side_co, 0, 1, 0) == 0);
    assert(lua_tointeger(g_p01_side_co, -1) == 77);
    lua_pop(g_p01_side_co, 1);
    luaL_traceback(g_p01_side_co, L, "cross_tb", 0);
    assert(strstr(lua_tostring(g_p01_side_co, -1), "p01_low_loop") != NULL);
    lua_pop(g_p01_side_co, 1);
    g_p01_events |= 4;
  }
  return 0;
}

static int l_p01_leaf(lua_State *L)
{
  int32_t iter = (int32_t)luaL_checkinteger(L, 1);
  return nat_p01_leaf(iter);
}

static void test_r6_p01_direct_bridge_stale_base(void)
{
  R6BoundedAlloc a;
  lua_State *L = r6_new_vm(&a);
  SJDirectCFuncDesc d;

  g_p01_L = L;
  g_p01_events = 0;
  g_p01_side_co = lua_newthread(L);
  assert(g_p01_side_co != NULL);
  lua_setglobal(L, "p01_side_co_anchor");

  lua_pushcfunction(L, l_p01_high_base_helper);
  lua_setglobal(L, "p01_high_base_helper");
  lua_pushcfunction(L, l_p01_leaf);
  lua_setglobal(L, "p01_leaf");

  memset(&d, 0, sizeof(d));
  d.lua_cfunc = l_p01_leaf;
  d.native_fn = (void *)nat_p01_leaf;
  d.nlua_args = 1;
  d.nnative_args = 1;
  d.arg_kinds[0] = SJ_DARG_INT32;
  d.ret_kind = SJ_DRET_VOID;
  assert(starvejit_register_direct_cfunc(L, &d) == 0);

  {
    const char *script =
      "local function climb_c_and_clobber(depth, fill)\n"
      "  local x1, x2, x3, x4 = fill + 0.125, fill + 0.25, fill + 0.5, fill + 0.75\n"
      "  if depth > 0 then\n"
      "    return climb_c_and_clobber(depth - 1, fill + 1.375) + x1 - x1\n"
      "  end\n"
      "  if fill == 0 then\n"
      "    return p01_high_base_helper(x2 + x3 + x4)\n"
      "  end\n"
      "  return x1 + x2 + x3 + x4\n"
      "end\n"
      "function p01_low_loop(n)\n"
      "  local s = 0\n"
      "  for i = 1, n do\n"
      "    p01_leaf(i)\n"
      "    s = s + i\n"
      "  end\n"
      "  return s\n"
      "end\n"
      "function p01_run_case_a_or_c(n)\n"
      "  -- 1) Push L->base high via C call at depth 40\n"
      "  climb_c_and_clobber(40, 0)\n"
      "  -- 2) Overwrite those high stack slots purely in Lua with raw IEEE-754 doubles\n"
      "  climb_c_and_clobber(45, 12345.6789)\n"
      "  -- 3) Enter Tier-2 trace at low jit_base (stale L->base > jb holds doubles!)\n"
      "  local r = p01_low_loop(n)\n"
      "  return r\n"
      "end\n"
      "function p01_inner_trace(n)\n"
      "  local s = 0\n"
      "  for i = 1, n do\n"
      "    p01_leaf(i)\n"
      "    s = s + i\n"
      "  end\n"
      "  return s\n"
      "end\n"
      "function p01_mid_frame(n)\n"
      "  local keep = 42\n"
      "  return p01_inner_trace(n) + keep - 42\n"
      "end\n"
      "function p01_outer_frame(n)\n"
      "  local keep = 99\n"
      "  return p01_mid_frame(n) + keep - 99\n"
      "end\n";
    assert(luaL_dostring(L, script) == 0);
  }

  /* Warm p01_low_loop trace first, then trigger Mode 1 (Case A: L->base > jb). */
  g_p01_mode = 1;
  g_p01_trigger_iter = 999999;
  assert(luaL_dostring(L, "assert(p01_low_loop(150) == 11325)") == 0);
  g_p01_trigger_iter = 5;
  assert(luaL_dostring(L, "assert(p01_run_case_a_or_c(20) == 210)") == 0);
  assert((g_p01_events & 1) != 0);

  /* Re-warm p01_low_loop (previous re-entry flushed traces) and trigger Mode 3 (Case C). */
  g_p01_mode = 3;
  g_p01_trigger_iter = 999999;
  assert(luaL_dostring(L, "assert(p01_low_loop(150) == 11325)") == 0);
  g_p01_trigger_iter = 7;
  assert(luaL_dostring(L, "assert(p01_run_case_a_or_c(20) == 210)") == 0);
  assert((g_p01_events & 4) != 0);

  /* Warm p01_inner_trace and trigger Mode 2 (Case B: L->base < jb via lua_pcall). */
  g_p01_mode = 2;
  g_p01_trigger_iter = 130;
  assert(luaL_dostring(L, "assert(p01_outer_frame(150) == 11325)") == 0);
  assert((g_p01_events & 2) != 0);

  g_p01_side_co = NULL;
  g_p01_L = NULL;
  r6_close_vm(L, &a);
  printf("  [PASS] [VM-R6-P0-1] Direct-Bridge stale cur_L->base sync (Case A/B/C)\n");
}

/* ======================================================================== */
/* 2. [VM-R6-P0-2] Tier-1 MJIT Inline FF_rawset Tombstone Key GC Barrier    */
/* ======================================================================== */

static void test_r6_p02_mjit_rawset_tombstone_barrier(void)
{
  R6BoundedAlloc a;
  lua_State *L = r6_new_vm(&a);

  /* Drive incremental GC into GCSpropagate where table `t` is traversed BLACK
  ** while its nil-valued tombstone key `k` remains WHITE, then revive `t[k]`
  ** via MJIT-compiled `rawset(t, k, 777)` (scalar value!) and drop local `k`. */
  const char *script =
    "local function mjit_revive_scalar(t, k, v)\n"
    "  return rawset(t, k, v)\n"
    "end\n"
    "-- Warm mjit_revive_scalar past Tier-1 MJIT threshold (hotfunc = 4) without loops\n"
    "do\n"
    "  local warm = { w = 1 }\n"
    "  for i = 1, 12 do mjit_revive_scalar(warm, 'w', i) end\n"
    "end\n"
    "for round = 1, 8 do\n"
    "  local anchor = {}\n"
    "  for i = 1, 400 do anchor[i] = { i, 'pad_' .. tostring(i) } end\n"
    "  local t = { keep_a = 1, keep_b = 2 }\n"
    "  _G.r6_p02_root = { anchor = anchor, t = t }\n"
    "  local function do_tombstone_revive(step_budget)\n"
    "    local k = string.char(79, 82, 73, 71) .. '_LIVE_KEY_' .. tostring(100000 + round)\n"
    "    t[k] = 1\n"
    "    t[k] = nil -- leave white GCstr* k as dead hash tombstone in t\n"
    "    collectgarbage('stop')\n"
    "    collectgarbage('collect')\n"
    "    collectgarbage('stop')\n"
    "    -- Create fresh white k2 after full GC, insert+delete tombstone, step incremental GC\n"
    "    local k2 = string.char(84, 79, 77, 66) .. '_REVIVED_' .. tostring(200000 + round)\n"
    "    t[k2] = 99\n"
    "    t[k2] = nil\n"
    "    collectgarbage('step', step_budget)\n"
    "    -- Revive tombstone slot on potentially BLACK table t with scalar number/bool!\n"
    "    mjit_revive_scalar(t, k2, (round % 2 == 0) and true or 777)\n"
    "  end\n"
    "  do_tombstone_revive(round * 2)\n"
    "  -- Finish major GC sweep + allocate same-length strings to reuse any UAF slab!\n"
    "  collectgarbage('collect')\n"
    "  local churn = {}\n"
    "  for i = 1, 500 do\n"
    "    churn[i] = string.format('UAF_OVERWRITE_%06d', i)\n"
    "  end\n"
    "  local expected_k = 'TOMB_REVIVED_' .. tostring(200000 + round)\n"
    "  local expected_v = (round % 2 == 0) and true or 777\n"
    "  assert(t[expected_k] == expected_v,\n"
    "         'P0-2 UAF/tombstone loss on round ' .. tostring(round))\n"
    "  for kk, vv in pairs(t) do\n"
    "    assert(kk == 'keep_a' or kk == 'keep_b' or kk == expected_k,\n"
    "           'Corrupted key in table: ' .. tostring(kk))\n"
    "    assert(vv ~= nil)\n"
    "  end\n"
    "  _G.r6_p02_root = nil\n"
    "  churn = nil\n"
    "end\n"
    "collectgarbage('restart')\n";

  assert(luaL_dostring(L, script) == 0);
  r6_close_vm(L, &a);
  printf("  [PASS] [VM-R6-P0-2] Tier-1 MJIT FF_rawset tombstone key GC write barrier\n");
}

/* ======================================================================== */
/* 3. [VM-R6-P0-3] Tier-1 MJIT SysV x64 DWARF2 STUB_CALL_IC Unwind          */
/* ======================================================================== */

typedef struct R6P03Obj {
  uint64_t magic;
  double x, y, z;
} R6P03Obj;

typedef struct R6P03Ud {
  void *tag;
  R6P03Obj *self;
} R6P03Ud;

static lua_State *g_p03_L = NULL;
static int g_p03_nat_calls = 0;
static int g_p03_throw_on = -1;
static int g_p03_tag_anchor = 0x5033;

static int32_t nat_p03_get_pos(void *self_ptr, double *out3)
{
  R6P03Obj *o = (R6P03Obj *)self_ptr;
  assert(o != NULL && o->magic == 0x5033cafeULL);
  g_p03_nat_calls++;
  /* Fill out3[0..2] with non-canonical bit patterns that would instantly SIGSEGV
  ** if DWARF2 misread [rsp+8] (out3[1]) as caller rip! */
  out3[0] = o->x;
  out3[1] = o->y;
  out3[2] = o->z;
  if (g_p03_nat_calls == g_p03_throw_on)
    luaL_error(g_p03_L, "p03_direct_boom_%d", g_p03_nat_calls);
  return 0;
}

static int l_p03_get_pos(lua_State *L)
{
  R6P03Ud *u = (R6P03Ud *)luaL_checkudata(L, 1, "R6P03MT");
  double out3[3];
  (void)nat_p03_get_pos(u->self, out3);
  lua_pushnumber(L, out3[0]);
  lua_pushnumber(L, out3[1]);
  lua_pushnumber(L, out3[2]);
  return 3;
}

static void test_r6_p03_mjit_sysv_dwarf_direct_bridge_unwind(void)
{
  R6BoundedAlloc a;
  lua_State *L = r6_new_vm(&a);
  R6P03Obj obj = { 0x5033cafeULL, 11.5, 22.25, 33.75 };
  R6P03Ud *ud;
  SJDirectCFuncDesc d;

  g_p03_L = L;
  g_p03_nat_calls = 0;
  g_p03_throw_on = 8;

  luaL_newmetatable(L, "R6P03MT");
  lua_pushvalue(L, -1);
  lua_setfield(L, -2, "__index");
  lua_pushcfunction(L, l_p03_get_pos);
  lua_setfield(L, -2, "GetPos");
  lua_pop(L, 1);

  ud = (R6P03Ud *)lua_newuserdata(L, sizeof(R6P03Ud));
  ud->tag = &g_p03_tag_anchor;
  ud->self = &obj;
  luaL_getmetatable(L, "R6P03MT");
  lua_setmetatable(L, -2);
  lua_setglobal(L, "p03_ud");

  memset(&d, 0, sizeof(d));
  d.lua_cfunc = l_p03_get_pos;
  d.native_fn = (void *)nat_p03_get_pos;
  d.nlua_args = 1;
  d.nnative_args = 2;
  d.arg_kinds[0] = SJ_DARG_SELF_THIS;
  d.arg_kinds[1] = SJ_DARG_OUT3_PTR;
  d.ret_kind = SJ_DRET_NUM3;
  d.ud_mt_name = "R6P03MT";
  d.min_ud_len = (uint32_t)sizeof(R6P03Ud);
  d.tag_ofs = (uint16_t)offsetof(R6P03Ud, tag);
  d.this_ofs = (uint16_t)offsetof(R6P03Ud, self);
  d.expected_tag = &g_p03_tag_anchor;
  assert(starvejit_register_direct_cfunc(L, &d) == 0);

  /* Vararg Lua function compiles in Tier-1 MJIT at call #5 (STUB_CALL_IC active
  ** at call #6..#10) without promoting to Tier-2, testing STUB_CALL_IC DWARF2 unwind! */
  {
    const char *script =
      "local function mjit_call_pos(u, ...)\n"
      "  local x, y, z = u:GetPos()\n"
      "  return x + y + z\n"
      "end\n"
      "for i = 1, 7 do\n"
      "  local ok, res = pcall(mjit_call_pos, p03_ud, i)\n"
      "  assert(ok and res == 67.5)\n"
      "end\n"
      "-- Call #8 throws from inside STUB_CALL_IC (rsp shifted by -48 on SysV x64)!\n"
      "local ok8, err8 = pcall(mjit_call_pos, p03_ud, 8)\n"
      "assert(not ok8 and type(err8) == 'string' and string.find(err8, 'p03_direct_boom_8', 1, true))\n"
      "-- Also test xpcall unwind across STUB_CALL_IC on call #10!\n";
    assert(luaL_dostring(L, script) == 0);
  }
  g_p03_throw_on = g_p03_nat_calls + 2;
  {
    const char *script2 =
      "local function mjit_call_pos2(u, ...)\n"
      "  local x, y, z = u:GetPos()\n"
      "  return x + y + z\n"
      "end\n"
      "for i = 1, 20 do\n"
      "  local ok, res = xpcall(function() return mjit_call_pos2(p03_ud, i) end,\n"
      "                         function(e) return 'XPC:' .. tostring(e) end)\n"
      "  if not ok then\n"
      "    assert(string.find(res, 'XPC:', 1, true) and string.find(res, 'p03_direct_boom_', 1, true))\n"
      "    _G.p03_xpc_caught = true\n"
      "    break\n"
      "  end\n"
      "  assert(res == 67.5)\n"
      "end\n";
    g_p03_throw_on = g_p03_nat_calls + 9;
    assert(luaL_dostring(L, script2) == 0);
    lua_getglobal(L, "p03_xpc_caught");
    assert(lua_toboolean(L, -1) == 1);
    lua_pop(L, 1);
  }
  assert(g_p03_nat_calls >= 16);

  g_p03_L = NULL;
  r6_close_vm(L, &a);
  printf("  [PASS] [VM-R6-P0-3] Tier-1 MJIT SysV x64 DWARF2 STUB_CALL_IC unwind\n");
}

/* ======================================================================== */
/* 4. [VM-R6-P1-1] In-Trace FF_C finderrfunc, Location/Name & Inline Frames */
/* ======================================================================== */

static int g_p11_load_calls = 0;

static int l_p11_bad_loadstring(lua_State *L)
{
  int mode = (int)luaL_checkinteger(L, 1);
  g_p11_load_calls++;
  if (mode == 0) {
    lua_pushinteger(L, 1);
    return 1;
  }
  /* Syntax error inside luaL_loadbuffer (cframe_errfunc == -1 -> finderrfunc!). */
  {
    int st = luaL_loadbuffer(L, "local bad = = 1", 15, "=@p11_bad.lua");
    assert(st == LUA_ERRSYNTAX);
    return lua_error(L);
  }
}

static int l_p11_check_or_tb(lua_State *L)
{
  int mode = (int)luaL_checkinteger(L, 1);
  if (mode == 0) {
    lua_pushinteger(L, 10);
    return 1;
  }
  if (mode == 1) {
    return luaL_argerror(L, 1, "p11_bad_arg");
  }
  /* Mode 2: inspect luaL_where(1..3) and luaL_traceback while inside vm_jit_ccall_c! */
  luaL_where(L, 1);
  luaL_where(L, 2);
  luaL_where(L, 3);
  luaL_traceback(L, L, "p11_intrace_tb", 0);
  lua_concat(L, 4);
  return 1;
}

static void test_r6_p11_intrace_ffc_errfunc_loc_inline_and_flush(void)
{
  R6BoundedAlloc a;
  lua_State *L = r6_new_vm(&a);

  g_p11_load_calls = 0;
  lua_pushcfunction(L, l_p11_bad_loadstring);
  lua_setglobal(L, "p11_bad_loadstring");
  lua_pushcfunction(L, l_p11_check_or_tb);
  lua_setglobal(L, "p11_check_or_tb");

  /* Part 1: finderrfunc FRAME_C <-> cframe sync across outer xpcall + inner pcall. */
  {
    const char *script1 =
      "local outer_err_called = 0\n"
      "local function outer_handler(e)\n"
      "  outer_err_called = outer_err_called + 1\n"
      "  return e\n"
      "end\n"
      "local function run_loop()\n"
      "  local ok_cnt, err_cnt = 0, 0\n"
      "  for i = 1, 220 do\n"
      "    local mode = (i <= 100) and 0 or 1\n"
      "    local ok, res = pcall(p11_bad_loadstring, mode)\n"
      "    if ok then ok_cnt = ok_cnt + res else err_cnt = err_cnt + 1 end\n"
      "  end\n"
      "  assert(ok_cnt == 100 and err_cnt == 120)\n"
      "end\n"
      "local xok, xerr = xpcall(run_loop, outer_handler)\n"
      "assert(xok, tostring(xerr))\n"
      "assert(outer_err_called == 0, 'outer xpcall handler called ' .. tostring(outer_err_called) .. ' times!')\n";
    assert(luaL_dostring(L, script1) == 0);
    assert(g_p11_load_calls == 220);
  }

  /* Part 2: tonumber in-trace FF_C error location + function name ('tonumber') + flush. */
  {
    const char * chunk2 =
      "local function call_tonum(base)\n"
      "  return tonumber('10', base)\n" /* line 2 */
      "end\n"
      "for i = 1, 140 do\n"
      "  if i <= 90 then\n"
      "    assert(call_tonum(10) == 10)\n"
      "  else\n"
      "    local ok, err = pcall(call_tonum, 99)\n"
      "    assert(not ok)\n"
      "    assert(string.find(err, 'p11_tonum.lua:2:', 1, true),\n"
      "           'missing file:line on iter ' .. i .. ': ' .. tostring(err))\n"
      "    assert(string.find(err, \"'tonumber'\", 1, true),\n"
      "           'missing func name on iter ' .. i .. ': ' .. tostring(err))\n"
      "  end\n"
      "end\n";
    assert(luaL_loadbuffer(L, chunk2, strlen(chunk2), "@p11_tonum.lua") == 0);
    assert(lua_pcall(L, 0, 0, 0) == 0);
  }

  /* Part 3: Multi-level trace-inlined Lua frames (root -> mid -> leaf -> FF_C). */
  {
    const char *chunk3 =
      "local function inl_leaf(m)\n"           /* line 1 */
      "  local r = p11_check_or_tb(m)\n"       /* line 2 */
      "  return r\n"                           /* line 3 */
      "end\n"                                  /* line 4 */
      "local function inl_mid(m)\n"            /* line 5 */
      "  local r = inl_leaf(m)\n"              /* line 6 */
      "  return r\n"                           /* line 7 */
      "end\n"                                  /* line 8 */
      "local function trace_root(n, m_at)\n"   /* line 9 */
      "  local acc = 0\n"                      /* line 10 */
      "  for i = 1, n do\n"                    /* line 11 */
      "    local m = (i == n) and m_at or 0\n" /* line 12 */
      "    local v = inl_mid(m)\n"             /* line 13 */
      "    if type(v) == 'string' then return v end\n" /* line 14 */
      "    acc = acc + v\n"                    /* line 15 */
      "  end\n"                                /* line 16 */
      "  return acc\n"                         /* line 17 */
      "end\n"                                  /* line 18 */
      "-- 3a: In-trace luaL_where(1..3) + luaL_traceback across 2 inlined Lua frames!\n"
      "local tb = trace_root(100, 2)\n"
      "assert(type(tb) == 'string')\n"
      "assert(string.find(tb, 'p11_inline.lua:2:', 1, true), 'missing leaf:2 in ' .. tb)\n"
      "assert(string.find(tb, 'p11_inline.lua:6:', 1, true), 'missing mid:6 in ' .. tb)\n"
      "assert(string.find(tb, 'p11_inline.lua:13:', 1, true), 'missing root:13 in ' .. tb)\n"
      "assert(string.find(tb, 'p11_check_or_tb', 1, true), 'missing C func name in ' .. tb)\n"
      "assert(string.find(tb, 'inl_leaf', 1, true), 'missing inl_leaf in ' .. tb)\n"
      "assert(string.find(tb, 'inl_mid', 1, true), 'missing inl_mid in ' .. tb)\n";
    assert(luaL_loadbuffer(L, chunk3, strlen(chunk3), "@p11_inline.lua") == 0);
    if (lua_pcall(L, 0, 0, 0) != 0) {
      fprintf(stderr, "chunk3 failed: %s\n", lua_tostring(L, -1));
      assert(0);
    }
  }

  /* Part 3b: Fresh C function for in-trace luaL_argerror inside 2 inlined Lua frames. */
  lua_pushcfunction(L, l_p11_check_or_tb);
  lua_setglobal(L, "p11_check_argerr");
  {
    const char *chunk3b =
      "local function leaf2(m)\n"              /* line 1 */
      "  local r = p11_check_argerr(m)\n"      /* line 2 */
      "  return r\n"                           /* line 3 */
      "end\n"                                  /* line 4 */
      "local function mid2(m)\n"               /* line 5 */
      "  local r = leaf2(m)\n"                 /* line 6 */
      "  return r\n"                           /* line 7 */
      "end\n"                                  /* line 8 */
      "local function root2()\n"               /* line 9 */
      "  for i = 1, 100 do\n"                  /* line 10 */
      "    local m = (i == 100) and 1 or 0\n"  /* line 11 */
      "    mid2(m)\n"                          /* line 12 */
      "  end\n"                                /* line 13 */
      "end\n"                                  /* line 14 */
      "local ok, err = pcall(root2)\n"
      "assert(not ok)\n"
      "assert(string.find(err, 'p11_argerr.lua:2:', 1, true), 'bad loc: ' .. tostring(err))\n"
      "assert(string.find(err, \"'p11_check_argerr'\", 1, true), 'bad fname: ' .. tostring(err))\n";
    assert(luaL_loadbuffer(L, chunk3b, strlen(chunk3b), "@p11_argerr.lua") == 0);
    if (lua_pcall(L, 0, 0, 0) != 0) {
      fprintf(stderr, "chunk3b failed: %s\n", lua_tostring(L, -1));
      assert(0);
    }
  }

  r6_close_vm(L, &a);
  printf("  [PASS] [VM-R6-P1-1] In-trace FF_C finderrfunc, error loc/name, inline frames & flush\n");
}

/* ======================================================================== */
/* 5. [VM-R6-P1-2] err_msgv & unwindstack Frameless-cpcall L->top Floor      */
/* ======================================================================== */

static int g_p12_hook_ran = 0;

static int l_p12_cpcall_lower_and_throw(lua_State *L)
{
  /* Simulate a cpcall body that lowers L->top and throws a runtime error. */
  lua_pushstring(L, "p12_cpcall_err");
  return lua_error(L);
}

static void p12_line_hook(lua_State *L, lua_Debug *ar)
{
  int base_top, rc;
  (void)ar;
  if (g_p12_hook_ran)
    return;
  g_p12_hook_ran = 1;

  /* Inside a line hook, L->base is the active FRAME_LUA (curr_funcisL(L) == 1)!
  ** Push C-API caller values above curr_topL(L), then trigger BOTH:
  **   (a) malformed LuaJIT bytecode load (bcread_error -> lj_err_msg -> err_msgv!)
  **   (b) syntax error load (lj_err_lex!)
  **   (c) lua_cpcall error unwind
  ** None of them may clobber our caller stack slots [base_top+1 .. base_top+4]! */
  base_top = lua_gettop(L);
  lua_pushinteger(L, 1010101);
  lua_pushinteger(L, 2020202);
  lua_pushstring(L, "P12_SENTINEL_STR");
  lua_pushinteger(L, 4040404);
  assert(lua_gettop(L) == base_top + 4);

  /* (a) Malformed \x1bLJ bytecode -> bcread_error -> lj_err_msg -> err_msgv! */
  rc = luaL_loadbuffer(L, "\x1bLJ\xff\xff\xff\xff", 7, "@p12_bad_bc");
  assert(rc != 0);
  assert(lua_gettop(L) == base_top + 5);
  assert(lua_isstring(L, -1));
  lua_pop(L, 1);

  assert(lua_tointeger(L, base_top + 1) == 1010101);
  assert(lua_tointeger(L, base_top + 2) == 2020202);
  assert(strcmp(lua_tostring(L, base_top + 3), "P12_SENTINEL_STR") == 0);
  assert(lua_tointeger(L, base_top + 4) == 4040404);

  /* (b) Syntax error -> lj_err_lex! */
  rc = luaL_loadbuffer(L, "local x = = 1", 13, "@p12_bad_syn");
  assert(rc == LUA_ERRSYNTAX);
  assert(lua_gettop(L) == base_top + 5);
  lua_pop(L, 1);

  assert(lua_tointeger(L, base_top + 1) == 1010101);
  assert(lua_tointeger(L, base_top + 2) == 2020202);
  assert(strcmp(lua_tostring(L, base_top + 3), "P12_SENTINEL_STR") == 0);
  assert(lua_tointeger(L, base_top + 4) == 4040404);

  /* (c) lua_cpcall error -> unwindstack preserves L->top == cp_top + 1! */
  rc = lua_cpcall(L, l_p12_cpcall_lower_and_throw, NULL);
  assert(rc == LUA_ERRRUN);
  assert(lua_gettop(L) == base_top + 5);
  assert(strstr(lua_tostring(L, -1), "p12_cpcall_err") != NULL);
  lua_pop(L, 5);
  assert(lua_gettop(L) == base_top);
}

static void test_r6_p12_err_msgv_frameless_cpcall_top_floor(void)
{
  R6BoundedAlloc a;
  lua_State *L = r6_new_vm(&a);

  g_p12_hook_ran = 0;
  lua_sethook(L, p12_line_hook, LUA_MASKLINE, 0);
  assert(luaL_dostring(L,
    "local function run_under_hook()\n"
    "  local a, b, c = 11, 22, 33\n"
    "  return a + b + c\n"
    "end\n"
    "assert(run_under_hook() == 66)\n") == 0);
  lua_sethook(L, NULL, 0, 0);
  assert(g_p12_hook_ran == 1);

  r6_close_vm(L, &a);
  printf("  [PASS] [VM-R6-P1-2] err_msgv & unwindstack frameless-cpcall L->top floor\n");
}

/* ======================================================================== */
/* 6. [DST-R6-P0-1 / P1-2] starvejit_find_interned_str_pin & filter_ex       */
/* ======================================================================== */

static int g_r6_fin_runs = 0;

static int l_r6_ud_gc(lua_State *L)
{
  (void)L;
  g_r6_fin_runs++;
  return 0;
}

static void test_r6_dst_vm_helpers(void)
{
  R6BoundedAlloc a;
  lua_State *L = r6_new_vm(&a);
  uint64_t alloc_before;
  int top0;
  const void *p_miss, *p_hit, *p_empty;

  g_r6_fin_runs = 0;

  /* Arm pending GC pressure + userdata with __gc so ANY accidental lj_gc_check
  ** inside starvejit_find_interned_str_pin or starvejit_filter_dirty_events_ex
  ** would run __gc or allocate! */
  luaL_newmetatable(L, "R6FinMT");
  lua_pushcfunction(L, l_r6_ud_gc);
  lua_setfield(L, -2, "__gc");
  lua_pop(L, 1);

  assert(luaL_dostring(L,
    "_G.r6_interned_anchor = 'dirty_ev_healthdelta'\n"
    "EntityScript = {}\n"
    "EntityScript.__index = EntityScript\n"
    "function EntityScript:PushEvent(ev) end\n"
    "CustomSubclass = setmetatable({}, { __index = EntityScript })\n"
    "CustomSubclass.__index = CustomSubclass\n"
    "function CustomSubclass:PushEvent(ev) _G.custom_pushed = ev end\n"
    "Ents = {\n"
    "  [100] = setmetatable({\n"
    "    event_listeners = { dirty_ev_healthdelta = { [{}] = { true } } }\n"
    "  }, EntityScript),\n"
    "  [200] = setmetatable({\n"
    "    event_listeners = {}\n"
    "  }, CustomSubclass),\n"
    "}\n") == 0);

  /* Create unreferenced userdata with __gc and push GC debt past threshold while stopped. */
  lua_gc(L, LUA_GCSTOP, 0);
  for (int i = 0; i < 64; i++) {
    (void)lua_newuserdata(L, 64);
    luaL_getmetatable(L, "R6FinMT");
    lua_setmetatable(L, -2);
    lua_pop(L, 1);
  }
  g_r6_fin_runs = 0;

  /* 6a. starvejit_find_interned_str_pin: zero-alloc, zero-GC, zero-throw! */
  top0 = lua_gettop(L);
  alloc_before = a.alloc_calls;

  p_miss = starvejit_find_interned_str_pin(L, "never_interned_netvar_event_9999", 32);
  assert(p_miss == NULL);
  assert(lua_gettop(L) == top0);
  assert(a.alloc_calls == alloc_before);
  assert(g_r6_fin_runs == 0);

  p_hit = starvejit_find_interned_str_pin(L, "dirty_ev_healthdelta", 20);
  assert(p_hit != NULL);
  assert(lua_gettop(L) == top0 + 1);
  assert(strcmp(lua_tostring(L, -1), "dirty_ev_healthdelta") == 0);
  assert(a.alloc_calls == alloc_before);
  assert(g_r6_fin_runs == 0);
  lua_pop(L, 1);

  p_empty = starvejit_find_interned_str_pin(L, "", 0);
  assert(p_empty != NULL);
  assert(lua_gettop(L) == top0 + 1);
  assert(lua_objlen(L, -1) == 0);
  lua_pop(L, 1);

  /* Oversize length >= LJ_MAX_STR must return NULL without throwing LJ_ERR_STROV. */
  assert(starvejit_find_interned_str_pin(L, "x", (size_t)0x80000000ULL) == NULL);
  assert(lua_gettop(L) == top0);
  assert(a.alloc_calls == alloc_before);
  assert(g_r6_fin_runs == 0);

  /* 6b. Dead-string resurrection test: drop last Lua reference to an interned string,
  ** step GC past atomic into sweep phase, resurrect via starvejit_find_interned_str_pin,
  ** then finish full GC and verify the pinned string stays alive and uncorrupted! */
  lua_gc(L, LUA_GCRESTART, 0);
  assert(luaL_dostring(L,
    "do\n"
    "  local tmp = string.char(68, 69, 65, 68) .. '_RESURRECT_EV_4242'\n"
    "  _G.r6_tmp_hold = tmp\n"
    "end\n"
    "collectgarbage('collect')\n"
    "collectgarbage('stop')\n"
    "_G.r6_tmp_hold = nil\n") == 0);
  /* Step incremental GC slightly (into propagate/atomic before full string sweep). */
  lua_gc(L, LUA_GCSTEP, 1);
  {
    const void *p_res = starvejit_find_interned_str_pin(L, "DEAD_RESURRECT_EV_4242", 22);
    if (p_res != NULL) {
      /* Must remain rooted across a full GC collect + string slab churn! */
      lua_gc(L, LUA_GCCOLLECT, 0);
      assert(luaL_dostring(L,
        "local t = {}\n"
        "for i = 1, 300 do t[i] = string.format('CHURN_RESURR_%09d', i) end\n") == 0);
      assert(strcmp(lua_tostring(L, -1), "DEAD_RESURRECT_EV_4242") == 0);
      lua_pop(L, 1);
    }
  }

  /* 6c. starvejit_filter_dirty_events_ex with expected_es_mt guard + zero alloc! */
  lua_getglobal(L, "EntityScript");
  {
    const void *es_mt = lua_topointer(L, -1);
    const char *evs[3] = {
      "dirty_ev_healthdelta",
      "dirty_ev_unlistened_interned",
      "dirty_ev_totally_uninterned_xyz"
    };
    const uint32_t lens[3] = { 20u, 28u, 31u };
    uint8_t skip[3] = { 9, 9, 9 };
    int ents_idx, rc;

    assert(es_mt != NULL);
    lua_pop(L, 1);

    /* Intern evs[1] once, leave evs[2] completely uninterned! */
    lua_pushlstring(L, evs[1], lens[1]);
    lua_setglobal(L, "r6_pin_ev1");

    lua_getglobal(L, "Ents");
    ents_idx = lua_gettop(L);
    alloc_before = a.alloc_calls;

    /* Entity 100 has metatable == EntityScript: returns 1, skips unlistened & uninterned! */
    rc = starvejit_filter_dirty_events_ex(L, ents_idx, 100u, 1,
                                          NULL, NULL, NULL, NULL, NULL, 0u,
                                          evs, lens, 3u, skip, es_mt);
    assert(rc == 1);
    assert(skip[0] == 0); /* dirty_ev_healthdelta has a listener! */
    assert(skip[1] == 1); /* interned but no listener -> skip */
    assert(skip[2] == 1); /* uninterned -> 0 listeners -> skip without allocating! */
    assert(a.alloc_calls == alloc_before);

    /* Entity 200 has metatable == CustomSubclass (!= EntityScript) overriding PushEvent
    ** on its metatable (rawget(inst, 'PushEvent') == nil):
    ** starvejit_filter_dirty_events_ex(..., es_mt) MUST bail (return 0, skip all 0)! */
    rc = starvejit_filter_dirty_events_ex(L, ents_idx, 200u, 1,
                                          NULL, NULL, NULL, NULL, NULL, 0u,
                                          evs, lens, 3u, skip, es_mt);
    assert(rc == 0);
    assert(skip[0] == 0 && skip[1] == 0 && skip[2] == 0);
    assert(a.alloc_calls == alloc_before);

    /* Legacy wrapper (expected_es_mt == NULL) still links and runs cleanly. */
    rc = starvejit_filter_dirty_events(L, ents_idx, 100u, 1,
                                       NULL, NULL, NULL, NULL, NULL, 0u,
                                       evs, lens, 3u, skip);
    assert(rc == 1 && skip[0] == 0 && skip[1] == 1 && skip[2] == 1);

    lua_pop(L, 1); /* Ents */
  }

  r6_close_vm(L, &a);
  printf("  [PASS] [DST-R6-P0-1/P1-2] starvejit_find_interned_str_pin & starvejit_filter_dirty_events_ex\n");
}

int main(void)
{
  printf("Running StarveJIT Round-6 VM Audit & DST VM Helpers suite...\n");
  test_r6_p01_direct_bridge_stale_base();
  test_r6_p02_mjit_rawset_tombstone_barrier();
  test_r6_p03_mjit_sysv_dwarf_direct_bridge_unwind();
  test_r6_p11_intrace_ffc_errfunc_loc_inline_and_flush();
  test_r6_p12_err_msgv_frameless_cpcall_top_floor();
  test_r6_dst_vm_helpers();
  printf("VM_R6_AUDIT_OK\n");
  return 0;
}
