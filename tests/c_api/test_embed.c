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
#if defined(__x86_64__) && (defined(_WIN32) || defined(__linux__))
  test_mjit_abi_and_unwind();
#endif
  printf("C_API_EMBED_OK\n");
  return 0;
}
