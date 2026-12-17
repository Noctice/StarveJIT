/* --- Self-Contained UTF-8-Aware io2 Library (Private Metatable) ---------- */

typedef struct SJIo2File {
  FILE *fp;
  int is_pipe;
} SJIo2File;

static int sj_io2_push_result(lua_State *L, int ok, const char *fname)
{
  int en = errno;
  if (ok) {
    lua_pushboolean(L, 1);
    return 1;
  }
  lua_pushnil(L);
  if (fname)
    lua_pushfstring(L, "%s: %s", fname, strerror(en));
  else
    lua_pushstring(L, strerror(en));
  lua_pushinteger(L, en);
  return 3;
}

static SJIo2File *sj_io2_newfile(lua_State *L)
{
  SJIo2File *f = (SJIo2File *)lua_newuserdata(L, sizeof(SJIo2File));
  f->fp = NULL;
  f->is_pipe = 0;
  luaL_getmetatable(L, SJ_IO2_MT_KEY);
  lua_setmetatable(L, -2);
  return f;
}

static SJIo2File *sj_io2_tofilep(lua_State *L, int idx)
{
  return (SJIo2File *)luaL_checkudata(L, idx, SJ_IO2_MT_KEY);
}

static FILE *sj_io2_tofile(lua_State *L, int idx)
{
  SJIo2File *f = sj_io2_tofilep(L, idx);
  if (f->fp == NULL)
    luaL_error(L, "attempt to use a closed file");
  return f->fp;
}

static int sj_io2_close_raw(SJIo2File *f)
{
  int ok;
  if (!f->fp) return 1;
  if (f->is_pipe) {
    /* Matches Lua 5.1 / LuaJIT lib_io.c:110 (LJ_52 == 0). */
#if defined(_WIN32)
    ok = (_pclose(f->fp) != -1);
#else
    ok = (pclose(f->fp) != -1);
#endif
  } else {
    ok = (fclose(f->fp) == 0);
  }
  f->fp = NULL;
  f->is_pipe = 0;
  return ok;
}

static int sj_io2_f_close(lua_State *L)
{
  SJIo2File *f = sj_io2_tofilep(L, 1);
  if (!f->fp)
    return luaL_error(L, "attempt to use a closed file");
  return sj_io2_push_result(L, sj_io2_close_raw(f), NULL);
}

static int sj_io2_f_gc(lua_State *L)
{
  SJIo2File *f = sj_io2_tofilep(L, 1);
  if (f->fp)
    sj_io2_close_raw(f);
  return 0;
}

static int sj_io2_f_tostring(lua_State *L)
{
  SJIo2File *f = sj_io2_tofilep(L, 1);
  if (f->fp == NULL)
    lua_pushliteral(L, "file (closed)");
  else
    lua_pushfstring(L, "file (%p)", (void *)f->fp);
  return 1;
}

static int sj_io2_read_number(lua_State *L, FILE *fp)
{
  double d;
  if (fscanf(fp, "%lf", &d) == 1) {
    lua_pushnumber(L, (lua_Number)d);
    return 1;
  }
  lua_pushnil(L);
  return 0;
}

static int sj_io2_test_eof(lua_State *L, FILE *fp)
{
  int c = getc(fp);
  if (c != EOF) ungetc(c, fp);
  lua_pushlstring(L, NULL, 0);
  return (c != EOF);
}

static int sj_io2_read_line(lua_State *L, FILE *fp)
{
  luaL_Buffer b;
  luaL_buffinit(L, &b);
  for (;;) {
    size_t l;
    char *p = luaL_prepbuffer(&b);
    if (fgets(p, LUAL_BUFFERSIZE, fp) == NULL) {
      luaL_pushresult(&b);
      return (lua_objlen(L, -1) > 0);
    }
    l = strlen(p);
    if (l == 0 || p[l - 1] != '\n') {
      luaL_addsize(&b, l);
    } else {
      luaL_addsize(&b, l - 1);
      luaL_pushresult(&b);
      return 1;
    }
  }
}

static void sj_io2_read_all(lua_State *L, FILE *fp)
{
  luaL_Buffer b;
  luaL_buffinit(L, &b);
  for (;;) {
    char *p = luaL_prepbuffer(&b);
    size_t nr = fread(p, 1, LUAL_BUFFERSIZE, fp);
    luaL_addsize(&b, nr);
    if (nr < LUAL_BUFFERSIZE) break;
  }
  luaL_pushresult(&b);
}

static int sj_io2_read_chars(lua_State *L, FILE *fp, size_t n)
{
  luaL_Buffer b;
  size_t rlen = LUAL_BUFFERSIZE;
  size_t nr;
  luaL_buffinit(L, &b);
  do {
    char *p = luaL_prepbuffer(&b);
    if (rlen > n) rlen = n;
    nr = fread(p, 1, rlen, fp);
    luaL_addsize(&b, nr);
    n -= nr;
  } while (n > 0 && nr == rlen);
  luaL_pushresult(&b);
  return (n == 0 || lua_objlen(L, -1) > 0);
}

static int sj_io2_g_read(lua_State *L, FILE *fp, int first)
{
  int nargs = lua_gettop(L) - first + 1;
  int success;
  int n;
  clearerr(fp);
  if (nargs <= 0) {
    success = sj_io2_read_line(L, fp);
    n = first + 1;
  } else {
    luaL_checkstack(L, nargs + LUA_MINSTACK, "too many arguments");
    success = 1;
    for (n = first; nargs-- && success; n++) {
      if (lua_type(L, n) == LUA_TNUMBER) {
        lua_Number num = lua_tonumber(L, n);
        size_t l;
        if (!(num >= 0.0) || num > (lua_Number)(~(size_t)0 >> 1))
          return luaL_argerror(L, n, "invalid format");
        l = (size_t)num;
        success = (l == 0) ? sj_io2_test_eof(L, fp) : sj_io2_read_chars(L, fp, l);
      } else {
        const char *p = lua_tostring(L, n);
        luaL_argcheck(L, p && p[0], n, "invalid format");
        if (p[0] == '*') p++;
        switch (p[0]) {
          case 'n': success = sj_io2_read_number(L, fp); break;
          case 'l': success = sj_io2_read_line(L, fp); break;
          case 'a': sj_io2_read_all(L, fp); success = 1; break;
          default: return luaL_argerror(L, n, "invalid format");
        }
      }
    }
  }
  if (ferror(fp))
    return sj_io2_push_result(L, 0, NULL);
  if (!success) {
    lua_pop(L, 1);
    lua_pushnil(L);
  }
  return n - first;
}

static int sj_io2_f_read(lua_State *L)
{
  return sj_io2_g_read(L, sj_io2_tofile(L, 1), 2);
}

static int sj_io2_f_write(lua_State *L)
{
  FILE *fp = sj_io2_tofile(L, 1);
  int arg = 2;
  int nargs = lua_gettop(L) - 1;
  int status = 1;
  for (; nargs--; arg++) {
    size_t l;
    const char *s = luaL_checklstring(L, arg, &l);
    status = status && (fwrite(s, 1, l, fp) == l);
  }
  if (status) {
    lua_pushvalue(L, 1);
    return 1;
  }
  return sj_io2_push_result(L, 0, NULL);
}

static int sj_io2_f_seek(lua_State *L)
{
  static const int mode[] = { SEEK_SET, SEEK_CUR, SEEK_END };
  static const char *const modenames[] = { "set", "cur", "end", NULL };
  FILE *fp = sj_io2_tofile(L, 1);
  int op = luaL_checkoption(L, 2, "cur", modenames);
  int64_t offset = (int64_t)luaL_optnumber(L, 3, 0);
  int rc;
#if defined(_WIN32)
  rc = _fseeki64(fp, offset, mode[op]);
  if (rc != 0) return sj_io2_push_result(L, 0, NULL);
  lua_pushnumber(L, (lua_Number)_ftelli64(fp));
#else
  rc = fseeko(fp, (off_t)offset, mode[op]);
  if (rc != 0) return sj_io2_push_result(L, 0, NULL);
  lua_pushnumber(L, (lua_Number)ftello(fp));
#endif
  return 1;
}

static int sj_io2_f_flush(lua_State *L)
{
  return sj_io2_push_result(L, fflush(sj_io2_tofile(L, 1)) == 0, NULL);
}

static int sj_io2_f_setvbuf(lua_State *L)
{
  static const int mode[] = { _IONBF, _IOFBF, _IOLBF };
  static const char *const modenames[] = { "no", "full", "line", NULL };
  FILE *fp = sj_io2_tofile(L, 1);
  int op = luaL_checkoption(L, 2, NULL, modenames);
  size_t sz = (size_t)luaL_optinteger(L, 3, LUAL_BUFFERSIZE);
  return sj_io2_push_result(L, setvbuf(fp, NULL, mode[op], sz) == 0, NULL);
}

static int sj_io2_readline_iter(lua_State *L)
{
  SJIo2File *f = (SJIo2File *)lua_touserdata(L, lua_upvalueindex(1));
  int autoclose = lua_toboolean(L, lua_upvalueindex(2));
  int ok;
  if (!f || !f->fp)
    return luaL_error(L, "file is already closed");
  ok = sj_io2_read_line(L, f->fp);
  if (ferror(f->fp))
    return luaL_error(L, "%s", strerror(errno));
  if (ok) return 1;
  if (autoclose) sj_io2_close_raw(f);
  return 0;
}

static int sj_io2_f_lines(lua_State *L)
{
  sj_io2_tofile(L, 1);
  lua_pushvalue(L, 1);
  lua_pushboolean(L, 0);
  lua_pushcclosure(L, sj_io2_readline_iter, 2);
  return 1;
}

/* Validate mode string before calling MSVCRT _wfopen/_wpopen (which trigger
** _invalid_parameter / 0xc000000d termination on invalid mode chars). */
static int sj_io2_valid_open_mode(const char *mode)
{
  int seen_plus = 0, seen_bt = 0;
  size_t i;
  if (!mode || (mode[0] != 'r' && mode[0] != 'w' && mode[0] != 'a'))
    return 0;
  for (i = 1; mode[i] != '\0'; i++) {
    if (i >= 3) return 0;
    if (mode[i] == '+') {
      if (seen_plus) return 0;
      seen_plus = 1;
    } else if (mode[i] == 'b'
#if defined(_WIN32)
               || mode[i] == 't'
#endif
              ) {
      if (seen_bt) return 0;
      seen_bt = 1;
    } else {
      return 0;
    }
  }
  return 1;
}

static int sj_io2_valid_popen_mode(const char *mode)
{
  if (!mode || (mode[0] != 'r' && mode[0] != 'w')) return 0;
  if (mode[1] == '\0') return 1;
  if (mode[2] != '\0') return 0;
  if (mode[1] == 'b') return 1;
#if defined(_WIN32)
  if (mode[1] == 't') return 1;
#endif
  return 0;
}

static int sj_io2_open(lua_State *L)
{
  const char *fname = luaL_checkstring(L, 1);
  const char *mode = luaL_optstring(L, 2, "r");
  SJIo2File *f;
  luaL_argcheck(L, sj_io2_valid_open_mode(mode), 2, "invalid mode");
  f = sj_io2_newfile(L);
  f->fp = sj_fopen_utf8(fname, mode);
  if (f->fp == NULL)
    return sj_io2_push_result(L, 0, fname);
  return 1;
}

static int sj_io2_popen(lua_State *L)
{
  const char *prog = luaL_checkstring(L, 1);
  const char *mode = luaL_optstring(L, 2, "r");
  SJIo2File *f;
  luaL_argcheck(L, sj_io2_valid_popen_mode(mode), 2, "invalid mode");
  f = sj_io2_newfile(L);
  f->is_pipe = 1;
#if defined(_WIN32)
  {
    wchar_t wprog[SJ_PATH_MAX];
    wchar_t wmode[32];
    if (!sj_utf8_to_wide(prog, wprog, SJ_PATH_MAX) ||
        !sj_utf8_to_wide(mode, wmode, 32)) {
      errno = EINVAL;
      return sj_io2_push_result(L, 0, prog);
    }
    f->fp = _wpopen(wprog, wmode);
  }
#else
  {
    /* POSIX popen() rejects 'b' with EINVAL; strip it after validation. */
    char posix_mode[2];
    posix_mode[0] = mode[0];
    posix_mode[1] = '\0';
    f->fp = popen(prog, posix_mode);
  }
#endif
  if (f->fp == NULL)
    return sj_io2_push_result(L, 0, prog);
  return 1;
}

static int sj_io2_tmpfile(lua_State *L)
{
  SJIo2File *f = sj_io2_newfile(L);
  f->fp = tmpfile();
  if (f->fp == NULL)
    return sj_io2_push_result(L, 0, NULL);
  return 1;
}

static int sj_io2_close(lua_State *L)
{
  if (lua_isnoneornil(L, 1)) {
    lua_pushnil(L);
    lua_pushliteral(L, "cannot close standard file");
    return 2;
  }
  return sj_io2_f_close(L);
}

static int sj_io2_flush(lua_State *L)
{
  return sj_io2_push_result(L, fflush(stdout) == 0, NULL);
}

static int sj_io2_lines(lua_State *L)
{
  const char *fname = luaL_checkstring(L, 1);
  SJIo2File *f = sj_io2_newfile(L);
  f->fp = sj_fopen_utf8(fname, "r");
  if (f->fp == NULL)
    return luaL_error(L, "cannot open file '%s' (%s)", fname, strerror(errno));
  lua_pushboolean(L, 1);
  lua_pushcclosure(L, sj_io2_readline_iter, 2);
  return 1;
}

static int sj_io2_type(lua_State *L)
{
  void *ud;
  luaL_checkany(L, 1);
  ud = lua_touserdata(L, 1);
  if (ud != NULL && lua_getmetatable(L, 1)) {
    luaL_getmetatable(L, SJ_IO2_MT_KEY);
    if (lua_rawequal(L, -1, -2)) {
      SJIo2File *f = (SJIo2File *)ud;
      lua_pop(L, 2);
      if (f->fp == NULL)
        lua_pushliteral(L, "closed file");
      else
        lua_pushliteral(L, "file");
      return 1;
    }
    lua_pop(L, 2);
  }
  lua_pushnil(L);
  return 1;
}

static void sj_io2_create_table(lua_State *L)
{
  static const luaL_Reg file_methods[] = {
    { "close",      sj_io2_f_close },
    { "read",       sj_io2_f_read },
    { "write",      sj_io2_f_write },
    { "seek",       sj_io2_f_seek },
    { "flush",      sj_io2_f_flush },
    { "setvbuf",    sj_io2_f_setvbuf },
    { "lines",      sj_io2_f_lines },
    { "__gc",       sj_io2_f_gc },
    { "__tostring", sj_io2_f_tostring },
    { NULL, NULL }
  };
  static const luaL_Reg io2_funcs[] = {
    { "open",    sj_io2_open },
    { "popen",   sj_io2_popen },
    { "tmpfile", sj_io2_tmpfile },
    { "close",   sj_io2_close },
    { "flush",   sj_io2_flush },
    { "lines",   sj_io2_lines },
    { "type",    sj_io2_type },
    { NULL, NULL }
  };

  if (luaL_newmetatable(L, SJ_IO2_MT_KEY)) {
    lua_pushvalue(L, -1);
    lua_setfield(L, -2, "__index");
    luaL_register(L, NULL, file_methods);
  }
  lua_pop(L, 1);

  lua_createtable(L, 0, 8);
  luaL_register(L, NULL, io2_funcs);
}

