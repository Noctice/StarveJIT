/*
** StarveJIT C-API ABI & Embedding Verification Test (PR-7 / VER-1)
** Tests drop-in Lua 5.1 C API compatibility against libstarvejit.a / libstarvejit.so.
*/

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>

#include "lua.h"
#include "lauxlib.h"
#include "lualib.h"
#include "luajit.h"
#include "../../dst/sj_telemetry.h"

static SJSharedTelemetry telemetry;

static void track_range(uint64_t base, uint64_t size, uint32_t kind)
{
  sj_telemetry_add_range(&telemetry, base, size, kind);
}

static void test_runtime_snapshot(void)
{
  SJRuntimeSnapshot s;
  lua_State *L;
  uint32_t i;
  starvejit_set_code_range_hook(track_range);
  L = luaL_newstate();
  assert(L);
  luaL_openlibs(L);
  assert(!starvejit_get_runtime_snapshot(NULL, &s));
  assert(!starvejit_get_runtime_snapshot(L, NULL));
  assert(starvejit_get_runtime_snapshot(L, &s) && s.gc_total_bytes);
  assert(luaL_dostring(L, "local n=0 for i=1,10000 do n=n+i end return n") == 0);
  assert(starvejit_get_runtime_snapshot(L, &s));
  assert(s.traces_compiled && s.live_traces && s.last_trace_no);
  assert(s.mcode_total_bytes > s.mcode_free_bytes);
  assert(s.num_code_ranges && s.num_code_ranges == telemetry.num_ranges);
  for (i=0; i<s.num_code_ranges; ++i) {
    uint32_t j;
    const SJCodeRange *range = &s.code_ranges[i];
    for (j=0; j<telemetry.num_ranges; ++j) {
      const SJTelemetryRange *seen = &telemetry.ranges[j];
      if (seen->base == range->base && seen->size == range->size && seen->kind == range->kind)
        break;
    }
    assert(j < telemetry.num_ranges);
  }
  lua_close(L);
  assert(telemetry.num_ranges == 0);
  starvejit_set_code_range_hook(NULL);
}

typedef struct DumpAcc {
  char *buf;
  size_t len;
  size_t cap;
} DumpAcc;

static int dump_writer(lua_State *L, const void *p, size_t sz, void *ud)
{
  DumpAcc *a = (DumpAcc *)ud;
  (void)L;
  if (a->len + sz > a->cap) {
    size_t ncap = a->cap ? a->cap * 2 : 256;
    while (ncap < a->len + sz) ncap *= 2;
    a->buf = (char *)realloc(a->buf, ncap);
    a->cap = ncap;
  }
  memcpy(a->buf + a->len, p, sz);
  a->len += sz;
  return 0;
}

static int g_c_hook_hits = 0;

static void c_count_hook(lua_State *L, lua_Debug *ar)
{
  (void)ar;
  g_c_hook_hits++;
  if (g_c_hook_hits >= 5) {
    lua_sethook(L, NULL, 0, 0);
    luaL_error(L, "C_HOOK_STOP");
  }
}

static int c_add(lua_State *L)
{
  lua_Number a = luaL_checknumber(L, 1);
  lua_Number b = luaL_checknumber(L, 2);
  lua_pushnumber(L, a + b);
  return 1;
}

int main(int argc, char **argv)
{
  lua_State *L;
  test_runtime_snapshot();
  L = luaL_newstate();
  DumpAcc acc;
  assert(L != NULL);
  luaL_openlibs(L);

  /* 1. Verify FR-4 stealth from C API. */
  lua_getglobal(L, "jit");
  assert(lua_isnil(L, -1));
  lua_pop(L, 1);

  lua_getglobal(L, "ffi");
  assert(lua_isnil(L, -1));
  lua_pop(L, 1);

  lua_getglobal(L, "starvejit");
  assert(lua_istable(L, -1));
  lua_pop(L, 1);

  /* 2. Register C function and call via luaL_loadstring + lua_pcall. */
  lua_pushcfunction(L, c_add);
  lua_setglobal(L, "c_add");
  assert(luaL_loadstring(L, "return c_add(19, 23)") == 0);
  assert(lua_pcall(L, 0, 1, 0) == 0);
  assert(lua_tonumber(L, -1) == 42.0);
  lua_pop(L, 1);

  /* 3. Verify lua_dump() emits standard \x1bLuaQ and reloads via luaL_loadbuffer(). */
  assert(luaL_loadstring(L, "local a, b = ...; return a * 10 + b") == 0);
  memset(&acc, 0, sizeof(acc));
  assert(lua_dump(L, dump_writer, &acc) == 0);
  assert(acc.len >= 12 && memcmp(acc.buf, "\x1bLuaQ", 5) == 0);
  lua_pop(L, 1);

  assert(luaL_loadbuffer(L, acc.buf, acc.len, "=dumped") == 0);
  lua_pushnumber(L, 7);
  lua_pushnumber(L, 5);
  assert(lua_pcall(L, 2, 1, 0) == 0);
  assert(lua_tonumber(L, -1) == 75.0);
  lua_pop(L, 1);
  free(acc.buf);

  /* 4. If a .luac path was passed on argv[1], load & run it via luaL_loadfile(). */
  if (argc > 1) {
    assert(luaL_loadfile(L, argv[1]) == 0);
    assert(lua_pcall(L, 0, 1, 0) == 0);
    assert(lua_tonumber(L, -1) == 55.0);
    lua_pop(L, 1);
  }

  /* 5. C-API lua_sethook must flush already-compiled JIT traces and fire reliably. */
  assert(luaL_loadstring(L,
    "function hot_sum(n) local s = 0; for i = 1, n do s = s + i end; return s end\n"
    "return hot_sum(2000)") == 0);
  assert(lua_pcall(L, 0, 1, 0) == 0);
  assert(lua_tonumber(L, -1) == 2001000.0);
  lua_pop(L, 1);

  g_c_hook_hits = 0;
  lua_sethook(L, c_count_hook, LUA_MASKCOUNT, 20);
  assert(luaL_loadstring(L, "return hot_sum(1000000)") == 0);
  assert(lua_pcall(L, 0, 1, 0) != 0);
  assert(g_c_hook_hits >= 5);
  assert(strstr(lua_tostring(L, -1), "C_HOOK_STOP") != NULL);
  lua_pop(L, 1);

  /* 6. C-API lua_pcall unwinding a deep Lua tail-call error must not leak tail frames. */
  assert(luaL_loadstring(L,
    "function tc_boom(n) if n == 0 then error({}) end; return tc_boom(n - 1) end\n"
    "function chk_clean() return debug.getinfo(2, 'S') == nil end\n") == 0);
  assert(lua_pcall(L, 0, 0, 0) == 0);

  lua_getglobal(L, "tc_boom");
  lua_pushinteger(L, 5);
  assert(lua_pcall(L, 1, 0, 0) != 0);
  lua_pop(L, 1);

  lua_getglobal(L, "chk_clean");
  assert(lua_pcall(L, 0, 1, 0) == 0);
  assert(lua_toboolean(L, -1) == 1);
  lua_pop(L, 1);

  /* 7. Bytecode builtins (LJLIB_LUA) must report lua_iscfunction()==1 and fail lua_dump(). */
  {
    const char *builtins[][2] = {
      {"string", "len"},
      {"math", "deg"},
      {"math", "rad"},
      {"table", "foreach"},
      {"table", "foreachi"},
      {"table", "getn"},
      {"table", "remove"},
      {"table", "move"},
    };
    size_t i;
    for (i = 0; i < sizeof(builtins) / sizeof(builtins[0]); i++) {
      lua_getglobal(L, builtins[i][0]);
      lua_getfield(L, -1, builtins[i][1]);
      assert(lua_isfunction(L, -1));
      assert(lua_iscfunction(L, -1) == 1);
      memset(&acc, 0, sizeof(acc));
      assert(lua_dump(L, dump_writer, &acc) != 0);
      free(acc.buf);
      lua_pop(L, 2);
    }
    /* C API lua_getupvalue still works on C closures with upvalues (Lua 5.1 C API parity). */
    lua_pushinteger(L, 123);
    lua_pushcclosure(L, c_add, 1);
    assert(lua_iscfunction(L, -1) == 1);
    {
      const char *uname = lua_getupvalue(L, -1, 1);
      assert(uname != NULL && strcmp(uname, "") == 0);
      assert(lua_tointeger(L, -1) == 123);
      lua_pop(L, 2);
    }
    /* C API lua_sethook(L, NULL, 0, 0) clears active Lua hooks and must not resurrect
    ** stale per-thread masks when another thread later installs a Lua hook. */
    assert(luaL_dostring(L,
      "_G._m_hits = 0; "
      "debug.sethook(function() _G._m_hits = _G._m_hits + 1 end, 'c')") == 0);
    lua_sethook(L, NULL, 0, 0);
    assert(luaL_dostring(L,
      "local _, m, c = debug.gethook(); assert(m == '' and c == 0); "
      "local co = coroutine.create(function() return 1 end); "
      "debug.sethook(co, function() end, 'l'); "
      "_G._m_hits = 0; "
      "local function ping() return 1 end; ping(); "
      "debug.sethook(co); debug.sethook(); "
      "assert(_G._m_hits == 0)") == 0);
  }

  /* 8. Verify starvejit_set_disallow_bytecode / starvejit_get_disallow_bytecode (Klei DST parity). */
  {
    const char *raw_bc = "\x1bLua";
    char *bc_copy = NULL;
    size_t bc_len = 0;

    /* NULL state safety & standalone default OFF. */
    assert(starvejit_get_disallow_bytecode(NULL) == 0);
    starvejit_set_disallow_bytecode(NULL, 1);
    assert(starvejit_get_disallow_bytecode(L) == 0);

    /* Dump a valid Lua 5.1 function before enabling disallow. */
    assert(luaL_loadstring(L, "return 123") == 0);
    memset(&acc, 0, sizeof(acc));
    assert(lua_dump(L, dump_writer, &acc) == 0);
    assert(acc.len >= 12 && memcmp(acc.buf, "\x1bLuaQ", 5) == 0);
    bc_copy = acc.buf;
    bc_len = acc.len;
    lua_pop(L, 1);

    /* Enable Klei DST bytecode rejection. */
    starvejit_set_disallow_bytecode(L, 1);
    assert(starvejit_get_disallow_bytecode(L) == 1);

    /* string.dump() MUST remain enabled while bytecode loading is disallowed. */
    assert(luaL_loadstring(L,
      "local bc = string.dump(function() return 1 end)\n"
      "assert(type(bc) == 'string' and bc:sub(1, 5) == '\\27LuaQ')\n"
      "local ok_p = pcall(string.dump, pcall)\n"
      "assert(ok_p == false)\n"
      "local f, e = loadstring(bc)\n"
      "assert(f == nil and e == 'binary string: Disallowed functionality in precompiled chunk', tostring(e))\n"
      "return 42") == 0);
    assert(lua_pcall(L, 0, 1, 0) == 0);
    assert(lua_tointeger(L, -1) == 42);
    lua_pop(L, 1);

    /* Exact Klei S.name formatting for all chunkname prefixes + NULL + 1-byte \x1b. */
    assert(luaL_loadbuffer(L, bc_copy, bc_len, bc_copy) == LUA_ERRSYNTAX);
    assert(strcmp(lua_tostring(L, -1), "binary string: Disallowed functionality in precompiled chunk") == 0);
    lua_pop(L, 1);

    assert(luaL_loadbuffer(L, raw_bc, 4, "@foo.lua") == LUA_ERRSYNTAX);
    assert(strcmp(lua_tostring(L, -1), "foo.lua: Disallowed functionality in precompiled chunk") == 0);
    lua_pop(L, 1);

    assert(luaL_loadbuffer(L, raw_bc, 4, "=bar") == LUA_ERRSYNTAX);
    assert(strcmp(lua_tostring(L, -1), "bar: Disallowed functionality in precompiled chunk") == 0);
    lua_pop(L, 1);

    assert(luaL_loadbuffer(L, raw_bc, 4, "mychunk") == LUA_ERRSYNTAX);
    assert(strcmp(lua_tostring(L, -1), "mychunk: Disallowed functionality in precompiled chunk") == 0);
    lua_pop(L, 1);

    assert(luaL_loadbuffer(L, raw_bc, 4, NULL) == LUA_ERRSYNTAX);
    assert(strcmp(lua_tostring(L, -1), "?: Disallowed functionality in precompiled chunk") == 0);
    lua_pop(L, 1);

    assert(luaL_loadbuffer(L, "\x1b", 1, "\x1b") == LUA_ERRSYNTAX);
    assert(strcmp(lua_tostring(L, -1), "binary string: Disallowed functionality in precompiled chunk") == 0);
    lua_pop(L, 1);

    /* Disable rejection again and confirm standalone bytecode loading works again. */
    starvejit_set_disallow_bytecode(L, 0);
    assert(starvejit_get_disallow_bytecode(L) == 0);
    assert(luaL_loadbuffer(L, bc_copy, bc_len, "=reloaded") == 0);
    assert(lua_pcall(L, 0, 1, 0) == 0);
    assert(lua_tointeger(L, -1) == 123);
    lua_pop(L, 1);
    free(bc_copy);
  }

  /* 9. Verify starvejit_set_msvcr90_strtod / starvejit_get_msvcr90_strtod (STARVEJIT-62). */
  {
    union { double d; uint64_t u; } bits;
    static const struct {
      const char *chunk;
      uint64_t ieee_bits;
      uint64_t msvcr90_bits;
    } cases[] = {
      { "return 1.3663645140947707e16",   UINT64_C(0x43484581a57b497e), UINT64_C(0x43484581a57b497d) },
      { "return 7e22",                    UINT64_C(0x44ada56a4b0835c0), UINT64_C(0x44ada56a4b0835bf) },
      { "return 3e-324",                  UINT64_C(0x0000000000000001), UINT64_C(0x0000000000000000) },
      { "return 2.2250738585072012e-308", UINT64_C(0x0010000000000000), UINT64_C(0x000fffffffffffff) },
      { "return 0x1.fp3",                 UINT64_C(0x402f000000000000), UINT64_C(0x402f000000000000) },
      { "return 999999999999999",         UINT64_C(0x430c6bf52633fff8), UINT64_C(0x430c6bf52633fff8) },
      { "return 42",                      UINT64_C(0x4045000000000000), UINT64_C(0x4045000000000000) },
      { "return .5",                      UINT64_C(0x3fe0000000000000), UINT64_C(0x3fe0000000000000) }
    };
    size_t i;

    /* NULL state safety & standalone default OFF (standard IEEE-754). */
    assert(starvejit_get_msvcr90_strtod(NULL) == 0);
    starvejit_set_msvcr90_strtod(NULL, 1);
    assert(starvejit_get_msvcr90_strtod(L) == 0);

    for (i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
      assert(luaL_loadstring(L, cases[i].chunk) == 0);
      assert(lua_pcall(L, 0, 1, 0) == 0);
      bits.d = lua_tonumber(L, -1);
      assert(bits.u == cases[i].ieee_bits);
      lua_pop(L, 1);
    }

    /* Enable Win64 MSVCR90.dll strtod parity mode. */
    starvejit_set_msvcr90_strtod(L, 1);
    assert(starvejit_get_msvcr90_strtod(L) == 1);

    for (i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
      assert(luaL_loadstring(L, cases[i].chunk) == 0);
      assert(lua_pcall(L, 0, 1, 0) == 0);
      bits.d = lua_tonumber(L, -1);
      assert(bits.u == cases[i].msvcr90_bits);
      lua_pop(L, 1);
    }

    /* Disable again and confirm standard IEEE-754 is restored. */
    starvejit_set_msvcr90_strtod(L, 0);
    assert(starvejit_get_msvcr90_strtod(L) == 0);
    assert(luaL_loadstring(L, "return 1.3663645140947707e16") == 0);
    assert(lua_pcall(L, 0, 1, 0) == 0);
    bits.d = lua_tonumber(L, -1);
    assert(bits.u == UINT64_C(0x43484581a57b497e));
    lua_pop(L, 1);
  }

  lua_close(L);
  printf("C_API_EMBED_OK\n");
  return 0;
}
