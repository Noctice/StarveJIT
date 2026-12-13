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
  uint32_t pad0;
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
  uint32_t pad1;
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

static inline void sj_telemetry_add_range(SJSharedTelemetry *t,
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

#endif /* SJ_TELEMETRY_H */
