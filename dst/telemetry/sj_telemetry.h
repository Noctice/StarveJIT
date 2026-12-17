/*
** StarveJIT Cross-Platform Shared Runtime Telemetry Block (Win64 + Linux)
**
** Memory-mapped fixed-size 4 KB POD page written by the DST injector
** (cold-path only: init, slab/arena alloc, periodic GC tick, panic, crash)
** and read out-of-process by StarveJITReporter / starvejit-reporter.
*/
#ifndef SJ_TELEMETRY_H
#define SJ_TELEMETRY_H

#include <stdint.h>
#include <stddef.h>
#include <string.h>
#if defined(_MSC_VER)
#include <intrin.h>
#endif
#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <sched.h>
#endif

#define SJ_TELEMETRY_MAGIC      0x544A5353u  /* "SSJT" */
#define SJ_TELEMETRY_VERSION    3u
#define SJ_TELEMETRY_MAX_RANGES 64u
#define SJ_TELEMETRY_MAX_BT     32u
#define SJ_TELEMETRY_NUM_REGS   14u
#define SJ_TELEMETRY_MAX_MCODE  32u

/* Code range kind values (match luajit.h SJCodeRange.kind) */
#define SJ_RANGE_TRACE_MCODE    1u
#define SJ_RANGE_MJIT_ARENA     2u
#define SJ_RANGE_ESTUB          3u
#define SJ_RANGE_TRAMPOLINE     4u

typedef struct SJTelemetryRange {
  uint64_t base;
  uint64_t size;
  uint32_t kind;
  uint32_t pad;
} SJTelemetryRange;

typedef struct SJSharedTelemetry {
  uint32_t magic;
  uint32_t version;
  uint32_t pid;
  uint32_t is_client;
  uint32_t jit_requested;
  uint32_t own_alloc;
  uint32_t auto_gc;
  uint32_t mjit_enabled;

  uint64_t exe_base;
  uint64_t self_base;
  uint64_t tick_count;
  uint64_t lua_states_created;

  /* VM snapshot (refreshed periodically + on panic/crash) */
  uint64_t gc_total_bytes;
  uint64_t mcode_total_bytes;
  uint64_t mcode_free_bytes;
  uint64_t traces_compiled;
  uint64_t traces_aborted;
  uint64_t traces_flushed;
  uint32_t live_traces;
  uint32_t jit_flags;
  uint32_t mjit_active;
  uint32_t last_trace_no;
  uint32_t last_abort_code;
  volatile uint32_t writer_busy; /* Cold-path in-process writer serialization flag */
  uint64_t mjit_compiled_funcs;
  uint64_t mjit_failed_funcs;
  uint64_t mjit_mcode_bytes;
  uint64_t mjit_arenas;

  char engine_version[32];
  char dst_build[32];
  char active_patches[256];
  char last_trace_loc[128];
  char starvejit_log_path[512];
  char panic_msg[256];

  /* Executable JIT / trampoline code ranges */
  volatile uint32_t num_ranges;
  volatile uint32_t seq;      /* Seqlock: odd during write, even when consistent */
  SJTelemetryRange ranges[SJ_TELEMETRY_MAX_RANGES];

  /* Native crash record (populated by signal handler / crash filter) */
  volatile uint32_t crash_recorded;
  uint32_t crash_signal;      /* POSIX signal number or Windows NTSTATUS */
  int32_t  crash_si_code;
  uint32_t crash_bt_len;
  uint64_t crash_fault_addr;
  uint64_t crash_rip;
  uint64_t crash_rsp;
  uint64_t crash_rbp;
  uint64_t crash_bt[SJ_TELEMETRY_MAX_BT];
  /* Normal Linux exit status for a detached observer (not a waitpid parent). */
  uint32_t exit_status;
  volatile uint32_t exit_recorded;

  /* Extended crash context (cold-path fault handler only) */
  uint32_t crash_has_regs;
  uint32_t crash_mcode_len;
  int32_t  crash_mcode_off;   /* byte offset of crash_mcode[0] relative to crash_rip */
  uint32_t crash_trace_no;    /* faulting GCtrace number if RIP in JIT mcode */
  uint32_t crash_tid;         /* faulting Win32 thread ID (for out-of-proc minidump) */
  uint32_t pad2;
  uint64_t crash_ep;          /* target EXCEPTION_POINTERS* for ClientPointers=TRUE */
  uint64_t crash_regs[SJ_TELEMETRY_NUM_REGS]; /* rax,rbx,rcx,rdx,rsi,rdi,r8..r15 */
  uint8_t  crash_mcode[SJ_TELEMETRY_MAX_MCODE];
  char     crash_trace_loc[128];
} SJSharedTelemetry;
typedef char SJTelemetryFitsInPage[sizeof(SJSharedTelemetry) <= 4096 ? 1 : -1];
typedef char SJTelemetryTickCountAligned[(offsetof(SJSharedTelemetry, tick_count) % 8u) == 0u ? 1 : -1];

static inline uint32_t sj_telemetry_range_kind(const SJSharedTelemetry *t, uint64_t addr)
{
  uint32_t i, n;
  if (!t || !addr) return 0;
  n = t->num_ranges;
  if (n > SJ_TELEMETRY_MAX_RANGES) n = SJ_TELEMETRY_MAX_RANGES;
  for (i = 0; i < n; i++) {
    if (t->ranges[i].base && t->ranges[i].size &&
        addr >= t->ranges[i].base && addr - t->ranges[i].base < t->ranges[i].size)
      return t->ranges[i].kind;
  }
  return 0;
}

static inline void sj_telemetry_copy_str(char *dst, size_t dst_sz, const char *src)
{
  size_t n;
  if (!dst || dst_sz == 0) return;
  if (!src) {
    dst[0] = '\0';
    return;
  }
  n = strlen(src);
  if (n >= dst_sz) n = dst_sz - 1;
  memcpy(dst, src, n);
  dst[n] = '\0';
}

#if defined(_MSC_VER)
static inline void sj_telem_fence_acquire(void) { _ReadWriteBarrier(); }
static inline void sj_telem_fence_release(void) { _ReadWriteBarrier(); }
static inline void sj_telem_cpu_pause(void) { _mm_pause(); }
static inline uint32_t sj_telem_load_acquire_u32(const volatile uint32_t *p)
{
  uint32_t v = *p;
  _ReadWriteBarrier();
  return v;
}
static inline void sj_telem_store_release_u32(volatile uint32_t *p, uint32_t v)
{
  _ReadWriteBarrier();
  *p = v;
}
static inline uint32_t sj_telem_xchg_u32(volatile uint32_t *p, uint32_t v)
{
  return (uint32_t)_InterlockedExchange((volatile long *)p, (long)v);
}
static inline uint64_t sj_telem_add_fetch_u64(volatile uint64_t *p, uint64_t delta)
{
  return (uint64_t)_InterlockedExchangeAdd64((volatile __int64 *)p, (__int64)delta) + delta;
}
#else
static inline void sj_telem_fence_acquire(void) { __atomic_thread_fence(__ATOMIC_ACQUIRE); }
static inline void sj_telem_fence_release(void) { __atomic_thread_fence(__ATOMIC_RELEASE); }
static inline void sj_telem_cpu_pause(void)
{
#if defined(__x86_64__) || defined(__i386__)
  __builtin_ia32_pause();
#endif
}
static inline uint32_t sj_telem_load_acquire_u32(const volatile uint32_t *p)
{
  return __atomic_load_n(p, __ATOMIC_ACQUIRE);
}
static inline void sj_telem_store_release_u32(volatile uint32_t *p, uint32_t v)
{
  __atomic_store_n(p, v, __ATOMIC_RELEASE);
}
static inline uint32_t sj_telem_xchg_u32(volatile uint32_t *p, uint32_t v)
{
  return __atomic_exchange_n(p, v, __ATOMIC_ACQ_REL);
}
static inline uint64_t sj_telem_add_fetch_u64(volatile uint64_t *p, uint64_t delta)
{
  return __atomic_add_fetch(p, delta, __ATOMIC_RELAXED);
}
#endif

/* Cold-path seqlock writer begin/end: serializes concurrent Lua states
** (e.g. L_main + WorldGen L_wg) and brackets mutations with an odd/even seq
** so the out-of-process reporter reads consistent snapshots. Bounded spin
** guarantees a wedged/crashed peer can never deadlock another thread. */
static inline int sj_telemetry_write_begin(SJSharedTelemetry *t, uint32_t *seq_out)
{
  int spins;
  if (!t) return 0;
  for (spins = 0; spins < 1024; spins++) {
    if (sj_telem_xchg_u32(&t->writer_busy, 1u) == 0u) {
      uint32_t s = (sj_telem_load_acquire_u32(&t->seq) + 1u) | 1u;
      sj_telem_store_release_u32(&t->seq, s);
      sj_telem_fence_release();
      if (seq_out) *seq_out = s;
      return 1;
    }
    sj_telem_cpu_pause();
  }
  return 0;
}

static inline void sj_telemetry_write_end(SJSharedTelemetry *t, uint32_t seq_odd)
{
  if (!t) return;
  sj_telem_fence_release();
  sj_telem_store_release_u32(&t->seq, seq_odd + 1u);
  sj_telem_store_release_u32(&t->writer_busy, 0u);
}

static inline void sj_telemetry_add_range_unlocked(SJSharedTelemetry *t,
                                                   uint64_t base, uint64_t size,
                                                   uint32_t kind)
{
  uint32_t i, n;
  if (!t || !base) return;
  n = t->num_ranges;
  if (n > SJ_TELEMETRY_MAX_RANGES) n = SJ_TELEMETRY_MAX_RANGES;
  for (i = 0; i < n; i++) {
    if (t->ranges[i].base != base) continue;
    if (!size) {
      if (t->ranges[i].kind == kind) {
        t->ranges[i] = t->ranges[n - 1];
        t->num_ranges = n - 1;
      }
    } else if (t->ranges[i].size != size || t->ranges[i].kind != kind) {
      t->ranges[i].size = size;
      t->ranges[i].kind = kind;
    }
    return;
  }
  if (size && n < SJ_TELEMETRY_MAX_RANGES) {
    t->ranges[n].base = base;
    t->ranges[n].size = size;
    t->ranges[n].kind = kind;
    t->ranges[n].pad = 0;
    t->num_ranges = n + 1;
  }
}

static inline void sj_telem_yield(void)
{
#if defined(_WIN32)
  SwitchToThread();
#else
  sched_yield();
#endif
}

static inline void sj_telemetry_add_range(SJSharedTelemetry *t,
                                          uint64_t base, uint64_t size,
                                          uint32_t kind)
{
  uint32_t seq;
  if (!t || !base) return;
  if (!sj_telemetry_write_begin(t, &seq)) {
    int tries;
    if (size != 0) return;
    /* Cold removal path (lua_close / mcode-free): yield-retry briefly so
    ** transient contention does not silently drop a range removal. */
    for (tries = 0; tries < 8; tries++) {
      sj_telem_yield();
      if (sj_telemetry_write_begin(t, &seq)) break;
    }
    if (tries == 8) return;
  }
  sj_telemetry_add_range_unlocked(t, base, size, kind);
  sj_telemetry_write_end(t, seq);
}

#endif /* SJ_TELEMETRY_H */
