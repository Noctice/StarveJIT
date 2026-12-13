/* Native Win64 regression test for STARVEJIT-1C / STARVEJIT-16:
 * Verifies that lj_err_unwind_win() immediately returns ExceptionContinueSearch
 * for hardware exceptions (0xC0000005, 0xC00000FD, etc.) in BOTH search and
 * unwind passes without touching L->base / frame_pc, while still unwinding
 * normal Lua errors cleanly through lua_pcall / pcall / xpcall.
 */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

#include "lua.h"
#include "lauxlib.h"
#include "lualib.h"
#include "lj_obj.h"

#ifdef _WIN32
extern int lj_err_unwind_win(EXCEPTION_RECORD *rec, void *f,
                             CONTEXT *ctx, void *dispatch);

static volatile LONG g_veh_av_count = 0;
static volatile uintptr_t g_first_fault_addr = 0;
static volatile uintptr_t g_second_fault_addr = 0;

static LONG CALLBACK veh_observer(EXCEPTION_POINTERS *ep)
{
  if (ep->ExceptionRecord->ExceptionCode == EXCEPTION_ACCESS_VIOLATION) {
    LONG n = InterlockedIncrement(&g_veh_av_count);
    uintptr_t addr = (uintptr_t)ep->ExceptionRecord->ExceptionInformation[1];
    if (n == 1) {
      g_first_fault_addr = addr;
    } else if (n == 2) {
      g_second_fault_addr = addr;
      fprintf(stderr,
              "FAIL: secondary AV inside SEH! count=%ld first=0x%llx second=0x%llx rip=0x%llx\n",
              (long)n,
              (unsigned long long)g_first_fault_addr,
              (unsigned long long)g_second_fault_addr,
              (unsigned long long)ep->ContextRecord->Rip);
      fflush(stderr);
      ExitProcess(42);
    }
  }
  return EXCEPTION_CONTINUE_SEARCH;
}

static LONG WINAPI uef_handler(EXCEPTION_POINTERS *ep)
{
  DWORD code = ep->ExceptionRecord->ExceptionCode;
  uintptr_t addr = (uintptr_t)ep->ExceptionRecord->ExceptionInformation[1];
  if (code == EXCEPTION_ACCESS_VIOLATION &&
      g_veh_av_count == 1 &&
      addr == (uintptr_t)0x50ULL) {
    printf("UEF_CLEAN: code=0x%08lx fault=0x%llx veh_av_count=%ld\n",
           (unsigned long)code, (unsigned long long)addr, (long)g_veh_av_count);
    printf("WIN64_SEH_AV_OK\n");
    fflush(stdout);
    ExitProcess(0);
  }
  fprintf(stderr, "FAIL: unexpected UEF code=0x%08lx fault=0x%llx veh_av_count=%ld\n",
          (unsigned long)code, (unsigned long long)addr, (long)g_veh_av_count);
  fflush(stderr);
  ExitProcess(43);
}

static int c_corrupt_and_av(lua_State *L)
{
  /* Corrupt the caller Lua frame's PC slot to an unmapped canonical address
   * (simulating a hardware AV while L->base / frame_pc is corrupted, as in
   * STARVEJIT-1C), then trigger a real hardware 0xC0000005 access violation. */
  TValue *frame = L->base - 1;
  volatile uintptr_t bad_addr = (uintptr_t)0x50ULL;
  frame->u64 = 0x0000000000000010ULL; /* FRAME_LUA (low 3 bits 0), unmapped PC */
  *(volatile uint64_t *)bad_addr = 1;
  return 0;
}

int main(int argc, char **argv)
{
  int skip_direct = (argc > 1 && strcmp(argv[1], "--skip-direct") == 0);
  lua_State *L = luaL_newstate();
  if (!L) { fprintf(stderr, "luaL_newstate failed\n"); return 1; }
  luaL_openlibs(L);

  /* 1. Verify normal Lua error / pcall / xpcall unwinding still works on Win64. */
  if (luaL_dostring(L,
        "local ok, err = pcall(function() error('boom_pcall') end)\n"
        "assert(not ok and tostring(err):find('boom_pcall', 1, true))\n"
        "local ok2, err2 = xpcall(function() error('boom_xpcall') end, function(e) return 'caught:'..tostring(e) end)\n"
        "assert(not ok2 and tostring(err2):find('caught:', 1, true))\n"
        "local function f(n) if n == 0 then error('deep_err') end return 1 + f(n - 1) end\n"
        "local ok3, err3 = pcall(f, 50)\n"
        "assert(not ok3 and tostring(err3):find('deep_err', 1, true))\n") != 0) {
    fprintf(stderr, "FAIL Lua error test: %s\n", lua_tostring(L, -1));
    return 2;
  }
  /* Verify top-level lua_pcall catches Lua error cleanly. */
  luaL_loadstring(L, "error('top_err')");
  if (lua_pcall(L, 0, 0, 0) != LUA_ERRRUN ||
      !strstr(lua_tostring(L, -1), "top_err")) {
    fprintf(stderr, "FAIL top-level lua_pcall\n");
    return 3;
  }
  lua_pop(L, 1);
  printf("LUA_ERROR_UNWIND_OK\n");

  /* 2. Directly verify lj_err_unwind_win unwind pass (EH_UNWINDING) returns
   *    ExceptionContinueSearch (1) for hardware exceptions without dereferencing cf/L. */
  if (!skip_direct) {
    EXCEPTION_RECORD rec;
    memset(&rec, 0, sizeof(rec));
    rec.ExceptionCode = EXCEPTION_ACCESS_VIOLATION;
    rec.ExceptionFlags = 2; /* EH_UNWINDING */
    int r1 = lj_err_unwind_win(&rec, (void *)(uintptr_t)0xdead0000ULL, NULL, NULL);
    rec.ExceptionCode = EXCEPTION_STACK_OVERFLOW;
    rec.ExceptionFlags = 6; /* EH_UNWINDING | EH_EXIT_UNWIND */
    int r2 = lj_err_unwind_win(&rec, (void *)(uintptr_t)0xdead0000ULL, NULL, NULL);
    rec.ExceptionCode = EXCEPTION_INT_DIVIDE_BY_ZERO;
    rec.ExceptionFlags = 0; /* search pass */
    int r3 = lj_err_unwind_win(&rec, (void *)(uintptr_t)0xdead0000ULL, NULL, NULL);
    if (r1 != 1 || r2 != 1 || r3 != 1) {
      fprintf(stderr, "FAIL direct lj_err_unwind_win check: r1=%d r2=%d r3=%d\n", r1, r2, r3);
      return 4;
    }
    printf("DIRECT_UNWIND_PASS_OK\n");
  }

  /* 3. Live Win64 SEH dispatch test: trigger real 0xC0000005 inside lua_pcall
   *    with corrupted L->base[-1], verifying lj_err_unwind_win does NOT recurse
   *    and control reaches UEF with veh_av_count == 1 and exact original fault addr. */
  SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
  AddVectoredExceptionHandler(1, veh_observer);
  SetUnhandledExceptionFilter(uef_handler);

  lua_pushcfunction(L, c_corrupt_and_av);
  lua_setglobal(L, "c_corrupt_and_av");
  luaL_loadstring(L, "local function wrap() return c_corrupt_and_av() end; return wrap()");
  (void)lua_pcall(L, 0, 0, 0);

  fprintf(stderr, "FAIL: expected AV to reach UEF\n");
  return 5;
}
#else
int main(void)
{
  printf("WIN64_SEH_AV_SKIP_NON_WIN32\n");
  return 0;
}
#endif
