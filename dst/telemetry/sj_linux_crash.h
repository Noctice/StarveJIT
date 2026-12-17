/* Signal context recorder shared with the disposable Linux crash fixture.
 * Only the independent reporter resolves images and builds reports. */
#ifndef SJ_LINUX_CRASH_H
#define SJ_LINUX_CRASH_H
#include "sj_telemetry.h"
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdlib.h>
#include <ucontext.h>
#include <unistd.h>

static SJSharedTelemetry *g_sj_telem;
static struct sigaction g_sj_prev_sa[32];
static volatile sig_atomic_t g_sj_crash_installed;
static volatile sig_atomic_t g_sj_in_crash_handler;

/* libunwind's local signal-frame APIs are signal-safe. Resolve before
 * installing handlers. Without libunwind, keep the fault PC and a bounded
 * frame-pointer walk. A pipe safely rejects unmapped stack addresses. */
#if defined(__x86_64__)
#define SJ_HAVE_LOCAL_UNWIND 1
#if !defined(SJ_UNWIND_NO_HEADERS) && __has_include(<libunwind.h>)
#define UNW_LOCAL_ONLY
#include <libunwind.h>
#else
/* libunwind.so.8 local x86-64 ABI (libunwind-x86_64.h, libunwind-common.h).
 * The cursor is opaque. Do not apply these constants to other architectures. */
typedef uint64_t unw_word_t;
typedef int unw_regnum_t;
typedef ucontext_t unw_context_t;
typedef struct { unw_word_t opaque[127]; } unw_cursor_t;
enum { UNW_INIT_SIGNAL_FRAME = 1, UNW_REG_IP = 16 };
#endif
static int (*sj_unwind_init)(unw_cursor_t *, unw_context_t *, int);
static int (*sj_unwind_step)(unw_cursor_t *);
static int (*sj_unwind_reg)(unw_cursor_t *, unw_regnum_t, unw_word_t *);
#endif

static int sj_trace_pipe[2] = {-1,-1};

static void sj_record_backtrace(SJSharedTelemetry *page, void *ctx)
{
  uint32_t n = 0;
  if (page->crash_rip) page->crash_bt[n++] = page->crash_rip;
#ifdef SJ_HAVE_LOCAL_UNWIND
  if (ctx && sj_unwind_init && sj_unwind_step && sj_unwind_reg) {
    unw_cursor_t cursor;
    if (sj_unwind_init(&cursor, (unw_context_t *)ctx, UNW_INIT_SIGNAL_FRAME) == 0) {
      while (n < SJ_TELEMETRY_MAX_BT && sj_unwind_step(&cursor) > 0) {
        unw_word_t ip = 0;
        if (sj_unwind_reg(&cursor, UNW_REG_IP, &ip) < 0 || !ip) break;
        page->crash_bt[n++] = (uint64_t)ip;
      }
    }
  }
#else
  (void)ctx;
#endif
  if (n <= 1 && sj_trace_pipe[0] >= 0) {
    uintptr_t fp = page->crash_rbp, sp = page->crash_rsp;
    while (n < SJ_TELEMETRY_MAX_BT && fp >= sp && fp-sp < (8u<<20) && !(fp&7)) {
      uintptr_t pair[2];
      if (write(sj_trace_pipe[1], (const void *)fp, sizeof(pair)) != sizeof(pair) ||
          read(sj_trace_pipe[0], pair, sizeof(pair)) != sizeof(pair) || !pair[1]) break;
      page->crash_bt[n++] = pair[1];
      if (pair[0] <= fp) break;
      fp = pair[0];
    }
  }
  page->crash_bt_len = n;
}

static void sj_telemetry_signal_handler(int sig, siginfo_t *si, void *ctx)
{
  int saved = errno;
  if (g_sj_telem && !__atomic_exchange_n(&g_sj_in_crash_handler, 1, __ATOMIC_RELAXED)) {
    SJSharedTelemetry *t = g_sj_telem;
    t->crash_signal = (uint32_t)sig;
    t->crash_si_code = si ? si->si_code : 0;
    t->crash_fault_addr = si && si->si_code > 0 ? (uintptr_t)si->si_addr : 0;
#if defined(__x86_64__)
    if (ctx) {
      ucontext_t *uc = (ucontext_t *)ctx;
      t->crash_rip = uc->uc_mcontext.gregs[REG_RIP];
      t->crash_rsp = uc->uc_mcontext.gregs[REG_RSP];
      t->crash_rbp = uc->uc_mcontext.gregs[REG_RBP];
    }
#endif
    sj_record_backtrace(t, ctx);
    __atomic_store_n(&t->crash_recorded, 1, __ATOMIC_RELEASE);
  }
  errno = saved;
  if (sig > 0 && sig < 32) {
    const struct sigaction *old = &g_sj_prev_sa[sig];
    if (old->sa_handler == SIG_IGN) return;
    if (old->sa_handler != SIG_DFL) {
      if (old->sa_flags & SA_SIGINFO) old->sa_sigaction(sig, si, ctx);
      else old->sa_handler(sig);
      return;
    }
  }
  /* SA_RESETHAND has already restored SIG_DFL. */
  raise(sig);
}

#if defined(__GLIBC__)
static void sj_record_exit_status(int code, void *opaque)
{
  SJSharedTelemetry *t = (SJSharedTelemetry *)opaque;
  t->exit_status = (uint32_t)code;
  __atomic_store_n(&t->exit_recorded, 1, __ATOMIC_RELEASE);
}
#endif

static void sj_telemetry_install_signals_linux(void)
{
  static const int sigs[] = {SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT};
  if (!g_sj_telem || g_sj_crash_installed) return;
  g_sj_crash_installed = 1;
#ifdef SJ_HAVE_LOCAL_UNWIND
  void *lib = dlopen("libunwind.so.8", RTLD_NOW | RTLD_LOCAL);
  if (lib) {
    *(void **)(&sj_unwind_init) = dlsym(lib, "_ULx86_64_init_local2");
    *(void **)(&sj_unwind_step) = dlsym(lib, "_ULx86_64_step");
    *(void **)(&sj_unwind_reg) = dlsym(lib, "_ULx86_64_get_reg");
  }
#endif
  if (pipe2(sj_trace_pipe, O_NONBLOCK | O_CLOEXEC) != 0)
    sj_trace_pipe[0] = sj_trace_pipe[1] = -1;
#if defined(__GLIBC__)
  on_exit(sj_record_exit_status, g_sj_telem);
#endif
  for (size_t i=0;i<sizeof(sigs)/sizeof(sigs[0]);++i) {
    int sig = sigs[i];
    struct sigaction action;
    if (sigaction(sig, NULL, &g_sj_prev_sa[sig]) != 0 ||
        g_sj_prev_sa[sig].sa_handler == SIG_IGN) continue;
    action = g_sj_prev_sa[sig];
    action.sa_sigaction = sj_telemetry_signal_handler;
    action.sa_flags = SA_SIGINFO | SA_RESETHAND | (action.sa_flags & (SA_ONSTACK|SA_RESTART));
    sigaction(sig, &action, NULL);
  }
}
#endif
