/*
** C-API Conformance & Codegen Verification Suite for VM Optimization Item #3:
**   1. CCI_NOFPRCLOBBER active under LJ_HASFFI=1 (12 live XMM accumulators
**      preserved across Direct-Bridge calls, zero XMM corruption, verified MCode).
**   2. Double `test eax, eax` elimination on SJ_DRET_BOOL / SJ_DRET_OPT_NUM /
**      SJ_DRET_OPT_BOOL (single `test eax, eax; jl <retry>; je/jne <alt>` in
**      emitted x86-64 MCode + exact 1/0/-1 fallible zero-double-exec semantics).
**   3. IR_CALLXS alias barrier precision:
**      (a) Consecutive SJ_DARG_OUT3_PTR calls do NOT CSE g->sj_ccall_raw[0..2]
**          (both straight-line and across lj_opt_loop unrolling).
**      (b) Pure read-only (SJ_DCALL_PURE_READ) calls allow XLOAD CSE of
**          userdata this_ptr and TNEW bloom folding.
**      (c) Mutating (non-PURE_READ) Direct-Bridge calls STILL act as XMEM
**          barriers (reloading mutated userdata this_ptr in unrolled loops).
**      (d) Table-mutating (SJ_DARG_TAB_PTR) Direct-Bridge calls STILL act as
**          Lua table load-forwarding barriers in unrolled loops!
*/

#include <assert.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "lua.h"
#include "lauxlib.h"
#include "lualib.h"
#include "luajit.h"

#ifndef STARVEJIT_HAS_DIRECT_CFUNC
#error "STARVEJIT_HAS_DIRECT_CFUNC must be defined"
#endif

typedef struct OptObj {
  double x, y, z;
  int32_t valid;
  int32_t opt_flag;
  double opt_num;
  int32_t bail_next;
} OptObj;

typedef struct OptProxy {
  OptObj *self;
  void *tag;
} OptProxy;

static const char *g_opt_mt = "OptItem3MT";
static void *g_opt_tag = (void *)(uintptr_t)0x13572468u;
static uint64_t g_nat_hits = 0;
static uint64_t g_lua_hits = 0;
static uint64_t g_side_effects = 0;

/* GPR-only XMM-pure bool getter (SJ_DCALL_NOFPRCLOBBER | SJ_DCALL_PURE_READ). */
__attribute__((target("no-sse")))
static int32_t nat_is_valid(void *self_p)
{
  OptObj *o = (OptObj *)self_p;
  if (o->bail_next > 0) {
    o->bail_next--;
    return -1;
  }
  g_nat_hits++;
  g_side_effects++;
  return o->valid ? 1 : 0;
}

static int l_is_valid(lua_State *L)
{
  OptProxy *p = (OptProxy *)luaL_checkudata(L, 1, g_opt_mt);
  g_lua_hits++;
  g_side_effects++;
  lua_pushboolean(L, p->self && p->self->valid);
  return 1;
}

/* Pure read-only OUT3_PTR getter (writes g->sj_ccall_raw[0..2]). */
static int32_t nat_get_pos(void *self_p, double *out)
{
  OptObj *o = (OptObj *)self_p;
  g_nat_hits++;
  out[0] = o->x;
  out[1] = o->y;
  out[2] = o->z;
  return 0;
}

static int l_get_pos(lua_State *L)
{
  OptProxy *p = (OptProxy *)luaL_checkudata(L, 1, g_opt_mt);
  g_lua_hits++;
  lua_pushnumber(L, p->self->x);
  lua_pushnumber(L, p->self->y);
  lua_pushnumber(L, p->self->z);
  return 3;
}

/* Pure read-only OPT_NUM getter (exercises GE + NE/EQ test fusion too). */
static int32_t nat_get_opt_num(void *self_p, double *out)
{
  OptObj *o = (OptObj *)self_p;
  if (o->bail_next > 0) {
    o->bail_next--;
    return -1;
  }
  g_nat_hits++;
  g_side_effects++;
  if (!o->opt_flag) return 0;
  out[0] = o->opt_num;
  return 1;
}

static int l_get_opt_num(lua_State *L)
{
  OptProxy *p = (OptProxy *)luaL_checkudata(L, 1, g_opt_mt);
  g_lua_hits++;
  g_side_effects++;
  if (!p->self->opt_flag) {
    lua_pushnil(L);
  } else {
    lua_pushnumber(L, p->self->opt_num);
  }
  return 1;
}

/* Pure read-only OPT_BOOL getter (0=false, 1=true, 2=nil, -1=deopt). */
__attribute__((target("no-sse")))
static int32_t nat_get_opt_bool(void *self_p)
{
  OptObj *o = (OptObj *)self_p;
  if (o->bail_next > 0) {
    o->bail_next--;
    return -1;
  }
  g_nat_hits++;
  g_side_effects++;
  return o->opt_flag; /* 0, 1, or 2 */
}

static int l_get_opt_bool(lua_State *L)
{
  OptProxy *p = (OptProxy *)luaL_checkudata(L, 1, g_opt_mt);
  g_lua_hits++;
  g_side_effects++;
  if (p->self->opt_flag == 2) lua_pushnil(L);
  else lua_pushboolean(L, p->self->opt_flag != 0);
  return 1;
}

/* Mutating (NON-PURE_READ) Direct-Bridge helper that swaps OptProxy::self
** in C memory to point at an alternate OptObj! Tests sj_last_callxs_xmem_ref! */
static OptProxy *g_swap_proxy = NULL;
static OptObj *g_swap_a = NULL;
static OptObj *g_swap_b = NULL;

static int32_t nat_swap_this(void *self_p)
{
  g_nat_hits++;
  if (g_swap_proxy) {
    g_swap_proxy->self = (self_p == (void *)g_swap_a) ? g_swap_b : g_swap_a;
  }
  return 0;
}

static int l_swap_this(lua_State *L)
{
  OptProxy *p = (OptProxy *)luaL_checkudata(L, 1, g_opt_mt);
  g_lua_hits++;
  (void)nat_swap_this(p->self);
  return 0;
}

/* Table-mutating (SJ_DARG_TAB_PTR + SJ_DARG_LUA_STATE) Direct-Bridge helper.
** Mutates tab.x = new_val using Lua C-API without touching any other state.
** Tests sj_last_callxs_mut_ref across lj_opt_loop unrolling! */
static int32_t nat_tab_set_x(void *tab_ptr, int32_t val, lua_State *L)
{
  /* Write directly via raw Lua table mutation helper? Easier: call lua_rawset
  ** on a global reference or mutate via C! Actually let's pass the table via
  ** a registry key so we don't depend on internal GCtab layout in this C test! */
  (void)tab_ptr;
  g_nat_hits++;
  lua_getfield(L, LUA_REGISTRYINDEX, "_opt_mut_tab");
  if (!lua_istable(L, -1)) {
    lua_pop(L, 1);
    return -1;
  }
  lua_pushinteger(L, val);
  lua_setfield(L, -2, "x");
  lua_pop(L, 1);
  return 0;
}

static int l_tab_set_x(lua_State *L)
{
  luaL_checktype(L, 1, LUA_TTABLE);
  int32_t val = (int32_t)luaL_checkinteger(L, 2);
  g_lua_hits++;
  lua_pushinteger(L, val);
  lua_setfield(L, 1, "x");
  return 0;
}

static int l_set_mut_tab(lua_State *L)
{
  luaL_checktype(L, 1, LUA_TTABLE);
  lua_pushvalue(L, 1);
  lua_setfield(L, LUA_REGISTRYINDEX, "_opt_mut_tab");
  return 0;
}

static int l_set_obj_pos(lua_State *L)
{
  OptProxy *p = (OptProxy *)luaL_checkudata(L, 1, g_opt_mt);
  p->self->x = luaL_checknumber(L, 2);
  p->self->y = luaL_checknumber(L, 3);
  p->self->z = luaL_checknumber(L, 4);
  return 0;
}

static int l_set_obj_state(lua_State *L)
{
  OptProxy *p = (OptProxy *)luaL_checkudata(L, 1, g_opt_mt);
  p->self->valid = (int32_t)luaL_checkinteger(L, 2);
  p->self->opt_flag = (int32_t)luaL_checkinteger(L, 3);
  p->self->opt_num = luaL_checknumber(L, 4);
  p->self->bail_next = (int32_t)luaL_checkinteger(L, 5);
  return 0;
}

static void push_proxy(lua_State *L, OptObj *o, OptProxy **out_proxy)
{
  OptProxy *p = (OptProxy *)lua_newuserdata(L, sizeof(OptProxy));
  p->self = o;
  p->tag = g_opt_tag;
  luaL_getmetatable(L, g_opt_mt);
  lua_setmetatable(L, -2);
  if (out_proxy) *out_proxy = p;
}

static lua_State *make_vm(OptObj *oa, OptObj *ob)
{
  lua_State *L = luaL_newstate();
  assert(L != NULL);
  luaL_openlibs(L);

  luaL_newmetatable(L, g_opt_mt);
  lua_pushvalue(L, -1);
  lua_setfield(L, -2, "__index");
  lua_pushcfunction(L, l_is_valid);     lua_setfield(L, -2, "is_valid");
  lua_pushcfunction(L, l_get_pos);      lua_setfield(L, -2, "get_pos");
  lua_pushcfunction(L, l_get_opt_num);  lua_setfield(L, -2, "get_opt_num");
  lua_pushcfunction(L, l_get_opt_bool); lua_setfield(L, -2, "get_opt_bool");
  lua_pushcfunction(L, l_swap_this);    lua_setfield(L, -2, "swap_this");
  lua_pop(L, 1);

  lua_pushcfunction(L, l_tab_set_x);    lua_setglobal(L, "tab_set_x");
  lua_pushcfunction(L, l_set_mut_tab);  lua_setglobal(L, "set_mut_tab");
  lua_pushcfunction(L, l_set_obj_pos);  lua_setglobal(L, "set_obj_pos");
  lua_pushcfunction(L, l_set_obj_state);lua_setglobal(L, "set_obj_state");

  SJDirectCFuncDesc d;

  /* 1. is_valid: SJ_DRET_BOOL + SJ_DCALL_NOFPRCLOBBER | SJ_DCALL_PURE_READ */
  memset(&d, 0, sizeof(d));
  d.lua_cfunc = l_is_valid;
  d.native_fn = (void *)nat_is_valid;
  d.nlua_args = 1; d.nnative_args = 1;
  d.arg_kinds[0] = SJ_DARG_SELF_THIS;
  d.ret_kind = SJ_DRET_BOOL;
  d.flags = SJ_DCALL_NOFPRCLOBBER | SJ_DCALL_PURE_READ;
  d.ud_mt_name = g_opt_mt; d.min_ud_len = sizeof(OptProxy);
  d.tag_ofs = (uint16_t)offsetof(OptProxy, tag);
  d.this_ofs = (uint16_t)offsetof(OptProxy, self);
  d.expected_tag = g_opt_tag;
  assert(starvejit_register_direct_cfunc(L, &d) == 0);

  /* 2. get_pos: SJ_DRET_NUM3 + SJ_DCALL_PURE_READ (OUT3_PTR) */
  memset(&d, 0, sizeof(d));
  d.lua_cfunc = l_get_pos;
  d.native_fn = (void *)nat_get_pos;
  d.nlua_args = 1; d.nnative_args = 2;
  d.arg_kinds[0] = SJ_DARG_SELF_THIS;
  d.arg_kinds[1] = SJ_DARG_OUT3_PTR;
  d.ret_kind = SJ_DRET_NUM3;
  d.flags = SJ_DCALL_PURE_READ;
  d.ud_mt_name = g_opt_mt; d.min_ud_len = sizeof(OptProxy);
  d.tag_ofs = (uint16_t)offsetof(OptProxy, tag);
  d.this_ofs = (uint16_t)offsetof(OptProxy, self);
  d.expected_tag = g_opt_tag;
  assert(starvejit_register_direct_cfunc(L, &d) == 0);

  /* 3. get_opt_num: SJ_DRET_OPT_NUM + SJ_DCALL_PURE_READ */
  memset(&d, 0, sizeof(d));
  d.lua_cfunc = l_get_opt_num;
  d.native_fn = (void *)nat_get_opt_num;
  d.nlua_args = 1; d.nnative_args = 2;
  d.arg_kinds[0] = SJ_DARG_SELF_THIS;
  d.arg_kinds[1] = SJ_DARG_OUT3_PTR;
  d.ret_kind = SJ_DRET_OPT_NUM;
  d.flags = SJ_DCALL_PURE_READ;
  d.ud_mt_name = g_opt_mt; d.min_ud_len = sizeof(OptProxy);
  d.tag_ofs = (uint16_t)offsetof(OptProxy, tag);
  d.this_ofs = (uint16_t)offsetof(OptProxy, self);
  d.expected_tag = g_opt_tag;
  assert(starvejit_register_direct_cfunc(L, &d) == 0);

  /* 4. get_opt_bool: SJ_DRET_OPT_BOOL + SJ_DCALL_NOFPRCLOBBER | SJ_DCALL_PURE_READ */
  memset(&d, 0, sizeof(d));
  d.lua_cfunc = l_get_opt_bool;
  d.native_fn = (void *)nat_get_opt_bool;
  d.nlua_args = 1; d.nnative_args = 1;
  d.arg_kinds[0] = SJ_DARG_SELF_THIS;
  d.ret_kind = SJ_DRET_OPT_BOOL;
  d.flags = SJ_DCALL_NOFPRCLOBBER | SJ_DCALL_PURE_READ;
  d.ud_mt_name = g_opt_mt; d.min_ud_len = sizeof(OptProxy);
  d.tag_ofs = (uint16_t)offsetof(OptProxy, tag);
  d.this_ofs = (uint16_t)offsetof(OptProxy, self);
  d.expected_tag = g_opt_tag;
  assert(starvejit_register_direct_cfunc(L, &d) == 0);

  /* 5. swap_this: SJ_DRET_VOID, flags=0 (NON-PURE_READ -> mutates C memory!) */
  memset(&d, 0, sizeof(d));
  d.lua_cfunc = l_swap_this;
  d.native_fn = (void *)nat_swap_this;
  d.nlua_args = 1; d.nnative_args = 1;
  d.arg_kinds[0] = SJ_DARG_SELF_THIS;
  d.ret_kind = SJ_DRET_VOID;
  d.flags = 0;
  d.ud_mt_name = g_opt_mt; d.min_ud_len = sizeof(OptProxy);
  d.tag_ofs = (uint16_t)offsetof(OptProxy, tag);
  d.this_ofs = (uint16_t)offsetof(OptProxy, self);
  d.expected_tag = g_opt_tag;
  assert(starvejit_register_direct_cfunc(L, &d) == 0);

  /* 6. tab_set_x: SJ_DARG_TAB_PTR + SJ_DARG_INT32 + SJ_DARG_LUA_STATE (mutates Lua table!) */
  memset(&d, 0, sizeof(d));
  d.lua_cfunc = l_tab_set_x;
  d.native_fn = (void *)nat_tab_set_x;
  d.nlua_args = 2; d.nnative_args = 3;
  d.arg_kinds[0] = SJ_DARG_TAB_PTR;
  d.arg_kinds[1] = SJ_DARG_INT32;
  d.arg_kinds[2] = SJ_DARG_LUA_STATE;
  d.ret_kind = SJ_DRET_VOID;
  d.flags = 0;
  assert(starvejit_register_direct_cfunc(L, &d) == 0);

  push_proxy(L, oa, &g_swap_proxy);
  lua_setglobal(L, "objA");
  push_proxy(L, ob, NULL);
  lua_setglobal(L, "objB");
  g_swap_a = oa;
  g_swap_b = ob;
  return L;
}

static void run_lua(lua_State *L, const char *code)
{
  if (luaL_dostring(L, code) != 0) {
    fprintf(stderr, "LUA ERROR: %s\n", lua_tostring(L, -1));
    abort();
  }
}

/* Test 1: CCI_NOFPRCLOBBER 12-XMM live preservation + double TEST elimination in MCode */
static void test_nofpr_and_fused_test(void)
{
  OptObj oa = { 1.0, 2.0, 3.0, 1, 1, 42.5, 0 };
  OptObj ob = { 4.0, 5.0, 6.0, 0, 2, 0.0, 0 };
  lua_State *L = make_vm(&oa, &ob);

  g_nat_hits = g_lua_hits = g_side_effects = 0;
  run_lua(L,
    "local util = require('starvejit.util')\n"
    "local a1,a2,a3,a4,a5,a6,a7,a8,a9,a10,a11,a12 = 1,2,3,4,5,6,7,8,9,10,11,12\n"
    "local ok_cnt = 0\n"
    "for i = 1, 300 do\n"
    "  if objA:is_valid() then ok_cnt = ok_cnt + 1 end\n"
    "  a1=a1+0.25; a2=a2+0.5; a3=a3+0.75; a4=a4+1.0\n"
    "  a5=a5+1.25; a6=a6+1.5; a7=a7+1.75; a8=a8+2.0\n"
    "  a9=a9+2.25; a10=a10+2.5; a11=a11+2.75; a12=a12+3.0\n"
    "end\n"
    "assert(ok_cnt == 300)\n"
    "local sum = a1+a2+a3+a4+a5+a6+a7+a8+a9+a10+a11+a12\n"
    "local exp = (1+2+3+4+5+6+7+8+9+10+11+12) + 300 * (0.25*78)\n"
    "assert(math.abs(sum - exp) < 1e-9, 'XMM corruption: '..sum..' vs '..exp)\n"
    "-- Inspect trace MCode: verify NO double `test eax,eax; jl rel32; test eax,eax`!\n"
    "local found_fused = false\n"
    "for tr = 1, 8 do\n"
    "  local mc = util.tracemc(tr)\n"
    "  if mc then\n"
    "    for p = 1, #mc - 13 do\n"
    "      local b0,b1,b2,b3 = mc:byte(p, p+3)\n"
    "      if b0 == 0x85 and b1 == 0xc0 and b2 == 0x0f and b3 == 0x8c then\n"
    "        local n0,n1 = mc:byte(p+8, p+9)\n"
    "        assert(not (n0 == 0x85 and n1 == 0xc0),\n"
    "               'Found redundant double TEST eax,eax in trace #'..tr)\n"
    "        if n0 == 0x0f and (n1 == 0x84 or n1 == 0x85) then\n"
    "          found_fused = true\n"
    "        end\n"
    "      end\n"
    "    end\n"
    "  end\n"
    "end\n"
    "assert(found_fused, 'Expected fused test eax,eax + jl + je/jne in trace MCode')\n"
  );
  assert(g_nat_hits >= 200);
  assert(g_side_effects == 300);

  /* Verify fallible (-1 deopt, zero double-exec) + 0/1/2 flipping on BOOL, OPT_NUM, OPT_BOOL */
  g_nat_hits = g_lua_hits = g_side_effects = 0;
  run_lua(L,
    "local bt, bf, on_sum, on_nil, ob_t, ob_f, ob_n = 0, 0, 0, 0, 0, 0, 0\n"
    "for i = 1, 480 do\n"
    "  local bail = (i == 240 or i == 360) and 1 or 0\n"
    "  local v = (i % 2 == 0) and 1 or 0\n"
    "  local of = i % 3\n"
    "  set_obj_state(objA, v, of, i * 0.5, bail)\n"
    "  if objA:is_valid() then bt = bt + 1 else bf = bf + 1 end\n"
    "  local n = objA:get_opt_num()\n"
    "  if n then on_sum = on_sum + n else on_nil = on_nil + 1 end\n"
    "  local b = objA:get_opt_bool()\n"
    "  if b == true then ob_t = ob_t + 1 elseif b == false then ob_f = ob_f + 1 else ob_n = ob_n + 1 end\n"
    "end\n"
    "assert(bt == 240 and bf == 240)\n"
    "assert(on_nil == 160 and on_sum > 0)\n"
    "assert(ob_t == 160 and ob_f == 160 and ob_n == 160)\n"
  );
  /* Exactly 480 * 3 = 1440 logical calls -> ZERO double-execution across deopts! */
  assert(g_side_effects == 1440);
  assert(g_lua_hits >= 2); /* At least the 2 forced -1 bails hit lua fallback */
  assert(g_nat_hits >= 900);
  lua_close(L);
}

/* Test 2: IR_CALLXS alias barrier precision (OUT3_PTR, PURE_READ, XMEM mut, TAB mut) */
static void test_callxs_aliasing(void)
{
  OptObj oa = { 10.0, 20.0, 30.0, 1, 1, 1.0, 0 };
  OptObj ob = { 100.0, 200.0, 300.0, 1, 1, 2.0, 0 };
  lua_State *L = make_vm(&oa, &ob);

  /* 2A: Consecutive OUT3_PTR calls in unrolled loop MUST NOT CSE sj_ccall_raw[0..2] */
  g_nat_hits = 0;
  run_lua(L,
    "local diff_sum = 0\n"
    "for i = 1, 300 do\n"
    "  set_obj_pos(objA, i, i * 2, i * 3)\n"
    "  set_obj_pos(objB, i + 1000, i * 2 + 2000, i * 3 + 3000)\n"
    "  local ax, ay, az = objA:get_pos()\n"
    "  local bx, by, bz = objB:get_pos()\n"
    "  assert(ax == i and ay == i*2 and az == i*3, 'objA pos wrong')\n"
    "  assert(bx == i+1000 and by == i*2+2000 and bz == i*3+3000, 'objB pos CSEd!')\n"
    "  diff_sum = diff_sum + (bx - ax) + (by - ay) + (bz - az)\n"
    "end\n"
    "assert(diff_sum == 300 * 6000)\n"
  );
  assert(g_nat_hits >= 400);

  /* 2B: Pure read-only calls allow XLOAD CSE + TNEW bloom folding without blocking */
  g_nat_hits = 0;
  run_lua(L,
    "set_obj_pos(objA, 7, 8, 9)\n"
    "local s = 0\n"
    "for i = 1, 300 do\n"
    "  local t = {}\n"
    "  if objA:is_valid() then\n"
    "    local x, y, z = objA:get_pos()\n"
    "    if objA:is_valid() then\n"
    "      s = s + x + y + z + (t.missing_key or 1)\n"
    "    end\n"
    "  end\n"
    "end\n"
    "assert(s == 300 * (7 + 8 + 9 + 1))\n"
  );
  assert(g_nat_hits >= 600);

  /* 2C: Mutating (non-PURE_READ) Direct-Bridge call STILL reloads userdata this_ptr
  **     across the call inside an unrolled loop! */
  oa.x = 11.0; oa.y = 0.0; oa.z = 0.0;
  ob.x = 99.0; ob.y = 0.0; ob.z = 0.0;
  g_swap_proxy->self = &oa;
  g_nat_hits = 0;
  run_lua(L,
    "local sum_before, sum_after = 0, 0\n"
    "for i = 1, 300 do\n"
    "  local x1 = objA:get_pos()\n"
    "  objA:swap_this()\n"
    "  local x2 = objA:get_pos()\n"
    "  assert(x1 ~= x2, 'Mutating CALLXS failed to reload mutated userdata this_ptr!')\n"
    "  sum_before = sum_before + x1\n"
    "  sum_after = sum_after + x2\n"
    "end\n"
    "assert(sum_before == 150 * (11 + 99))\n"
    "assert(sum_after  == 150 * (11 + 99))\n"
  );
  assert(g_nat_hits >= 600);

  /* 2D: Table-mutating (SJ_DARG_TAB_PTR) Direct-Bridge call STILL acts as a
  **     Lua table load-forwarding barrier across lj_opt_loop unrolling! */
  g_nat_hits = 0;
  run_lua(L,
    "local t = { x = 0 }\n"
    "set_mut_tab(t)\n"
    "local acc = 0\n"
    "for i = 1, 300 do\n"
    "  t.x = i\n"
    "  local v1 = t.x\n"
    "  tab_set_x(t, i * 10)\n"
    "  local v2 = t.x\n"
    "  assert(v1 == i and v2 == i * 10,\n"
    "         'Table-mutating CALLXS load-forwarded stale t.x: '..tostring(v1)..','..tostring(v2))\n"
    "  acc = acc + v2\n"
    "end\n"
    "assert(acc == 300 * 301 / 2 * 10)\n"
  );
  assert(g_nat_hits >= 200);

  lua_close(L);
}

int main(void)
{
  test_nofpr_and_fused_test();
  test_callxs_aliasing();
  printf("OPT_TRACE_IR_C_OK\n");
  return 0;
}
