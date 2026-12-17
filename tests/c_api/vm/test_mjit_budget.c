/* A spent trace budget must delay method compilation without poisoning the
** prototype. Avoid timing assertions that depend on the test machine's speed. */
#include <assert.h>
#include <stdio.h>
#include "lua.h"
#include "lauxlib.h"
#include "lualib.h"
#include "luajit.h"
#include "lj_obj.h"
#include "lj_jit.h"
#include "lj_dispatch.h"

static void exercise(lua_State *L)
{
  int i;
  for (i = 0; i < 20; i++) {
    lua_pushvalue(L, 1);
    lua_pushinteger(L, i);
    lua_call(L, 1, 1);
    assert(lua_tointeger(L, -1) == i + 1);
    lua_pop(L, 1);
  }
}

int main(void)
{
  lua_State *L = luaL_newstate();
  jit_State *J;
  GCproto *pt;
  assert(L);
  luaL_openlibs(L);
  assert(luaL_dostring(L, "return function(x) return x+1 end") == 0);
  pt = funcproto(funcV(L->top - 1));
  J = G2J(G(L));
  starvejit_jit_frame_reset(L);
  assert(J->sj_frame_start_ns && J->sj_frame_budget_ns);
  J->sj_frame_compile_ns = J->sj_frame_budget_ns;
  exercise(L);
  assert(!pt->sj_mjit_entry);
  starvejit_jit_frame_reset(L);
  assert(!J->sj_frame_compile_ns);
  exercise(L);
  assert(pt->sj_mjit_entry && J->sj_frame_compile_ns > 0);
  assert(luaL_dostring(L, "assert(starvejit.profiler.start{sample_us=0})") == 0);
  starvejit_jit_frame_reset(L); /* Discard the previous, partial interval. */
  J->sj_frame_compile_ns = J->sj_frame_budget_ns;
  starvejit_jit_frame_reset(L);
  J->sj_frame_compile_ns = J->sj_frame_budget_ns + 1;
  starvejit_jit_frame_reset(L);
  assert(luaL_dostring(L,
    "local b=starvejit.profiler.stop().compile_budget; "
    "assert(b.intervals==2 and b.overruns==1); "
    "assert(b.max_ns==b.limit_ns+1 and b.total_ns==2*b.limit_ns+1)") == 0);
  lua_close(L);
  puts("MJIT_BUDGET_OK");
  return 0;
}
