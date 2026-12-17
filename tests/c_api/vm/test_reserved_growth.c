/* Compare the JIT's nonthrowing string insertions with the VM at every
** logical resize. Check physical storage independently of traversal order. */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "lauxlib.h"
#include "lj_obj.h"
#include "lj_tab.h"

static void same_order(lua_State *L)
{
  lua_pushnil(L);
  lua_pushnil(L);
  for (;;) {
    int a, b;
    lua_insert(L, -2);
    a = lua_next(L, 1);
    if (a) lua_pop(L, 1);
    if (a) lua_insert(L, -2);
    b = lua_next(L, 2);
    assert(a == b);
    if (!b) break;
    lua_pop(L, 1);
    assert(lua_rawequal(L, -1, -2));
  }
  assert(lua_gettop(L) == 2);
}

int main(void)
{
  lua_State *L = luaL_newstate();
  GCtab *t;
  uint32_t i;
  assert(L);
  lua_newtable(L);
  t = lj_tab_new_reserved(L, 6);
  settabV(L, L->top, t);
  L->top++;
  assert(!t->hmask);
  for (i = 0; i < 64; i++) {
    char name[32];
    TValue *slot;
    snprintf(name, sizeof(name), "field%u", i);
    lua_pushnumber(L, i+1);
    lua_setfield(L, 1, name);
    lua_pushstring(L, name);
    slot = lj_tab_newkey_str_slow(L, t, strV(L->top-1));
    assert(slot && tvisnil(slot));
    setnumV(slot, (lua_Number)i+1);
    lua_pop(L, 1);
    assert(t->hmask == ((GCtab *)lua_topointer(L, 1))->hmask);
    assert(noderef(t->node) == (Node *)((char *)t + sizeof(GCtab)));
    same_order(L);
    if (i == 12) {
      lua_pushnil(L); lua_setfield(L, 1, "field2");
      lua_pushnil(L); lua_setfield(L, 2, "field2");
    }
    lua_gc(L, LUA_GCCOLLECT, 0);
  }
  for (i = 0; i < 128; i++) {
    lua_pushinteger(L, i); lua_rawseti(L, 1, i);
    lua_pushinteger(L, i); lua_rawseti(L, 2, i);
  }
  same_order(L);
  lua_close(L);
  puts("RESERVED_GROWTH_OK");
  return 0;
}
