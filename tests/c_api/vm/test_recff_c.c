/*
** Adversarial Stress Test Suite for StarveJIT Stage B:
** Direct in-trace recording of leaf lua_CFunction calls (recff_c -> sj_jit_ccall).
*/
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <assert.h>

#include "lua.h"
#include "lauxlib.h"
#include "lualib.h"

static int g_exec_count = 0;
static int g_void_sum = 0;

static int c_reset(lua_State *L) {
  g_exec_count = 0;
  g_void_sum = 0;
  return 0;
}

static int c_get_exec(lua_State *L) {
  lua_pushinteger(L, g_exec_count);
  return 1;
}

static int c_get_void_sum(lua_State *L) {
  lua_pushinteger(L, g_void_sum);
  return 1;
}

/* 1. Void leaf C function (0 results) */
static int c_void_add(lua_State *L) {
  int a = (int)lua_tonumber(L, 1);
  int b = (int)lua_tonumber(L, 2);
  g_exec_count++;
  g_void_sum += a + b;
  return 0;
}

/* 2. Multi-return leaf C function (3 numbers, like Transform:GetWorldPosition) */
static int c_get_pos(lua_State *L) {
  double i = lua_tonumber(L, 1);
  g_exec_count++;
  lua_pushnumber(L, i * 1.5);
  lua_pushnumber(L, i * 2.5);
  lua_pushnumber(L, i * 3.5);
  return 3;
}

/* 3. Boolean alternating leaf C function (like Entity:HasTag / IsValid) */
static int c_is_even(lua_State *L) {
  int i = (int)lua_tonumber(L, 1);
  g_exec_count++;
  lua_pushboolean(L, (i & 1) == 0);
  return 1;
}

/* 4. Object-or-nil leaf C function (like Map:GetPlatformAtPoint) */
static int c_maybe_tab(lua_State *L) {
  int i = (int)lua_tonumber(L, 1);
  g_exec_count++;
  if ((i % 3) == 0) {
    lua_pushnil(L);
  } else {
    lua_pushvalue(L, 2); /* return passed table */
  }
  return 1;
}

/* 5. Polymorphic C function: changes return type at specific iterations (MUST NOT double-exec!) */
static int c_poly(lua_State *L) {
  int i = (int)lua_tonumber(L, 1);
  g_exec_count++;
  if (i <= 200) {
    lua_pushnumber(L, i * 10);
  } else if (i == 201) {
    lua_pushstring(L, "str_201");
  } else if (i == 202) {
    lua_newtable(L);
    lua_pushinteger(L, 202);
    lua_rawseti(L, -2, 1);
  } else if (i == 203) {
    lua_pushnil(L);
  } else if (i == 204) {
    lua_pushboolean(L, 0);
  } else if (i == 205) {
    lua_pushboolean(L, 1);
  } else if (i == 206) {
    lua_pushlightuserdata(L, (void *)(uintptr_t)0x12340);
  } else {
    lua_pushnumber(L, i * 10);
  }
  return 1;
}

/* 6. MULTRES result-count changing C function (including >16 results!) */
static int c_multres_var(lua_State *L) {
  int i = (int)lua_tonumber(L, 1);
  g_exec_count++;
  if (i <= 200) {
    lua_pushnumber(L, i);
    lua_pushnumber(L, i + 1);
    lua_pushnumber(L, i + 2);
    return 3;
  } else if (i == 201) {
    return 0;
  } else if (i == 202) {
    lua_pushstring(L, "one");
    return 1;
  } else if (i == 203) {
    int k;
    lua_checkstack(L, 30);
    for (k = 1; k <= 25; k++)
      lua_pushinteger(L, k * 2);
    return 25;
  } else {
    lua_pushnumber(L, i);
    lua_pushnumber(L, i + 1);
    lua_pushnumber(L, i + 2);
    return 3;
  }
}

/* 7. Table mutator C function (tests IR_CALLS heap barrier in lj_opt_mem.c) */
static int c_mutate_table(lua_State *L) {
  int i = (int)lua_tonumber(L, 2);
  g_exec_count++;
  /* Read current t.x (verifies prior HSTORE was NOT eliminated by DSE!) */
  lua_pushliteral(L, "x");
  lua_rawget(L, 1);
  int prev = (int)lua_tonumber(L, -1);
  lua_pop(L, 1);
  /* Mutate t.x = prev + 100 and t[1] = i * 7 */
  lua_pushliteral(L, "x");
  lua_pushnumber(L, prev + 100);
  lua_rawset(L, 1);
  lua_pushnumber(L, i * 7);
  lua_rawseti(L, 1, 1);
  return 0;
}

/* 8. Allocation storm inside leaf C function (tests GC suppression + as->gcsteps++) */
static int c_alloc_storm(lua_State *L) {
  int i = (int)lua_tonumber(L, 1);
  char buf[64];
  g_exec_count++;
  snprintf(buf, sizeof(buf), "alloc_str_%d_payload_abcdef", i);
  lua_createtable(L, 4, 2);
  lua_pushstring(L, buf);
  lua_rawseti(L, -2, 1);
  lua_pushinteger(L, i);
  lua_rawseti(L, -2, 2);
  return 1;
}

/* 9. Error-throwing C function (leaf for 1..200, then luaL_error at 201) */
static int c_maybe_error(lua_State *L) {
  int i = (int)lua_tonumber(L, 1);
  g_exec_count++;
  if (i == 201)
    return luaL_error(L, "boom_%d", i);
  lua_pushnumber(L, i * 2);
  return 1;
}

/* 10. Late re-entry C function: pure leaf for 1..200, then lua_pcall / lua_call! */
static int c_late_pcall(lua_State *L) {
  int i = (int)lua_tonumber(L, 1);
  g_exec_count++;
  if (i <= 200) {
    lua_pushnumber(L, i + 1);
    return 1;
  }
  /* Re-enter Lua via lua_pcall */
  lua_pushvalue(L, 2);
  lua_pushnumber(L, i);
  int rc = lua_pcall(L, 1, 1, 0);
  if (rc != 0) {
    lua_pushliteral(L, "caught:");
    lua_insert(L, -2);
    lua_concat(L, 2);
  }
  return 1;
}

static int c_late_call(lua_State *L) {
  int i = (int)lua_tonumber(L, 1);
  g_exec_count++;
  if (i <= 200) {
    lua_pushnumber(L, i + 1);
    return 1;
  }
  /* Re-enter Lua via uncaught lua_call (may succeed OR throw!) */
  lua_pushvalue(L, 2);
  lua_pushnumber(L, i);
  lua_call(L, 1, 1);
  return 1;
}

static int c_late_call_reenter(lua_State *L) {
  return c_late_call(L);
}

static int c_late_index_mm(lua_State *L) {
  int i = (int)lua_tonumber(L, 1);
  g_exec_count++;
  /* Plain table lookup for 1..200, table with Lua __index for 201+ */
  lua_getfield(L, 2, "val");
  return 1;
}

/* 11. Late stack growth (reallocates L->stack while inside sj_jit_ccall!) */
static int c_late_growstack(lua_State *L) {
  int i = (int)lua_tonumber(L, 1);
  g_exec_count++;
  if (i == 201) {
    lua_checkstack(L, 4000);
    if (lua_toboolean(L, 2))
      return luaL_error(L, "grew_and_threw");
  }
  lua_pushnumber(L, i * 3);
  return 1;
}

/* 12. Shared dispatcher C closure with lightuserdata upvalue 0 (Klei binding pattern) */
static int g_tag_a = 10, g_tag_b = 20;
static int c_dispatch(lua_State *L) {
  void *tag = lua_touserdata(L, lua_upvalueindex(1));
  double x = lua_tonumber(L, 1);
  g_exec_count++;
  if (tag == &g_tag_a) {
    lua_pushnumber(L, x + 10.0);
  } else {
    lua_pushstring(L, "dispatch_b");
  }
  return 1;
}

/* 13. Yielding C function */
static int c_yielder(lua_State *L) {
  int x = (int)lua_tonumber(L, 1);
  g_exec_count++;
  lua_pushinteger(L, x * 2);
  return lua_yield(L, 1);
}

/* 14. Late lua_gc / lua_sethook caller */
static void dummy_hook(lua_State *L, lua_Debug *ar) {
  (void)L; (void)ar;
}

static int c_late_gc_hook(lua_State *L) {
  int i = (int)lua_tonumber(L, 1);
  g_exec_count++;
  if (i == 201) {
    lua_gc(L, LUA_GCCOLLECT, 0);
  } else if (i == 202) {
    lua_sethook(L, dummy_hook, LUA_MASKCOUNT, 10000);
    lua_sethook(L, NULL, 0, 0);
  }
  lua_pushnumber(L, i + 5);
  return 1;
}

/* 15. Allocates fresh table and returns it (tests GCROOT_SJ_CCALL_TAB write barrier) */
static int c_alloc_ret(lua_State *L) {
  g_exec_count++;
  lua_createtable(L, 4, 4);
  lua_pushinteger(L, g_exec_count);
  lua_rawseti(L, -2, 1);
  return 1;
}

/* 16. Late lua_resume inside recorded leaf C function */
static int c_late_resume(lua_State *L) {
  g_exec_count++;
  if (g_exec_count == 100) {
    lua_State *co = lua_tothread(L, 1);
    int st = lua_resume(co, 0);
    lua_settop(co, 0);
    lua_pushinteger(L, st);
    return 1;
  }
  lua_pushinteger(L, g_exec_count);
  return 1;
}

/* 17. Late lua_setupvalue / lua_sethook / lua_setmetatable(basemt) inside sj_jit_ccall */
static int g_line_hits = 0;
static void line_count_hook(lua_State *L, lua_Debug *ar) {
  (void)L; (void)ar;
  g_line_hits++;
}

static int c_get_line_hits(lua_State *L) {
  lua_pushinteger(L, g_line_hits);
  return 1;
}

static int c_reset_line_hits(lua_State *L) {
  (void)L;
  g_line_hits = 0;
  return 0;
}

static int c_late_setupval(lua_State *L) {
  g_exec_count++;
  if ((int)lua_tointeger(L, 2) == 180) {
    lua_pushinteger(L, 99);
    lua_setupvalue(L, 1, 1);
  }
  return 0;
}

static int c_late_line_hook(lua_State *L) {
  g_exec_count++;
  if ((int)lua_tointeger(L, 1) == 180) {
    lua_sethook(L, line_count_hook, LUA_MASKLINE, 0);
  }
  return 0;
}

static int c_late_setbasemt(lua_State *L) {
  g_exec_count++;
  if ((int)lua_tointeger(L, 1) == 180) {
    lua_pushboolean(L, 1);
    lua_newtable(L);
    lua_setmetatable(L, -2);
    lua_pop(L, 1);
  }
  return 0;
}

/* 18. Stack inspection via lua_getstack/lua_getinfo/lua_getlocal */
static int c_inspect_stack(lua_State *L) {
  lua_Debug ar;
  g_exec_count++;
  if (lua_getstack(L, 1, &ar)) {
    const char *lname;
    int lval = -1;
    lua_getinfo(L, "nSl", &ar);
    lname = lua_getlocal(L, &ar, 1);
    if (lname) {
      lval = (int)lua_tointeger(L, -1);
      lua_pop(L, 1);
    }
    lua_pushstring(L, ar.name ? ar.name : (ar.what ? ar.what : "?"));
    lua_pushinteger(L, ar.currentline);
    lua_pushstring(L, lname ? lname : "noloc");
    lua_pushinteger(L, lval);
    return 4;
  }
  lua_pushstring(L, "none");
  lua_pushinteger(L, -1);
  lua_pushstring(L, "noloc");
  lua_pushinteger(L, -1);
  return 4;
}

/* 19. Special return values (NaN, -0.0, userdata, thread) and wild MULTRES (0..300) */
static int c_special_vals(lua_State *L) {
  int mode = (int)lua_tointeger(L, 1);
  g_exec_count++;
  if (mode == 0) {
    volatile double z = 0.0;
    lua_pushnumber(L, z / z);
    lua_pushnumber(L, -0.0);
    return 2;
  } else if (mode == 1) {
    void *ud = lua_newuserdata(L, 16);
    memset(ud, 0xAB, 16);
    lua_pushthread(L);
    return 2;
  }
  lua_pushlightuserdata(L, (void *)(uintptr_t)0x12340);
  return 1;
}

static int c_multres_wild(lua_State *L) {
  int mode = (int)lua_tointeger(L, 1);
  g_exec_count++;
  if (mode == 0) {
    lua_pushinteger(L, 11);
    lua_pushinteger(L, 22);
    return 2;
  } else if (mode == 1) {
    return 0;
  } else {
    int i;
    luaL_checkstack(L, 320, "wild");
    for (i = 1; i <= 300; i++) lua_pushinteger(L, i);
    return 300;
  }
}

/* 20. Late lua_pcall growing stack + subsequent luaL_argerror */
static int c_pcall_grow_then_err(lua_State *L) {
  g_exec_count++;
  if (g_exec_count == 100) {
    lua_getglobal(L, "__sj_grow_stack_fn");
    if (lua_pcall(L, 0, 1, 0) != 0) lua_error(L);
    lua_pop(L, 1);
    return luaL_argerror(L, 1, "post_grow_argerror");
  }
  lua_pushinteger(L, g_exec_count);
  return 1;
}

/* 21. Late luaL_loadstring inside recorded leaf C function */
static int c_late_loadstring(lua_State *L) {
  int i = (int)lua_tointeger(L, 1);
  g_exec_count++;
  if (i == 180) {
    if (luaL_loadstring(L, "return 4242") != 0) lua_error(L);
    lua_pop(L, 1);
    lua_pushinteger(L, 4242);
    return 1;
  }
  lua_pushinteger(L, i);
  return 1;
}

/* 22. All-type round-trip C function (tests unboxed sj_ccall_raw for every type + NULL lightud) */
static int c_all_types_rt(lua_State *L) {
  g_exec_count++;
  /* Args: (1)num, (2)bool, (3)nil, (4)str, (5)tab, (6)udata, (7)lightud, (8)null_lightud */
  double n = lua_tonumber(L, 1);
  int b = lua_toboolean(L, 2);
  int isnil = lua_isnil(L, 3);
  size_t slen = 0;
  const char *s = lua_tolstring(L, 4, &slen);
  int istab = lua_istable(L, 5);
  int *ud = (int *)lua_touserdata(L, 6);
  void *lud = lua_touserdata(L, 7);
  void *nlud = lua_touserdata(L, 8);
  assert(isnil && s != NULL && slen >= 1 && istab && ud != NULL);
  assert(lud == (void *)(uintptr_t)0x56780 && nlud == NULL);
  lua_pushnumber(L, n + (double)(*ud) + (double)slen);
  lua_pushboolean(L, !b);
  lua_pushnil(L);
  lua_pushvalue(L, 4);
  lua_pushvalue(L, 5);
  lua_pushvalue(L, 6);
  lua_pushlightuserdata(L, nlud);
  return 7;
}

/* 23. Helper pushing userdata and lightuserdata (including NULL lightuserdata) */
static int c_make_ud_bundle(lua_State *L) {
  int *ud = (int *)lua_newuserdata(L, sizeof(int));
  *ud = (int)lua_tointeger(L, 1);
  lua_pushlightuserdata(L, (void *)(uintptr_t)0x56780);
  lua_pushlightuserdata(L, NULL);
  return 3;
}

/* 24. Polymorphic & >7 MULTRES GC-object producer with GC step + late error unwind */
static int c_poly_gc_ext(lua_State *L) {
  int mode = (int)lua_tointeger(L, 1);
  int i = (int)lua_tointeger(L, 2);
  g_exec_count++;
  if (mode == 0) {
    /* Stable fast path: returns 2 numbers */
    lua_pushinteger(L, i);
    lua_pushinteger(L, i * 2);
    return 2;
  } else if (mode == 1) {
    /* Polymorphic >7 MULTRES returning 16 freshly allocated tables + strings! */
    int k;
    luaL_checkstack(L, 24, "poly_gc_ext");
    for (k = 1; k <= 16; k++) {
      char buf[32];
      lua_createtable(L, 2, 0);
      snprintf(buf, sizeof(buf), "g_%d_%d", i, k);
      lua_pushstring(L, buf);
      lua_rawseti(L, -2, 1);
      lua_pushinteger(L, i * 100 + k);
      lua_rawseti(L, -2, 2);
    }
    return 16;
  } else {
    /* Throw after allocating objects to verify sj_ccall_poly_flag unwind cleanup */
    lua_createtable(L, 4, 0);
    return luaL_error(L, "poly_gc_err_%d", i);
  }
}

static const char *LUA_SCRIPT =
"local T = _G.TEST_C\n"
"local function check_exec(exp, name)\n"
"  local got = T.get_exec()\n"
"  assert(got == exp, string.format('%s: exec_count=%d expected=%d (DOUBLE EXEC?)', name, got, exp))\n"
"end\n"
"\n"
"-- Test 1: Void + Multi-return + Tailcall + MULTRES in hot loops (verifies single trace, no stitch)\n"
"do\n"
"  T.reset()\n"
"  local stitch_count = 0\n"
"  local compiled_count = 0\n"
"  starvejit.attach(function(what, tr, fn, pc, otr, oex)\n"
"    if what == 'stop' then compiled_count = compiled_count + 1 end\n"
"    if what == 'abort' and tostring(otr):find('stitch') then stitch_count = stitch_count + 1 end\n"
"  end, 'trace')\n"
"  local sx, sy, sz = 0, 0, 0\n"
"  local function wrap_pos(i) return T.get_pos(i) end -- BC_CALLT -> BC_RETM!\n"
"  local function sum3(a, b, c) return a + b + c end\n"
"  local msum = 0\n"
"  for i = 1, 300 do\n"
"    T.void_add(i, 1)\n"
"    local x, y, z = wrap_pos(i)\n"
"    sx = sx + x; sy = sy + y; sz = sz + z\n"
"    msum = msum + sum3(T.get_pos(i)) -- BC_CALL B=0 -> BC_CALLM!\n"
"  end\n"
"  starvejit.attach(function() end)\n"
"  check_exec(900, 'test1_leaf')\n"
"  assert(T.get_void_sum() == 300 * 301 / 2 + 300)\n"
"  local tri = 300 * 301 / 2\n"
"  assert(sx == tri * 1.5 and sy == tri * 2.5 and sz == tri * 3.5)\n"
"  assert(msum == tri * 7.5)\n"
"  assert(compiled_count >= 1, 'Expected at least 1 compiled trace for Test 1')\n"
"  assert(stitch_count == 0, 'Expected 0 stitches for Test 1')\n"
"end\n"
"\n"
"-- Test 2: Polymorphic return types (ZERO double execution!)\n"
"do\n"
"  T.reset()\n"
"  local res = {}\n"
"  for i = 1, 250 do\n"
"    res[i] = T.poly(i)\n"
"  end\n"
"  check_exec(250, 'test2_poly')\n"
"  assert(res[1] == 10 and res[200] == 2000)\n"
"  assert(res[201] == 'str_201')\n"
"  assert(type(res[202]) == 'table' and res[202][1] == 202)\n"
"  assert(res[203] == nil)\n"
"  assert(res[204] == false)\n"
"  assert(res[205] == true)\n"
"  assert(type(res[206]) == 'userdata')\n"
"  assert(res[207] == 2070 and res[250] == 2500)\n"
"end\n"
"\n"
"-- Test 3: Boolean & obj/nil hot side-traces (status == 2)\n"
"do\n"
"  T.reset()\n"
"  local evens, odds = 0, 0\n"
"  local tabs, nils = 0, 0\n"
"  local marker = { ok = 1 }\n"
"  for i = 1, 300 do\n"
"    if T.is_even(i) then evens = evens + 1 else odds = odds + 1 end\n"
"    local mt = T.maybe_tab(i, marker)\n"
"    if mt then tabs = tabs + mt.ok else nils = nils + 1 end\n"
"  end\n"
"  check_exec(600, 'test3_alt_side')\n"
"  assert(evens == 150 and odds == 150)\n"
"  assert(tabs == 200 and nils == 100)\n"
"end\n"
"\n"
"-- Test 4: MULTRES changing result count (0, 1, 3, 25 > 16)\n"
"do\n"
"  T.reset()\n"
"  local function pack(...) return { n = select('#', ...), ... } end\n"
"  local p200, p201, p202, p203, p210\n"
"  for i = 1, 220 do\n"
"    local p = pack(T.multres_var(i))\n"
"    if i == 200 then p200 = p\n"
"    elseif i == 201 then p201 = p\n"
"    elseif i == 202 then p202 = p\n"
"    elseif i == 203 then p203 = p\n"
"    elseif i == 210 then p210 = p end\n"
"  end\n"
"  check_exec(220, 'test4_multres')\n"
"  assert(p200.n == 3 and p200[1] == 200 and p200[3] == 202)\n"
"  assert(p201.n == 0)\n"
"  assert(p202.n == 1 and p202[1] == 'one')\n"
"  assert(p203.n == 25 and p203[1] == 2 and p203[25] == 50)\n"
"  assert(p210.n == 3 and p210[1] == 210 and p210[3] == 212)\n"
"end\n"
"\n"
"-- Test 5: Heap side-effect barrier (no stale HLOAD/ALOAD forwarding or premature DSE)\n"
"do\n"
"  T.reset()\n"
"  local tbl = { 0, x = 0 }\n"
"  local sum_x, sum_a = 0, 0\n"
"  for i = 1, 250 do\n"
"    tbl.x = i\n"
"    T.mutate_table(tbl, i)\n"
"    -- tbl.x MUST be i + 100 (NOT stale i!), and tbl[1] MUST be i * 7!\n"
"    assert(tbl.x == i + 100, 'stale HLOAD across sj_jit_ccall: ' .. tostring(tbl.x))\n"
"    assert(tbl[1] == i * 7, 'stale ALOAD across sj_jit_ccall: ' .. tostring(tbl[1]))\n"
"    sum_x = sum_x + tbl.x\n"
"    sum_a = sum_a + tbl[1]\n"
"  end\n"
"  check_exec(250, 'test5_barrier')\n"
"  assert(sum_x == 250 * 251 / 2 + 25000)\n"
"  assert(sum_a == 7 * 250 * 251 / 2)\n"
"end\n"
"\n"
"-- Test 6: GC storm inside leaf C function with live trace-register allocations\n"
"do\n"
"  T.reset()\n"
"  collectgarbage('collect')\n"
"  collectgarbage('setpause', 105)\n"
"  collectgarbage('setstepmul', 400)\n"
"  local last_s = ''\n"
"  for i = 1, 5000 do\n"
"    local live_t = { tag = 'live_' .. i, v = i }\n"
"    local c_t = T.alloc_storm(i)\n"
"    assert(live_t.v == i and live_t.tag == 'live_' .. i)\n"
"    assert(c_t[2] == i and c_t[1] == 'alloc_str_' .. i .. '_payload_abcdef')\n"
"    last_s = c_t[1]\n"
"  end\n"
"  collectgarbage('setpause', 200)\n"
"  collectgarbage('setstepmul', 200)\n"
"  check_exec(5000, 'test6_gc_storm')\n"
"  assert(last_s == 'alloc_str_5000_payload_abcdef')\n"
"end\n"
"\n"
"-- Test 7: Error throwing inside sj_jit_ccall (pcall + xpcall traceback + GC restored)\n"
"do\n"
"  T.reset()\n"
"  local tb_msg = nil\n"
"  local ok, err = xpcall(function()\n"
"    local s = 0\n"
"    for i = 1, 250 do\n"
"      s = s + T.maybe_error(i)\n"
"    end\n"
"    return s\n"
"  end, function(e)\n"
"    tb_msg = debug.traceback(e, 1)\n"
"    return e\n"
"  end)\n"
"  assert(not ok and tostring(err):find('boom_201'), 'unexpected err: ' .. tostring(err))\n"
"  assert(tb_msg and tb_msg:find('boom_201'), 'missing traceback')\n"
"  check_exec(201, 'test7_error')\n"
"  -- Ensure GC is still running (threshold was not left stuck at LJ_MAX_MEM)\n"
"  collectgarbage('collect')\n"
"  local before = collectgarbage('count')\n"
"  for i = 1, 20000 do local t = { i, i+1, i+2, i+3 } end\n"
"  local after = collectgarbage('count')\n"
"  assert(after < before + 4096, 'GC appears stuck after error in sj_jit_ccall!')\n"
"end\n"
"\n"
"-- Test 8: Unexpected late Lua re-entry (lua_pcall, lua_call, __index mm)\n"
"do\n"
"  T.reset()\n"
"  local cb_ok = function(x) return x * 100 end\n"
"  local cb_err = function(x) error('inner_err_' .. x) end\n"
"  local r = {}\n"
"  for i = 1, 220 do\n"
"    r[i] = T.late_pcall(i, (i == 202) and cb_err or cb_ok)\n"
"  end\n"
"  check_exec(220, 'test8a_late_pcall')\n"
"  assert(r[200] == 201 and r[201] == 20100)\n"
"  assert(type(r[202]) == 'string' and r[202]:find('caught:') and r[202]:find('inner_err_202'))\n"
"  assert(r[220] == 22000)\n"
"\n"
"  -- Uncaught lua_call re-entry: succeeds at 201, throws at 202!\n"
"  T.reset()\n"
"  local r201 = nil\n"
"  local ok, err = pcall(function()\n"
"    for i = 1, 210 do\n"
"      local v = T.late_call(i, (i == 202) and cb_err or cb_ok)\n"
"      if i == 201 then r201 = v end\n"
"    end\n"
"  end)\n"
"  assert(not ok and tostring(err):find('inner_err_202'))\n"
"  assert(r201 == 20100)\n"
"  check_exec(202, 'test8b_late_call_throw')\n"
"\n"
"  -- Late __index metamethod re-entry\n"
"  T.reset()\n"
"  local plain = { val = 7 }\n"
"  local fancy = setmetatable({}, { __index = function(t, k) return k == 'val' and 99 or 0 end })\n"
"  local sum_mm = 0\n"
"  for i = 1, 220 do\n"
"    sum_mm = sum_mm + T.late_index_mm(i, (i <= 200) and plain or fancy)\n"
"  end\n"
"  check_exec(220, 'test8c_late_index_mm')\n"
"  assert(sum_mm == 200 * 7 + 20 * 99)\n"
"end\n"
"\n"
"-- Test 9: Unexpected late stack growth (L->stack reallocation + throw variant)\n"
"do\n"
"  T.reset()\n"
"  local s = 0\n"
"  for i = 1, 220 do\n"
"    s = s + T.late_growstack(i, false)\n"
"  end\n"
"  check_exec(220, 'test9a_growstack')\n"
"  assert(s == 3 * 220 * 221 / 2)\n"
"\n"
"  T.reset()\n"
"  local ok, err = pcall(function()\n"
"    for i = 1, 220 do\n"
"      T.late_growstack(i, true)\n"
"    end\n"
"  end)\n"
"  assert(not ok and tostring(err):find('grew_and_threw'))\n"
"  check_exec(201, 'test9b_growstack_throw')\n"
"end\n"
"\n"
"-- Test 10: Shared C dispatcher closure with distinct lightuserdata upvalue 0\n"
"do\n"
"  T.reset()\n"
"  local sa = 0\n"
"  for i = 1, 200 do\n"
"    sa = sa + T.dispatch_a(i)\n"
"    assert(T.dispatch_b(i) == 'dispatch_b')\n"
"  end\n"
"  check_exec(400, 'test10_dispatch')\n"
"  assert(sa == 200 * 201 / 2 + 2000)\n"
"end\n"
"\n"
"-- Test 11: Yielding C function inside coroutine\n"
"do\n"
"  T.reset()\n"
"  local co = coroutine.create(function()\n"
"    for i = 1, 150 do\n"
"      T.yielder(i)\n"
"    end\n"
"    return 'done'\n"
"  end)\n"
"  for i = 1, 150 do\n"
"    local ok, v = coroutine.resume(co)\n"
"    assert(ok and v == i * 2)\n"
"  end\n"
"  local ok, v = coroutine.resume(co)\n"
"  assert(ok and v == 'done')\n"
"  check_exec(150, 'test11_yield')\n"
"end\n"
"\n"
"-- Test 12: Late lua_gc / lua_sethook inside sj_jit_ccall\n"
"do\n"
"  T.reset()\n"
"  local s = 0\n"
"  for i = 1, 220 do\n"
"    s = s + T.late_gc_hook(i)\n"
"  end\n"
"  check_exec(220, 'test12_gc_hook')\n"
"  assert(s == 220 * 221 / 2 + 220 * 5)\n"
"end\n"
"\n"
"-- Test 13: Re-entrant sj_jit_ccall (nested JIT trace inside late lua_call callback)\n"
"do\n"
"  local function inner_hot(n)\n"
"    local acc = 0\n"
"    for j = 1, n do\n"
"      local x, y, z = T.get_pos(j)\n"
"      acc = acc + x + y + z\n"
"    end\n"
"    return acc\n"
"  end\n"
"  -- Pre-compile inner_hot so it enters mcode re-entrantly during late_call!\n"
"  local expected_inner = inner_hot(200)\n"
"  T.reset()\n"
"  local got_inner = 0\n"
"  for i = 1, 205 do\n"
"    local v = T.late_call_reenter(i, function(k) return inner_hot(200) + k end)\n"
"    if i == 201 then got_inner = v end\n"
"  end\n"
"  assert(got_inner == expected_inner + 201)\n"
"  -- 205 calls to late_call_reenter + 5 * 200 calls to get_pos = 1205\n"
"  check_exec(1205, 'test13_reentrant_ccall')\n"
"end\n"
"\n"
"-- Test 14: GC tri-color invariant on GCROOT_SJ_CCALL_TAB (BLACK bridge + WHITE arg/ret)\n"
"do\n"
"  T.reset()\n"
"  local function run_one(t)\n"
"    local r = T.alloc_ret(t)\n"
"    return r[1]\n"
"  end\n"
"  for i = 1, 200 do run_one({i}) end\n"
"  for round = 1, 60 do\n"
"    collectgarbage('restart')\n"
"    collectgarbage('setpause', 100)\n"
"    collectgarbage('setstepmul', 200)\n"
"    local keep = {}\n"
"    for k = 1, 40 do keep[k] = { tostring(k), {k} } end\n"
"    collectgarbage('step', 1)\n"
"    collectgarbage('step', 1)\n"
"    local v = run_one({ 'white_arg_' .. round })\n"
"    assert(v > 0)\n"
"    keep = nil\n"
"    for s = 1, 25 do collectgarbage('step', 5) end\n"
"    local junk = {}\n"
"    for k = 1, 150 do junk[k] = string.rep(string.char((k % 26) + 65), 48) end\n"
"    junk = nil\n"
"    collectgarbage('collect')\n"
"  end\n"
"  check_exec(260, 'test14_gc_ccall_tab_barrier')\n"
"end\n"
"\n"
"-- Test 15: Late lua_resume inside recorded leaf C function (cur_L & jit_base safety)\n"
"do\n"
"  T.reset()\n"
"  local co = coroutine.create(function()\n"
"    local s = 0\n"
"    for j = 1, 200 do s = s + j end\n"
"    collectgarbage('collect')\n"
"    return s\n"
"  end)\n"
"  local last = 0\n"
"  for i = 1, 120 do\n"
"    last = T.late_resume(co)\n"
"  end\n"
"  assert(coroutine.status(co) == 'dead', 'test15 status=' .. coroutine.status(co))\n"
"  assert(last == 120)\n"
"  check_exec(120, 'test15_late_resume')\n"
"end\n"
"\n"
"-- Test 16: Deferred trace flush on lua_setupvalue, lua_sethook, and basemt lua_setmetatable\n"
"do\n"
"  T.reset()\n"
"  local function make_g()\n"
"    local x = 10\n"
"    return function() return x end\n"
"  end\n"
"  local getter = make_g()\n"
"  local function hot_sum(g)\n"
"    local s = 0\n"
"    for i = 1, 200 do s = s + g() end\n"
"    return s\n"
"  end\n"
"  assert(hot_sum(getter) == 2000)\n"
"  local su = T.late_setupval\n"
"  for i = 1, 200 do su(getter, i) end\n"
"  assert(hot_sum(getter) == 19800, 'test16 setupval stale trace!')\n"
"\n"
"  local function hot_work()\n"
"    local s = 0\n"
"    for i = 1, 200 do s = s + i end\n"
"    return s\n"
"  end\n"
"  assert(hot_work() == 20100)\n"
"  T.reset_line_hits()\n"
"  local sh = T.late_line_hook\n"
"  for i = 1, 200 do sh(i) end\n"
"  local before = T.get_line_hits()\n"
"  assert(hot_work() == 20100)\n"
"  local after = T.get_line_hits()\n"
"  debug.sethook()\n"
"  assert(after - before >= 200, 'test16 line hook missed: ' .. tostring(after - before))\n"
"\n"
"  local sb = T.late_setbasemt\n"
"  for i = 1, 200 do sb(i) end\n"
"  debug.setmetatable(true, nil)\n"
"  check_exec(600, 'test16_deferred_flush')\n"
"end\n"
"\n"
"-- Test 17: lua_getstack/lua_getinfo/lua_getlocal inside C function (blacklisted, accurate frames)\n"
"do\n"
"  T.reset()\n"
"  local function inner(myarg)\n"
"    local w, l, ln, lv = T.inspect_stack()\n"
"    return w, l, ln, lv\n"
"  end\n"
"  local w0, l0, ln0, lv0 = inner(123)\n"
"  assert(w0 == 'inner' and ln0 == 'myarg' and lv0 == 123)\n"
"  for i = 1, 200 do\n"
"    local w, l, ln, lv = inner(i)\n"
"    assert(w == w0 and l == l0 and ln == ln0 and lv == i,\n"
"      string.format('test17 mismatch at %d: (%s,%s,%s,%s)', i, tostring(w), tostring(l), tostring(ln), tostring(lv)))\n"
"  end\n"
"  check_exec(201, 'test17_inspect_stack')\n"
"end\n"
"\n"
"-- Test 18: Deep recursion headroom boundary (-1 exit) & fresh coroutine 40-slot pre-grow\n"
"do\n"
"  T.reset()\n"
"  local function deep(n)\n"
"    if n <= 0 then return 0 end\n"
"    local a,b,c,d,e,f,g,h = 1,2,3,4,5,6,7,8\n"
"    local x = T.get_pos(n)\n"
"    assert(x == n * 1.5)\n"
"    return deep(n - 1) + a - a\n"
"  end\n"
"  for round = 1, 4 do deep(250) end\n"
"  check_exec(1000, 'test18_deep_recursion_zero_double_exec')\n"
"\n"
"  T.reset()\n"
"  local co = coroutine.create(function()\n"
"    local acc = 0\n"
"    for i = 1, 300 do\n"
"      local x, y, z = T.get_pos(i)\n"
"      acc = acc + x + y + z\n"
"    end\n"
"    return acc\n"
"  end)\n"
"  local ok, acc = coroutine.resume(co)\n"
"  assert(ok and acc == (300 * 301 / 2) * 7.5)\n"
"  check_exec(300, 'test18_fresh_coroutine_ccall')\n"
"end\n"
"\n"
"-- Test 19: NaN/-0.0/userdata/thread, has_alt in MULTRES, and MULTRES 2 -> 0 -> 300\n"
"do\n"
"  T.reset()\n"
"  for i = 1, 150 do\n"
"    local a, b = T.special_vals(0)\n"
"    assert(a ~= a and b == 0 and 1/b == -math.huge)\n"
"    local t = { 'P', T.special_vals(0) }\n"
"    assert(t[1] == 'P' and t[2] ~= t[2] and 1/t[3] == -math.huge)\n"
"    local u, th = T.special_vals(1)\n"
"    assert(type(u) == 'userdata' and type(th) == 'thread')\n"
"    local t2 = { T.special_vals(1) }\n"
"    assert(type(t2[1]) == 'userdata' and type(t2[2]) == 'thread')\n"
"  end\n"
"  check_exec(600, 'test19_special_vals')\n"
"\n"
"  T.reset()\n"
"  local function retm_b(i) return 'X', T.is_even(i) end\n"
"  local function retm_o(i, tb) return 'X', T.maybe_tab(i, tb) end\n"
"  local function take2(a, b) return a, b end\n"
"  for i = 1, 200 do\n"
"    local t = { 'H', T.is_even(i) }\n"
"    assert(t[1] == 'H' and t[2] == (i % 2 == 0))\n"
"    local x, y = retm_b(i)\n"
"    assert(x == 'X' and y == (i % 2 == 0))\n"
"    local p, q = take2('K', T.is_even(i))\n"
"    assert(p == 'K' and q == (i % 2 == 0))\n"
"    local tb = { v = i }\n"
"    local to = { 'H', T.maybe_tab(i, tb) }\n"
"    if i % 3 == 0 then assert(to[2] == nil) else assert(to[2].v == i) end\n"
"    local ox, oy = retm_o(i, tb)\n"
"    assert(ox == 'X')\n"
"    if i % 3 == 0 then assert(oy == nil) else assert(oy.v == i) end\n"
"  end\n"
"  check_exec(1000, 'test19_has_alt_multres')\n"
"\n"
"  T.reset()\n"
"  local function run_wild(m)\n"
"    local k1, k2, k3 = 'a', 'b', 'c'\n"
"    local t = { 'P', T.multres_wild(m) }\n"
"    assert(k1 == 'a' and k2 == 'b' and k3 == 'c')\n"
"    return t\n"
"  end\n"
"  for i = 1, 150 do\n"
"    local m = 0\n"
"    if i == 100 then m = 1 elseif i == 105 then m = 2 end\n"
"    local t = run_wild(m)\n"
"    if m == 0 then assert(#t == 3 and t[1] == 'P' and t[2] == 11 and t[3] == 22)\n"
"    elseif m == 1 then assert(#t == 1 and t[1] == 'P')\n"
"    else assert(#t == 301 and t[1] == 'P' and t[2] == 1 and t[301] == 300) end\n"
"  end\n"
"  check_exec(150, 'test19_multres_wild')\n"
"end\n"
"\n"
"-- Test 20: Late lua_pcall growing stack + subsequent luaL_argerror (jit_base relocation)\n"
"do\n"
"  T.reset()\n"
"  _G.__sj_grow_stack_fn = function()\n"
"    local function deep(n)\n"
"      if n == 0 then return 1 end\n"
"      local a,b,c,d,e,f = n,n,n,n,n,n\n"
"      return deep(n - 1) + a - a\n"
"    end\n"
"    return deep(400)\n"
"  end\n"
"  local ok, err = pcall(function()\n"
"    local s = 0\n"
"    for i = 1, 150 do\n"
"      s = s + T.pcall_grow_then_err(i)\n"
"    end\n"
"    return s\n"
"  end)\n"
"  _G.__sj_grow_stack_fn = nil\n"
"  assert(not ok and tostring(err):find('post_grow_argerror', 1, true))\n"
"  check_exec(100, 'test20_pcall_grow_then_err')\n"
"end\n"
"\n"
"-- Test 21: Late luaL_loadstring inside recorded leaf C function\n"
"do\n"
"  T.reset()\n"
"  local got180 = 0\n"
"  for i = 1, 200 do\n"
"    local v = T.late_loadstring(i)\n"
"    if i == 180 then got180 = v else assert(v == i) end\n"
"  end\n"
"  assert(got180 == 4242)\n"
"  check_exec(200, 'test21_late_loadstring')\n"
"end\n"
"\n"
"-- Test 22 (Track B3): recff_c inside side trace AFTER IR_RETF (J->retdepth > 0, zero stitches!)\n"
"do\n"
"  T.reset()\n"
"  local function inner_hot(n)\n"
"    local s = 0\n"
"    for i = 1, n do s = s + i end\n"
"    return s\n"
"  end\n"
"  local function outer_retf_ccall(k)\n"
"    local a = inner_hot(70)\n"
"    -- Side trace exiting inner_hot returns via IR_RETF (retdepth=1) then calls leaf C funcs!\n"
"    local x, y, z = T.get_pos(k)\n"
"    local ev = T.is_even(k)\n"
"    T.void_add(k, ev and 1 or 0)\n"
"    return a + x + y + z\n"
"  end\n"
"  local prof = starvejit.profiler\n"
"  assert(prof.start({ sample_us = 0, alloc_bytes = 0 }) == true)\n"
"  local tot = 0\n"
"  for k = 1, 200 do\n"
"    tot = tot + outer_retf_ccall(k)\n"
"  end\n"
"  local sum = prof.stop()\n"
"  -- Exact check: 200 calls * 3 leaf C functions = 600\n"
"  check_exec(600, 'test22_retdepth_ccall')\n"
"  assert(tot == 200 * (70 * 71 / 2) + 7.5 * (200 * 201 / 2))\n"
"  assert(sum.jit.compiles >= 2 and sum.jit.aborts == 0,\n"
"    string.format('test22 expected >=2 compiles and 0 aborts, got c=%d a=%d', sum.jit.compiles, sum.jit.aborts))\n"
"end\n"
"\n"
"-- Test 23 (Track B3): Unboxed sj_ccall_raw all-type round-trip (incl. full udata & NULL lightud)\n"
"do\n"
"  T.reset()\n"
"  local ud, lud, nlud = T.make_ud_bundle(33)\n"
"  local tb = { k = 99 }\n"
"  local s_acc = 0\n"
"  for i = 1, 250 do\n"
"    local b = (i % 2 == 0)\n"
"    local str = (i % 2 == 0) and 'abcd' or 'xyz'\n"
"    local r1, r2, r3, r4, r5, r6, r7 = T.all_types_rt(i, b, nil, str, tb, ud, lud, nlud)\n"
"    assert(r1 == i + 33 + #str)\n"
"    assert(r2 == (not b))\n"
"    assert(r3 == nil)\n"
"    assert(r4 == str)\n"
"    assert(r5 == tb and r5.k == 99)\n"
"    assert(r6 == ud)\n"
"    assert(r7 == nlud)\n"
"    s_acc = s_acc + r1\n"
"  end\n"
"  check_exec(250, 'test23_all_types_raw')\n"
"  assert(s_acc > 0)\n"
"end\n"
"\n"
"-- Test 24 (Track B3): sj_ccall_poly + >7 MULTRES sj_ccall_poly_ext GC rooting & error unwind\n"
"do\n"
"  T.reset()\n"
"  local function pack_ext(mode, i)\n"
"    return { T.poly_gc_ext(mode, i) }\n"
"  end\n"
"  local errs = 0\n"
"  for i = 1, 260 do\n"
"    local mode = 0\n"
"    if i == 150 or i == 180 or i == 210 then mode = 1\n"
"    elseif i == 165 or i == 225 then mode = 2 end\n"
"    local ok, res = pcall(pack_ext, mode, i)\n"
"    if mode == 2 then\n"
"      assert(not ok and tostring(res):find('poly_gc_err_' .. i, 1, true))\n"
"      errs = errs + 1\n"
"    else\n"
"      assert(ok)\n"
"      if mode == 0 then\n"
"        assert(#res == 2 and res[1] == i and res[2] == i * 2)\n"
"      else\n"
"        assert(#res == 16)\n"
"        for k = 1, 16 do\n"
"          assert(res[k][1] == ('g_' .. i .. '_' .. k) and res[k][2] == i * 100 + k)\n"
"        end\n"
"      end\n"
"    end\n"
"    if i % 10 == 0 then collectgarbage('step', 20) end\n"
"  end\n"
"  collectgarbage('collect')\n"
"  assert(errs == 2)\n"
"  check_exec(260, 'test24_poly_gc_ext')\n"
"end\n"
"\n"
"-- Test 25 (Track B3): Fresh coroutine first-C-call headroom (LJ_STACK_START=64, +LUA_MINSTACK)\n"
"do\n"
"  T.reset()\n"
"  -- Warm up hot C-call helper on main thread first\n"
"  local function coro_tick(n)\n"
"    local s = 0\n"
"    for i = 1, n do\n"
"      local x, y, z = T.get_pos(i)\n"
"      local ev = T.is_even(i)\n"
"      s = s + x + y + z + (ev and 1 or 0)\n"
"    end\n"
"    return s\n"
"  end\n"
"  assert(coro_tick(100) > 0)\n"
"  T.reset()\n"
"  -- Spawn 400 brand-new coroutines that immediately enter the already-compiled trace!\n"
"  local tot = 0\n"
"  for c = 1, 400 do\n"
"    local co = coroutine.create(function()\n"
"      return coro_tick(5)\n"
"    end)\n"
"    local ok, v = coroutine.resume(co)\n"
"    assert(ok and v == 7.5 * 15 + 2)\n"
"    tot = tot + v\n"
"  end\n"
"  check_exec(400 * 5 * 2, 'test25_coro_headroom')\n"
"  assert(tot == 400 * (7.5 * 15 + 2))\n"
"end\n"
"\n"
"print('RECFF_C_STRESS_OK')\n";

int main(void) {
  lua_State *L = luaL_newstate();
  assert(L != NULL);
  luaL_openlibs(L);

  lua_newtable(L);
  lua_pushcfunction(L, c_reset);         lua_setfield(L, -2, "reset");
  lua_pushcfunction(L, c_get_exec);      lua_setfield(L, -2, "get_exec");
  lua_pushcfunction(L, c_get_void_sum);  lua_setfield(L, -2, "get_void_sum");
  lua_pushcfunction(L, c_void_add);      lua_setfield(L, -2, "void_add");
  lua_pushcfunction(L, c_get_pos);       lua_setfield(L, -2, "get_pos");
  lua_pushcfunction(L, c_is_even);       lua_setfield(L, -2, "is_even");
  lua_pushcfunction(L, c_maybe_tab);     lua_setfield(L, -2, "maybe_tab");
  lua_pushcfunction(L, c_poly);          lua_setfield(L, -2, "poly");
  lua_pushcfunction(L, c_multres_var);   lua_setfield(L, -2, "multres_var");
  lua_pushcfunction(L, c_mutate_table);  lua_setfield(L, -2, "mutate_table");
  lua_pushcfunction(L, c_alloc_storm);   lua_setfield(L, -2, "alloc_storm");
  lua_pushcfunction(L, c_maybe_error);   lua_setfield(L, -2, "maybe_error");
  lua_pushcfunction(L, c_late_pcall);    lua_setfield(L, -2, "late_pcall");
  lua_pushcfunction(L, c_late_call);     lua_setfield(L, -2, "late_call");
  lua_pushcfunction(L, c_late_call_reenter); lua_setfield(L, -2, "late_call_reenter");
  lua_pushcfunction(L, c_late_index_mm); lua_setfield(L, -2, "late_index_mm");
  lua_pushcfunction(L, c_late_growstack);lua_setfield(L, -2, "late_growstack");
  lua_pushlightuserdata(L, &g_tag_a);
  lua_pushcclosure(L, c_dispatch, 1);    lua_setfield(L, -2, "dispatch_a");
  lua_pushlightuserdata(L, &g_tag_b);
  lua_pushcclosure(L, c_dispatch, 1);    lua_setfield(L, -2, "dispatch_b");
  lua_pushcfunction(L, c_yielder);       lua_setfield(L, -2, "yielder");
  lua_pushcfunction(L, c_late_gc_hook);  lua_setfield(L, -2, "late_gc_hook");
  lua_pushcfunction(L, c_alloc_ret);     lua_setfield(L, -2, "alloc_ret");
  lua_pushcfunction(L, c_late_resume);   lua_setfield(L, -2, "late_resume");
  lua_pushcfunction(L, c_get_line_hits); lua_setfield(L, -2, "get_line_hits");
  lua_pushcfunction(L, c_reset_line_hits); lua_setfield(L, -2, "reset_line_hits");
  lua_pushcfunction(L, c_late_setupval); lua_setfield(L, -2, "late_setupval");
  lua_pushcfunction(L, c_late_line_hook);lua_setfield(L, -2, "late_line_hook");
  lua_pushcfunction(L, c_late_setbasemt);lua_setfield(L, -2, "late_setbasemt");
  lua_pushcfunction(L, c_inspect_stack); lua_setfield(L, -2, "inspect_stack");
  lua_pushcfunction(L, c_special_vals);  lua_setfield(L, -2, "special_vals");
  lua_pushcfunction(L, c_multres_wild);  lua_setfield(L, -2, "multres_wild");
  lua_pushcfunction(L, c_pcall_grow_then_err); lua_setfield(L, -2, "pcall_grow_then_err");
  lua_pushcfunction(L, c_late_loadstring); lua_setfield(L, -2, "late_loadstring");
  lua_pushcfunction(L, c_all_types_rt);    lua_setfield(L, -2, "all_types_rt");
  lua_pushcfunction(L, c_make_ud_bundle);  lua_setfield(L, -2, "make_ud_bundle");
  lua_pushcfunction(L, c_poly_gc_ext);     lua_setfield(L, -2, "poly_gc_ext");
  lua_setglobal(L, "TEST_C");

  if (luaL_loadstring(L, LUA_SCRIPT) != 0 || lua_pcall(L, 0, 0, 0) != 0) {
    fprintf(stderr, "RECFF_C STRESS FAILED: %s\n", lua_tostring(L, -1));
    lua_close(L);
    return 1;
  }

  lua_close(L);
  return 0;
}
