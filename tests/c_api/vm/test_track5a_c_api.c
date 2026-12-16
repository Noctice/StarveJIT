/* Track 5A C-API test: starvejit_has_child_field_ex with class.lua property classes */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "lua.h"
#include "lauxlib.h"
#include "lualib.h"
#include "luajit.h"

#ifndef STARVEJIT_HAS_CHILD_FIELD_EX
#error "STARVEJIT_HAS_CHILD_FIELD_EX must be defined in luajit.h"
#endif

static void test_has_child_field_ex(lua_State *L)
{
  int top0 = lua_gettop(L);

  /* Model DST class.lua property classes:
  **   _index(t, k): local p = rawget(t, "_")[k]; if p then return p[1] end; return mt[k]
  */
  assert(luaL_dostring(L,
    "local function prop_index(t, k)\n"
    "  local p = rawget(t, '_')[k]\n"
    "  if p then return p[1] end\n"
    "  return getmetatable(t)[k]\n"
    "end\n"
    "local function other_index(t, k) return nil end\n"
    "local function make_prop_class(methods, extra_mt)\n"
    "  local c = {}\n"
    "  if methods then for k, v in pairs(methods) do c[k] = v end end\n"
    "  c.__index = prop_index\n"
    "  local cmt = extra_mt or { __call = function() end }\n"
    "  setmetatable(c, cmt)\n"
    "  return c\n"
    "end\n"
    "\n"
    "local PropEmpty = make_prop_class(nil)\n"
    "local PropHasMtField = make_prop_class({ OnPhysicsWake = function() end })\n"
    "local PropMtWithIdx = make_prop_class(nil, { __index = { OnPhysicsWake = function() end } })\n"
    "local UnknownFnClass = { __index = other_index }\n"
    "local PlainEmpty = {}; PlainEmpty.__index = PlainEmpty\n"
    "\n"
    "local function inst_prop(cls, props, raw_extra)\n"
    "  local o = { _ = props }\n"
    "  if raw_extra then for k, v in pairs(raw_extra) do o[k] = v end end\n"
    "  return setmetatable(o, cls)\n"
    "end\n"
    "\n"
    "local Ents = {\n"
    "  -- 1: property child, nil everywhere (empty _ table, mt has __call only) -> 0\n"
    "  [1] = { components = { a = inst_prop(PropEmpty, {}), b = setmetatable({}, PlainEmpty) } },\n"
    "  -- 2: property child with _[field] = { nil, setter } ([1] is nil!) -> 0\n"
    "  [2] = { components = { a = inst_prop(PropEmpty, { OnPhysicsWake = { nil, function() end } }) } },\n"
    "  -- 3: property child with _[field] = { fn, setter } ([1] is non-nil!) -> 1\n"
    "  [3] = { components = { a = inst_prop(PropEmpty, { OnPhysicsWake = { function() end, function() end } }) } },\n"
    "  -- 4: property child with field on mt[field] -> 1\n"
    "  [4] = { components = { a = inst_prop(PropHasMtField, {}) } },\n"
    "  -- 5: property child with field rawset directly on instance -> 1\n"
    "  [5] = { components = { a = inst_prop(PropEmpty, {}, { OnPhysicsWake = function() end }) } },\n"
    "  -- 6: direct field on entity inst itself -> 1\n"
    "  [6] = { OnPhysicsWake = function() end, components = { a = inst_prop(PropEmpty, {}) } },\n"
    "  -- 7: unknown __index function (not prop_index) -> conservative 1\n"
    "  [7] = { components = { a = setmetatable({ _ = {} }, UnknownFnClass) } },\n"
    "  -- 8: property child missing '_' table -> conservative 1\n"
    "  [8] = { components = { a = setmetatable({}, PropEmpty) } },\n"
    "  -- 9: property child with non-table '_' -> conservative 1\n"
    "  [9] = { components = { a = setmetatable({ _ = 42 }, PropEmpty) } },\n"
    "  -- 10: property child with non-table _[field] entry -> conservative 1\n"
    "  [10] = { components = { a = inst_prop(PropEmpty, { OnPhysicsWake = 123 }) } },\n"
    "  -- 11: property child whose '_' store has a metatable -> conservative 1\n"
    "  [11] = { components = { a = inst_prop(PropEmpty, setmetatable({}, { __index = {} })) } },\n"
    "  -- 12: property child whose mt has its own __index metatable -> conservative 1\n"
    "  [12] = { components = { a = inst_prop(PropMtWithIdx, {}) } },\n"
    "  -- 13: property child in array part of components, proven nil -> 0\n"
    "  [13] = { components = { inst_prop(PropEmpty, { other = { 1 } }) } },\n"
    "  -- 14: property child in array part of components, _[field][1] non-nil -> 1\n"
    "  [14] = { components = { inst_prop(PropEmpty, {}), inst_prop(PropEmpty, { OnPhysicsWake = { true } }) } },\n"
    "  -- 15: property child whose _[field] entry table has a metatable -> conservative 1\n"
    "  [15] = { components = { a = inst_prop(PropEmpty, { OnPhysicsWake = setmetatable({}, { __index = { 1 } }) }) } },\n"
    "}\n"
    "return Ents, prop_index\n"
  ) == 0);

  /* Stack: -2 = Ents, -1 = prop_index */
  assert(lua_gettop(L) == top0 + 2);

  /* Missing key -> -1 */
  assert(starvejit_has_child_field_ex(L, -2, 999, "OnPhysicsWake", "components", -1, "_") == -1);

  /* Case 1: proven nil across property + plain components -> 0 */
  assert(starvejit_has_child_field_ex(L, -2, 1, "OnPhysicsWake", "components", -1, "_") == 0);
  /* Without prop_index_fn (0 or NULL): must stay conservative -> 1 */
  assert(starvejit_has_child_field_ex(L, -2, 1, "OnPhysicsWake", "components", 0, "_") == 1);
  assert(starvejit_has_child_field_ex(L, -2, 1, "OnPhysicsWake", "components", -1, NULL) == 1);
  assert(starvejit_has_child_field(L, -2, 1, "OnPhysicsWake", "components") == 1);

  /* Case 2: property entry exists with [1] == nil -> proven absent 0 */
  assert(starvejit_has_child_field_ex(L, -2, 2, "OnPhysicsWake", "components", -1, "_") == 0);

  /* Case 3: property entry exists with [1] ~= nil -> present 1 */
  assert(starvejit_has_child_field_ex(L, -2, 3, "OnPhysicsWake", "components", -1, "_") == 1);

  /* Case 4: field on class metatable mt[field] -> present 1 */
  assert(starvejit_has_child_field_ex(L, -2, 4, "OnPhysicsWake", "components", -1, "_") == 1);

  /* Case 5: field rawset directly on child instance -> present 1 */
  assert(starvejit_has_child_field_ex(L, -2, 5, "OnPhysicsWake", "components", -1, "_") == 1);

  /* Case 6: field directly on entity inst -> present 1 */
  assert(starvejit_has_child_field_ex(L, -2, 6, "OnPhysicsWake", "components", -1, "_") == 1);

  /* Case 7: unknown __index function -> conservative 1 */
  assert(starvejit_has_child_field_ex(L, -2, 7, "OnPhysicsWake", "components", -1, "_") == 1);

  /* Case 8: missing '_' store -> conservative 1 */
  assert(starvejit_has_child_field_ex(L, -2, 8, "OnPhysicsWake", "components", -1, "_") == 1);

  /* Case 9: non-table '_' store -> conservative 1 */
  assert(starvejit_has_child_field_ex(L, -2, 9, "OnPhysicsWake", "components", -1, "_") == 1);

  /* Case 10: non-table _[field] entry -> conservative 1 */
  assert(starvejit_has_child_field_ex(L, -2, 10, "OnPhysicsWake", "components", -1, "_") == 1);

  /* Case 11: '_' store has metatable -> conservative 1 */
  assert(starvejit_has_child_field_ex(L, -2, 11, "OnPhysicsWake", "components", -1, "_") == 1);

  /* Case 12: mt itself has __index metatable -> conservative 1 */
  assert(starvejit_has_child_field_ex(L, -2, 12, "OnPhysicsWake", "components", -1, "_") == 1);

  /* Case 13: array part property child, proven absent -> 0 */
  assert(starvejit_has_child_field_ex(L, -2, 13, "OnPhysicsWake", "components", -1, "_") == 0);

  /* Case 14: array part property child, present in _[field][1] -> 1 */
  assert(starvejit_has_child_field_ex(L, -2, 14, "OnPhysicsWake", "components", -1, "_") == 1);

  /* Case 15: _[field] entry table has metatable -> conservative 1 */
  assert(starvejit_has_child_field_ex(L, -2, 15, "OnPhysicsWake", "components", -1, "_") == 1);

  /* Positive stack indices also work */
  assert(starvejit_has_child_field_ex(L, top0 + 1, 1, "OnPhysicsWake", "components", top0 + 2, "_") == 0);
  assert(starvejit_has_child_field_ex(L, top0 + 1, 3, "OnPhysicsWake", "components", top0 + 2, "_") == 1);

  lua_settop(L, top0);
}

int main(void)
{
  lua_State *L = luaL_newstate();
  assert(L != NULL);
  luaL_openlibs(L);
  test_has_child_field_ex(L);
  lua_close(L);
  printf("TRACK5A_C_API_OK\n");
  return 0;
}
