/* Compare the production Ents lookup paths to raw Lua table access, including
** a positive array part, key zero, collisions and stale batch reciprocals. */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include "lauxlib.h"
/* Make the allocation boundary deterministic. Simulate a finalizer
** replacing Ents and collecting the former binding during allocation. */
static void rebind_during_alloc(lua_State *L, int n, int h)
{
  lua_newtable(L);
  lua_setglobal(L, "Ents");
  lua_gc(L, LUA_GCCOLLECT, 0);
  lua_createtable(L, n, h);
}
#define lua_createtable rebind_during_alloc
#include "sj_dst_guid.h"
#undef lua_createtable

static void put(lua_State *L, uint32_t guid)
{
  lua_pushnumber(L, (lua_Number)guid);
  lua_pushnumber(L, (lua_Number)guid + 1);
  lua_rawset(L, 1);
}

static void check(lua_State *L, uint32_t guid, uint32_t old)
{
  const GCtab *t = (const GCtab *)lua_topointer(L, 1);
  const uint32_t divisors[] = {old, t->hmask | 1u};
  size_t i;
  lua_pushnumber(L, (lua_Number)guid);
  lua_rawget(L, 1);
  for (i = 0; i < 3; i++) {
    cTValue *v;
    if (i == 2) {
      v = sj_lj_tab_getu32_fast(t, guid);
    } else {
      uint32_t d = divisors[i];
      v = sj_lj_tab_getu32_fastmod(t, guid, UINT64_MAX / d + 1u, d);
    }
    if (lua_isnil(L, -1)) {
      assert(!v || tvisnil(v));
    } else {
      assert(v && tvisnum(v) && numV(v) == lua_tonumber(L, -1));
    }
  }
  lua_pop(L, 1);
}

/* The previous table can be live and perfectly well-formed. Reachability
** alone is not a sufficient guard after replacing a global or registry slot. */
static void check_bindings(lua_State *L)
{
  int ents_ref, name_ref, mt_ref;
  GCtab *old;
  lua_pushliteral(L, "Ents");
  ents_ref = luaL_ref(L, LUA_REGISTRYINDEX);
  lua_pushliteral(L, "Entity");
  name_ref = luaL_ref(L, LUA_REGISTRYINDEX);
  lua_newtable(L);
  lua_pushvalue(L, -1);
  lua_setfield(L, LUA_REGISTRYINDEX, "Entity");
  mt_ref = luaL_ref(L, LUA_REGISTRYINDEX);
  assert(sj_binding_matches_mt(L, mt_ref, sj_binding_key(L, name_ref, "Entity")));

  lua_newtable(L);
  old = tabV(L->top - 1);
  lua_pushvalue(L, -1);
  lua_setglobal(L, "Ents");
  assert(sj_current_plain_ents(L, ents_ref) == old);
  lua_newtable(L);
  lua_pushvalue(L, -1);
  lua_setglobal(L, "Ents");
  lua_gc(L, LUA_GCCOLLECT, 0);
  assert(sj_current_plain_ents(L, ents_ref) == tabV(L->top - 1));
  assert(sj_current_plain_ents(L, ents_ref) != old);
  lua_newtable(L);
  lua_setmetatable(L, -2);
  assert(!sj_current_plain_ents(L, ents_ref));
  lua_pushnil(L);
  lua_setglobal(L, "Ents");
  assert(!sj_current_plain_ents(L, ents_ref));

  lua_newtable(L);
  lua_setfield(L, LUA_REGISTRYINDEX, "Entity");
  assert(!sj_binding_matches_mt(L, mt_ref, sj_binding_key(L, name_ref, "Entity")));
  lua_rawgeti(L, LUA_REGISTRYINDEX, mt_ref);
  lua_setfield(L, LUA_REGISTRYINDEX, "Entity");
  assert(sj_binding_matches_mt(L, mt_ref, sj_binding_key(L, name_ref, "Entity")));
  lua_pushboolean(L, 1);
  lua_rawseti(L, LUA_REGISTRYINDEX, mt_ref);
  assert(!sj_binding_matches_mt(L, mt_ref, sj_binding_key(L, name_ref, "Entity")));
  lua_pushliteral(L, "entity");
  lua_rawseti(L, LUA_REGISTRYINDEX, name_ref);
  assert(!sj_binding_key(L, name_ref, "Entity"));
  lua_pushnil(L);
  lua_rawseti(L, LUA_REGISTRYINDEX, ents_ref);
  assert(!sj_binding_key(L, ents_ref, "Ents"));
  assert(lua_gettop(L) == 2);
  lua_settop(L, 0);
}

int main(void)
{
  lua_State *L = luaL_newstate();
  uint32_t i, old;
  assert(L);
  check_bindings(L);
  lua_createtable(L, 32, 2);
  put(L, 0);
  put(L, 1);
  put(L, UINT32_MAX);
  old = ((const GCtab *)lua_topointer(L, 1))->hmask | 1u;
  check(L, 0, old);
  check(L, 1, old);
  check(L, 2, old);
  for (i = 0; i < 4096; i++)
    put(L, 0x80000000u + i * 65537u);
  assert((((const GCtab *)lua_topointer(L, 1))->hmask | 1u) != old);
  check(L, 0, old);
  check(L, UINT32_MAX, old);
  for (i = 0; i < 4096; i++) {
    check(L, 0x80000000u + i * 65537u, old);
    check(L, 0x80000001u + i * 65537u, old);
  }
  lua_settop(L, 0);
  lua_createtable(L, 16, 4);
  put(L, 0);
  put(L, 100001);
  check(L, 0, 8191);
  check(L, 100001, 8191);
  {
    const GCtab *source = tabV(L->top - 1);
    cTValue *value;
    lua_setglobal(L, "Ents");
    sj_guid_new_result(L, source, 1);
    assert(lua_gettop(L) == 1 && lua_istable(L, 1));
    value = sj_lj_tab_getu32_fast(source, 100001);
    assert(value && tvisnum(value) && numV(value) == 100002);
    lua_getglobal(L, "Ents");
    assert(tabV(L->top - 1) != source);
  }
  lua_close(L);
  puts("GUID_LOOKUP_OK");
  return 0;
}
