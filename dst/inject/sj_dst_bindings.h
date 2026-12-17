/*
** StarveJIT DST Parity Bindings (PR-7)
**
** Provides Klei's Don't Starve Together Lua 5.1 engine bindings for standalone,
** embedded, and test environments:
**   - kleiloadlua(filename [, manifest [, chunkname]])
**   - kleifileexists(filename [, manifest [, filepath]])
**   - kleiregistermods(mods_table)
**   - Sandboxed io.open (restricted to data tree & unsafedata/ for writes)
**   - Restricted DST os library (clock, date, difftime, time)
**   - debug.traceback crash-reporter integration
*/

#ifndef STARVEJIT_DST_BINDINGS_H
#define STARVEJIT_DST_BINDINGS_H

#include <stddef.h>
#include "lua.h"
#include "lauxlib.h"
#include "luajit.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef void (*StarveJITCrashHandler)(lua_State *L,
                                      const char *err_msg,
                                      const char *traceback,
                                      void *userdata);

typedef struct StarveJITDSTConfig {
  const char *data_root;               /* Base data directory (default ".") */
  const char *mods_root;               /* Optional mods root (default "../mods") */
  int sandbox_io_os;                   /* Non-zero: sandbox io.open & restrict os.* */
  StarveJITCrashHandler crash_handler; /* Optional crash-reporter callback */
  void *crash_userdata;
} StarveJITDSTConfig;

/* Install DST bindings, sandboxed io.open, and crash-reporter hooks into L. */
int starvejit_dst_open(lua_State *L, const StarveJITDSTConfig *cfg);

/* Update or replace the crash-reporter handler on an already-initialized state. */
void starvejit_dst_set_crash_handler(lua_State *L,
                                     StarveJITCrashHandler handler,
                                     void *userdata);

/* Protected call integrated with debug.traceback and the DST crash reporter. */
int starvejit_dst_pcall(lua_State *L, int nargs, int nresults);

/* Push the registered mods table (from kleiregistermods) onto L's stack, or nil. */
void starvejit_dst_get_registered_mods(lua_State *L);

/* Klei C API extensions (checkboolean / optboolean). */
int starvejit_dst_checkboolean(lua_State *L, int narg);
int starvejit_dst_optboolean(lua_State *L, int narg, int def);

/* Klei VFS luaL_loadfile function signature (matches Lua 5.1 luaL_loadfile). */
typedef int (*sj_dst_loadfile_fn)(lua_State *L, const char *filename);

/* Replace _G.dofile and _G.loadfile with zero-upvalue Lua 5.1 C wrappers that
   route file loads through Klei's VFS luaL_loadfile (instead of raw fopen). */
void starvejit_dst_install_vfs_file_funcs(lua_State *L,
                                          sj_dst_loadfile_fn loadfile_fn);

/* Link Klei's package.preload table to StarveJIT's registry _PRELOAD table so
   lj_lib_prereg() modules (starvejit.util, starvejit.profile, table.new, etc.)
   remain discoverable via require() when using Klei's native luaopen_package. */
void starvejit_dst_sync_package_preload(lua_State *L);

#ifdef __cplusplus
}
#endif

#endif /* STARVEJIT_DST_BINDINGS_H */
