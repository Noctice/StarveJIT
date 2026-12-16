/*
** StarveJIT Trace Mode Bridge (ONLY included under -DSTARVEJIT_ORACLE_TRACE)
**
** Provides schema-identical C-API trace wrappers, Klei-VFS passthrough
** hooks (luaL_loadfile, ll_require), and the StarveJIT-side Diagnostic
** Overlay Channel (JIT trace lifecycle via registry _VMEVENTS + Direct-Bridge
** / JIT-ccall re-entrancy detection via luaSJ_in_jit).
**
** Production builds (make dst, make dst-win64, tools/release/build_pgo.sh) NEVER
** define STARVEJIT_ORACLE_TRACE and therefore compile ZERO bytes of this file.
*/

#ifndef STARVEJIT_DST_ORACLE_SJ_H
#define STARVEJIT_DST_ORACLE_SJ_H

#include <stdarg.h>
#include "lua.h"
#include "lauxlib.h"
#include "luajit.h"
#include "sj_dst_oracle_trace.h"

/* Exact LJ_VMEVENT_* hashes from vm/src/lj_vmevent.h (zero vm/src/ edits) */
#define SJ_ORACLE_VMEVENT_TRACE_HASH  ((int)((uint32_t)0x12d91467u << 3))
#define SJ_ORACLE_VMEVENT_TEXIT_HASH  ((int)((uint32_t)0x129df2b0u << 3))

/* Typed adapters matching SjOracleLuaApi for zero -Wcast-function-type warnings */
static int sj_oapi_gettop(void *L) { return lua_gettop((lua_State *)L); }
static void sj_oapi_settop(void *L, int idx) { lua_settop((lua_State *)L, idx); }
static int sj_oapi_type(void *L, int idx) { return lua_type((lua_State *)L, idx); }
static const char *sj_oapi_tolstring(void *L, int idx, size_t *len)
{
  return lua_tolstring((lua_State *)L, idx, len);
}
static double sj_oapi_tonumber(void *L, int idx)
{
  return (double)lua_tonumber((lua_State *)L, idx);
}
static int sj_oapi_toboolean(void *L, int idx)
{
  return lua_toboolean((lua_State *)L, idx);
}
static int sj_oapi_getstack(void *L, int level, SjOracleDebug *ar)
{
  return lua_getstack((lua_State *)L, level, (lua_Debug *)ar);
}
static int sj_oapi_getinfo(void *L, const char *what, SjOracleDebug *ar)
{
  return lua_getinfo((lua_State *)L, what, (lua_Debug *)ar);
}
static const char *sj_oapi_getlocal(void *L, const SjOracleDebug *ar, int n)
{
  return lua_getlocal((lua_State *)L, (const lua_Debug *)ar, n);
}
static const char *sj_oapi_getupvalue(void *L, int funcindex, int n)
{
  return lua_getupvalue((lua_State *)L, funcindex, n);
}

static const SjOracleLuaApi g_sj_trace_api = {
  sj_oapi_gettop,
  sj_oapi_settop,
  sj_oapi_type,
  sj_oapi_tolstring,
  sj_oapi_tonumber,
  sj_oapi_toboolean,
  sj_oapi_getstack,
  sj_oapi_getinfo,
  sj_oapi_getlocal,
  sj_oapi_getupvalue
};

static const char *sj_trace_peek_err(lua_State *L)
{
  int t;
  if (!L || lua_gettop(L) <= 0) return "<empty>";
  t = lua_type(L, -1);
  if (t == LUA_TSTRING) {
    size_t len = 0;
    const char *s = lua_tolstring(L, -1, &len);
    return s ? s : "";
  }
  return sj_oracle_type_tag(t);
}

/* --- StarveJIT Diagnostic Overlay Channel -------------------------------- */

SJ_ORACLE_UNUSED
static void sj_trace_check_reentry(lua_State *L, const char *api_name)
{
#ifdef STARVEJIT_HAS_IN_JIT
  if (!L || !sj_oracle_wants(SJ_ORACLE_EV_OVERLAY)) return;
  if (luaSJ_in_jit(L)) {
    if (sj_oracle_tls_enter_trace()) {
      SJRuntimeSnapshot snap;
      memset(&snap, 0, sizeof(snap));
      (void)starvejit_get_runtime_snapshot(L, &snap);
      sj_oracle_log_overlay_reentry(api_name, snap.last_trace_no,
                                    snap.last_trace_loc, (void *)L, &g_sj_trace_api);
      sj_oracle_tls_leave_trace();
    }
  }
#else
  (void)L; (void)api_name;
#endif
}

static int sj_trace_vmevent_trace_cb(lua_State *L)
{
  const char *kind;
  int traceno = 0;
  char src[128];
  int line = 0;
  char detail[128];

  if (!sj_oracle_wants(SJ_ORACLE_EV_OVERLAY)) return 0;
  if (!sj_oracle_tls_enter_trace()) return 0;

  src[0] = '\0';
  detail[0] = '\0';
  kind = (lua_type(L, 1) == LUA_TSTRING) ? lua_tostring(L, 1) : "?";
  /* Skip high-frequency "start" unless explicitly requested via env var */
  if (strcmp(kind, "start") == 0) {
    const char *e = getenv("STARVEJIT_ORACLE_OVERLAY_START");
    if (!(e && e[0] && strcmp(e, "0") != 0)) {
      sj_oracle_tls_leave_trace();
      return 0;
    }
  }
  if (lua_gettop(L) >= 2 && lua_type(L, 2) == LUA_TNUMBER) {
    traceno = (int)lua_tointeger(L, 2);
  }
  if (lua_gettop(L) >= 3 && lua_type(L, 3) == LUA_TFUNCTION) {
    lua_Debug ar;
    memset(&ar, 0, sizeof(ar));
    lua_pushvalue(L, 3);
    if (lua_getinfo(L, ">S", &ar)) {
      sj_oracle_copy_key(ar.short_src[0] ? ar.short_src : ar.source, src, sizeof(src));
      line = ar.linedefined;
    }
  }
  if (strcmp(kind, "abort") == 0 && lua_gettop(L) >= 5) {
    int dt = lua_type(L, 5);
    if (dt == LUA_TSTRING) {
      sj_oracle_copy_key(lua_tostring(L, 5), detail, sizeof(detail));
    } else if (dt == LUA_TNUMBER) {
      snprintf(detail, sizeof(detail), "err=%d", (int)lua_tointeger(L, 5));
    }
  }
  sj_oracle_log_overlay_trace(kind, traceno, src, line, detail);
  sj_oracle_tls_leave_trace();
  return 0;
}

static int sj_trace_vmevent_texit_cb(lua_State *L)
{
  int traceno, exitno;
  if (!sj_oracle_wants(SJ_ORACLE_EV_OVERLAY) || !g_sj_oracle.overlay_exits) return 0;
  if (!sj_oracle_tls_enter_trace()) return 0;
  traceno = (lua_type(L, 1) == LUA_TNUMBER) ? (int)lua_tointeger(L, 1) : 0;
  exitno  = (lua_type(L, 2) == LUA_TNUMBER) ? (int)lua_tointeger(L, 2) : 0;
  sj_oracle_log_overlay_exit(traceno, exitno);
  sj_oracle_tls_leave_trace();
  return 0;
}

SJ_ORACLE_UNUSED
static void sj_trace_install_vmevents(lua_State *L)
{
  if (!L || !sj_oracle_wants(SJ_ORACLE_EV_OVERLAY)) return;
  /* Use starvejit.attach(cb, event) so G(L)->vmevmask is invalidated cleanly
     to VMEVENT_NOCACHE without touching vm/src/ or _G. */
  lua_getfield(L, LUA_GLOBALSINDEX, "starvejit");
  if (lua_istable(L, -1)) {
    lua_getfield(L, -1, "attach");
    if (lua_isfunction(L, -1)) {
      lua_pushvalue(L, -1);
      lua_pushcfunction(L, sj_trace_vmevent_trace_cb);
      lua_pushliteral(L, "trace");
      (void)lua_pcall(L, 2, 0, 0);
      if (g_sj_oracle.overlay_exits) {
        lua_pushvalue(L, -1);
        lua_pushcfunction(L, sj_trace_vmevent_texit_cb);
        lua_pushliteral(L, "texit");
        (void)lua_pcall(L, 2, 0, 0);
      }
    }
    lua_pop(L, 1);
  }
  lua_pop(L, 1);
}

/* --- Opt-in lua_sethook callback (ONLY when STARVEJIT_ORACLE_HOOK=1) ----- */

static void sj_trace_lua_hook_cb(lua_State *L, lua_Debug *ar)
{
  const char *what = "other";
  if (!ar || !sj_oracle_tls_enter_trace()) return;
  (void)lua_getinfo(L, "nSl", ar);
  switch (ar->event) {
    case LUA_HOOKCALL:    what = "call"; break;
    case LUA_HOOKRET:     what = "ret"; break;
    case LUA_HOOKLINE:    what = "line"; break;
    case LUA_HOOKTAILRET: what = "tailret"; break;
    default: break;
  }
  sj_oracle_log_hook(what,
                     ar->short_src[0] ? ar->short_src : (ar->source ? ar->source : "?"),
                     ar->currentline,
                     ar->name);
  sj_oracle_tls_leave_trace();
}

SJ_ORACLE_UNUSED
static inline void sj_trace_ensure_hook(lua_State *L)
{
  if (L && sj_oracle_hook_enabled() && lua_gethook(L) == NULL) {
    lua_sethook(L, sj_trace_lua_hook_cb, g_sj_oracle.hook_mask, 0);
  }
}

SJ_ORACLE_UNUSED
static void sj_trace_on_newstate(lua_State *L)
{
  sj_trace_ensure_hook(L);
}

/* --- Tee reader / tee writer --------------------------------------------- */

typedef struct SjTraceTeeReader {
  lua_Reader orig_reader;
  void *orig_ud;
  SjOracleTeeBuf buf;
} SjTraceTeeReader;

static const char *sj_trace_tee_reader_cb(lua_State *L, void *ud, size_t *sz)
{
  SjTraceTeeReader *tr = (SjTraceTeeReader *)ud;
  size_t chunk_sz = 0;
  const char *p = tr->orig_reader(L, tr->orig_ud, &chunk_sz);
  if (sz) *sz = chunk_sz;
  if (p && chunk_sz > 0) sj_oracle_teebuf_append(&tr->buf, p, chunk_sz);
  return p;
}

typedef struct SjTraceTeeWriter {
  lua_Writer orig_writer;
  void *orig_ud;
  SjOracleTeeBuf buf;
} SjTraceTeeWriter;

static int sj_trace_tee_writer_cb(lua_State *L, const void *p, size_t sz, void *ud)
{
  SjTraceTeeWriter *tw = (SjTraceTeeWriter *)ud;
  if (p && sz > 0) sj_oracle_teebuf_append(&tw->buf, p, sz);
  return tw->orig_writer(L, p, sz, tw->orig_ud);
}

/* --- C API trace wrappers matching Vanilla Oracle schema 100% ------------ */

SJ_ORACLE_UNUSED
static int sj_trace_lual_loadbuffer(lua_State *L, const char *buff, size_t sz, const char *name)
{
  int rc;
  sj_trace_check_reentry(L, "luaL_loadbuffer");
  sj_oracle_tls_inc_in_loadbuf();
  rc = luaL_loadbuffer(L, buff, sz, name);
  sj_oracle_tls_dec_in_loadbuf();
  if (sj_oracle_tls_enter_trace()) {
    sj_oracle_log_loadbuf(name, buff, sz, rc, rc != 0 ? sj_trace_peek_err(L) : NULL);
    sj_oracle_tls_leave_trace();
  }
  return rc;
}

SJ_ORACLE_UNUSED
static int sj_trace_lual_loadstring(lua_State *L, const char *s)
{
  size_t sz = s ? strlen(s) : 0u;
  int rc;
  sj_trace_check_reentry(L, "luaL_loadstring");
  sj_oracle_tls_inc_in_loadbuf();
  rc = luaL_loadbuffer(L, s, sz, s);
  sj_oracle_tls_dec_in_loadbuf();
  if (sj_oracle_tls_enter_trace()) {
    sj_oracle_log_loadbuf(s, s, sz, rc, rc != 0 ? sj_trace_peek_err(L) : NULL);
    sj_oracle_tls_leave_trace();
  }
  return rc;
}

SJ_ORACLE_UNUSED
static int sj_trace_lua_load_wrap(lua_State *L, lua_Reader reader, void *dt, const char *chunkname)
{
  sj_trace_check_reentry(L, "lua_load");
  if (!reader || sj_oracle_tls_get_in_loadbuf() > 0 ||
      sj_oracle_tls_get_in_loadfile() > 0 || !sj_oracle_wants_load_or_dump()) {
    return lua_load(L, reader, dt, chunkname);
  }
  {
    SjTraceTeeReader tr;
    char cname_copy[512];
    int rc;
    sj_oracle_copy_key(chunkname, cname_copy, sizeof(cname_copy));
    tr.orig_reader = reader;
    tr.orig_ud = dt;
    sj_oracle_teebuf_init(&tr.buf);
    rc = lua_load(L, sj_trace_tee_reader_cb, &tr, chunkname);
    if (sj_oracle_tls_enter_trace()) {
      sj_oracle_log_loadbuf(chunkname ? cname_copy : "?",
                            sj_oracle_teebuf_data(&tr.buf), tr.buf.len,
                            rc, rc != 0 ? sj_trace_peek_err(L) : NULL);
      sj_oracle_tls_leave_trace();
    }
    sj_oracle_teebuf_free(&tr.buf);
    return rc;
  }
}

SJ_ORACLE_UNUSED
static int sj_trace_lua_error(lua_State *L)
{
  sj_trace_check_reentry(L, "lua_error");
  if (sj_oracle_tls_enter_trace()) {
    sj_oracle_log_error_ex((void *)L, &g_sj_trace_api,
                           sj_oracle_tls_get_pcall_depth(),
                           sj_trace_peek_err(L));
    sj_oracle_tls_leave_trace();
  }
  return lua_error(L);
}

SJ_ORACLE_UNUSED
static int sj_trace_lual_error(lua_State *L, const char *fmt, ...)
{
  va_list ap;
  luaL_where(L, 1);
  va_start(ap, fmt);
  lua_pushvfstring(L, fmt, ap);
  va_end(ap);
  lua_concat(L, 2);
  return sj_trace_lua_error(L);
}

SJ_ORACLE_UNUSED
static void sj_trace_lua_call(lua_State *L, int nargs, int nresults)
{
  sj_trace_check_reentry(L, "lua_call");
  if (!sj_oracle_wants(SJ_ORACLE_EV_CALL)) {
    lua_call(L, nargs, nresults);
    return;
  }
  {
    int depth = sj_oracle_tls_inc_call_depth();
    if (sj_oracle_tls_enter_trace()) {
      sj_oracle_log_call(0, depth, nargs, nresults);
      sj_oracle_tls_leave_trace();
    }
    lua_call(L, nargs, nresults);
    if (sj_oracle_tls_enter_trace()) {
      sj_oracle_log_call(1, depth, nargs, nresults);
      sj_oracle_tls_leave_trace();
    }
    sj_oracle_tls_dec_call_depth();
  }
}

SJ_ORACLE_UNUSED
static int sj_trace_lua_dump(lua_State *L, lua_Writer writer, void *data)
{
  SjTraceTeeWriter tw;
  int rc;
  if (!writer || !sj_oracle_wants_dump()) {
    return lua_dump(L, writer, data);
  }
  tw.orig_writer = writer;
  tw.orig_ud = data;
  sj_oracle_teebuf_init(&tw.buf);
  rc = lua_dump(L, sj_trace_tee_writer_cb, &tw);
  if (sj_oracle_tls_enter_trace()) {
    sj_oracle_log_dump(sj_oracle_teebuf_data(&tw.buf), tw.buf.len, rc);
    sj_oracle_tls_leave_trace();
  }
  sj_oracle_teebuf_free(&tw.buf);
  return rc;
}

SJ_ORACLE_UNUSED
static void sj_trace_lua_getfield(lua_State *L, int idx, const char *k)
{
  if (!sj_oracle_wants(SJ_ORACLE_EV_FIELD)) {
    lua_getfield(L, idx, k);
    return;
  }
  {
    char keybuf[SJ_ORACLE_MAX_KEY_LOG];
    sj_oracle_copy_key(k, keybuf, sizeof(keybuf));
    lua_getfield(L, idx, k);
    if (sj_oracle_tls_enter_trace()) {
      sj_oracle_log_field(0, keybuf, lua_type(L, -1));
      sj_oracle_tls_leave_trace();
    }
  }
}

SJ_ORACLE_UNUSED
static void sj_trace_lua_setfield(lua_State *L, int idx, const char *k)
{
  if (!sj_oracle_wants(SJ_ORACLE_EV_FIELD)) {
    lua_setfield(L, idx, k);
    return;
  }
  {
    char keybuf[SJ_ORACLE_MAX_KEY_LOG];
    int vt = lua_type(L, -1);
    sj_oracle_copy_key(k, keybuf, sizeof(keybuf));
    lua_setfield(L, idx, k);
    if (sj_oracle_tls_enter_trace()) {
      sj_oracle_log_field(1, keybuf, vt);
      sj_oracle_tls_leave_trace();
    }
  }
}

SJ_ORACLE_UNUSED
static int sj_trace_lua_setfenv(lua_State *L, int idx)
{
  if (!sj_oracle_wants(SJ_ORACLE_EV_COMPAT)) return lua_setfenv(L, idx);
  {
    int tt = lua_type(L, idx);
    int rc = lua_setfenv(L, idx);
    if (sj_oracle_tls_enter_trace()) {
      sj_oracle_log_compat_fenv(1, tt, rc);
      sj_oracle_tls_leave_trace();
    }
    return rc;
  }
}

SJ_ORACLE_UNUSED
static void sj_trace_lua_getfenv(lua_State *L, int idx)
{
  if (!sj_oracle_wants(SJ_ORACLE_EV_COMPAT)) {
    lua_getfenv(L, idx);
    return;
  }
  {
    int tt = lua_type(L, idx);
    lua_getfenv(L, idx);
    if (sj_oracle_tls_enter_trace()) {
      sj_oracle_log_compat_fenv(0, tt, lua_type(L, -1) != LUA_TNIL ? 1 : 0);
      sj_oracle_tls_leave_trace();
    }
  }
}

SJ_ORACLE_UNUSED
static int sj_trace_lua_setmetatable(lua_State *L, int objindex)
{
  if (!sj_oracle_wants(SJ_ORACLE_EV_COMPAT)) return lua_setmetatable(L, objindex);
  {
    int tt = lua_type(L, objindex);
    int rc = lua_setmetatable(L, objindex);
    if (sj_oracle_tls_enter_trace()) {
      sj_oracle_log_compat_mt(1, tt, rc);
      sj_oracle_tls_leave_trace();
    }
    return rc;
  }
}

SJ_ORACLE_UNUSED
static int sj_trace_lua_getmetatable(lua_State *L, int objindex)
{
  if (!sj_oracle_wants(SJ_ORACLE_EV_COMPAT)) return lua_getmetatable(L, objindex);
  {
    int tt = lua_type(L, objindex);
    int rc = lua_getmetatable(L, objindex);
    if (sj_oracle_tls_enter_trace()) {
      sj_oracle_log_compat_mt(0, tt, rc);
      sj_oracle_tls_leave_trace();
    }
    return rc;
  }
}

SJ_ORACLE_UNUSED
static int sj_trace_lua_resume(lua_State *L, int narg)
{
  if (!sj_oracle_wants(SJ_ORACLE_EV_COMPAT)) return lua_resume(L, narg);
  {
    int saved_call_depth = sj_oracle_tls_get_call_depth();
    int rc;
    if (sj_oracle_tls_enter_trace()) {
      sj_oracle_log_compat_resume(0, narg, 0, NULL);
      sj_oracle_tls_leave_trace();
    }
    rc = lua_resume(L, narg);
    if (rc > 1) {
      while (sj_oracle_tls_get_call_depth() > saved_call_depth)
        sj_oracle_tls_dec_call_depth();
    }
    if (sj_oracle_tls_enter_trace()) {
      sj_oracle_log_compat_resume(1, narg, rc, rc > 1 ? sj_trace_peek_err(L) : NULL);
      sj_oracle_tls_leave_trace();
    }
    return rc;
  }
}

/* --- Pure-C Lua stdlib bindings installed in sj_dst_openlibs -------------
**
** Installed BEFORE any Lua script runs, as genuine C functions (what == "C",
** string.dump fails identically to PUC-Rio Lua 5.1) so Lua-level calls to
** loadstring/load/error/assert (and compat/dump when enabled) emit identical
** C-API events to Vanilla PUC-Rio Lua 5.1.
*/

static int sj_trace_load_aux(lua_State *L, int status)
{
  if (status == 0) {
    return 1;
  } else {
    lua_pushnil(L);
    lua_insert(L, -2);
    return 2;
  }
}

static const char *sj_trace_generic_reader(lua_State *L, void *ud, size_t *size)
{
  (void)ud;
  luaL_checkstack(L, 2, "too many nested functions");
  lua_pushvalue(L, 1);
  lua_call(L, 0, 1);
  if (lua_isnil(L, -1)) {
    *size = 0;
    return NULL;
  } else if (lua_isstring(L, -1)) {
    lua_replace(L, 3);
    return lua_tolstring(L, 3, size);
  } else {
    sj_trace_lual_error(L, "reader function must return a string");
  }
  return NULL;
}

static int sj_trace_cf_loadstring(lua_State *L)
{
  size_t l = 0;
  const char *s = luaL_checklstring(L, 1, &l);
  const char *chunkname = luaL_optstring(L, 2, s);
  return sj_trace_load_aux(L, sj_trace_lual_loadbuffer(L, s, l, chunkname));
}

static int sj_trace_cf_load(lua_State *L)
{
  if (lua_type(L, 1) == LUA_TSTRING || lua_type(L, 1) == LUA_TNUMBER) {
    return sj_trace_cf_loadstring(L);
  }
  {
    const char *cname = luaL_optstring(L, 2, "=(load)");
    luaL_checktype(L, 1, LUA_TFUNCTION);
    lua_settop(L, 3);
    return sj_trace_load_aux(L, sj_trace_lua_load_wrap(L, sj_trace_generic_reader, NULL, cname));
  }
}

static int sj_trace_cf_error(lua_State *L)
{
  int level = (int)luaL_optinteger(L, 2, 1);
  lua_settop(L, 1);
  if (lua_isstring(L, 1) && level > 0) {
    luaL_where(L, level);
    lua_pushvalue(L, 1);
    lua_concat(L, 2);
  }
  return sj_trace_lua_error(L);
}

static int sj_trace_cf_assert(lua_State *L)
{
  luaL_checkany(L, 1);
  if (!lua_toboolean(L, 1)) {
    if (lua_gettop(L) >= 2 && !lua_isstring(L, 2)) {
      lua_settop(L, 2);
      return sj_trace_lua_error(L);
    }
    return sj_trace_lual_error(L, "%s", luaL_optstring(L, 2, "assertion failed!"));
  }
  return lua_gettop(L);
}

static int sj_trace_str_dump_writer(lua_State *L, const void *b, size_t size, void *ud)
{
  (void)L;
  luaL_addlstring((luaL_Buffer *)ud, (const char *)b, size);
  return 0;
}

static int sj_trace_cf_string_dump(lua_State *L)
{
  luaL_Buffer b;
  luaL_checktype(L, 1, LUA_TFUNCTION);
  lua_settop(L, 1);
  luaL_buffinit(L, &b);
  if (sj_trace_lua_dump(L, sj_trace_str_dump_writer, &b) != 0)
    return sj_trace_lual_error(L, "unable to dump given function");
  luaL_pushresult(&b);
  return 1;
}

static int sj_trace_cf_getmetatable(lua_State *L)
{
  luaL_checkany(L, 1);
  if (!sj_trace_lua_getmetatable(L, 1)) {
    lua_pushnil(L);
    return 1;
  }
  luaL_getmetafield(L, 1, "__metatable");
  return 1;
}

static int sj_trace_cf_setmetatable(lua_State *L)
{
  int t = lua_type(L, 2);
  luaL_checktype(L, 1, LUA_TTABLE);
  luaL_argcheck(L, t == LUA_TNIL || t == LUA_TTABLE, 2, "nil or table expected");
  if (luaL_getmetafield(L, 1, "__metatable"))
    return sj_trace_lual_error(L, "cannot change a protected metatable");
  lua_settop(L, 2);
  sj_trace_lua_setmetatable(L, 1);
  return 1;
}

static void sj_trace_getfunc(lua_State *L, int opt)
{
  if (lua_isfunction(L, 1)) {
    lua_pushvalue(L, 1);
  } else {
    lua_Debug ar;
    int level = opt ? (int)luaL_optinteger(L, 1, 1) : (int)luaL_checkinteger(L, 1);
    luaL_argcheck(L, level >= 0, 1, "level must be non-negative");
    if (lua_getstack(L, level, &ar) == 0)
      luaL_argerror(L, 1, "invalid level");
    lua_getinfo(L, "f", &ar);
    if (lua_isnil(L, -1))
      sj_trace_lual_error(L, "no function environment for tail call at level %d", level);
  }
}

static int sj_trace_cf_getfenv(lua_State *L)
{
  sj_trace_getfunc(L, 1);
  if (lua_iscfunction(L, -1))
    lua_pushvalue(L, LUA_GLOBALSINDEX);
  else
    sj_trace_lua_getfenv(L, -1);
  return 1;
}

static int sj_trace_cf_setfenv(lua_State *L)
{
  luaL_checktype(L, 2, LUA_TTABLE);
  sj_trace_getfunc(L, 0);
  lua_pushvalue(L, 2);
  if (lua_isnumber(L, 1) && lua_tonumber(L, 1) == 0) {
    lua_pushthread(L);
    lua_insert(L, -2);
    sj_trace_lua_setfenv(L, -2);
    return 0;
  } else if (lua_iscfunction(L, -2) || sj_trace_lua_setfenv(L, -2) == 0) {
    return sj_trace_lual_error(L, "'setfenv' cannot change environment of given object");
  }
  return 1;
}

static int sj_trace_auxresume(lua_State *L, lua_State *co, int narg)
{
  int status;
  if (!lua_checkstack(co, narg))
    luaL_error(L, "too many arguments to resume");
  if (lua_status(co) == 0 && lua_gettop(co) == 0) {
    lua_pushliteral(L, "cannot resume dead coroutine");
    return -1;
  }
  lua_xmove(L, co, narg);
  status = sj_trace_lua_resume(co, narg);
  if (status == 0 || status == LUA_YIELD) {
    int nres = lua_gettop(co);
    if (!lua_checkstack(L, nres + 1))
      luaL_error(L, "too many results to resume");
    lua_xmove(co, L, nres);
    return nres;
  } else {
    lua_xmove(co, L, 1);
    return -1;
  }
}

static int sj_trace_cf_coresume(lua_State *L)
{
  lua_State *co = lua_tothread(L, 1);
  int r;
  luaL_argcheck(L, co, 1, "coroutine expected");
  r = sj_trace_auxresume(L, co, lua_gettop(L) - 1);
  if (r < 0) {
    lua_pushboolean(L, 0);
    lua_insert(L, -2);
    return 2;
  } else {
    lua_pushboolean(L, 1);
    lua_insert(L, -(r + 1));
    return r + 1;
  }
}

static int sj_trace_cf_collectgarbage(lua_State *L)
{
  static const char *const opts[] = {
    "stop", "restart", "collect", "count", "step", "setpause", "setstepmul", NULL
  };
  static const int optsnum[] = {
    LUA_GCSTOP, LUA_GCRESTART, LUA_GCCOLLECT, LUA_GCCOUNT,
    LUA_GCSTEP, LUA_GCSETPAUSE, LUA_GCSETSTEPMUL
  };
  int o = luaL_checkoption(L, 1, "collect", opts);
  int ex = (int)luaL_optinteger(L, 2, 0);
  int res = lua_gc(L, optsnum[o], ex);
  if (sj_oracle_tls_enter_trace()) {
    sj_oracle_log_compat_gc(optsnum[o], ex, res);
    sj_oracle_tls_leave_trace();
  }
  switch (optsnum[o]) {
    case LUA_GCCOUNT: {
      int b = lua_gc(L, LUA_GCCOUNTB, 0);
      lua_pushnumber(L, (lua_Number)res + ((lua_Number)b / 1024));
      return 1;
    }
    case LUA_GCSTEP:
      lua_pushboolean(L, res);
      return 1;
    default:
      lua_pushnumber(L, (lua_Number)res);
      return 1;
  }
}

SJ_ORACLE_UNUSED
static void sj_trace_install_openlibs_hooks(lua_State *L)
{
  if (!L || !sj_oracle_is_active()) return;

  if (sj_oracle_wants_load_or_dump()) {
    lua_pushcfunction(L, sj_trace_cf_loadstring);
    lua_setfield(L, LUA_GLOBALSINDEX, "loadstring");
    lua_pushcfunction(L, sj_trace_cf_load);
    lua_setfield(L, LUA_GLOBALSINDEX, "load");
  }
  if (sj_oracle_wants(SJ_ORACLE_EV_ERR)) {
    lua_pushcfunction(L, sj_trace_cf_error);
    lua_setfield(L, LUA_GLOBALSINDEX, "error");
    lua_pushcfunction(L, sj_trace_cf_assert);
    lua_setfield(L, LUA_GLOBALSINDEX, "assert");
  }
  if (sj_oracle_wants_dump()) {
    lua_getfield(L, LUA_GLOBALSINDEX, "string");
    if (lua_istable(L, -1)) {
      lua_pushcfunction(L, sj_trace_cf_string_dump);
      lua_setfield(L, -2, "dump");
    }
    lua_pop(L, 1);
  }
  if (sj_oracle_wants(SJ_ORACLE_EV_COMPAT)) {
    lua_pushcfunction(L, sj_trace_cf_getmetatable);
    lua_setfield(L, LUA_GLOBALSINDEX, "getmetatable");
    lua_pushcfunction(L, sj_trace_cf_setmetatable);
    lua_setfield(L, LUA_GLOBALSINDEX, "setmetatable");
    lua_pushcfunction(L, sj_trace_cf_getfenv);
    lua_setfield(L, LUA_GLOBALSINDEX, "getfenv");
    lua_pushcfunction(L, sj_trace_cf_setfenv);
    lua_setfield(L, LUA_GLOBALSINDEX, "setfenv");
    lua_pushcfunction(L, sj_trace_cf_collectgarbage);
    lua_setfield(L, LUA_GLOBALSINDEX, "collectgarbage");
    lua_getfield(L, LUA_GLOBALSINDEX, "coroutine");
    if (lua_istable(L, -1)) {
      lua_pushcfunction(L, sj_trace_cf_coresume);
      lua_setfield(L, -2, "resume");
    }
    lua_pop(L, 1);
  }

  sj_trace_install_vmevents(L);
  sj_trace_ensure_hook(L);
}

/* --- Klei-native passthrough hooks (luaL_loadfile & ll_require) ---------- */

typedef int (*sj_trace_loadfile_pfn)(lua_State *L, const char *filename);
typedef int (*sj_trace_require_pfn)(lua_State *L);

static sj_trace_loadfile_pfn g_sj_tramp_klei_loadfile = NULL;
static sj_trace_require_pfn  g_sj_tramp_klei_require  = NULL;

SJ_ORACLE_UNUSED
static int sj_trace_klei_loadfile_hook(lua_State *L, const char *filename)
{
  char fname_copy[512];
  int rc;
  sj_oracle_copy_key(filename, fname_copy, sizeof(fname_copy));
  sj_oracle_tls_inc_in_loadfile();
  rc = g_sj_tramp_klei_loadfile(L, filename);
  sj_oracle_tls_dec_in_loadfile();
  if (sj_oracle_tls_enter_trace()) {
    sj_oracle_log_loadfile(filename ? fname_copy : NULL, rc,
                           rc != 0 ? sj_trace_peek_err(L) : NULL);
    sj_oracle_tls_leave_trace();
  }
  return rc;
}

SJ_ORACLE_UNUSED
static int sj_trace_klei_require_hook(lua_State *L)
{
  char modname[SJ_ORACLE_MAX_NAME_LOG];
  int nret;
  modname[0] = '\0';
  if (L && lua_type(L, 1) == LUA_TSTRING) {
    size_t len = 0;
    const char *s = lua_tolstring(L, 1, &len);
    sj_oracle_copy_key(s, modname, sizeof(modname));
  }
  nret = g_sj_tramp_klei_require(L);
  if (sj_oracle_tls_enter_trace()) {
    int rt = (L && nret > 0) ? lua_type(L, -1) : SJ_ORACLE_TNONE;
    sj_oracle_log_compat_require(modname[0] ? modname : "?", rt);
    sj_oracle_tls_leave_trace();
  }
  return nret;
}

#endif /* STARVEJIT_DST_ORACLE_SJ_H */
