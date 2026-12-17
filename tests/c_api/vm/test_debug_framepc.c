/* A return PC from a different call is not a GCtrace, even when the
** preceding instruction is RET. Reproduced while sampling nested AI calls. */
#include <assert.h>
#include <stdio.h>
#include "lua.h"
#include "lauxlib.h"
#include "lualib.h"
#include "lj_obj.h"
#include "lj_frame.h"
#include "lj_bc.h"
#include "lj_jit.h"
#include "lj_dispatch.h"
#include "lj_debug.h"

int main(void)
{
  lua_State *L = luaL_newstate();
  GCfunc *fn;
  GCproto *pt;
  TValue next;
  GCtrace other = {0};
  GCRef mock[2] = {{0}};
  GCRef *saved;
  MSize size;
  jit_State *J;
  BCLine line;
  assert(L);
  luaL_openlibs(L);
  assert(luaL_loadstring(L, "local x=1\nreturn x+1") == 0);
  fn = funcV(L->top - 1);
  pt = funcproto(fn);
  assert(pt->sizebc > 2 && !pt->trace);
  setframe_pc(&next, proto_bc(pt)+2);
  line = lj_debug_frameline(L, fn, &next);
  assert(line == 1);

  /* A foreign return with coincidentally plausible metadata must not
  ** acquire the caller's line, or dereference arbitrary surrounding data. */
  other.startins = BCINS_AD(BC_RET0, 0, 1);
  setmref(other.startpc, proto_bc(pt)+1);
  setgcref(other.startpt, obj2gco(pt));
  setframe_pc(&next, (&other.startins)+1);
  assert(lj_debug_frameline(L, fn, &next) == -1);

  /* A live root's saved instruction is the one valid out-of-line PC. */
  J = G2J(G(L));
  saved = J->trace;
  size = J->sizetrace;
  setgcref(mock[1], obj2gco(&other));
  J->trace = mock;
  J->sizetrace = 2;
  pt->trace = other.traceno = 1;
  assert(lj_debug_frameline(L, fn, &next) == line);
  other.startins = BCINS_AD(BC_ITERN, 4, 0);
  assert(lj_debug_frameline(L, fn, &next) == line);
  setmref(other.startpc, proto_bc(pt)+pt->sizebc);
  assert(lj_debug_frameline(L, fn, &next) == -1);
  pt->trace = 0;
  J->trace = saved;
  J->sizetrace = size;

  /* One beyond the final next-PC must not index the constant pool. */
  setframe_pc(&next, proto_bc(pt)+pt->sizebc+1);
  assert(lj_debug_frameline(L, fn, &next) == -1);
  lua_close(L);
  puts("DEBUG_FRAMEPC_OK");
  return 0;
}
