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
#include "../../../dst/telemetry/sj_telemetry.h"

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

static int c_throw_boom(lua_State *L)
{
  const char *msg = luaL_optstring(L, 1, "c_throw_boom");
  return luaL_error(L, "%s", msg);
}

static int c_reenter_lua(lua_State *L)
{
  /* Calls back into Lua (which may itself be MJIT-compiled) via lua_pcall. */
  int should_throw = lua_toboolean(L, 2);
  lua_pushvalue(L, 1);
  lua_pushboolean(L, should_throw);
  if (lua_pcall(L, 1, 1, 0) != 0)
    return lua_error(L);
  return 1;
}

#if defined(__x86_64__) && (defined(_WIN32) || defined(__linux__))
typedef struct SJAbiSentinels {
  uint64_t gpr[8];       /* Linux: [0..5]=rbx,rbp,r12..r15; Win64: rbx,rbp,rdi,rsi,r12..r15 */
  uint64_t xmm[10][2];   /* Win64 only: xmm6..xmm15 (128-bit) */
} SJAbiSentinels;

static const uint64_t sj_exp_gpr_win[8] = {
  UINT64_C(0x1122334455667701), /* rbx */
  UINT64_C(0x1122334455667702), /* rbp */
  UINT64_C(0x1122334455667703), /* rdi */
  UINT64_C(0x1122334455667704), /* rsi */
  UINT64_C(0x1122334455667705), /* r12 */
  UINT64_C(0x1122334455667706), /* r13 */
  UINT64_C(0x1122334455667707), /* r14 */
  UINT64_C(0x1122334455667708), /* r15 */
};

static const uint64_t sj_exp_gpr_sysv[6] = {
  UINT64_C(0x1122334455667701), /* rbx */
  UINT64_C(0x1122334455667702), /* rbp */
  UINT64_C(0x1122334455667705), /* r12 */
  UINT64_C(0x1122334455667706), /* r13 */
  UINT64_C(0x1122334455667707), /* r14 */
  UINT64_C(0x1122334455667708), /* r15 */
};

#if defined(_WIN32)
__attribute__((aligned(16)))
const uint64_t sj_sentinel_xmms[10][2] = {
  { UINT64_C(0x6060606001020306), UINT64_C(0xa6a6a6a610203006) },
  { UINT64_C(0x6060606001020307), UINT64_C(0xa7a7a7a710203007) },
  { UINT64_C(0x6060606001020308), UINT64_C(0xa8a8a8a810203008) },
  { UINT64_C(0x6060606001020309), UINT64_C(0xa9a9a9a910203009) },
  { UINT64_C(0x606060600102030a), UINT64_C(0xaaaaaaaa1020300a) },
  { UINT64_C(0x606060600102030b), UINT64_C(0xabababab1020300b) },
  { UINT64_C(0x606060600102030c), UINT64_C(0xacacacac1020300c) },
  { UINT64_C(0x606060600102030d), UINT64_C(0xadadadad1020300d) },
  { UINT64_C(0x606060600102030e), UINT64_C(0xaeaeaeae1020300e) },
  { UINT64_C(0x606060600102030f), UINT64_C(0xafafafaf1020300f) },
};

extern int sj_abi_sentinel_pcall(lua_State *L, int nargs, int nresults,
                                 int errfunc, SJAbiSentinels *out);
__asm__(
  ".text\n"
  ".p2align 4\n"
  ".globl sj_abi_sentinel_pcall\n"
  ".seh_proc sj_abi_sentinel_pcall\n"
  "sj_abi_sentinel_pcall:\n"
  "  pushq %rbx\n"
  "  .seh_pushreg %rbx\n"
  "  pushq %rbp\n"
  "  .seh_pushreg %rbp\n"
  "  pushq %rdi\n"
  "  .seh_pushreg %rdi\n"
  "  pushq %rsi\n"
  "  .seh_pushreg %rsi\n"
  "  pushq %r12\n"
  "  .seh_pushreg %r12\n"
  "  pushq %r13\n"
  "  .seh_pushreg %r13\n"
  "  pushq %r14\n"
  "  .seh_pushreg %r14\n"
  "  pushq %r15\n"
  "  .seh_pushreg %r15\n"
  "  subq $216, %rsp\n"
  "  .seh_stackalloc 216\n"
  "  movaps %xmm6,   32(%rsp)\n"
  "  .seh_savexmm %xmm6, 32\n"
  "  movaps %xmm7,   48(%rsp)\n"
  "  .seh_savexmm %xmm7, 48\n"
  "  movaps %xmm8,   64(%rsp)\n"
  "  .seh_savexmm %xmm8, 64\n"
  "  movaps %xmm9,   80(%rsp)\n"
  "  .seh_savexmm %xmm9, 80\n"
  "  movaps %xmm10,  96(%rsp)\n"
  "  .seh_savexmm %xmm10, 96\n"
  "  movaps %xmm11, 112(%rsp)\n"
  "  .seh_savexmm %xmm11, 112\n"
  "  movaps %xmm12, 128(%rsp)\n"
  "  .seh_savexmm %xmm12, 128\n"
  "  movaps %xmm13, 144(%rsp)\n"
  "  .seh_savexmm %xmm13, 144\n"
  "  movaps %xmm14, 160(%rsp)\n"
  "  .seh_savexmm %xmm14, 160\n"
  "  movaps %xmm15, 176(%rsp)\n"
  "  .seh_savexmm %xmm15, 176\n"
  "  .seh_endprologue\n"
  "  movq 320(%rsp), %rax\n"
  "  movq %rax, 192(%rsp)\n"
  "  movabsq $0x1122334455667701, %rbx\n"
  "  movabsq $0x1122334455667702, %rbp\n"
  "  movabsq $0x1122334455667703, %rdi\n"
  "  movabsq $0x1122334455667704, %rsi\n"
  "  movabsq $0x1122334455667705, %r12\n"
  "  movabsq $0x1122334455667706, %r13\n"
  "  movabsq $0x1122334455667707, %r14\n"
  "  movabsq $0x1122334455667708, %r15\n"
  "  leaq sj_sentinel_xmms(%rip), %rax\n"
  "  movaps   0(%rax), %xmm6\n"
  "  movaps  16(%rax), %xmm7\n"
  "  movaps  32(%rax), %xmm8\n"
  "  movaps  48(%rax), %xmm9\n"
  "  movaps  64(%rax), %xmm10\n"
  "  movaps  80(%rax), %xmm11\n"
  "  movaps  96(%rax), %xmm12\n"
  "  movaps 112(%rax), %xmm13\n"
  "  movaps 128(%rax), %xmm14\n"
  "  movaps 144(%rax), %xmm15\n"
  "  call lua_pcall\n"
  "  movq 192(%rsp), %r10\n"
  "  movq %rbx,  0(%r10)\n"
  "  movq %rbp,  8(%r10)\n"
  "  movq %rdi, 16(%r10)\n"
  "  movq %rsi, 24(%r10)\n"
  "  movq %r12, 32(%r10)\n"
  "  movq %r13, 40(%r10)\n"
  "  movq %r14, 48(%r10)\n"
  "  movq %r15, 56(%r10)\n"
  "  movups %xmm6,   64(%r10)\n"
  "  movups %xmm7,   80(%r10)\n"
  "  movups %xmm8,   96(%r10)\n"
  "  movups %xmm9,  112(%r10)\n"
  "  movups %xmm10, 128(%r10)\n"
  "  movups %xmm11, 144(%r10)\n"
  "  movups %xmm12, 160(%r10)\n"
  "  movups %xmm13, 176(%r10)\n"
  "  movups %xmm14, 192(%r10)\n"
  "  movups %xmm15, 208(%r10)\n"
  "  movaps  32(%rsp), %xmm6\n"
  "  movaps  48(%rsp), %xmm7\n"
  "  movaps  64(%rsp), %xmm8\n"
  "  movaps  80(%rsp), %xmm9\n"
  "  movaps  96(%rsp), %xmm10\n"
  "  movaps 112(%rsp), %xmm11\n"
  "  movaps 128(%rsp), %xmm12\n"
  "  movaps 144(%rsp), %xmm13\n"
  "  movaps 160(%rsp), %xmm14\n"
  "  movaps 176(%rsp), %xmm15\n"
  "  addq $216, %rsp\n"
  "  popq %r15\n"
  "  popq %r14\n"
  "  popq %r13\n"
  "  popq %r12\n"
  "  popq %rsi\n"
  "  popq %rdi\n"
  "  popq %rbp\n"
  "  popq %rbx\n"
  "  ret\n"
  ".seh_endproc\n"
);
#else
extern int sj_abi_sentinel_pcall(lua_State *L, int nargs, int nresults,
                                 int errfunc, SJAbiSentinels *out);
__asm__(
  ".text\n"
  ".p2align 4\n"
  ".globl sj_abi_sentinel_pcall\n"
  ".type sj_abi_sentinel_pcall, @function\n"
  "sj_abi_sentinel_pcall:\n"
  "  .cfi_startproc\n"
  "  pushq %rbx\n"
  "  .cfi_def_cfa_offset 16\n"
  "  .cfi_offset %rbx, -16\n"
  "  pushq %rbp\n"
  "  .cfi_def_cfa_offset 24\n"
  "  .cfi_offset %rbp, -24\n"
  "  pushq %r12\n"
  "  .cfi_def_cfa_offset 32\n"
  "  .cfi_offset %r12, -32\n"
  "  pushq %r13\n"
  "  .cfi_def_cfa_offset 40\n"
  "  .cfi_offset %r13, -40\n"
  "  pushq %r14\n"
  "  .cfi_def_cfa_offset 48\n"
  "  .cfi_offset %r14, -48\n"
  "  pushq %r15\n"
  "  .cfi_def_cfa_offset 56\n"
  "  .cfi_offset %r15, -56\n"
  "  pushq %r8\n"
  "  .cfi_def_cfa_offset 64\n"
  "  movabsq $0x1122334455667701, %rbx\n"
  "  movabsq $0x1122334455667702, %rbp\n"
  "  movabsq $0x1122334455667705, %r12\n"
  "  movabsq $0x1122334455667706, %r13\n"
  "  movabsq $0x1122334455667707, %r14\n"
  "  movabsq $0x1122334455667708, %r15\n"
  "  call lua_pcall@PLT\n"
  "  popq %r10\n"
  "  .cfi_def_cfa_offset 56\n"
  "  movq %rbx,  0(%r10)\n"
  "  movq %rbp,  8(%r10)\n"
  "  movq %r12, 16(%r10)\n"
  "  movq %r13, 24(%r10)\n"
  "  movq %r14, 32(%r10)\n"
  "  movq %r15, 40(%r10)\n"
  "  popq %r15\n"
  "  popq %r14\n"
  "  popq %r13\n"
  "  popq %r12\n"
  "  popq %rbp\n"
  "  popq %rbx\n"
  "  .cfi_def_cfa_offset 8\n"
  "  ret\n"
  "  .cfi_endproc\n"
  ".size sj_abi_sentinel_pcall, .-sj_abi_sentinel_pcall\n"
);
#endif

static void check_abi_sentinels(const SJAbiSentinels *got, const char *label)
{
  size_t i;
#if defined(_WIN32)
  for (i = 0; i < 8; i++) {
    if (got->gpr[i] != sj_exp_gpr_win[i]) {
      fprintf(stderr, "ABI CLOBBER (%s): Win64 GPR[%u] got=0x%016llx exp=0x%016llx\n",
              label, (unsigned)i, (unsigned long long)got->gpr[i],
              (unsigned long long)sj_exp_gpr_win[i]);
      abort();
    }
  }
  for (i = 0; i < 10; i++) {
    if (got->xmm[i][0] != sj_sentinel_xmms[i][0] ||
        got->xmm[i][1] != sj_sentinel_xmms[i][1]) {
      fprintf(stderr, "ABI CLOBBER (%s): Win64 XMM%u got=(0x%016llx,0x%016llx)\n",
              label, (unsigned)(i + 6), (unsigned long long)got->xmm[i][0],
              (unsigned long long)got->xmm[i][1]);
      abort();
    }
  }
  (void)sj_exp_gpr_sysv;
#else
  for (i = 0; i < 6; i++) {
    if (got->gpr[i] != sj_exp_gpr_sysv[i]) {
      fprintf(stderr, "ABI CLOBBER (%s): SysV GPR[%u] got=0x%016llx exp=0x%016llx\n",
              label, (unsigned)i, (unsigned long long)got->gpr[i],
              (unsigned long long)sj_exp_gpr_sysv[i]);
      abort();
    }
  }
  (void)sj_exp_gpr_win;
#endif
}

static int sentinel_pcall_checked(lua_State *L, int nargs, int nresults,
                                  int errfunc, const char *label)
{
  SJAbiSentinels got;
  int rc;
  memset(&got, 0, sizeof(got));
  rc = sj_abi_sentinel_pcall(L, nargs, nresults, errfunc, &got);
  check_abi_sentinels(&got, label);
  return rc;
}

static void test_mjit_abi_and_unwind(void)
{
  lua_State *L = luaL_newstate();
  SJRuntimeSnapshot snap;
  int rc;
  assert(L != NULL);
  luaL_openlibs(L);

  lua_pushcfunction(L, c_add);
  lua_setglobal(L, "c_add");
  lua_pushcfunction(L, c_throw_boom);
  lua_setglobal(L, "c_throw_boom");
  lua_pushcfunction(L, c_reenter_lua);
  lua_setglobal(L, "c_reenter_lua");

  assert(luaL_dostring(L,
    "function mjit_leaf(x, y)\n"
    "  local t = { a = x, b = y }\n"
    "  local u = { x + 1, y + 2, x + y }\n"
    "  return t.a * 3 + t.b + u[1] + u[2] + u[3] + c_add(x, y)\n"
    "end\n"
    "function mjit_varg(k, ...)\n"
    "  local a, b, c = ...\n"
    "  return k + (a or 0) + (b or 0) + (c or 0)\n"
    "end\n"
    "function mjit_rec(n, do_err)\n"
    "  if n <= 0 then\n"
    "    if do_err == 1 then error('deep_mjit_lua_err') end\n"
    "    if do_err == 2 then c_throw_boom('deep_mjit_c_err') end\n"
    "    return 7\n"
    "  end\n"
    "  return mjit_rec(n - 1, do_err) + 1\n"
    "end\n"
    "function mjit_osr_loop(n)\n"
    "  local s = 0\n"
    "  for i = 1, n do s = s + i * 2 - 1 end\n"
    "  return s\n"
    "end\n"
    "function mjit_inner_pcall(do_err)\n"
    "  local ok, val = pcall(mjit_rec, 12, do_err)\n"
    "  local ok2, val2 = xpcall(function() return mjit_rec(10, do_err) end,\n"
    "    function(e) return 'XP:' .. tostring(e) .. ':' .. debug.traceback() end)\n"
    "  return ok, tostring(val), ok2, tostring(val2)\n"
    "end\n"
    "function mjit_coro_worker(n)\n"
    "  local acc = 0\n"
    "  for i = 1, n do\n"
    "    acc = acc + mjit_leaf(i, i + 1)\n"
    "    coroutine.yield(acc)\n"
    "  end\n"
    "  return acc\n"
    "end\n"
    "function mjit_coro_driver()\n"
    "  local co = coroutine.create(mjit_coro_worker)\n"
    "  local last = 0\n"
    "  for i = 1, 10 do\n"
    "    local ok, v = coroutine.resume(co, 10)\n"
    "    assert(ok, tostring(v))\n"
    "    last = v\n"
    "  end\n"
    "  local ok, final = coroutine.resume(co)\n"
    "  assert(ok and final == last)\n"
    "  return final\n"
    "end\n"
    "function mjit_nested_c(do_throw)\n"
    "  return c_reenter_lua(function(t)\n"
    "    if t then return mjit_rec(8, 1) end\n"
    "    return mjit_leaf(4, 5)\n"
    "  end, do_throw)\n"
    "end\n"
    "-- Tier-2 -> Tier-1 bridge (fixed-arg + vararg) with error unwind!\n"
    "function mjit_bridged_fixed(x, boom)\n"
    "  local f = function() return x + 1 end\n"
    "  if boom then error('bridge_fixed_boom') end\n"
    "  return f()\n"
    "end\n"
    "function mjit_bridged_varg(boom, ...)\n"
    "  local a, b = ...\n"
    "  local f = function() return (a or 0) + (b or 0) end\n"
    "  if boom then error('bridge_varg_boom') end\n"
    "  return f()\n"
    "end\n"
    "function mjit_t2_bridge_fixed(n, boom_at)\n"
    "  local s = 0\n"
    "  for i = 1, n do\n"
    "    s = s + mjit_bridged_fixed(i, i == boom_at)\n"
    "  end\n"
    "  return s\n"
    "end\n"
    "function mjit_t2_bridge_varg(n, boom_at)\n"
    "  local s = 0\n"
    "  for i = 1, n do\n"
    "    s = s + mjit_bridged_varg(i == boom_at, i, i + 2)\n"
    "  end\n"
    "  return s\n"
    "end\n"
    "-- Warm all functions past MJIT hotfunc threshold (default 4)\n"
    "for i = 1, 20 do\n"
    "  assert(mjit_leaf(i, i + 1) > 0)\n"
    "  assert(mjit_varg(i, 1, 2, 3) == i + 6)\n"
    "  assert(mjit_rec(5, 0) == 12)\n"
    "  assert(mjit_osr_loop(10) == 100)\n"
    "  mjit_inner_pcall(0)\n"
    "  mjit_nested_c(false)\n"
    "  assert(mjit_bridged_fixed(i, false) == i + 1)\n"
    "  assert(mjit_bridged_varg(false, i, i + 2) == 2 * i + 2)\n"
    "end\n"
    "assert(mjit_t2_bridge_fixed(200, 0) == 20300)\n"
    "assert(mjit_t2_bridge_varg(200, 0) == 40600)\n"
  ) == 0);

  /* 1. Confirm SJ_HAS_MJIT compiled & activated native Tier-1 functions. */
  memset(&snap, 0, sizeof(snap));
  assert(starvejit_get_runtime_snapshot(L, &snap));
  {
    const char *env = getenv("STARVEJIT_MJIT");
    if (!env || env[0] != '0') {
      assert(snap.mjit_enabled == 1);
      assert(snap.mjit_compiled_funcs >= 8);
      assert(snap.mjit_arenas >= 1);
      assert(snap.mjit_mcode_bytes > 0);
    }
  }

  /* 2. Normal return from MJIT hot fixed-arg & vararg functions. */
  lua_getglobal(L, "mjit_leaf");
  lua_pushnumber(L, 10);
  lua_pushnumber(L, 20);
  assert(sentinel_pcall_checked(L, 2, 1, 0, "mjit_normal_fixed") == 0);
  assert(lua_tonumber(L, -1) == 143.0);
  lua_pop(L, 1);

  lua_getglobal(L, "mjit_varg");
  lua_pushnumber(L, 100);
  lua_pushnumber(L, 10);
  lua_pushnumber(L, 20);
  lua_pushnumber(L, 30);
  assert(sentinel_pcall_checked(L, 4, 1, 0, "mjit_normal_varg") == 0);
  assert(lua_tonumber(L, -1) == 160.0);
  lua_pop(L, 1);

  /* 3. OSR loop exit (Tier-1 -> Tier-2 BC_JFORL via lj_vm_mjit_osr_exit). */
  lua_getglobal(L, "mjit_osr_loop");
  lua_pushnumber(L, 500);
  assert(sentinel_pcall_checked(L, 1, 1, 0, "mjit_osr_loop") == 0);
  assert(lua_tonumber(L, -1) == 250000.0);
  lua_pop(L, 1);

  /* 4. Deep recursive MJIT error() & C-func luaL_error() caught by C lua_pcall. */
  lua_getglobal(L, "mjit_rec");
  lua_pushnumber(L, 18);
  lua_pushnumber(L, 1);
  rc = sentinel_pcall_checked(L, 2, 1, 0, "mjit_deep_lua_error");
  assert(rc == LUA_ERRRUN && strstr(lua_tostring(L, -1), "deep_mjit_lua_err") != NULL);
  lua_pop(L, 1);

  lua_getglobal(L, "mjit_rec");
  lua_pushnumber(L, 18);
  lua_pushnumber(L, 2);
  rc = sentinel_pcall_checked(L, 2, 1, 0, "mjit_deep_c_error");
  assert(rc == LUA_ERRRUN && strstr(lua_tostring(L, -1), "deep_mjit_c_err") != NULL);
  lua_pop(L, 1);

  /* 5. Nested Lua pcall + xpcall traceback INSIDE MJIT (lj_vm_unwind_ff_eh). */
  lua_getglobal(L, "mjit_inner_pcall");
  lua_pushnumber(L, 1);
  assert(sentinel_pcall_checked(L, 1, 4, 0, "mjit_inner_pcall_lua") == 0);
  assert(lua_toboolean(L, -4) == 0 && strstr(lua_tostring(L, -3), "deep_mjit_lua_err") != NULL);
  assert(lua_toboolean(L, -2) == 0 && strstr(lua_tostring(L, -1), "XP:") != NULL &&
         strstr(lua_tostring(L, -1), "mjit_rec") != NULL);
  lua_pop(L, 4);

  lua_getglobal(L, "mjit_inner_pcall");
  lua_pushnumber(L, 2);
  assert(sentinel_pcall_checked(L, 1, 4, 0, "mjit_inner_pcall_c") == 0);
  assert(lua_toboolean(L, -4) == 0 && strstr(lua_tostring(L, -3), "deep_mjit_c_err") != NULL);
  assert(lua_toboolean(L, -2) == 0 && strstr(lua_tostring(L, -1), "XP:") != NULL);
  lua_pop(L, 4);

  /* 6. Coroutine yield / resume across MJIT frames. */
  lua_getglobal(L, "mjit_coro_driver");
  assert(sentinel_pcall_checked(L, 0, 1, 0, "mjit_coro_yield_resume") == 0);
  assert(lua_tonumber(L, -1) > 0);
  lua_pop(L, 1);

  /* 7. Nested C -> MJIT -> C -> MJIT normal return AND error unwind. */
  lua_getglobal(L, "mjit_nested_c");
  lua_pushboolean(L, 0);
  assert(sentinel_pcall_checked(L, 1, 1, 0, "mjit_nested_c_ok") == 0);
  assert(lua_tonumber(L, -1) > 0);
  lua_pop(L, 1);

  lua_getglobal(L, "mjit_nested_c");
  lua_pushboolean(L, 1);
  rc = sentinel_pcall_checked(L, 1, 1, 0, "mjit_nested_c_err");
  assert(rc == LUA_ERRRUN && strstr(lua_tostring(L, -1), "deep_mjit_lua_err") != NULL);
  lua_pop(L, 1);

  /* 8. Tier-2 -> Tier-1 bridge (lj_vm_mjit_direct_call & _varg) normal + error unwind! */
  lua_getglobal(L, "mjit_t2_bridge_fixed");
  lua_pushnumber(L, 200);
  lua_pushnumber(L, 0);
  assert(sentinel_pcall_checked(L, 2, 1, 0, "mjit_t2_bridge_fixed_ok") == 0);
  assert(lua_tonumber(L, -1) == 20300.0);
  lua_pop(L, 1);

  lua_getglobal(L, "mjit_t2_bridge_fixed");
  lua_pushnumber(L, 200);
  lua_pushnumber(L, 150);
  rc = sentinel_pcall_checked(L, 2, 1, 0, "mjit_t2_bridge_fixed_err");
  assert(rc == LUA_ERRRUN && strstr(lua_tostring(L, -1), "bridge_fixed_boom") != NULL);
  lua_pop(L, 1);

  lua_getglobal(L, "mjit_t2_bridge_varg");
  lua_pushnumber(L, 200);
  lua_pushnumber(L, 0);
  assert(sentinel_pcall_checked(L, 2, 1, 0, "mjit_t2_bridge_varg_ok") == 0);
  assert(lua_tonumber(L, -1) == 40600.0);
  lua_pop(L, 1);

  lua_getglobal(L, "mjit_t2_bridge_varg");
  lua_pushnumber(L, 200);
  lua_pushnumber(L, 150);
  rc = sentinel_pcall_checked(L, 2, 1, 0, "mjit_t2_bridge_varg_err");
  assert(rc == LUA_ERRRUN && strstr(lua_tostring(L, -1), "bridge_varg_boom") != NULL);
  lua_pop(L, 1);

  lua_close(L);
  printf("  [OK] test_mjit_abi_and_unwind (compiled=%llu, arenas=%llu, sentinels=ALL_INTACT)\n",
         (unsigned long long)snap.mjit_compiled_funcs,
         (unsigned long long)snap.mjit_arenas);
}

/* Tier-2 lj_vm_jit_ccall_c trampoline (fast path, slow fallbacks, post_slow,
** and SEH/DWARF unwind from throwing C functions with full ABI sentinel check). */
static int g_cc_void_hits = 0;
static double g_cc_void_sum = 0.0;
static int g_cc_execs = 0;
static int g_cc_lud_sentinel = 0x51a7e;

static int cc_void0(lua_State *L)
{
  (void)L;
  g_cc_void_hits++;
  return 0;
}

static int cc_void4(lua_State *L)
{
  double a = luaL_checknumber(L, 1);
  int b = lua_toboolean(L, 2);
  size_t slen = 0;
  const char *s = luaL_checklstring(L, 3, &slen);
  double tv;
  (void)s;
  luaL_checktype(L, 4, LUA_TTABLE);
  lua_rawgeti(L, 4, 1);
  tv = lua_tonumber(L, -1);
  lua_pop(L, 1);
  g_cc_void_sum += a + (double)b + (double)slen + tv;
  return 0;
}

static int cc_num1(lua_State *L)
{
  double x = luaL_checknumber(L, 1);
  lua_pushnumber(L, x * 3.0 + 1.0);
  return 1;
}

static int cc_bool_alt(lua_State *L)
{
  int b = lua_toboolean(L, 1);
  assert(lua_isnil(L, 2));
  lua_pushboolean(L, !b);
  return 1;
}

static int cc_ret_str3(lua_State *L)
{
  uint32_t *ud;
  assert(lua_isstring(L, 1));
  assert(lua_istable(L, 2));
  ud = (uint32_t *)lua_touserdata(L, 3);
  assert(ud != NULL && *ud == 0xCAFEBABEu);
  lua_pushvalue(L, 1);
  return 1;
}

static int cc_ret_tab3(lua_State *L)
{
  uint32_t *ud;
  assert(lua_isstring(L, 1));
  assert(lua_istable(L, 2));
  ud = (uint32_t *)lua_touserdata(L, 3);
  assert(ud != NULL && *ud == 0xCAFEBABEu);
  lua_pushvalue(L, 2);
  return 1;
}

static int cc_ret_ud3(lua_State *L)
{
  uint32_t *ud;
  assert(lua_isstring(L, 1));
  assert(lua_istable(L, 2));
  ud = (uint32_t *)lua_touserdata(L, 3);
  assert(ud != NULL && *ud == 0xCAFEBABEu);
  lua_pushvalue(L, 3);
  return 1;
}

static int cc_four_lud(lua_State *L)
{
  void *p = lua_touserdata(L, 1);
  double x = luaL_checknumber(L, 2);
  int b = lua_toboolean(L, 3);
  const char *s = luaL_checkstring(L, 4);
  assert(p == (void *)&g_cc_lud_sentinel);
  assert(x >= 1.0);
  assert(b == 0 || b == 1);
  assert(strcmp(s, "k4") == 0);
  lua_pushlightuserdata(L, p);
  return 1;
}

static int cc_obj_or_nil(lua_State *L)
{
  int i = (int)luaL_checknumber(L, 1);
  assert(lua_istable(L, 2));
  if ((i % 5) == 0) {
    lua_pushnil(L);
  } else {
    lua_pushvalue(L, 2);
  }
  return 1;
}

static int cc_ret0_as_nil(lua_State *L)
{
  (void)luaL_checknumber(L, 1);
  return 0;
}

static int cc_five5(lua_State *L)
{
  double s = luaL_checknumber(L, 1) + luaL_checknumber(L, 2) +
             luaL_checknumber(L, 3) + luaL_checknumber(L, 4) +
             luaL_checknumber(L, 5);
  lua_pushnumber(L, s);
  return 1;
}

static int cc_two_res(lua_State *L)
{
  double x = luaL_checknumber(L, 1);
  lua_pushnumber(L, x + 1.0);
  lua_pushnumber(L, x * 2.0);
  return 2;
}

static int cc_multres(lua_State *L)
{
  double x = luaL_checknumber(L, 1);
  lua_pushnumber(L, x);
  lua_pushnumber(L, x + 1.0);
  lua_pushnumber(L, x + 2.0);
  return 3;
}

static int cc_grow_stack(lua_State *L)
{
  int i = (int)luaL_checknumber(L, 1);
  g_cc_execs++;
  if (i == 220)
    assert(lua_checkstack(L, 4000));
  lua_pushnumber(L, (double)(i * 2));
  return 1;
}

static int cc_reenter_late(lua_State *L)
{
  int i = (int)luaL_checknumber(L, 1);
  g_cc_execs++;
  if (i < 220) {
    lua_pushnumber(L, (double)(i + 5));
    return 1;
  }
  lua_pushvalue(L, 2);
  lua_pushnumber(L, (double)i);
  assert(lua_pcall(L, 1, 1, 0) == 0);
  return 1;
}

static int cc_poly_late(lua_State *L)
{
  int i = (int)luaL_checknumber(L, 1);
  g_cc_execs++;
  if (i == 220) {
    lua_pushliteral(L, "poly220");
  } else if (i == 221) {
    lua_newtable(L);
    lua_pushinteger(L, 221);
    lua_rawseti(L, -2, 1);
  } else if (i == 222) {
    lua_pushboolean(L, 1);
  } else {
    lua_pushnumber(L, (double)(i * 10));
  }
  return 1;
}

static int cc_throw_at(lua_State *L)
{
  int i = (int)luaL_checknumber(L, 1);
  int boom_at = (int)luaL_checknumber(L, 2);
  g_cc_execs++;
  if (i == boom_at)
    return luaL_error(L, "t2_ccall_boom_%d", i);
  lua_pushnumber(L, (double)(i + 3));
  return 1;
}

static int cc_grow_and_throw(lua_State *L)
{
  int i = (int)luaL_checknumber(L, 1);
  int boom_at = (int)luaL_checknumber(L, 2);
  g_cc_execs++;
  if (i == boom_at) {
    assert(lua_checkstack(L, 4000));
    return luaL_error(L, "t2_grow_boom_%d", i);
  }
  lua_pushnumber(L, (double)(i + 7));
  return 1;
}

static int cc_reenter_throw(lua_State *L)
{
  int i = (int)luaL_checknumber(L, 1);
  int boom_at = (int)luaL_checknumber(L, 2);
  g_cc_execs++;
  if (i == boom_at) {
    lua_pushvalue(L, 3);
    lua_pushnumber(L, (double)i);
    lua_call(L, 1, 1);
    return 1;
  }
  lua_pushnumber(L, (double)(i + 11));
  return 1;
}

static void test_t2_jit_ccall_trampoline_and_unwind(void)
{
  lua_State *L = luaL_newstate();
  SJRuntimeSnapshot snap;
  uint32_t *ud;
  int rc;
  assert(L != NULL);
  luaL_openlibs(L);

  lua_pushcfunction(L, cc_void0); lua_setglobal(L, "cc_void0");
  lua_pushcfunction(L, cc_void4); lua_setglobal(L, "cc_void4");
  lua_pushcfunction(L, cc_num1); lua_setglobal(L, "cc_num1");
  lua_pushcfunction(L, cc_bool_alt); lua_setglobal(L, "cc_bool_alt");
  lua_pushcfunction(L, cc_ret_str3); lua_setglobal(L, "cc_ret_str3");
  lua_pushcfunction(L, cc_ret_tab3); lua_setglobal(L, "cc_ret_tab3");
  lua_pushcfunction(L, cc_ret_ud3); lua_setglobal(L, "cc_ret_ud3");
  lua_pushcfunction(L, cc_four_lud); lua_setglobal(L, "cc_four_lud");
  lua_pushcfunction(L, cc_obj_or_nil); lua_setglobal(L, "cc_obj_or_nil");
  lua_pushcfunction(L, cc_ret0_as_nil); lua_setglobal(L, "cc_ret0_as_nil");
  lua_pushcfunction(L, cc_five5); lua_setglobal(L, "cc_five5");
  lua_pushcfunction(L, cc_two_res); lua_setglobal(L, "cc_two_res");
  lua_pushcfunction(L, cc_multres); lua_setglobal(L, "cc_multres");
  lua_pushcfunction(L, cc_grow_stack); lua_setglobal(L, "cc_grow_stack");
  lua_pushcfunction(L, cc_reenter_late); lua_setglobal(L, "cc_reenter_late");
  lua_pushcfunction(L, cc_poly_late); lua_setglobal(L, "cc_poly_late");
  lua_pushcfunction(L, cc_throw_at); lua_setglobal(L, "cc_throw_at");
  lua_pushcfunction(L, cc_grow_and_throw); lua_setglobal(L, "cc_grow_and_throw");
  lua_pushcfunction(L, cc_reenter_throw); lua_setglobal(L, "cc_reenter_throw");

  ud = (uint32_t *)lua_newuserdata(L, sizeof(uint32_t));
  *ud = 0xCAFEBABEu;
  lua_setglobal(L, "g_ud");
  lua_pushlightuserdata(L, &g_cc_lud_sentinel);
  lua_setglobal(L, "g_lud");

  assert(luaL_dostring(L,
    "function run_cc_fast()\n"
    "  local t = { 10 }\n"
    "  local s_acc = 0\n"
    "  local b_true = 0\n"
    "  local nil_hits = 0\n"
    "  for i = 1, 300 do\n"
    "    cc_void0()\n"
    "    cc_void4(i, (i % 2) == 0, 'abc', t)\n"
    "    s_acc = s_acc + cc_num1(i)\n"
    "    if cc_bool_alt((i % 2) == 0, nil) then b_true = b_true + 1 end\n"
    "    assert(cc_ret_str3('hello', t, g_ud) == 'hello')\n"
    "    assert(cc_ret_tab3('hello', t, g_ud) == t)\n"
    "    assert(cc_ret_ud3('hello', t, g_ud) == g_ud)\n"
    "    assert(cc_four_lud(g_lud, i, (i % 2) == 1, 'k4') == g_lud)\n"
    "    local o = cc_obj_or_nil(i, t)\n"
    "    if (i % 5) == 0 then assert(o == nil); nil_hits = nil_hits + 1 else assert(o == t) end\n"
    "    assert(cc_ret0_as_nil(i) == nil)\n"
    "  end\n"
    "  assert(b_true == 150 and nil_hits == 60)\n"
    "  return s_acc\n"
    "end\n"
    "function run_cc_slow()\n"
    "  local s5, s2, sm = 0, 0, 0\n"
    "  for i = 1, 300 do\n"
    "    s5 = s5 + cc_five5(i, 1, 2, 3, 4)\n"
    "    local a, b = cc_two_res(i)\n"
    "    s2 = s2 + a + b\n"
    "    local m = { cc_multres(i) }\n"
    "    assert(#m == 3 and m[1] == i and m[2] == i + 1 and m[3] == i + 2)\n"
    "    sm = sm + m[1] + m[2] + m[3]\n"
    "  end\n"
    "  return s5, s2, sm\n"
    "end\n"
    "function run_cc_grow()\n"
    "  local s = 0\n"
    "  for i = 1, 250 do s = s + cc_grow_stack(i) end\n"
    "  return s\n"
    "end\n"
    "function run_cc_reenter()\n"
    "  local s = 0\n"
    "  local function cb(x) return cc_num1(x) end\n"
    "  for i = 1, 250 do s = s + cc_reenter_late(i, cb) end\n"
    "  return s\n"
    "end\n"
    "function run_cc_poly()\n"
    "  local sum = 0\n"
    "  for i = 1, 250 do\n"
    "    local v = cc_poly_late(i)\n"
    "    if i == 220 then assert(v == 'poly220')\n"
    "    elseif i == 221 then assert(type(v) == 'table' and v[1] == 221)\n"
    "    elseif i == 222 then assert(v == true)\n"
    "    else assert(v == i * 10); sum = sum + v end\n"
    "  end\n"
    "  return sum\n"
    "end\n"
    "function run_cc_throw_loop(n, boom_at)\n"
    "  local s = 0\n"
    "  for i = 1, n do s = s + cc_throw_at(i, boom_at) end\n"
    "  return s\n"
    "end\n"
    "function run_cc_pcall_xpcall()\n"
    "  local ok1, e1 = pcall(run_cc_throw_loop, 250, 210)\n"
    "  local ok2, e2 = xpcall(function() local r = run_cc_throw_loop(250, 215); return r end,\n"
    "    function(e) return 'XPCC:' .. tostring(e) .. ':' .. debug.traceback() end)\n"
    "  return ok1, tostring(e1), ok2, tostring(e2)\n"
    "end\n"
    "function run_cc_grow_throw(n, boom_at)\n"
    "  local s = 0\n"
    "  for i = 1, n do s = s + cc_grow_and_throw(i, boom_at) end\n"
    "  return s\n"
    "end\n"
    "function run_cc_reenter_throw(n, boom_at)\n"
    "  local s = 0\n"
    "  local function cb(x) error('t2_reenter_boom_' .. tostring(x)) end\n"
    "  for i = 1, n do s = s + cc_reenter_throw(i, boom_at, cb) end\n"
    "  return s\n"
    "end\n"
  ) == 0);

  /* 1. Fast path (0..4 args of all types, 0..1 returns, alt_irt exits). */
  g_cc_void_hits = 0;
  g_cc_void_sum = 0.0;
  lua_getglobal(L, "run_cc_fast");
  assert(sentinel_pcall_checked(L, 0, 1, 0, "t2_ccall_fast") == 0);
  /* sum_{i=1..300}(3*i + 1) = 3*45150 + 300 = 135750 */
  assert(lua_tonumber(L, -1) == 135750.0);
  assert(g_cc_void_hits == 300);
  /* sum_{i=1..300}(i + (i%2==0?1:0) + 3 + 10) = 45150 + 150 + 3900 = 49200 */
  assert(g_cc_void_sum == 49200.0);
  lua_pop(L, 1);

  /* 2. Slow fallback paths (nargs > 4, nwant > 1, multres). */
  lua_getglobal(L, "run_cc_slow");
  assert(sentinel_pcall_checked(L, 0, 3, 0, "t2_ccall_slow_fallback") == 0);
  assert(lua_tonumber(L, -3) == 45150.0 + 3000.0);
  assert(lua_tonumber(L, -2) == 3.0 * 45150.0 + 300.0);
  assert(lua_tonumber(L, -1) == 3.0 * 45150.0 + 900.0);
  lua_pop(L, 3);

  /* 3. Stack growth -> post_slow (exact execution count, zero double-exec). */
  g_cc_execs = 0;
  lua_getglobal(L, "run_cc_grow");
  assert(sentinel_pcall_checked(L, 0, 1, 0, "t2_ccall_grow") == 0);
  assert(lua_tonumber(L, -1) == 2.0 * 31375.0);
  assert(g_cc_execs == 250);
  lua_pop(L, 1);

  /* 4. Recursive C re-entry -> post_slow (depth 1 -> nested traced C call). */
  g_cc_execs = 0;
  lua_getglobal(L, "run_cc_reenter");
  assert(sentinel_pcall_checked(L, 0, 1, 0, "t2_ccall_reenter") == 0);
  assert(g_cc_execs == 250);
  lua_pop(L, 1);

  /* 5. Polymorphic return -> post_slow (exact execution count, zero double-exec). */
  g_cc_execs = 0;
  lua_getglobal(L, "run_cc_poly");
  assert(sentinel_pcall_checked(L, 0, 1, 0, "t2_ccall_poly") == 0);
  assert(lua_tonumber(L, -1) == (31375.0 - 220.0 - 221.0 - 222.0) * 10.0);
  assert(g_cc_execs == 250);
  lua_pop(L, 1);

  /* 6. Warm Tier-2 traces for throwing C functions (no throw during warmup!). */
  lua_getglobal(L, "run_cc_throw_loop");
  lua_pushnumber(L, 250); lua_pushnumber(L, 0);
  assert(sentinel_pcall_checked(L, 2, 1, 0, "t2_ccall_throw_warm") == 0);
  assert(lua_tonumber(L, -1) == 31375.0 + 750.0);
  lua_pop(L, 1);

  lua_getglobal(L, "run_cc_grow_throw");
  lua_pushnumber(L, 250); lua_pushnumber(L, 0);
  assert(sentinel_pcall_checked(L, 2, 1, 0, "t2_ccall_grow_throw_warm") == 0);
  lua_pop(L, 1);

  lua_getglobal(L, "run_cc_reenter_throw");
  lua_pushnumber(L, 250); lua_pushnumber(L, 0);
  assert(sentinel_pcall_checked(L, 2, 1, 0, "t2_ccall_reenter_throw_warm") == 0);
  lua_pop(L, 1);

  /* Verify Tier-2 traces genuinely compiled before testing unwind! */
  memset(&snap, 0, sizeof(snap));
  assert(starvejit_get_runtime_snapshot(L, &snap));
  assert(snap.traces_compiled >= 8);

  /* 7a. luaL_error() from inside traced lj_vm_jit_ccall_c caught by outer C lua_pcall! */
  g_cc_execs = 0;
  lua_getglobal(L, "run_cc_throw_loop");
  lua_pushnumber(L, 250); lua_pushnumber(L, 210);
  rc = sentinel_pcall_checked(L, 2, 1, 0, "t2_ccall_throw_outer_pcall");
  assert(rc == LUA_ERRRUN && strstr(lua_tostring(L, -1), "t2_ccall_boom_210") != NULL);
  assert(g_cc_execs == 210);
  lua_pop(L, 1);

  /* 7b. luaL_error() from inside traced lj_vm_jit_ccall_c caught by Lua pcall + xpcall! */
  lua_getglobal(L, "run_cc_pcall_xpcall");
  assert(sentinel_pcall_checked(L, 0, 4, 0, "t2_ccall_throw_lua_pcall_xpcall") == 0);
  assert(lua_toboolean(L, -4) == 0 && strstr(lua_tostring(L, -3), "t2_ccall_boom_210") != NULL);
  assert(lua_toboolean(L, -2) == 0 && strstr(lua_tostring(L, -1), "XPCC:") != NULL &&
         strstr(lua_tostring(L, -1), "t2_ccall_boom_215") != NULL &&
         strstr(lua_tostring(L, -1), "run_cc_throw_loop") != NULL);
  lua_pop(L, 4);

  /* 7c. Stack growth + luaL_error() inside same traced lj_vm_jit_ccall_c call! */
  g_cc_execs = 0;
  lua_getglobal(L, "run_cc_grow_throw");
  lua_pushnumber(L, 250); lua_pushnumber(L, 210);
  rc = sentinel_pcall_checked(L, 2, 1, 0, "t2_ccall_grow_and_throw");
  assert(rc == LUA_ERRRUN && strstr(lua_tostring(L, -1), "t2_grow_boom_210") != NULL);
  assert(g_cc_execs == 210);
  lua_pop(L, 1);

  /* 7d. Late lua_call re-entry throwing inside traced lj_vm_jit_ccall_c! */
  g_cc_execs = 0;
  lua_getglobal(L, "run_cc_reenter_throw");
  lua_pushnumber(L, 250); lua_pushnumber(L, 210);
  rc = sentinel_pcall_checked(L, 2, 1, 0, "t2_ccall_reenter_throw");
  assert(rc == LUA_ERRRUN && strstr(lua_tostring(L, -1), "t2_reenter_boom_210") != NULL);
  assert(g_cc_execs == 210);
  lua_pop(L, 1);

  /* 8. Verify VM & GC health after all Tier-2 C-call unwinds. */
  assert(luaL_dostring(L, "collectgarbage('collect'); return run_cc_fast()") == 0);
  assert(lua_tonumber(L, -1) == 135750.0);
  lua_pop(L, 1);

  lua_close(L);
  printf("  [OK] test_t2_jit_ccall_trampoline_and_unwind (traces=%llu, sentinels=ALL_INTACT)\n",
         (unsigned long long)snap.traces_compiled);
}
#endif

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

    /* VM P2-1: tonumber(s), string coercion, lua_tonumber, and traced IR_STRTO
    ** must all match literal rounding under starvejit_set_msvcr90_strtod(L, 1). */
    assert(luaL_dostring(L,
      "assert(tonumber('3e-324') == 3e-324)\n"
      "assert(tonumber('1.3663645140947707e16') == 1.3663645140947707e16)\n"
      "assert(('1.3663645140947707e16' + 0) == 1.3663645140947707e16)\n"
      "assert(('3e-324' + 0) == 3e-324)\n"
      "local arr = { '3e-324', '1.3663645140947707e16' }\n"
      "for i = 1, 200 do\n"
      "  local a = tonumber(arr[1])\n"
      "  local b = tonumber(arr[2])\n"
      "  assert(a == 3e-324 and b == 1.3663645140947707e16)\n"
      "end\n") == 0);
    lua_pushliteral(L, "1.3663645140947707e16");
    bits.d = lua_tonumber(L, -1);
    assert(bits.u == UINT64_C(0x43484581a57b497d));
    lua_pop(L, 1);

    /* Disable again and confirm standard IEEE-754 is restored. */
    starvejit_set_msvcr90_strtod(L, 0);
    assert(starvejit_get_msvcr90_strtod(L) == 0);
    assert(luaL_loadstring(L, "return 1.3663645140947707e16") == 0);
    assert(lua_pcall(L, 0, 1, 0) == 0);
    bits.d = lua_tonumber(L, -1);
    assert(bits.u == UINT64_C(0x43484581a57b497e));
    lua_pop(L, 1);
  }

  /* 10. Verify starvejit_check_components_no_field (DST P0-3, A-04, A-16). */
  {
    const void *mt_ptrs[64];
    uint8_t mt_states[64];
    const void *class_idx_fn;
    int ents_idx;
    memset(mt_ptrs, 0, sizeof(mt_ptrs));
    memset(mt_states, 0, sizeof(mt_states));
    assert(luaL_dostring(L,
      "local function prop_idx(t, k)\n"
      "  local p = rawget(t, '_')[k]\n"
      "  if p ~= nil then return p[1] end\n"
      "  return getmetatable(t)[k]\n"
      "end\n"
      "local mt_safe = {}\n"
      "mt_safe.__index = mt_safe\n"
      "local mt_unsafe = { OnEntityWake = function() end }\n"
      "mt_unsafe.__index = mt_unsafe\n"
      "local mt_prop_safe = { __index = prop_idx }\n"
      "local mt_prop_unsafe = { __index = prop_idx, OnEntityWake = function() end }\n"
      "local base_wake = { OnEntityWake = function() end }\n"
      "local derived_self = {}\n"
      "derived_self.__index = derived_self\n"
      "setmetatable(derived_self, { __index = base_wake })\n"
      "local derived_prop = { __index = prop_idx }\n"
      "setmetatable(derived_prop, { __index = base_wake })\n"
      "local plain_ctor_cls = {}\n"
      "plain_ctor_cls.__index = plain_ctor_cls\n"
      "setmetatable(plain_ctor_cls, { __call = function() end })\n"
      "local ents = {\n"
      "  [1] = { components = { a = setmetatable({}, mt_safe) } },\n"
      "  [2] = { components = { a = setmetatable({}, mt_unsafe) } },\n"
      "  [3] = { components = { a = setmetatable({ _ = {} }, mt_prop_safe) } },\n"
      "  [4] = { components = { a = setmetatable({ _ = { OnEntityWake = { true } } }, mt_prop_safe) } },\n"
      "  [5] = { components = { a = setmetatable({}, mt_prop_safe) } }, -- A-16 missing _\n"
      "  [6] = { components = { a = setmetatable({ _ = 123 }, mt_prop_safe) } }, -- A-16 non-table _\n"
      "  [7] = { components = { a = setmetatable({ _ = {} }, mt_prop_unsafe) } },\n"
      "  [8] = {}, -- A-04 nil components, no mt -> 1\n"
      "  [9] = setmetatable({}, { __index = { components = {} } }), -- A-04 nil components + mt -> -1\n"
      "  [10] = { components = { a = setmetatable({}, derived_self) } }, -- R2 P1-1 inherited Class(Base)\n"
      "  [11] = { components = { a = setmetatable({ _ = {} }, derived_prop) } }, -- R2 P1-1 inherited prop Class(Base)\n"
      "  [12] = { components = { a = setmetatable({}, plain_ctor_cls) } }, -- Class(ctor) w/ __call only -> 1\n"
      "}\n"
      "return ents, prop_idx\n") == 0);
    class_idx_fn = lua_topointer(L, -1);
    assert(class_idx_fn != NULL);
    ents_idx = lua_gettop(L) - 1;

    /* Run twice each to test BOTH uncached classification AND cached mt_states[] hits! */
    assert(starvejit_check_components_no_field(L, ents_idx, 1, "OnEntityWake", 12, class_idx_fn, mt_ptrs, mt_states, 63) == 1);
    assert(starvejit_check_components_no_field(L, ents_idx, 1, "OnEntityWake", 12, class_idx_fn, mt_ptrs, mt_states, 63) == 1);
    assert(starvejit_check_components_no_field(L, ents_idx, 2, "OnEntityWake", 12, class_idx_fn, mt_ptrs, mt_states, 63) == 0);
    assert(starvejit_check_components_no_field(L, ents_idx, 2, "OnEntityWake", 12, class_idx_fn, mt_ptrs, mt_states, 63) == 0);
    assert(starvejit_check_components_no_field(L, ents_idx, 3, "OnEntityWake", 12, class_idx_fn, mt_ptrs, mt_states, 63) == 1);
    assert(starvejit_check_components_no_field(L, ents_idx, 3, "OnEntityWake", 12, class_idx_fn, mt_ptrs, mt_states, 63) == 1);
    assert(starvejit_check_components_no_field(L, ents_idx, 4, "OnEntityWake", 12, class_idx_fn, mt_ptrs, mt_states, 63) == 0);
    assert(starvejit_check_components_no_field(L, ents_idx, 5, "OnEntityWake", 12, class_idx_fn, mt_ptrs, mt_states, 63) == -1);
    assert(starvejit_check_components_no_field(L, ents_idx, 6, "OnEntityWake", 12, class_idx_fn, mt_ptrs, mt_states, 63) == -1);
    assert(starvejit_check_components_no_field(L, ents_idx, 7, "OnEntityWake", 12, class_idx_fn, mt_ptrs, mt_states, 63) == 0);
    assert(starvejit_check_components_no_field(L, ents_idx, 7, "OnEntityWake", 12, class_idx_fn, mt_ptrs, mt_states, 63) == 0);
    assert(starvejit_check_components_no_field(L, ents_idx, 8, "OnEntityWake", 12, class_idx_fn, mt_ptrs, mt_states, 63) == 1);
    assert(starvejit_check_components_no_field(L, ents_idx, 9, "OnEntityWake", 12, class_idx_fn, mt_ptrs, mt_states, 63) == -1);
    assert(starvejit_check_components_no_field(L, ents_idx, 10, "OnEntityWake", 12, class_idx_fn, mt_ptrs, mt_states, 63) == 0);
    assert(starvejit_check_components_no_field(L, ents_idx, 10, "OnEntityWake", 12, class_idx_fn, mt_ptrs, mt_states, 63) == 0);
    assert(starvejit_check_components_no_field(L, ents_idx, 11, "OnEntityWake", 12, class_idx_fn, mt_ptrs, mt_states, 63) == 0);
    assert(starvejit_check_components_no_field(L, ents_idx, 11, "OnEntityWake", 12, class_idx_fn, mt_ptrs, mt_states, 63) == 0);
    assert(starvejit_check_components_no_field(L, ents_idx, 12, "OnEntityWake", 12, class_idx_fn, mt_ptrs, mt_states, 63) == 1);
    assert(starvejit_check_components_no_field(L, ents_idx, 12, "OnEntityWake", 12, class_idx_fn, mt_ptrs, mt_states, 63) == 1);
    /* Verify canonical mt_states values match SJ_COMP_MT_SAFE=1, UNSAFE=2, PROP=3. */
    {
      int saw_safe = 0, saw_unsafe = 0, saw_prop = 0, k;
      for (k = 0; k < 64; k++) {
        if (mt_states[k] == SJ_COMP_MT_SAFE) saw_safe = 1;
        else if (mt_states[k] == SJ_COMP_MT_UNSAFE) saw_unsafe = 1;
        else if (mt_states[k] == SJ_COMP_MT_PROP) saw_prop = 1;
        else assert(mt_states[k] == 0u);
      }
      assert(saw_safe && saw_unsafe && saw_prop);
    }
    lua_pop(L, 2);
  }

  lua_close(L);
#if defined(__x86_64__) && (defined(_WIN32) || defined(__linux__))
  test_mjit_abi_and_unwind();
  test_t2_jit_ccall_trampoline_and_unwind();
#endif
  printf("C_API_EMBED_OK\n");
  return 0;
}
