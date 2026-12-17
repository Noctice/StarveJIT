/*
** StarveJIT DST Lua Plugin Host (Layer 2: DontStarveLuaJIT2 3.6.x Compat)
**
** Provides drop-in compatibility for DontStarveLuaJIT2 3.6.x Lua plugins
** (plugin.json + plugin_main.lua + isolated ffi/jit/bit/io2/os/table/buffer
** surface + ctx / ctx.injector / ctx.services / ctx.import / ctx.get_config)
** while maintaining 100% Lua 5.1 parity and stealth outside explicit plugins:
**
**   - Zero _G / package.loaded / package.preload leakage of ffi/jit/io2.
**   - Zero main.lua source rewriting (hooks ModManager.LoadMods cleanly via a
**     C-closure wrapper on _G.require preserving fenv=package and what=="C").
**   - Lazy luaopen_ffi(L): zero FFI allocation when no plugin.json mod exists.
**   - Unwind-safe starvejit_set_ffi_lex_allow(L, 1/0) strictly scoped around
**     plugin_main.lua and ctx.import() compilation.
**   - Default policy: enabled (1) on Client, disabled (0) on Dedicated Server;
**     controllable via STARVEJIT_DST_PLUGINS=0|1.
*/

#ifndef STARVEJIT_DST_PLUGINS_H
#define STARVEJIT_DST_PLUGINS_H

#include "lua.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef void (*sj_dst_plugin_log_fn)(const char *msg);
typedef void (*sj_dst_plugin_preload_cb)(const char *plugin_id, const char *modname);

/* Register an optional pre-dispatch hook invoked right before executing a
** discovered plugin's entry chunk (e.g. so Win64 client Opt 8B can yield
** DrawAnimFrame's prologue before dst_animation_tween inspects it). */
void sj_dst_plugins_set_preload_cb(sj_dst_plugin_preload_cb cb);

/* Returns 1 if the Lua plugin host is enabled for this process/role.
**   STARVEJIT_DST_PLUGINS=0|false|off|no -> 0 (hard kill-switch)
**   STARVEJIT_DST_PLUGINS=1|true|on|yes  -> 1 (explicit opt-in on server)
**   unset / empty                        -> (is_client != 0)
*/
int sj_dst_plugins_is_enabled(int is_client);

/* Initialize per-lua_State plugin host metadata and wrap _G.require (C closure
** preserving fenv=package) to post-hook ModManager.LoadMods when require("mods")
** completes. Safe no-op when sj_dst_plugins_is_enabled(is_client) == 0.
*/
void sj_dst_plugins_init(lua_State *L, int is_client, sj_dst_plugin_log_fn log_fn);

/* Direct dispatcher for an array of mod environment tables at stack index
** mods_idx (each table having string field `modname`). Exposed primarily for
** C-API unit tests; production DST invokes this automatically after
** ModManager:LoadMods() completes. Returns number of plugins executed.
*/
int sj_dst_plugins_dispatch_mods(lua_State *L, int mods_idx);

/* Test-only path override (pass NULL to clear any override and restore
** automatic game/UGC/Workshop directory discovery).
*/
void sj_dst_plugins_set_test_paths(const char *game_root,
                                   const char *ugc_dir,
                                   const char *workshop_dir);

#ifdef __cplusplus
}
#endif

#endif /* STARVEJIT_DST_PLUGINS_H */
