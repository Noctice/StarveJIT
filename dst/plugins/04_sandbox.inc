/* --- Private Plugin Extension Surface (Isolated from _G / package) ------- */

static int sj_plugin_table_new(lua_State *L)
{
  int narr = (int)luaL_checkinteger(L, 1);
  int nrec = (int)luaL_checkinteger(L, 2);
  lua_createtable(L, narr > 0 ? narr : 0, nrec > 0 ? nrec : 0);
  return 1;
}

static int sj_plugin_table_clear(lua_State *L)
{
  luaL_checktype(L, 1, LUA_TTABLE);
  lua_pushnil(L);
  while (lua_next(L, 1) != 0) {
    lua_pop(L, 1);
    lua_pushvalue(L, -1);
    lua_pushnil(L);
    lua_rawset(L, 1);
  }
  return 0;
}

static int sj_injector_get_workshop_dir(lua_State *L)
{
  char dir[SJ_PATH_MAX];
  if (sj_resolve_workshop_dir(dir, sizeof(dir)) && dir[0]) {
    sj_normalize_slashes_forward(dir);
    lua_pushstring(L, dir);
    return 1;
  }
  lua_pushnil(L);
  return 1;
}

static int sj_injector_get_mod_dir(lua_State *L)
{
  char root[SJ_PATH_MAX];
  char mods[SJ_PATH_MAX];
  if (sj_resolve_game_root(root, sizeof(root)) &&
      sj_path_join(mods, sizeof(mods), root, "mods")) {
    sj_normalize_slashes_forward(mods);
    lua_pushstring(L, mods);
    return 1;
  }
  lua_pushnil(L);
  return 1;
}

static int sj_injector_get_vm_type_name(lua_State *L)
{
  lua_pushliteral(L, "luajit");
  return 1;
}

static int sj_injector_get_mod_version(lua_State *L)
{
  lua_pushliteral(L, SJ_ENGINE_VERSION);
  return 1;
}

static int sj_injector_can_switch_vm(lua_State *L)
{
  lua_pushboolean(L, 0);
  return 1;
}

/* Service provider for "io2": plugins call ctx.services:get("io2")(). */
static int sj_service_io2_factory(lua_State *L)
{
  lua_pushvalue(L, lua_upvalueindex(1));
  return 1;
}

static void sj_shallow_copy_global_table(lua_State *L, const char *gname)
{
  lua_createtable(L, 0, 16);
  lua_getfield(L, LUA_GLOBALSINDEX, gname);
  if (lua_istable(L, -1)) {
    lua_pushnil(L);
    while (lua_next(L, -2) != 0) {
      lua_pushvalue(L, -2);
      lua_insert(L, -2);
      lua_rawset(L, -5);
    }
  }
  lua_pop(L, 1);
}

/* Capture StarveJIT's full os library into a private table without touching
** Klei's sandboxed _G.os or package.loaded.os. */
static void sj_capture_private_os_full(lua_State *L)
{
  int top = lua_gettop(L);
  /* Save _G.os and _LOADED.os */
  lua_pushliteral(L, "os");
  lua_rawget(L, LUA_GLOBALSINDEX);             /* top+1: saved_g_os */
  luaL_findtable(L, LUA_REGISTRYINDEX, "_LOADED", 16); /* top+2: _LOADED */
  lua_getfield(L, top + 2, "os");              /* top+3: saved_loaded_os */

  /* Temporarily clear both so luaopen_os allocates a brand-new table */
  lua_pushliteral(L, "os");
  lua_pushnil(L);
  lua_rawset(L, LUA_GLOBALSINDEX);
  lua_pushnil(L);
  lua_setfield(L, top + 2, "os");

  lua_pushcfunction(L, luaopen_os);
  lua_pushliteral(L, LUA_OSLIBNAME);
  lua_call(L, 1, 1);                           /* top+4: private_os_full */

  /* Restore _G.os and _LOADED.os immediately */
  lua_pushliteral(L, "os");
  lua_pushvalue(L, top + 1);
  lua_rawset(L, LUA_GLOBALSINDEX);
  lua_pushvalue(L, top + 3);
  lua_setfield(L, top + 2, "os");

  /* Keep only private_os_full on top */
  lua_replace(L, top + 1);
  lua_settop(L, top + 1);
}

/* Push our private per-lua_State plugin state table, or nil if uninitialized. */
static int sj_push_plugin_state(lua_State *L)
{
  lua_pushlightuserdata(L, (void *)&SJ_PLUGINS_REG_KEY);
  lua_rawget(L, LUA_REGISTRYINDEX);
  if (lua_istable(L, -1)) return 1;
  lua_pop(L, 1);
  return 0;
}

/* Lazily open luaopen_ffi(L) into state.ffi (never leaks to _G / _LOADED / _PRELOAD). */
static void sj_ensure_ffi_table(lua_State *L, int state_idx)
{
  state_idx = sj_absindex(L, state_idx);
  lua_getfield(L, state_idx, "ffi");
  if (!lua_isnil(L, -1)) return;
  lua_pop(L, 1);

#ifdef STARVEJIT_HAS_FFI_LEX_ALLOW
  /* Save any pre-existing _LOADED.ffi just in case, open ffi, and scrub. */
  luaL_findtable(L, LUA_REGISTRYINDEX, "_LOADED", 16);
  lua_getfield(L, -1, "ffi"); /* prev _LOADED.ffi (should be nil) */
  lua_pushcfunction(L, luaopen_ffi);
  lua_call(L, 0, 1);          /* ffi_table */
  lua_pushvalue(L, -2);       /* prev _LOADED.ffi */
  lua_setfield(L, -4, "ffi"); /* restore _LOADED.ffi (nil) */
  lua_remove(L, -2);          /* remove prev */
  lua_remove(L, -2);          /* remove _LOADED */

  lua_pushvalue(L, -1);
  lua_setfield(L, state_idx, "ffi");
#else
  lua_pushnil(L);
#endif
}

/* Resolve a built-in LuaJIT extension module name from private plugin state.
** Returns 1 and pushes module if matched, else returns 0 (stack unchanged). */
static int sj_resolve_private_module(lua_State *L, int state_idx, const char *name)
{
  state_idx = sj_absindex(L, state_idx);
  if (!name) return 0;

  if (strcmp(name, "ffi") == 0) {
    sj_ensure_ffi_table(L, state_idx);
    if (!lua_isnil(L, -1)) return 1;
    lua_pop(L, 1);
    return 0;
  }
  if (strcmp(name, "jit") == 0) {
    lua_getfield(L, state_idx, "jit");
    if (!lua_isnil(L, -1)) return 1;
    lua_pop(L, 1);
    return 0;
  }
  if (strcmp(name, "jit.opt") == 0) {
    lua_getfield(L, state_idx, "jit");
    if (lua_istable(L, -1)) {
      lua_getfield(L, -1, "opt");
      lua_remove(L, -2);
      if (!lua_isnil(L, -1)) return 1;
    }
    lua_pop(L, 1);
    return 0;
  }
  if (strcmp(name, "jit.util") == 0 || strcmp(name, "jit.profile") == 0) {
    const char *cache_key = (name[4] == 'u') ? "jit_util" : "jit_profile";
    const char *preload_key = (name[4] == 'u') ? "starvejit.util" : "starvejit.profile";
    lua_getfield(L, state_idx, cache_key);
    if (!lua_isnil(L, -1)) return 1;
    lua_pop(L, 1);

    luaL_findtable(L, LUA_REGISTRYINDEX, "_PRELOAD", 4);
    lua_getfield(L, -1, preload_key);
    lua_remove(L, -2);
    if (lua_isfunction(L, -1)) {
      lua_pushstring(L, preload_key);
      lua_call(L, 1, 1);
      if (!lua_isnil(L, -1)) {
        lua_pushvalue(L, -1);
        lua_setfield(L, state_idx, cache_key);
        return 1;
      }
    }
    lua_pop(L, 1);
    return 0;
  }
  if (strcmp(name, "bit") == 0) {
    lua_getfield(L, LUA_GLOBALSINDEX, "bit");
    if (!lua_isnil(L, -1)) return 1;
    lua_pop(L, 1);
    return 0;
  }
  if (strcmp(name, "table.new") == 0) {
    lua_pushcfunction(L, sj_plugin_table_new);
    return 1;
  }
  if (strcmp(name, "table.clear") == 0) {
    lua_pushcfunction(L, sj_plugin_table_clear);
    return 1;
  }
  if (strcmp(name, "string.buffer") == 0) {
    lua_getfield(L, state_idx, "string_buffer");
    if (!lua_isnil(L, -1)) return 1;
    lua_pop(L, 1);
    return 0;
  }
  return 0;
}

/* Ensure lazy private surface tables (ffi, jit, table_ext, string_ext, debug_ext,
** io2) exist in `state` before dispatching the first actual plugin. */
static void sj_ensure_plugin_surface(lua_State *L, int state_idx)
{
  luaL_checkstack(L, 16, "plugin surface init");
  state_idx = sj_absindex(L, state_idx);

  /* 1. FFI (lazy) */
  sj_ensure_ffi_table(L, state_idx);
  lua_pop(L, 1);

  /* 2. Check if remaining surface already initialized */
  lua_getfield(L, state_idx, "surface_ready");
  if (lua_toboolean(L, -1)) {
    lua_pop(L, 1);
    return;
  }
  lua_pop(L, 1);

  /* 3. Private jit table cloned from _G.starvejit */
  sj_shallow_copy_global_table(L, LUA_STARVEJITLIBNAME);
  lua_setfield(L, state_idx, "jit");

  /* 4. Private string.buffer */
  lua_pushcfunction(L, luaopen_string_buffer);
  lua_call(L, 0, 1);
  lua_pushvalue(L, -1);
  lua_setfield(L, state_idx, "string_buffer");

  /* 5. Private string table copy with .buffer */
  sj_shallow_copy_global_table(L, "string");
  lua_insert(L, -2);
  lua_setfield(L, -2, "buffer");
  lua_setfield(L, state_idx, "string_ext");

  /* 6. Private table copy with .new and .clear */
  sj_shallow_copy_global_table(L, "table");
  lua_pushcfunction(L, sj_plugin_table_new);
  lua_setfield(L, -2, "new");
  lua_pushcfunction(L, sj_plugin_table_clear);
  lua_setfield(L, -2, "clear");
  lua_setfield(L, state_idx, "table_ext");

  /* 7. Private debug copy */
  sj_shallow_copy_global_table(L, "debug");
  lua_setfield(L, state_idx, "debug_ext");

  lua_pushboolean(L, 1);
  lua_setfield(L, state_idx, "surface_ready");
}

/* --- Plugin Chunk Compilation & Sandbox Execution ------------------------ */

/* Compile a Lua file inside canon_root with FFI lexer literals allowed ONLY
** for the duration of luaL_loadbuffer. Pushes compiled chunk on success (returns 1)
** or pushes error string on failure (returns 0). */
static int sj_plugin_load_file(lua_State *L,
                               const char *canon_root,
                               const char *relpath)
{
  char canon_target[SJ_PATH_MAX];
  char err_buf[512];
  char chunkname[SJ_PATH_MAX + 2];
  size_t len = 0;
  char *buf;
  const char *src;
  size_t src_len;
  int status;
#ifdef STARVEJIT_HAS_FFI_LEX_ALLOW
  int prev_allow;
#endif

  buf = sj_read_file_in_root(canon_root, relpath, SJ_LUA_MAX_BYTES,
                             canon_target, sizeof(canon_target),
                             &len, err_buf, sizeof(err_buf));
  if (!buf) {
    lua_pushstring(L, err_buf);
    return 0;
  }

  src = buf;
  src_len = len;
  /* Skip optional UTF-8 BOM (matches luaL_loadfile behavior) BEFORE checking
  ** for binary bytecode so \xEF\xBB\xBF\x1b... cannot bypass text-only gating. */
  if (src_len >= 3 &&
      (unsigned char)src[0] == 0xEF &&
      (unsigned char)src[1] == 0xBB &&
      (unsigned char)src[2] == 0xBF) {
    src += 3;
    src_len -= 3;
  }

  /* Reject binary Lua bytecode (must be text Lua source). */
  if (src_len >= 1 && (unsigned char)src[0] == 0x1b) {
    free(buf);
    lua_pushfstring(L, "binary bytecode rejected in plugin file '%s'", relpath);
    return 0;
  }

  snprintf(chunkname, sizeof(chunkname), "@%s", canon_target);

#ifdef STARVEJIT_HAS_FFI_LEX_ALLOW
  prev_allow = starvejit_set_ffi_lex_allow(L, 1);
#endif
  /* Enforce text-only mode ("t") to also block double-BOM + \x1b payloads. */
  status = luaL_loadbufferx(L, src, src_len, chunkname, "t");
#ifdef STARVEJIT_HAS_FFI_LEX_ALLOW
  starvejit_set_ffi_lex_allow(L, prev_allow);
#endif

  free(buf);
  return (status == 0);
}

static void sj_plugin_depth_delta(lua_State *L, int state_idx, int delta)
{
  int d;
  state_idx = sj_absindex(L, state_idx);
  lua_getfield(L, state_idx, "plugin_depth");
  d = (int)lua_tointeger(L, -1) + delta;
  if (d < 0) d = 0;
  lua_pop(L, 1);
  lua_pushinteger(L, d);
  lua_setfield(L, state_idx, "plugin_depth");
}

/* Plugin-scoped require(name): upvalues = (state_tbl, owner_tbl) */
static int sj_plugin_scoped_require(lua_State *L)
{
  size_t nlen = 0;
  const char *name = luaL_checklstring(L, 1, &nlen);
  int state_idx = lua_upvalueindex(1);
  int owner_idx = lua_upvalueindex(2);
  int status;

  luaL_checkstack(L, 16, "plugin require");
  lua_settop(L, 1);
  if (memchr(name, '\0', nlen) == NULL &&
      sj_resolve_private_module(L, state_idx, name))
    return 1;

  /* Delegate non-extension modules to owner.require (if function) or orig_require,
  ** bumping plugin_depth unwind-safely so helper modules loaded lazily inside
  ** post-init plugin callbacks can also resolve private extension modules. */
  lua_pushliteral(L, "require");
  lua_rawget(L, owner_idx);
  if (!lua_isfunction(L, -1)) {
    lua_pop(L, 1);
    lua_getfield(L, state_idx, "orig_require");
  }
  lua_pushvalue(L, 1);
  sj_plugin_depth_delta(L, state_idx, +1);
  status = lua_pcall(L, 1, LUA_MULTRET, 0);
  sj_plugin_depth_delta(L, state_idx, -1);
  if (status != 0)
    return lua_error(L);
  return lua_gettop(L) - 1;
}

/* Plugin env __index(t, key): upvalues = (bindings_tbl, owner_tbl, captured _G) */
static int sj_plugin_env_index(lua_State *L)
{
  int bindings_idx = lua_upvalueindex(1);
  int owner_idx = lua_upvalueindex(2);

  /* 1. bindings[key] */
  lua_pushvalue(L, 2);
  lua_rawget(L, bindings_idx);
  if (!lua_isnil(L, -1)) return 1;
  lua_pop(L, 1);

  /* 2. owner[key] (raw first, then metatable if owner has one; special-case "env") */
  lua_pushvalue(L, 2);
  lua_rawget(L, owner_idx);
  if (!lua_isnil(L, -1)) return 1;
  lua_pop(L, 1);

  if (lua_type(L, 2) == LUA_TSTRING) {
    size_t klen = 0;
    const char *k = lua_tolstring(L, 2, &klen);
    if (k && klen == 3 && memcmp(k, "env", 3) == 0) {
      lua_pushvalue(L, owner_idx);
      return 1;
    }
  }

  if (lua_getmetatable(L, owner_idx)) {
    lua_pop(L, 1);
    lua_pushvalue(L, 2);
    lua_gettable(L, owner_idx);
    if (!lua_isnil(L, -1)) return 1;
    lua_pop(L, 1);
  }

  /* 3. rawget(captured _G, key) (avoids strict.lua false-positive and coroutine
  **    setfenv(0, ...) hijacking, matching sj_plugin_env_newindex) */
  lua_pushvalue(L, 2);
  lua_rawget(L, lua_upvalueindex(3));
  return 1;
}

/* Plugin env __newindex(t, key, val): upvalue 1 = captured _G.
** Forward ordinary global writes to the captured _G, while keeping writes to
** private stealth keys ("ffi", "jit", "io2") strictly plugin-local. */
static int sj_plugin_env_newindex(lua_State *L)
{
  if (lua_type(L, 2) == LUA_TSTRING) {
    size_t klen = 0;
    const char *k = lua_tolstring(L, 2, &klen);
    if (k && klen == 3 &&
        (memcmp(k, "ffi", 3) == 0 ||
         memcmp(k, "jit", 3) == 0 ||
         memcmp(k, "io2", 3) == 0)) {
      lua_pushvalue(L, 2);
      lua_pushvalue(L, 3);
      lua_rawset(L, 1);
      return 0;
    }
  }
  lua_pushvalue(L, 2);
  lua_pushvalue(L, 3);
  lua_settable(L, lua_upvalueindex(1));
  return 0;
}

/* ctx.get_config(key) or ctx:get_config(key):
** upvalues = (owner_tbl, config_tbl, ctx_tbl, state_tbl) */
static int sj_plugin_ctx_get_config(lua_State *L)
{
  int top = lua_gettop(L);
  int key_idx = 1;
  if (top >= 2 && lua_rawequal(L, 1, lua_upvalueindex(3)))
    key_idx = 2;

  luaL_checkstack(L, 8, "plugin get_config");
  lua_pushliteral(L, "GetModConfigData");
  lua_rawget(L, lua_upvalueindex(1));
  if (lua_isfunction(L, -1)) {
    int saved_depth, status;
    /* Isolate ordinary mod GetModConfigData from private plugin_depth so it
    ** cannot resolve private ffi/jit via _G.require; restore unwind-safely. */
    lua_getfield(L, lua_upvalueindex(4), "plugin_depth");
    saved_depth = (int)lua_tointeger(L, -1);
    lua_pop(L, 1);
    lua_pushinteger(L, 0);
    lua_setfield(L, lua_upvalueindex(4), "plugin_depth");

    if (key_idx <= top) lua_pushvalue(L, key_idx);
    else lua_pushnil(L);
    status = lua_pcall(L, 1, 1, 0);

    lua_pushinteger(L, saved_depth);
    lua_setfield(L, lua_upvalueindex(4), "plugin_depth");

    if (status != 0)
      return lua_error(L);
    if (!lua_isnil(L, -1))
      return 1;
    lua_pop(L, 1);
  } else {
    lua_pop(L, 1);
  }

  if (key_idx <= top) lua_pushvalue(L, key_idx);
  else lua_pushnil(L);
  lua_gettable(L, lua_upvalueindex(2));
  return 1;
}

/* ctx.import(relpath) or ctx:import(relpath):
** upvalues = (canon_root_str, plugin_env_tbl, ctx_tbl, state_tbl) */
static int sj_plugin_ctx_import(lua_State *L)
{
  int path_idx = 1;
  const char *canon_root;
  const char *relpath;
  int top_before;
  int status;

  luaL_checkstack(L, 16, "plugin import");
  if (lua_gettop(L) >= 2 && lua_rawequal(L, 1, lua_upvalueindex(3)))
    path_idx = 2;

  relpath = luaL_checkstring(L, path_idx);
  canon_root = lua_tostring(L, lua_upvalueindex(1));

  if (!sj_plugin_load_file(L, canon_root, relpath)) {
    return lua_error(L);
  }

  /* Bind chunk to plugin sandbox env and run chunk(ctx) unwind-safely. */
  lua_pushvalue(L, lua_upvalueindex(2));
  lua_setfenv(L, -2);
  lua_pushvalue(L, lua_upvalueindex(3));

  top_before = lua_gettop(L) - 2;
  sj_plugin_depth_delta(L, lua_upvalueindex(4), +1);
  status = lua_pcall(L, 1, LUA_MULTRET, 0);
  sj_plugin_depth_delta(L, lua_upvalueindex(4), -1);

  if (status != 0)
    return lua_error(L);
  return lua_gettop(L) - top_before;
}

static const char SJ_STAGED_CLOSED_KEY = 0;

/* ctx.services:get(id) or ctx.services.get(id):
** upvalues = (committed_services_tbl, staged_services_tbl, iface_tbl) */
static int sj_plugin_services_get(lua_State *L)
{
  int id_idx = 1;
  const char *id;
  if (lua_gettop(L) >= 2 && lua_rawequal(L, 1, lua_upvalueindex(3)))
    id_idx = 2;
  id = luaL_checkstring(L, id_idx);
  /* Check current plugin's staged services while staging is open, then committed. */
  lua_pushlightuserdata(L, (void *)&SJ_STAGED_CLOSED_KEY);
  lua_rawget(L, lua_upvalueindex(2));
  if (!lua_toboolean(L, -1)) {
    lua_pop(L, 1);
    lua_pushstring(L, id);
    lua_rawget(L, lua_upvalueindex(2));
    if (!lua_isnil(L, -1)) return 1;
    lua_pop(L, 1);
  } else {
    lua_pop(L, 1);
  }
  lua_pushstring(L, id);
  lua_rawget(L, lua_upvalueindex(1));
  return 1;
}

/* ctx.services:publish(id, val) or ctx.services.publish(id, val):
** Stages publication into staged_services_tbl; committed ONLY on pcall == 0.
** upvalues = (committed_services_tbl, staged_services_tbl, iface_tbl,
**             plugin_id_str, allowed_services_tbl) */
static int sj_plugin_services_publish(lua_State *L)
{
  int id_idx = 1;
  int val_idx = 2;
  const char *id;
  const char *plugin_id;
  if (lua_gettop(L) >= 2 && lua_rawequal(L, 1, lua_upvalueindex(3))) {
    id_idx = 2;
    val_idx = 3;
  }
  id = luaL_checkstring(L, id_idx);
  luaL_checkany(L, val_idx);
  if (lua_isnil(L, val_idx))
    return luaL_error(L, "cannot publish nil value for service '%s'", id);
  plugin_id = lua_tostring(L, lua_upvalueindex(4));
  if (!plugin_id) plugin_id = "<unknown>";
  lua_pushlightuserdata(L, (void *)&SJ_STAGED_CLOSED_KEY);
  lua_rawget(L, lua_upvalueindex(2));
  if (lua_toboolean(L, -1)) {
    lua_pop(L, 1);
    return luaL_error(L, "plugin '%s': cannot publish service '%s' after plugin initialization",
                      plugin_id, id);
  }
  lua_pop(L, 1);
  if (!sj_is_safe_id(id, SJ_PLUGIN_ID_MAX))
    return luaL_error(L, "invalid service id '%s'", id);
  if (strcmp(id, "vm.luajit") == 0 || strcmp(id, "io2") == 0 ||
      strcmp(id, "core.vm") == 0)
    return luaL_error(L, "cannot publish reserved service '%s'", id);

  /* Verify publisher owns this service ID (plugin id or manifest provides). */
  lua_pushstring(L, id);
  lua_rawget(L, lua_upvalueindex(5));
  if (!lua_toboolean(L, -1)) {
    lua_pop(L, 1);
    return luaL_error(L, "plugin '%s' is not authorized to publish service '%s'",
                      plugin_id, id);
  }
  lua_pop(L, 1);

  lua_pushstring(L, id);
  lua_rawget(L, lua_upvalueindex(1));
  if (!lua_isnil(L, -1)) {
    lua_pop(L, 1);
    return luaL_error(L, "plugin '%s': service '%s' is already published", plugin_id, id);
  }
  lua_pop(L, 1);

  lua_pushstring(L, id);
  lua_rawget(L, lua_upvalueindex(2));
  if (!lua_isnil(L, -1)) {
    lua_pop(L, 1);
    return luaL_error(L, "plugin '%s': service '%s' is already staged", plugin_id, id);
  }
  lua_pop(L, 1);

  lua_pushstring(L, id);
  lua_pushvalue(L, val_idx);
  lua_rawset(L, lua_upvalueindex(2));
  return 0;
}

/* Leaves 3 values on stack: (plugin_env, ctx, staged_services). */
static void sj_build_plugin_env_and_ctx(lua_State *L,
                                        int state_idx,
                                        int owner_idx,
                                        const SJPluginManifest *m)
{
  int bindings_idx, env_idx, ctx_idx, cfg_idx, svc_iface_idx, staged_idx, k;

  luaL_checkstack(L, 24, "build plugin env/ctx");
  state_idx = sj_absindex(L, state_idx);
  owner_idx = sj_absindex(L, owner_idx);

  /* 1. Build per-plugin bindings table */
  lua_createtable(L, 0, 10);
  bindings_idx = lua_gettop(L);

  lua_pushvalue(L, LUA_GLOBALSINDEX);
  lua_setfield(L, bindings_idx, "GLOBAL");

  lua_getfield(L, state_idx, "ffi");
  lua_setfield(L, bindings_idx, "ffi");

  lua_getfield(L, state_idx, "jit");
  lua_setfield(L, bindings_idx, "jit");

  lua_getfield(L, LUA_GLOBALSINDEX, "bit");
  lua_setfield(L, bindings_idx, "bit");

  lua_getfield(L, state_idx, "os_full");
  lua_setfield(L, bindings_idx, "os");

  lua_getfield(L, state_idx, "table_ext");
  lua_setfield(L, bindings_idx, "table");

  lua_getfield(L, state_idx, "string_ext");
  lua_setfield(L, bindings_idx, "string");

  lua_getfield(L, state_idx, "debug_ext");
  lua_setfield(L, bindings_idx, "debug");

  lua_pushvalue(L, state_idx);
  lua_pushvalue(L, owner_idx);
  lua_pushcclosure(L, sj_plugin_scoped_require, 2);
  lua_setfield(L, bindings_idx, "require");

  /* 2. Build plugin sandbox env = setmetatable({}, { __index = ..., __newindex = ... }) */
  lua_createtable(L, 0, 0);
  env_idx = lua_gettop(L);
  lua_createtable(L, 0, 2);
  lua_pushvalue(L, bindings_idx);
  lua_pushvalue(L, owner_idx);
  lua_pushvalue(L, LUA_GLOBALSINDEX);
  lua_pushcclosure(L, sj_plugin_env_index, 3);
  lua_setfield(L, -2, "__index");
  lua_pushvalue(L, LUA_GLOBALSINDEX);
  lua_pushcclosure(L, sj_plugin_env_newindex, 1);
  lua_setfield(L, -2, "__newindex");
  lua_setmetatable(L, env_idx);

  /* 3. Build ctx table */
  lua_createtable(L, 0, 10);
  ctx_idx = lua_gettop(L);

  lua_getfield(L, state_idx, "is_client");
  lua_setfield(L, ctx_idx, "is_client");

#if defined(_WIN32)
  lua_pushboolean(L, 1);
#else
  lua_pushboolean(L, 0);
#endif
  lua_setfield(L, ctx_idx, "is_windows");

  lua_pushboolean(L, 1);
  lua_setfield(L, ctx_idx, "has_luajit");

  lua_pushvalue(L, owner_idx);
  lua_setfield(L, ctx_idx, "mod_env");

  lua_createtable(L, 0, 0);
  cfg_idx = lua_gettop(L);
  lua_pushvalue(L, cfg_idx);
  lua_setfield(L, ctx_idx, "config");

  lua_pushvalue(L, owner_idx);
  lua_pushvalue(L, cfg_idx);
  lua_pushvalue(L, ctx_idx);
  lua_pushvalue(L, state_idx);
  lua_pushcclosure(L, sj_plugin_ctx_get_config, 4);
  lua_setfield(L, ctx_idx, "get_config");

  lua_pop(L, 1); /* pop cfg_idx */

  lua_pushstring(L, m->canon_root);
  lua_pushvalue(L, env_idx);
  lua_pushvalue(L, ctx_idx);
  lua_pushvalue(L, state_idx);
  lua_pushcclosure(L, sj_plugin_ctx_import, 4);
  lua_setfield(L, ctx_idx, "import");

  /* ctx.services (staged per plugin, committed only on pcall == 0) */
  lua_createtable(L, 0, 4);
  staged_idx = lua_gettop(L);

  lua_createtable(L, 0, 2);
  svc_iface_idx = lua_gettop(L);
  lua_getfield(L, state_idx, "services");
  lua_pushvalue(L, staged_idx);
  lua_pushvalue(L, svc_iface_idx);
  lua_pushcclosure(L, sj_plugin_services_get, 3);
  lua_setfield(L, svc_iface_idx, "get");

  lua_getfield(L, state_idx, "services");
  lua_pushvalue(L, staged_idx);
  lua_pushvalue(L, svc_iface_idx);
  lua_pushstring(L, m->id);
  lua_createtable(L, 0, m->n_provides + 1);
  lua_pushboolean(L, 1);
  lua_setfield(L, -2, m->id);
  for (k = 0; k < m->n_provides; k++) {
    lua_pushboolean(L, 1);
    lua_setfield(L, -2, m->provides_ids[k]);
  }
  lua_pushcclosure(L, sj_plugin_services_publish, 5);
  lua_setfield(L, svc_iface_idx, "publish");
  lua_setfield(L, ctx_idx, "services");

  /* ctx.injector & ctx.game_lua_injector */
  lua_getfield(L, state_idx, "injector");
  lua_setfield(L, ctx_idx, "injector");

  lua_createtable(L, 0, 0);
  lua_setfield(L, ctx_idx, "game_lua_injector");

  /* Remove temporary bindings_idx -> leaves (env, ctx, staged_services) */
  lua_remove(L, bindings_idx);
}

