/*
** StarveJIT DST Parity Bindings (PR-7)
*/

#include "sj_dst_bindings.h"
#include "lualib.h"

#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#define SJ_DST_CFG_KEY   "STARVEJIT_DST_CONFIG"
#define SJ_DST_MODS_KEY  "STARVEJIT_DST_REGISTERED_MODS"
#define SJ_DST_IO_ORIG   "STARVEJIT_DST_ORIG_IO_OPEN"

typedef struct SJDSTState {
  char data_root[PATH_MAX];
  char mods_root[PATH_MAX];
  int sandbox_io_os;
  StarveJITCrashHandler crash_handler;
  void *crash_userdata;
} SJDSTState;

static SJDSTState *get_dst_state(lua_State *L)
{
  SJDSTState *st;
  lua_getfield(L, LUA_REGISTRYINDEX, SJ_DST_CFG_KEY);
  st = (SJDSTState *)lua_touserdata(L, -1);
  lua_pop(L, 1);
  return st;
}

static int normalize_slashes(const char *src, char *dst, size_t dstsz)
{
  size_t i = 0;
  if (!src || dstsz == 0) {
    if (dstsz > 0) dst[0] = '\0';
    return 0;
  }
  while (src[i]) {
    if (i + 1 >= dstsz) {
      dst[0] = '\0';
      return 0;
    }
    dst[i] = (src[i] == '\\') ? '/' : src[i];
    i++;
  }
  dst[i] = '\0';
  return 1;
}

/* Returns 1 if path is safe (relative, no "..", no leading "/"). */
static int is_safe_relative_path(const char *rel)
{
  const char *p = rel;
  if (!rel || rel[0] == '\0') return 0;
  if (rel[0] == '/' || rel[0] == '\\') return 0;
  /* Reject Windows drive letters like C:... */
  if (isalpha((unsigned char)rel[0]) && rel[1] == ':') return 0;

  while (*p) {
    if (p[0] == '.' && p[1] == '.' &&
        (p[2] == '\0' || p[2] == '/' || p[2] == '\\')) {
      return 0;
    }
    while (*p && *p != '/' && *p != '\\') p++;
    while (*p == '/' || *p == '\\') p++;
  }
  return 1;
}

static int file_exists_regular(const char *path)
{
  struct stat st;
  if (stat(path, &st) != 0) return 0;
  return S_ISREG(st.st_mode) ? 1 : 0;
}

/* Resolve a DST asset/script filename against data_root (and mods_root for ../mods/). */
static int resolve_dst_path(const SJDSTState *st, const char *raw_filename,
                            char *out, size_t outsz)
{
  char norm[PATH_MAX];
  int wr;
  if (!normalize_slashes(raw_filename, norm, sizeof(norm)) || norm[0] == '\0')
    return 0;

  /* Allow DST's standard "../mods/..." prefix mapped into mods_root. */
  if (strncmp(norm, "../mods/", 8) == 0 && st->mods_root[0] != '\0') {
    const char *rest = norm + 8;
    if (!is_safe_relative_path(rest)) return 0;
    wr = snprintf(out, outsz, "%s/%s", st->mods_root, rest);
    if (wr < 0 || (size_t)wr >= outsz) return 0;
    return 1;
  }

  /* Absolute path allowed only for kleiloadlua/kleifileexists if explicitly
     inside data_root or when sandboxing is disabled. */
  if (norm[0] == '/') {
    if (!st->sandbox_io_os) {
      wr = snprintf(out, outsz, "%s", norm);
      if (wr < 0 || (size_t)wr >= outsz) return 0;
      return 1;
    }
    return 0;
  }

  if (!is_safe_relative_path(norm)) return 0;

  if (st->data_root[0] != '\0' && strcmp(st->data_root, ".") != 0) {
    wr = snprintf(out, outsz, "%s/%s", st->data_root, norm);
    if (wr < 0 || (size_t)wr >= outsz) return 0;
  } else {
    wr = snprintf(out, outsz, "%s", norm);
    if (wr < 0 || (size_t)wr >= outsz) return 0;
  }
  return 1;
}

static char *read_entire_file(const char *path, size_t *out_len)
{
  FILE *fp = fopen(path, "rb");
  long sz;
  char *buf;
  size_t nread;

  if (!fp) return NULL;
  if (fseek(fp, 0, SEEK_END) != 0) { fclose(fp); return NULL; }
  sz = ftell(fp);
  if (sz < 0) { fclose(fp); return NULL; }
  if (fseek(fp, 0, SEEK_SET) != 0) { fclose(fp); return NULL; }

  buf = (char *)malloc((size_t)sz + 1);
  if (!buf) { fclose(fp); return NULL; }

  nread = (sz > 0) ? fread(buf, 1, (size_t)sz, fp) : 0;
  fclose(fp);
  if (nread != (size_t)sz) {
    free(buf);
    return NULL;
  }
  buf[sz] = '\0';
  *out_len = (size_t)sz;
  return buf;
}

/*
** kleiloadlua(filename [, manifest [, chunkname]])
**
** Exact DST semantics:
**   - File not found -> returns nil
**   - Syntax/load error -> returns error message string (NOT nil, err)
**   - Success (both .lua source and \x1bLuaQ .luac bytecode) -> returns function
**   - Optional 3rd arg chunkname overrides function source via starvejit_setfuncsource
*/
static int l_kleiloadlua(lua_State *L)
{
  const SJDSTState *st = get_dst_state(L);
  const char *filename = luaL_checkstring(L, 1);
  const char *chunkname = luaL_optstring(L, 3, NULL);
  char resolved[PATH_MAX];
  char chunk_buf[PATH_MAX + 2];
  char *data;
  size_t len = 0;
  int status;

  if (!st || !resolve_dst_path(st, filename, resolved, sizeof(resolved))) {
    lua_pushnil(L);
    return 1;
  }

  if (!file_exists_regular(resolved)) {
    lua_pushnil(L);
    return 1;
  }

  data = read_entire_file(resolved, &len);
  if (!data) {
    lua_pushnil(L);
    return 1;
  }

  /* Strip UTF-8 BOM if present on text Lua files (matching DST behavior). */
  const char *src = data;
  size_t srclen = len;
  if (srclen >= 3 &&
      (unsigned char)src[0] == 0xEF &&
      (unsigned char)src[1] == 0xBB &&
      (unsigned char)src[2] == 0xBF) {
    src += 3;
    srclen -= 3;
  }

  snprintf(chunk_buf, sizeof(chunk_buf), "@%s", chunkname ? chunkname : filename);
  status = luaL_loadbuffer(L, src, srclen, chunk_buf);
  free(data);

  if (status != 0) {
    /* Return error string directly, matching DST's kleiloadlua convention. */
    return 1;
  }

  if (chunkname && chunkname[0] != '\0') {
    starvejit_setfuncsource(L, -1, chunk_buf);
  }
  return 1;
}

/*
** kleifileexists(filename [, manifest [, filepath]]) -> boolean
*/
static int l_kleifileexists(lua_State *L)
{
  const SJDSTState *st = get_dst_state(L);
  const char *filename = luaL_checkstring(L, 1);
  char resolved[PATH_MAX];

  if (!st || !resolve_dst_path(st, filename, resolved, sizeof(resolved))) {
    lua_pushboolean(L, 0);
    return 1;
  }
  lua_pushboolean(L, file_exists_regular(resolved));
  return 1;
}

/*
** kleiregistermods(mods_table)
*/
static int l_kleiregistermods(lua_State *L)
{
  if (lua_gettop(L) >= 1 && lua_istable(L, 1)) {
    lua_pushvalue(L, 1);
  } else {
    lua_newtable(L);
  }
  lua_setfield(L, LUA_REGISTRYINDEX, SJ_DST_MODS_KEY);
  return 0;
}

/*
** Sandboxed io.open(filename [, mode])
** Matches official DST:
**   - Rejects absolute paths and ".." traversal by raising luaL_error("invalid filepath")
**   - For write/append/update modes ('w', 'a', '+'), requires first path
**     component to be "unsafedata" (matching DST's liolib.c check!)
**   - Resolves path relative to data_root and delegates to original io.open
*/
static int l_sandboxed_io_open(lua_State *L)
{
  const SJDSTState *st = get_dst_state(L);
  const char *filename = luaL_checkstring(L, 1);
  const char *mode = luaL_optstring(L, 2, "r");
  char norm[PATH_MAX];
  char resolved[PATH_MAX];
  int base_top;
  int is_write;

  if (!normalize_slashes(filename, norm, sizeof(norm)) ||
      !is_safe_relative_path(norm)) {
    return luaL_error(L, "invalid filepath");
  }

  is_write = (strchr(mode, 'w') != NULL ||
              strchr(mode, 'a') != NULL ||
              strchr(mode, '+') != NULL);
  if (is_write && strncmp(norm, "unsafedata/", 11) != 0) {
    return luaL_error(L, "invalid filepath");
  }

  if (!st || !resolve_dst_path(st, norm, resolved, sizeof(resolved))) {
    return luaL_error(L, "invalid filepath");
  }

  base_top = lua_gettop(L);
  lua_getfield(L, LUA_REGISTRYINDEX, SJ_DST_IO_ORIG);
  lua_pushstring(L, resolved);
  lua_pushstring(L, mode);
  lua_call(L, 2, LUA_MULTRET);
  return lua_gettop(L) - base_top;
}

static void apply_io_os_sandbox(lua_State *L)
{
  /* Sandbox io: wrap io.open idempotently, remove io.popen & io.tmpfile (matching DST). */
  lua_getglobal(L, "io");
  if (lua_istable(L, -1)) {
    lua_getfield(L, LUA_REGISTRYINDEX, SJ_DST_IO_ORIG);
    if (lua_isnil(L, -1)) {
      lua_pop(L, 1);
      lua_getfield(L, -1, "open");
      if (lua_isfunction(L, -1) && lua_tocfunction(L, -1) != l_sandboxed_io_open) {
        lua_setfield(L, LUA_REGISTRYINDEX, SJ_DST_IO_ORIG);
      } else {
        lua_pop(L, 1);
      }
    } else {
      lua_pop(L, 1);
    }
    lua_getfield(L, LUA_REGISTRYINDEX, SJ_DST_IO_ORIG);
    if (lua_isfunction(L, -1)) {
      lua_pop(L, 1);
      lua_pushcfunction(L, l_sandboxed_io_open);
      lua_setfield(L, -2, "open");
    } else {
      lua_pop(L, 1);
    }
    lua_pushnil(L); lua_setfield(L, -2, "popen");
    lua_pushnil(L); lua_setfield(L, -2, "tmpfile");
  }
  lua_pop(L, 1);

  /* Restrict os to {clock, date, difftime, time} matching DST's loslib. */
  lua_getglobal(L, "os");
  if (lua_istable(L, -1)) {
    static const char *const forbidden[] = {
      "execute", "exit", "getenv", "remove", "rename", "setlocale", "tmpname",
      NULL
    };
    int i;
    for (i = 0; forbidden[i]; i++) {
      lua_pushnil(L);
      lua_setfield(L, -2, forbidden[i]);
    }
  }
  lua_pop(L, 1);
}

static int l_dst_errhandler(lua_State *L)
{
  SJDSTState *st = get_dst_state(L);
  const char *raw_err = lua_tostring(L, 1);
  const char *tb_str = NULL;

  /* Format full traceback via debug.traceback (with StarveJIT Lua 5.1 parity).
  ** Use lua_rawget so throwing __index metamethods cannot trigger LUA_ERRERR
  ** and bypass crash_handler. */
  lua_pushliteral(L, "debug");
  lua_rawget(L, LUA_GLOBALSINDEX);
  if (lua_istable(L, -1)) {
    lua_pushliteral(L, "traceback");
    lua_rawget(L, -2);
    if (lua_isfunction(L, -1)) {
      lua_pushvalue(L, 1);
      lua_pushinteger(L, 2);
      if (lua_pcall(L, 2, 1, 0) == 0) {
        tb_str = lua_tostring(L, -1);
      } else {
        lua_pop(L, 1);
      }
    } else {
      lua_pop(L, 1);
    }
  }
  if (!tb_str) {
    lua_pushvalue(L, 1);
    tb_str = raw_err ? raw_err : "(error object is not a string)";
  }

  if (st && st->crash_handler) {
    st->crash_handler(L, raw_err ? raw_err : "", tb_str, st->crash_userdata);
  }
  return 1;
}

int starvejit_dst_open(lua_State *L, const StarveJITDSTConfig *cfg)
{
  SJDSTState *st;
  const char *data_root = (cfg && cfg->data_root && cfg->data_root[0]) ? cfg->data_root : ".";
  const char *mods_root = (cfg && cfg->mods_root) ? cfg->mods_root : "../mods";

  st = (SJDSTState *)lua_newuserdata(L, sizeof(SJDSTState));
  memset(st, 0, sizeof(*st));
  snprintf(st->data_root, sizeof(st->data_root), "%s", data_root);
  snprintf(st->mods_root, sizeof(st->mods_root), "%s", mods_root);
  st->sandbox_io_os = cfg ? cfg->sandbox_io_os : 1;
  st->crash_handler = cfg ? cfg->crash_handler : NULL;
  st->crash_userdata = cfg ? cfg->crash_userdata : NULL;
  lua_setfield(L, LUA_REGISTRYINDEX, SJ_DST_CFG_KEY);

  lua_pushcfunction(L, l_kleiloadlua);
  lua_setglobal(L, "kleiloadlua");

  lua_pushcfunction(L, l_kleifileexists);
  lua_setglobal(L, "kleifileexists");

  lua_pushcfunction(L, l_kleiregistermods);
  lua_setglobal(L, "kleiregistermods");

  if (st->sandbox_io_os) {
    apply_io_os_sandbox(L);
  }
  return 0;
}

void starvejit_dst_set_crash_handler(lua_State *L,
                                     StarveJITCrashHandler handler,
                                     void *userdata)
{
  SJDSTState *st = get_dst_state(L);
  if (st) {
    st->crash_handler = handler;
    st->crash_userdata = userdata;
  }
}

int starvejit_dst_pcall(lua_State *L, int nargs, int nresults)
{
  int base = lua_gettop(L) - nargs;
  int status;
  lua_pushcfunction(L, l_dst_errhandler);
  lua_insert(L, base);
  status = lua_pcall(L, nargs, nresults, base);
  lua_remove(L, base);
  return status;
}

void starvejit_dst_get_registered_mods(lua_State *L)
{
  lua_getfield(L, LUA_REGISTRYINDEX, SJ_DST_MODS_KEY);
}

int starvejit_dst_checkboolean(lua_State *L, int narg)
{
  if (!lua_isboolean(L, narg)) {
    luaL_typerror(L, narg, lua_typename(L, LUA_TBOOLEAN));
  }
  return lua_toboolean(L, narg);
}

int starvejit_dst_optboolean(lua_State *L, int narg, int def)
{
  if (lua_isnoneornil(L, narg)) {
    return def;
  }
  return starvejit_dst_checkboolean(L, narg);
}

static const char SJ_VFS_LOADFILE_KEY = 0;

static sj_dst_loadfile_fn sj_get_vfs_loadfile(lua_State *L)
{
  sj_dst_loadfile_fn fn = NULL;
  lua_pushlightuserdata(L, (void *)&SJ_VFS_LOADFILE_KEY);
  lua_rawget(L, LUA_REGISTRYINDEX);
  if (lua_islightuserdata(L, -1))
    fn = (sj_dst_loadfile_fn)(uintptr_t)lua_touserdata(L, -1);
  lua_pop(L, 1);
  return fn;
}

static int l_sj_vfs_dofile(lua_State *L)
{
  sj_dst_loadfile_fn fn = sj_get_vfs_loadfile(L);
  const char *fname = luaL_optstring(L, 1, NULL);
  int n = lua_gettop(L);
  if (!fn)
    return luaL_error(L, "VFS loadfile hook not initialized");
  if (fn(L, fname) != 0)
    lua_error(L);
  lua_call(L, 0, LUA_MULTRET);
  return lua_gettop(L) - n;
}

static int l_sj_vfs_loadfile(lua_State *L)
{
  sj_dst_loadfile_fn fn = sj_get_vfs_loadfile(L);
  const char *fname = luaL_optstring(L, 1, NULL);
  if (!fn)
    return luaL_error(L, "VFS loadfile hook not initialized");
  if (fn(L, fname) == 0)
    return 1;
  lua_pushnil(L);
  lua_insert(L, -2);  /* put before error message */
  return 2;
}

void starvejit_dst_install_vfs_file_funcs(lua_State *L,
                                          sj_dst_loadfile_fn loadfile_fn)
{
  if (!L || !loadfile_fn) return;
  lua_pushlightuserdata(L, (void *)&SJ_VFS_LOADFILE_KEY);
  lua_pushlightuserdata(L, (void *)(uintptr_t)loadfile_fn);
  lua_rawset(L, LUA_REGISTRYINDEX);

  lua_pushcfunction(L, l_sj_vfs_dofile);
  lua_setfield(L, LUA_GLOBALSINDEX, "dofile");
  lua_pushcfunction(L, l_sj_vfs_loadfile);
  lua_setfield(L, LUA_GLOBALSINDEX, "loadfile");
}

void starvejit_dst_sync_package_preload(lua_State *L)
{
  if (!L) return;
  lua_getfield(L, LUA_GLOBALSINDEX, LUA_LOADLIBNAME);
  if (lua_istable(L, -1)) {
    int pkg_idx = lua_gettop(L);
    luaL_findtable(L, LUA_REGISTRYINDEX, "_PRELOAD", 4);
    lua_getfield(L, pkg_idx, "preload");
    if (lua_istable(L, -1) && !lua_rawequal(L, -1, -2)) {
      lua_pushnil(L);
      while (lua_next(L, -2) != 0) {
        lua_pushvalue(L, -2);
        lua_insert(L, -2);
        lua_rawset(L, -5);
      }
    }
    lua_pop(L, 1);
    lua_setfield(L, pkg_idx, "preload");
  }
  lua_pop(L, 1);
}
