/* Track 4A C-API test: starvejit_table_gather_ints & starvejit_has_child_field */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "lua.h"
#include "lauxlib.h"
#include "lualib.h"
#include "luajit.h"

#ifndef STARVEJIT_HAS_TABLE_HELPERS
#error "STARVEJIT_HAS_TABLE_HELPERS must be defined in luajit.h"
#endif

static void test_gather_ints(lua_State *L)
{
  const uint32_t keys[] = { 1, 5, 99999, 1000000, 3000000000u, 2, 0 };
  int top0 = lua_gettop(L);

  assert(luaL_dostring(L,
    "return { [0] = 'zero', [1] = 'one', [2] = 'two', [5] = 'five', "
    "[1000000] = 'million', [3000000000] = 'three_billion' }"
  ) == 0);

  /* Gather using negative stack index (-1). */
  starvejit_table_gather_ints(L, -1, keys, 7);
  assert(lua_gettop(L) == top0 + 2);
  assert(lua_istable(L, -1));

  lua_rawgeti(L, -1, 1); assert(strcmp(lua_tostring(L, -1), "one") == 0); lua_pop(L, 1);
  lua_rawgeti(L, -1, 2); assert(strcmp(lua_tostring(L, -1), "five") == 0); lua_pop(L, 1);
  lua_rawgeti(L, -1, 3); assert(lua_isnil(L, -1)); lua_pop(L, 1);
  lua_rawgeti(L, -1, 4); assert(strcmp(lua_tostring(L, -1), "million") == 0); lua_pop(L, 1);
  lua_rawgeti(L, -1, 5); assert(strcmp(lua_tostring(L, -1), "three_billion") == 0); lua_pop(L, 1);
  lua_rawgeti(L, -1, 6); assert(strcmp(lua_tostring(L, -1), "two") == 0); lua_pop(L, 1);
  lua_rawgeti(L, -1, 7); assert(strcmp(lua_tostring(L, -1), "zero") == 0); lua_pop(L, 1);

  /* Empty gather (n = 0). */
  starvejit_table_gather_ints(L, -2, keys, 0);
  assert(lua_istable(L, -1));
  assert(lua_objlen(L, -1) == 0);

  lua_settop(L, top0);
}

static void test_has_child_field(lua_State *L)
{
  int top0 = lua_gettop(L);

  assert(luaL_dostring(L,
    "local CompNoWake = {}; CompNoWake.__index = CompNoWake\n"
    "local CompWake = { OnPhysicsWake = function() end }; CompWake.__index = CompWake\n"
    "local CompFnIdx = {}; CompFnIdx.__index = function() return nil end\n"
    "local CycA, CycB = {}, {}\n"
    "setmetatable(CycA, { __index = CycB })\n"
    "setmetatable(CycB, { __index = CycA })\n"
    "local DeepBase = { OnPhysicsWake = function() end }\n"
    "local d = DeepBase\n"
    "for i = 1, 5 do local n = {}; setmetatable(n, { __index = d }); d = n end\n"
    "local Ents = {\n"
    "  [1] = { components = { a = setmetatable({}, CompNoWake), b = setmetatable({}, CompNoWake) } },\n"
    "  [2] = { OnPhysicsWake = function() end },\n"
    "  [3] = { components = { a = setmetatable({}, CompNoWake), b = setmetatable({}, CompWake) } },\n"
    "  [4] = { components = { setmetatable({}, CompNoWake), setmetatable({}, CompWake) } },\n"
    "  [5] = { components = { a = setmetatable({}, CompFnIdx) } },\n"
    "  [6] = { components = { a = CycA } },\n"
    "  [7] = { components = { a = d } },\n"
    "  [8] = {},\n"
    "  [9] = { components = { a = 123 } },\n"
    "  [3000000001] = { components = { a = setmetatable({}, CompNoWake) } },\n"
    "}\n"
    "return Ents\n"
  ) == 0);

  /* Missing entity -> -1 */
  assert(starvejit_has_child_field(L, -1, 999, "OnPhysicsWake", "components") == -1);
  /* Entity 1: proven absent (raw + __index table chain) -> 0 */
  assert(starvejit_has_child_field(L, -1, 1, "OnPhysicsWake", "components") == 0);
  /* Entity 2: direct field on inst -> 1 */
  assert(starvejit_has_child_field(L, -1, 2, "OnPhysicsWake", "components") == 1);
  /* Entity 3: field on hash component via __index -> 1 */
  assert(starvejit_has_child_field(L, -1, 3, "OnPhysicsWake", "components") == 1);
  /* Entity 4: field on array component via __index -> 1 */
  assert(starvejit_has_child_field(L, -1, 4, "OnPhysicsWake", "components") == 1);
  /* Entity 5: __index is a function -> conservative 1 */
  assert(starvejit_has_child_field(L, -1, 5, "OnPhysicsWake", "components") == 1);
  /* Entity 6: cyclic __index -> terminates and returns conservative 1 */
  assert(starvejit_has_child_field(L, -1, 6, "OnPhysicsWake", "components") == 1);
  /* Entity 7: deep __index chain (depth 5) finds field -> 1 */
  assert(starvejit_has_child_field(L, -1, 7, "OnPhysicsWake", "components") == 1);
  /* Entity 8: no components table -> proven absent 0 */
  assert(starvejit_has_child_field(L, -1, 8, "OnPhysicsWake", "components") == 0);
  /* Entity 9: non-table component -> conservative 1 */
  assert(starvejit_has_child_field(L, -1, 9, "OnPhysicsWake", "components") == 1);
  /* Large uint32 key (> INT32_MAX) -> proven absent 0 */
  assert(starvejit_has_child_field(L, -1, 3000000001u, "OnPhysicsWake", "components") == 0);
  /* child_table == NULL -> checks inst[field] only */
  assert(starvejit_has_child_field(L, -1, 3, "OnPhysicsWake", NULL) == 0);
  assert(starvejit_has_child_field(L, -1, 2, "OnPhysicsWake", NULL) == 1);

  /* Map with __index metatable: missing key must return conservative 1 */
  assert(luaL_dostring(L,
    "return setmetatable({}, { __index = function() return { OnPhysicsWake = true } end })"
  ) == 0);
  assert(starvejit_has_child_field(L, -1, 42, "OnPhysicsWake", "components") == 1);

  lua_settop(L, top0);
}

int main(void)
{
  lua_State *L = luaL_newstate();
  assert(L != NULL);
  luaL_openlibs(L);
  test_gather_ints(L);
  test_has_child_field(L);
  lua_close(L);
  printf("TRACK4A_C_API_OK\n");
  return 0;
}
