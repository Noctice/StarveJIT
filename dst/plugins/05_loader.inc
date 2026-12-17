/* --- Dependency Resolution & Stable Topological Sort --------------------- */

static sj_dst_plugin_preload_cb g_sj_plugin_preload_cb = NULL;

void sj_dst_plugins_set_preload_cb(sj_dst_plugin_preload_cb cb)
{
  g_sj_plugin_preload_cb = cb;
}

static int sj_is_builtin_service(const char *id)
{
  return (strcmp(id, "vm.luajit") == 0 || strcmp(id, "io2") == 0);
}

static int sj_find_provider_index(const SJPluginManifest *arr,
                                  const uint8_t *active,
                                  int n,
                                  const char *service_id)
{
  int i, j;
  for (i = 0; i < n; i++) {
    if (!active[i]) continue;
    if (strcmp(arr[i].id, service_id) == 0) return i;
    for (j = 0; j < arr[i].n_provides; j++) {
      if (strcmp(arr[i].provides_ids[j], service_id) == 0) return i;
    }
  }
  return -1;
}

static int sj_resolve_and_order_plugins(const SJPluginManifest *arr,
                                        int n,
                                        int *order_out,
                                        sj_dst_plugin_log_fn log_fn)
{
  uint8_t *active = NULL;
  uint8_t *emitted = NULL;
  int *indeg = NULL;
  int out_cnt = 0;
  int i, j, k, changed;

  if (n <= 0) return 0;
  active = (uint8_t *)calloc((size_t)n, 1);
  emitted = (uint8_t *)calloc((size_t)n, 1);
  indeg = (int *)calloc((size_t)n, sizeof(int));
  if (!active || !emitted || !indeg) {
    free(active);
    free(emitted);
    free(indeg);
    return 0;
  }

  /* 1. Deduplicate plugin IDs and provided service IDs (preserving first). */
  for (i = 0; i < n; i++) {
    int dup = 0;
    for (j = 0; j < i; j++) {
      if (!active[j]) continue;
      if (strcmp(arr[j].id, arr[i].id) == 0) {
        sj_plog(log_fn, "duplicate plugin id '%s' in mod '%s' (already declared by '%s'); skipping",
                arr[i].id, arr[i].modname, arr[j].modname);
        dup = 1;
        break;
      }
      for (k = 0; k < arr[j].n_provides && !dup; k++) {
        if (strcmp(arr[j].provides_ids[k], arr[i].id) == 0) {
          sj_plog(log_fn, "plugin id '%s' collides with service provided by '%s'; skipping",
                  arr[i].id, arr[j].id);
          dup = 1;
          break;
        }
      }
      if (dup) break;
      for (k = 0; k < arr[i].n_provides && !dup; k++) {
        int m;
        if (strcmp(arr[j].id, arr[i].provides_ids[k]) == 0) {
          sj_plog(log_fn, "plugin '%s' provides '%s' which collides with plugin '%s'; skipping",
                  arr[i].id, arr[i].provides_ids[k], arr[j].id);
          dup = 1;
          break;
        }
        for (m = 0; m < arr[j].n_provides; m++) {
          if (strcmp(arr[j].provides_ids[m], arr[i].provides_ids[k]) == 0) {
            sj_plog(log_fn, "plugin '%s' provides duplicate service '%s' (already provided by '%s'); skipping",
                    arr[i].id, arr[i].provides_ids[k], arr[j].id);
            dup = 1;
            break;
          }
        }
      }
      if (dup) break;
    }
    if (!dup) active[i] = 1;
  }

  /* 2. Fixed-point pruning of plugins with missing or self-cyclic requirements. */
  do {
    changed = 0;
    for (i = 0; i < n; i++) {
      if (!active[i]) continue;
      for (k = 0; k < arr[i].n_requires; k++) {
        const char *req = arr[i].requires_ids[k];
        int prov;
        if (sj_is_builtin_service(req)) continue;
        prov = sj_find_provider_index(arr, active, n, req);
        if (prov < 0) {
          sj_plog(log_fn, "plugin '%s' requires unavailable service '%s'; skipping",
                  arr[i].id, req);
          active[i] = 0;
          changed = 1;
          break;
        }
        if (prov == i) {
          sj_plog(log_fn, "plugin '%s' has self-dependency on '%s'; skipping",
                  arr[i].id, req);
          active[i] = 0;
          changed = 1;
          break;
        }
      }
    }
  } while (changed);

  /* 3. Compute in-degrees (deduplicating multiple requires targeting the same provider). */
  for (i = 0; i < n; i++) {
    if (!active[i]) continue;
    for (k = 0; k < arr[i].n_requires; k++) {
      const char *req = arr[i].requires_ids[k];
      int prov, prev_k, seen = 0;
      if (sj_is_builtin_service(req)) continue;
      prov = sj_find_provider_index(arr, active, n, req);
      if (prov < 0) continue;
      for (prev_k = 0; prev_k < k; prev_k++) {
        if (!sj_is_builtin_service(arr[i].requires_ids[prev_k]) &&
            sj_find_provider_index(arr, active, n, arr[i].requires_ids[prev_k]) == prov) {
          seen = 1;
          break;
        }
      }
      if (!seen) indeg[i]++;
    }
  }

  /* 4. Stable Kahn's topological sort (always pick lowest original index with indeg==0). */
  for (;;) {
    int pick = -1;
    for (i = 0; i < n; i++) {
      if (active[i] && !emitted[i] && indeg[i] == 0) {
        pick = i;
        break;
      }
    }
    if (pick < 0) break;
    emitted[pick] = 1;
    order_out[out_cnt++] = pick;

    for (i = 0; i < n; i++) {
      int depends_on_pick = 0;
      if (!active[i] || emitted[i]) continue;
      for (k = 0; k < arr[i].n_requires; k++) {
        const char *req = arr[i].requires_ids[k];
        if (!sj_is_builtin_service(req) &&
            sj_find_provider_index(arr, active, n, req) == pick) {
          depends_on_pick = 1;
          break;
        }
      }
      if (depends_on_pick) indeg[i]--;
    }
  }

  /* 5. Report any remaining active plugins stuck in a dependency cycle. */
  for (i = 0; i < n; i++) {
    if (active[i] && !emitted[i]) {
      sj_plog(log_fn, "plugin '%s' skipped due to dependency cycle", arr[i].id);
    }
  }

  free(active);
  free(emitted);
  free(indeg);
  return out_cnt;
}

/* --- Main Plugin Dispatcher (OOM-Safe GC-Anchored Allocations) ----------- */

typedef struct SJDispatchBuf {
  SJPluginManifest *manifests;
  SJPluginManifest *scan_tmp;
  int *order;
  uint8_t *failed;
} SJDispatchBuf;

static void sj_dispatch_buf_release(SJDispatchBuf *b)
{
  if (!b) return;
  free(b->manifests); b->manifests = NULL;
  free(b->scan_tmp);  b->scan_tmp = NULL;
  free(b->order);     b->order = NULL;
  free(b->failed);    b->failed = NULL;
}

static int sj_dispatch_buf_gc(lua_State *L)
{
  SJDispatchBuf *b = (SJDispatchBuf *)lua_touserdata(L, 1);
  sj_dispatch_buf_release(b);
  return 0;
}

static SJDispatchBuf *sj_new_dispatch_buf(lua_State *L)
{
  SJDispatchBuf *b = (SJDispatchBuf *)lua_newuserdata(L, sizeof(SJDispatchBuf));
  memset(b, 0, sizeof(*b));
  if (luaL_newmetatable(L, SJ_DISPATCH_BUF_MT)) {
    lua_pushcfunction(L, sj_dispatch_buf_gc);
    lua_setfield(L, -2, "__gc");
  }
  lua_setmetatable(L, -2);
  return b;
}

static int sj_manifest_declares_service(const SJPluginManifest *m, const char *svc)
{
  int k;
  for (k = 0; k < m->n_provides; k++) {
    if (strcmp(m->provides_ids[k], svc) == 0) return 1;
  }
  return 0;
}

static int sj_check_runtime_deps_ok(lua_State *L,
                                    int state_idx,
                                    const SJPluginManifest *manifests,
                                    const int *order,
                                    const uint8_t *failed,
                                    int cur_pos,
                                    sj_dst_plugin_log_fn log_fn)
{
  const SJPluginManifest *m = &manifests[order[cur_pos]];
  int k, j;
  for (k = 0; k < m->n_requires; k++) {
    const char *req = m->requires_ids[k];
    if (sj_is_builtin_service(req)) continue;
    for (j = 0; j < cur_pos; j++) {
      int p = order[j];
      int by_id = (strcmp(manifests[p].id, req) == 0);
      int by_prov = sj_manifest_declares_service(&manifests[p], req);
      int prov_ok;
      if (!by_id && !by_prov) continue;
      if (failed[p]) {
        sj_plog(log_fn, "plugin '%s' skipped because required provider '%s' failed",
                m->id, manifests[p].id);
        return 0;
      }
      lua_getfield(L, state_idx, "succeeded");
      lua_getfield(L, -1, manifests[p].id);
      prov_ok = lua_toboolean(L, -1);
      lua_pop(L, 2);
      if (!prov_ok) {
        sj_plog(log_fn, "plugin '%s' skipped because required provider '%s' did not succeed",
                m->id, manifests[p].id);
        return 0;
      }
      if (by_prov) {
        int published;
        lua_getfield(L, state_idx, "services");
        lua_pushstring(L, req);
        lua_rawget(L, -2);
        published = !lua_isnil(L, -1);
        lua_pop(L, 2);
        if (!published) {
          sj_plog(log_fn, "plugin '%s' skipped because required service '%s' was not published by '%s'",
                  m->id, req, manifests[p].id);
          return 0;
        }
      }
      break;
    }
  }
  return 1;
}

static void sj_commit_staged_services(lua_State *L, int state_idx, int staged_idx)
{
  state_idx = sj_absindex(L, state_idx);
  staged_idx = sj_absindex(L, staged_idx);
  lua_getfield(L, state_idx, "services");
  lua_pushnil(L);
  while (lua_next(L, staged_idx) != 0) {
    if (lua_type(L, -2) == LUA_TSTRING) {
      lua_pushvalue(L, -2);
      lua_insert(L, -2);
      lua_rawset(L, -4);
    } else {
      lua_pop(L, 1);
    }
  }
  lua_pop(L, 1); /* pop committed services */
}

int sj_dst_plugins_dispatch_mods(lua_State *L, int mods_idx)
{
  int state_idx;
  sj_dst_plugin_log_fn log_fn;
  int n_mods, i;
  SJDispatchBuf *dbuf;
  int n_manifests = 0, cap_manifests = 0;
  int n_ordered = 0;
  int executed = 0;

  if (!L) return 0;
  if (!lua_checkstack(L, 32)) return 0;
  mods_idx = sj_absindex(L, mods_idx);
  if (!lua_istable(L, mods_idx)) return 0;
  if (!sj_push_plugin_state(L)) return 0;
  state_idx = lua_gettop(L);
  log_fn = sj_state_get_log_fn(L, state_idx);

  /* Cold-path guard against DontStarveLuaJIT2 loaded after sj_dst_plugins_init
  ** (e.g. via late dinput8.dll/winmm.dll attachment): skip plugin_main.lua
  ** dispatch so plugins are never double-executed on the same lua_State. */
  {
    const char *coload = sj_plugins_detect_coload();
    if (coload) {
      lua_getfield(L, state_idx, "coload_warned");
      if (!lua_toboolean(L, -1)) {
        lua_pop(L, 1);
        lua_pushboolean(L, 1);
        lua_setfield(L, state_idx, "coload_warned");
        sj_plog(log_fn, "co-loaded DontStarveLuaJIT2 detected (%s); skipping plugin_main.lua dispatch to avoid double-executing plugins", coload);
      } else {
        lua_pop(L, 1);
      }
      lua_pop(L, 1); /* state_idx */
      return 0;
    }
  }

  n_mods = (int)lua_objlen(L, mods_idx);
  if (n_mods <= 0) {
    lua_pop(L, 1);
    return 0;
  }

  /* Anchor all heap buffers in a GC userdata so OOM longjmp never leaks. */
  dbuf = sj_new_dispatch_buf(L);
  dbuf->scan_tmp = (SJPluginManifest *)malloc(sizeof(SJPluginManifest));
  if (!dbuf->scan_tmp) {
    lua_pop(L, 2); /* dbuf, state_idx */
    return 0;
  }

  /* Scan every loaded mod directory for plugin.json. */
  for (i = 1; i <= n_mods; i++) {
    const char *modname;
    char canon_root[SJ_PATH_MAX];
    char pjson_path[SJ_PATH_MAX];
    char err_buf[256];
    char *json_buf;
    size_t json_len = 0;
    SJPluginManifest *m = dbuf->scan_tmp;

    lua_rawgeti(L, mods_idx, i);
    if (!lua_istable(L, -1)) {
      lua_pop(L, 1);
      continue;
    }
    lua_pushliteral(L, "modname");
    lua_rawget(L, -2);
    modname = lua_isstring(L, -1) ? lua_tostring(L, -1) : NULL;
    if (!modname || !sj_resolve_mod_root(modname, canon_root, sizeof(canon_root))) {
      lua_pop(L, 2);
      continue;
    }

    /* Quick existence check before full read/parse (microseconds per normal mod). */
    if (!sj_path_join(pjson_path, sizeof(pjson_path), canon_root, "plugin.json") ||
        !sj_file_exists(pjson_path)) {
      lua_pop(L, 2);
      continue;
    }

    memset(m, 0, sizeof(*m));
    snprintf(m->modname, sizeof(m->modname), "%s", modname);
    snprintf(m->canon_root, sizeof(m->canon_root), "%s", canon_root);
    m->mod_lua_idx = i;

    lua_pop(L, 2); /* pop modname and mod table */

    json_buf = sj_read_file_in_root(canon_root, "plugin.json", SJ_JSON_MAX_BYTES,
                                    NULL, 0, &json_len, err_buf, sizeof(err_buf));
    if (!json_buf) {
      sj_plog(log_fn, "mod '%s': failed to read plugin.json (%s); skipping",
              m->modname, err_buf);
      continue;
    }
    if (!sj_parse_plugin_json(json_buf, json_len, m, err_buf, sizeof(err_buf))) {
      sj_plog(log_fn, "mod '%s': invalid plugin.json (%s); skipping",
              m->modname, err_buf);
      free(json_buf);
      continue;
    }
    free(json_buf);

    if (m->has_native) {
      sj_plog(log_fn, "plugin '%s' (mod '%s') declares native section (unsupported in Layer 1+2; native face skipped)",
              m->id, m->modname);
    }
    if (!m->has_lua) {
      sj_plog(log_fn, "plugin '%s' (mod '%s') has no lua face; skipping gracefully",
              m->id, m->modname);
      continue;
    }

    if (n_manifests >= cap_manifests) {
      int next_cap = cap_manifests ? cap_manifests * 2 : 8;
      SJPluginManifest *nm = (SJPluginManifest *)realloc(
          dbuf->manifests, (size_t)next_cap * sizeof(SJPluginManifest));
      if (!nm) break;
      dbuf->manifests = nm;
      cap_manifests = next_cap;
    }
    dbuf->manifests[n_manifests++] = *m;
  }

  free(dbuf->scan_tmp);
  dbuf->scan_tmp = NULL;

  if (n_manifests == 0) {
    sj_dispatch_buf_release(dbuf);
    lua_pop(L, 2); /* dbuf, state_idx */
    return 0;
  }

  /* Lazily initialize isolated FFI & LuaJIT extension surface only now! */
  sj_ensure_plugin_surface(L, state_idx);

  dbuf->order = (int *)malloc((size_t)n_manifests * sizeof(int));
  dbuf->failed = (uint8_t *)calloc((size_t)n_manifests, 1);
  if (dbuf->order && dbuf->failed) {
    n_ordered = sj_resolve_and_order_plugins(dbuf->manifests, n_manifests,
                                             dbuf->order, log_fn);
  }

  for (i = 0; i < n_ordered; i++) {
    int idx_m = dbuf->order[i];
    const SJPluginManifest *m = &dbuf->manifests[idx_m];
    int owner_idx, env_idx, ctx_idx, staged_idx, status;

    /* Per-lua_State attempted guard (prevents double-run in same VM, re-runs on Reset). */
    lua_getfield(L, state_idx, "attempted");
    lua_getfield(L, -1, m->id);
    if (lua_toboolean(L, -1)) {
      lua_pop(L, 2);
      continue;
    }
    lua_pop(L, 1);

    if (!sj_check_runtime_deps_ok(L, state_idx, dbuf->manifests,
                                  dbuf->order, dbuf->failed, i, log_fn)) {
      dbuf->failed[idx_m] = 1;
      lua_pop(L, 1); /* pop attempted */
      continue;
    }

    lua_pushboolean(L, 1);
    lua_setfield(L, -2, m->id);
    lua_pop(L, 1); /* pop attempted */

    lua_rawgeti(L, mods_idx, m->mod_lua_idx);
    owner_idx = lua_gettop(L);

    sj_build_plugin_env_and_ctx(L, state_idx, owner_idx, m);
    env_idx = lua_gettop(L) - 2;
    ctx_idx = lua_gettop(L) - 1;
    staged_idx = lua_gettop(L);

    if (!sj_plugin_load_file(L, m->canon_root, m->lua_entry)) {
      const char *err = lua_tostring(L, -1);
      sj_plog(log_fn, "plugin '%s' (%s) load failed: %s",
              m->id, m->lua_entry, err ? err : "(unknown error)");
      dbuf->failed[idx_m] = 1;
      lua_pop(L, 5); /* err, staged, ctx, env, owner */
      continue;
    }

    lua_pushvalue(L, env_idx);
    lua_setfenv(L, -2);
    lua_pushvalue(L, ctx_idx);

    sj_plog(log_fn, "loading plugin '%s' (mod '%s', entry '%s')",
            m->id, m->modname, m->lua_entry);

    if (g_sj_plugin_preload_cb)
      g_sj_plugin_preload_cb(m->id, m->modname);

    sj_plugin_depth_delta(L, state_idx, +1);
    status = lua_pcall(L, 1, 0, 0);
    sj_plugin_depth_delta(L, state_idx, -1);

    if (status != 0) {
      const char *err = lua_tostring(L, -1);
      sj_plog(log_fn, "plugin '%s' runtime error: %s",
              m->id, err ? err : "(non-string error)");
      dbuf->failed[idx_m] = 1;
      lua_pop(L, 1);
    } else {
      sj_commit_staged_services(L, state_idx, staged_idx);
      lua_getfield(L, state_idx, "succeeded");
      lua_pushboolean(L, 1);
      lua_setfield(L, -2, m->id);
      lua_pop(L, 1);
      executed++;
    }

    /* Close staging once plugin init finishes so retained ctx cannot publish
    ** post-init or observe rolled-back staged entries. */
    lua_pushlightuserdata(L, (void *)&SJ_STAGED_CLOSED_KEY);
    lua_pushboolean(L, 1);
    lua_rawset(L, staged_idx);

    lua_pop(L, 4); /* staged, ctx, env, owner */
  }

  sj_dispatch_buf_release(dbuf);
  lua_pop(L, 2); /* dbuf, state_idx */
  return executed;
}

/* --- ModManager.LoadMods Post-Hook & Stealth _G.require Wrapper ---------- */

/* Collect successfully loaded, mode-compatible mods from ModManager into a fresh
** array table and dispatch their Lua plugins. Returns 1 once an eligible
** non-worldgen self.mods table was inspected (including empty {}), or 0 on
** early bail (worldgen / WORLDGEN_MAIN / non-table self.mods). */
static int sj_dispatch_from_modmanager(lua_State *L, int modmgr_idx)
{
  int failed_idx, out_idx, n_mods, i, out_n = 0;
  int has_compat_fn = 0, kmi_idx = 0, compat_fn_idx = 0;

  if (!lua_checkstack(L, 32)) return 0;
  modmgr_idx = sj_absindex(L, modmgr_idx);
  if (!lua_istable(L, modmgr_idx)) return 0;

  /* Never execute Client/Server FFI plugins inside DST's background WorldGen
  ** thread (which runs scripts/worldgen_main.lua -> ModManager:LoadMods(true)
  ** concurrently with the live main/render thread). */
  lua_getfield(L, modmgr_idx, "worldgen");
  if (lua_toboolean(L, -1)) {
    lua_pop(L, 1);
    return 0;
  }
  lua_pop(L, 1);

  lua_pushliteral(L, "WORLDGEN_MAIN");
  lua_rawget(L, LUA_GLOBALSINDEX);
  if (!lua_isnil(L, -1)) {
    lua_pop(L, 1);
    return 0;
  }
  lua_pop(L, 1);

  lua_getfield(L, modmgr_idx, "mods");
  if (!lua_istable(L, -1)) {
    lua_pop(L, 1);
    return 0;
  }

  /* Build failedmods set */
  lua_createtable(L, 0, 4);
  failed_idx = lua_gettop(L);
  lua_getfield(L, modmgr_idx, "failedmods");
  if (lua_istable(L, -1)) {
    int nf = (int)lua_objlen(L, -1);
    for (i = 1; i <= nf; i++) {
      lua_rawgeti(L, -1, i);
      if (lua_istable(L, -1)) {
        lua_getfield(L, -1, "name");
        if (lua_isstring(L, -1)) {
          lua_pushboolean(L, 1);
          lua_rawset(L, failed_idx);
        } else {
          lua_pop(L, 1);
        }
      }
      lua_pop(L, 1);
    }
  }
  lua_pop(L, 1); /* pop failedmods */

  /* Optional KnownModIndex:IsModCompatibleWithMode(modname) filter */
  lua_pushliteral(L, "KnownModIndex");
  lua_rawget(L, LUA_GLOBALSINDEX);
  if (lua_istable(L, -1)) {
    kmi_idx = lua_gettop(L);
    lua_getfield(L, kmi_idx, "IsModCompatibleWithMode");
    if (lua_isfunction(L, -1)) {
      compat_fn_idx = lua_gettop(L);
      has_compat_fn = 1;
    } else {
      lua_pop(L, 2);
      kmi_idx = 0;
    }
  } else {
    lua_pop(L, 1);
  }

  lua_createtable(L, 8, 0);
  out_idx = lua_gettop(L);

  n_mods = (int)lua_objlen(L, failed_idx - 1);
  for (i = 1; i <= n_mods; i++) {
    int skip = 0;
    lua_rawgeti(L, failed_idx - 1, i);
    if (!lua_istable(L, -1)) {
      lua_pop(L, 1);
      continue;
    }
    lua_pushliteral(L, "modname");
    lua_rawget(L, -2);
    if (!lua_isstring(L, -1)) {
      lua_pop(L, 2);
      continue;
    }

    /* Skip failed mods */
    lua_pushvalue(L, -1);
    lua_rawget(L, failed_idx);
    if (lua_toboolean(L, -1)) skip = 1;
    lua_pop(L, 1);

    /* Respect KnownModIndex:IsModCompatibleWithMode(modname) if present */
    if (!skip && has_compat_fn) {
      lua_pushvalue(L, compat_fn_idx);
      lua_pushvalue(L, kmi_idx);
      lua_pushvalue(L, -3); /* modname */
      if (lua_pcall(L, 2, 1, 0) == 0) {
        if (!lua_toboolean(L, -1)) skip = 1;
      }
      lua_pop(L, 1);
    }

    lua_pop(L, 1); /* pop modname */
    if (!skip) {
      lua_rawseti(L, out_idx, ++out_n);
    } else {
      lua_pop(L, 1);
    }
  }

  if (out_n > 0) {
    sj_dst_plugins_dispatch_mods(L, out_idx);
  }

  /* Clean stack back to entry height */
  lua_pop(L, 1); /* out_idx */
  if (has_compat_fn) lua_pop(L, 2); /* compat_fn_idx, kmi_idx */
  lua_pop(L, 2); /* failed_idx, self.mods */
  return 1;
}

static int sj_plugin_loadmods_wrap(lua_State *L);

static void sj_restore_loadmods_if_wrapper(lua_State *L, int tbl_idx,
                                           int wrap_idx, int orig_idx,
                                           int was_raw)
{
  tbl_idx = sj_absindex(L, tbl_idx);
  wrap_idx = sj_absindex(L, wrap_idx);
  orig_idx = sj_absindex(L, orig_idx);
  if (!lua_istable(L, tbl_idx)) return;
  lua_pushliteral(L, "LoadMods");
  lua_rawget(L, tbl_idx);
  if (lua_rawequal(L, -1, wrap_idx)) {
    lua_pop(L, 1);
    lua_pushliteral(L, "LoadMods");
    if (was_raw)
      lua_pushvalue(L, orig_idx);
    else
      lua_pushnil(L);
    lua_rawset(L, tbl_idx);
  } else {
    lua_pop(L, 1);
  }
}

/* Post-hook wrapper for ModManager:LoadMods(...):
**   upvalue 1 = orig_LoadMods
**   upvalue 2 = was_raw (boolean: ModManager originally had a raw "LoadMods" key) */
static int sj_plugin_loadmods_wrap(lua_State *L)
{
  int nargs = lua_gettop(L);
  int had_self = (nargs >= 1 && lua_istable(L, 1));
  /* Capture LoadMods(true) worldgen argument before lua_call pops args. */
  int is_worldgen_arg = (had_self && nargs >= 2 && lua_toboolean(L, 2));
  int self_ref_idx = 0;
  int nret;

  luaL_checkstack(L, 32, "ModManager.LoadMods wrapper");
  if (had_self) {
    lua_pushvalue(L, 1);
    lua_insert(L, 1); /* stack[1] = saved self, stack[2..nargs+1] = original args */
    self_ref_idx = 1;
  }

  lua_pushvalue(L, lua_upvalueindex(1));
  lua_insert(L, self_ref_idx + 1);
  lua_call(L, nargs, LUA_MULTRET);

  nret = lua_gettop(L) - self_ref_idx;
  if (had_self) {
    if (!is_worldgen_arg && sj_dispatch_from_modmanager(L, self_ref_idx)) {
      int was_raw = lua_toboolean(L, lua_upvalueindex(2));
      lua_Debug ar;
      if (lua_getstack(L, 0, &ar) && lua_getinfo(L, "f", &ar)) {
        int wrap_idx = lua_gettop(L);
        /* Restore original ModManager.LoadMods (or remove raw shadow if inherited)
        ** only if no mod has wrapped/replaced it. */
        sj_restore_loadmods_if_wrapper(L, self_ref_idx, wrap_idx,
                                       lua_upvalueindex(1), was_raw);
        lua_pushliteral(L, "ModManager");
        lua_rawget(L, LUA_GLOBALSINDEX);
        sj_restore_loadmods_if_wrapper(L, -1, wrap_idx,
                                       lua_upvalueindex(1), was_raw);
        lua_pop(L, 2); /* ModManager, wrap_idx */
      }
    }
    lua_remove(L, self_ref_idx);
  }
  return nret;
}

static void sj_try_hook_modmanager(lua_State *L, int state_idx)
{
  state_idx = sj_absindex(L, state_idx);
  lua_getfield(L, state_idx, "hooked_mods");
  if (lua_toboolean(L, -1)) {
    lua_pop(L, 1);
    return;
  }
  lua_pop(L, 1);

  lua_pushliteral(L, "ModManager");
  lua_rawget(L, LUA_GLOBALSINDEX);
  if (lua_istable(L, -1)) {
    int modmgr_idx = lua_gettop(L);
    int was_raw;
    lua_pushliteral(L, "LoadMods");
    lua_rawget(L, modmgr_idx);
    was_raw = !lua_isnil(L, -1);
    lua_pop(L, 1);

    lua_getfield(L, modmgr_idx, "LoadMods");
    if (lua_isfunction(L, -1)) {
      lua_pushboolean(L, was_raw);
      lua_pushcclosure(L, sj_plugin_loadmods_wrap, 2);
      lua_pushliteral(L, "LoadMods");
      lua_insert(L, -2);
      lua_rawset(L, modmgr_idx);
      lua_pushboolean(L, 1);
      lua_setfield(L, state_idx, "hooked_mods");
    } else {
      lua_pop(L, 1);
    }
  }
  lua_pop(L, 1);
}

/* Stealth C-function wrapper for _G.require (nups == 0, what == "C",
** fenv == package, exact arg-error attribution "bad argument #1 to 'require'"). */
static int sj_plugin_global_require(lua_State *L)
{
  size_t mod_len = 0;
  const char *mod_arg = luaL_checklstring(L, 1, &mod_len);
  int nargs = lua_gettop(L);
  int has_nul = (memchr(mod_arg, '\0', mod_len) != NULL);
  int is_mods = (!has_nul && mod_len == 4 && memcmp(mod_arg, "mods", 4) == 0);

  luaL_checkstack(L, 16, "require wrapper");

  if (!sj_push_plugin_state(L)) {
    return luaL_error(L, "internal require state missing");
  }
  {
    int st_idx = lua_gettop(L);
    if (!is_mods && !has_nul) {
      int depth;
      lua_getfield(L, st_idx, "plugin_depth");
      depth = (int)lua_tointeger(L, -1);
      lua_pop(L, 1);
      if (depth > 0 && sj_resolve_private_module(L, st_idx, mod_arg)) {
        lua_remove(L, st_idx);
        return 1;
      }
    }
    lua_getfield(L, st_idx, "orig_require");
    lua_remove(L, st_idx); /* keep only orig_require on top */
  }

  lua_insert(L, 1);
  lua_call(L, nargs, LUA_MULTRET);

  if (is_mods && sj_push_plugin_state(L)) {
    sj_try_hook_modmanager(L, -1);
    lua_pop(L, 1);
  }
  return lua_gettop(L);
}

/* --- Public Entrypoint: sj_dst_plugins_init ------------------------------ */

void sj_dst_plugins_init(lua_State *L, int is_client, sj_dst_plugin_log_fn log_fn)
{
  int state_idx;

  if (!L) return;
  if (!sj_dst_plugins_is_enabled(is_client)) {
    return;
  }
  /* Cold-path co-load check: if DontStarveLuaJIT2 is already loaded in this
  ** process, skip StarveJIT's plugin host so plugins are not double-executed. */
  {
    const char *coload = sj_plugins_detect_coload();
    if (coload) {
      sj_plog(log_fn, "co-loaded DontStarveLuaJIT2 detected (%s); skipping StarveJIT plugin host to avoid double-executing plugins", coload);
      return;
    }
  }
  luaL_checkstack(L, 16, "plugin init");

  /* Avoid double-initialization on the same lua_State. */
  if (sj_push_plugin_state(L)) {
    lua_pop(L, 1);
    return;
  }

  /* Create private registry state table. */
  lua_createtable(L, 0, 16);
  state_idx = lua_gettop(L);

  lua_pushboolean(L, is_client ? 1 : 0);
  lua_setfield(L, state_idx, "is_client");

  if (log_fn) {
    lua_pushlightuserdata(L, (void *)(uintptr_t)log_fn);
    lua_setfield(L, state_idx, "log_ud");
  }

  lua_pushinteger(L, 0);
  lua_setfield(L, state_idx, "plugin_depth");

  lua_pushboolean(L, 0);
  lua_setfield(L, state_idx, "hooked_mods");

  lua_createtable(L, 0, 8);
  lua_setfield(L, state_idx, "attempted");

  lua_createtable(L, 0, 8);
  lua_setfield(L, state_idx, "succeeded");

  /* Capture private full os table (with os.getenv) before any user Lua runs,
  ** preserving Klei's sandboxed _G.os and package.loaded.os untouched. */
  sj_capture_private_os_full(L);
  lua_setfield(L, state_idx, "os_full");

  /* Create private UTF-8-aware io2 library (never touches _G.io or FILE*). */
  sj_io2_create_table(L);
  lua_pushvalue(L, -1);
  lua_setfield(L, state_idx, "io2");

  /* Initialize built-in services table: "vm.luajit" = true, "io2" = factory(). */
  lua_createtable(L, 0, 8);
  lua_pushboolean(L, 1);
  lua_setfield(L, -2, "vm.luajit");
  lua_pushvalue(L, -2); /* io2 table as upvalue 1 */
  lua_pushcclosure(L, sj_service_io2_factory, 1);
  lua_setfield(L, -2, "io2");
  lua_setfield(L, state_idx, "services");
  lua_pop(L, 1); /* pop io2 table */

  /* Build ctx.injector table. */
  {
    static const luaL_Reg injector_funcs[] = {
      { "DS_LUAJIT_get_workshop_dir", sj_injector_get_workshop_dir },
      { "DS_LUAJIT_get_mod_dir",      sj_injector_get_mod_dir },
      { "DS_LUAJIT_get_vm_type_name", sj_injector_get_vm_type_name },
      { "DS_LUAJIT_get_mod_version",  sj_injector_get_mod_version },
      { "DS_LUAJIT_can_switch_vm",    sj_injector_can_switch_vm },
      { NULL, NULL }
    };
    lua_createtable(L, 0, 6);
    luaL_register(L, NULL, injector_funcs);
    lua_setfield(L, state_idx, "injector");
  }

  /* Store state table in Lua registry under private lightuserdata key. */
  lua_pushlightuserdata(L, (void *)&SJ_PLUGINS_REG_KEY);
  lua_pushvalue(L, state_idx);
  lua_rawset(L, LUA_REGISTRYINDEX);

  /* Wrap _G.require as a zero-upvalue C function preserving fenv=package
  ** (matching vanilla lib_package.c:624 with nups == 0). */
  lua_pushliteral(L, "require");
  lua_rawget(L, LUA_GLOBALSINDEX);
  if (lua_isfunction(L, -1)) {
    lua_pushvalue(L, -1);
    lua_setfield(L, state_idx, "orig_require");

    lua_pushcfunction(L, sj_plugin_global_require);
    lua_getfenv(L, -2);   /* preserve package fenv on wrapper */
    lua_setfenv(L, -2);
    lua_pushliteral(L, "require");
    lua_insert(L, -2);
    lua_rawset(L, LUA_GLOBALSINDEX);
  }
  lua_pop(L, 2); /* pop orig_require and state_idx */
}
