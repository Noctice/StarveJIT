/*
** StarveJIT Real-DST Transparent C-Level Oracle Trace & Forensics Core
**
** Shared lightweight, thread-safe, buffered JSONL trace, chunk dumper,
** callstack/locals forensics, and crash-safe flight-recorder ring buffer
** compiled identically into:
**   - Vanilla Passthrough Oracle: dst/sj_dst_oracle_linux.c, dst/sj_dst_oracle_win64.c
**   - StarveJIT Trace Mode:       dst/sj_dst_inject.c, dst/sj_dst_inject_win64.c
**                                 (ONLY when -DSTARVEJIT_ORACLE_TRACE is defined)
**
** Zero external dependencies (zero libwinpthread on Win64; Win32 SRWLOCK + TLS
** + VEH on Windows, POSIX pthread_mutex_t + __thread + sigaction on Linux).
**
** Environment variables:
**   STARVEJIT_ORACLE_LOG=<path>          JSONL trace output path (disabled if unset)
**   STARVEJIT_ORACLE_EVENTS=<csv>        Default "load,pcall,err"; supports:
**                                        load, pcall, err, call, dump, field,
**                                        compat, tick, overlay, all, hook
**   STARVEJIT_ORACLE_DUMP_CHUNKS=<dir>   Save LOADBUF/lua_load/DUMP payloads as
**                                        <seq>_<fnv1a64>.lua / .luac / _dump.luac
**   STARVEJIT_ORACLE_FILTER=<substr>     Optional substring filter on chunk/file/err/key
**   STARVEJIT_ORACLE_SNAP_ON_ERR=1       Capture top-frame locals & upvalues on error
**   STARVEJIT_ORACLE_NO_BT=1             Disable automatic Lua callstack on error
**   STARVEJIT_ORACLE_RING=<N>            Flight-recorder ring buffer (last N events;
**                                        auto-flushes on ERROR, crash, or exit)
**   STARVEJIT_ORACLE_TICK_EVERY=<N>      Top-level pcall cadence for TICK checkpoints (64)
**   STARVEJIT_ORACLE_HOOK=1              Opt-in lua_sethook tracing (OFF by default!)
**   STARVEJIT_ORACLE_HOOK_MASK=<crl>     Hook mask for STARVEJIT_ORACLE_HOOK (default "cr")
**   STARVEJIT_ORACLE_HOOK_FILTER=<sub >  Source substring filter for HOOK events
**   STARVEJIT_ORACLE_OVERLAY=0           Disable StarveJIT diagnostic overlay channel
**   STARVEJIT_ORACLE_OVERLAY_EXITS=1     Include JIT TEXIT events in overlay channel
**   STARVEJIT_ORACLE_FLUSH=1             Immediate fflush on every event
**   STARVEJIT_ORACLE_DISABLE=1           Disable oracle tracing completely
*/

#ifndef STARVEJIT_DST_ORACLE_TRACE_H
#define STARVEJIT_DST_ORACLE_TRACE_H

#include <ctype.h>
#include <errno.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <direct.h>
#include <io.h>
#else
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
#endif

#if defined(__GNUC__) || defined(__clang__)
#define SJ_ORACLE_UNUSED __attribute__((unused))
#else
#define SJ_ORACLE_UNUSED
#endif

/* Event category bitmask */
#define SJ_ORACLE_EV_LOAD     (1u << 0)
#define SJ_ORACLE_EV_PCALL    (1u << 1)
#define SJ_ORACLE_EV_ERR      (1u << 2)
#define SJ_ORACLE_EV_CALL     (1u << 3)
#define SJ_ORACLE_EV_DUMP     (1u << 4)
#define SJ_ORACLE_EV_FIELD    (1u << 5)
#define SJ_ORACLE_EV_COMPAT   (1u << 6)
#define SJ_ORACLE_EV_TICK     (1u << 7)
#define SJ_ORACLE_EV_OVERLAY  (1u << 8)
#define SJ_ORACLE_EV_HOOK     (1u << 9)

#define SJ_ORACLE_EV_DEFAULT  (SJ_ORACLE_EV_LOAD | SJ_ORACLE_EV_PCALL | SJ_ORACLE_EV_ERR)
/* Note: 'all' deliberately excludes HOOK so debug.gethook() stays nil unless opted in. */
#define SJ_ORACLE_EV_ALL      (SJ_ORACLE_EV_LOAD | SJ_ORACLE_EV_PCALL | SJ_ORACLE_EV_ERR | \
                               SJ_ORACLE_EV_CALL | SJ_ORACLE_EV_DUMP  | SJ_ORACLE_EV_FIELD | \
                               SJ_ORACLE_EV_COMPAT | SJ_ORACLE_EV_TICK | SJ_ORACLE_EV_OVERLAY)

/* Lua 5.1 / LuaJIT ABI-identical constants */
#define SJ_ORACLE_TNONE          (-1)
#define SJ_ORACLE_TNIL           0
#define SJ_ORACLE_TBOOLEAN       1
#define SJ_ORACLE_TLIGHTUSERDATA 2
#define SJ_ORACLE_TNUMBER        3
#define SJ_ORACLE_TSTRING        4
#define SJ_ORACLE_TTABLE         5
#define SJ_ORACLE_TFUNCTION      6
#define SJ_ORACLE_TUSERDATA      7
#define SJ_ORACLE_TTHREAD        8

#define SJ_ORACLE_HOOKCALL       0
#define SJ_ORACLE_HOOKRET        1
#define SJ_ORACLE_HOOKLINE       2
#define SJ_ORACLE_HOOKCOUNT      3
#define SJ_ORACLE_HOOKTAILRET    4

#define SJ_ORACLE_MASKCALL       (1 << SJ_ORACLE_HOOKCALL)
#define SJ_ORACLE_MASKRET        (1 << SJ_ORACLE_HOOKRET)
#define SJ_ORACLE_MASKLINE       (1 << SJ_ORACLE_HOOKLINE)

#define SJ_ORACLE_IDSIZE         60
#define SJ_ORACLE_BUF_SIZE       65536u
#define SJ_ORACLE_FLUSH_THRESH   16384u
#define SJ_ORACLE_MAX_NAME_LOG   256u
#define SJ_ORACLE_MAX_ERR_LOG    2048u
#define SJ_ORACLE_MAX_KEY_LOG    256u
#define SJ_ORACLE_MAX_BT_FRAMES  16
#define SJ_ORACLE_MAX_SNAP_VARS  16
#define SJ_ORACLE_MAX_TEE_BYTES  (64u * 1024u * 1024u)
#define SJ_ORACLE_RING_SLOT_MAX  2040u
#define SJ_ORACLE_RING_MIN       64u
#define SJ_ORACLE_RING_MAX       131072u

/* Exact PUC-Rio Lua 5.1.4 & StarveJIT struct lua_Debug ABI */
typedef struct SjOracleDebug {
  int event;
  const char *name;
  const char *namewhat;
  const char *what;
  const char *source;
  int currentline;
  int nups;
  int linedefined;
  int lastlinedefined;
  char short_src[SJ_ORACLE_IDSIZE];
  int i_ci;
} SjOracleDebug;

/* Portable unhooked Lua C API function table for zero-recursion forensics */
typedef struct SjOracleLuaApi {
  int         (*gettop)(void *L);
  void        (*settop)(void *L, int idx);
  int         (*type)(void *L, int idx);
  const char *(*tolstring)(void *L, int idx, size_t *len);
  double      (*tonumber)(void *L, int idx);
  int         (*toboolean)(void *L, int idx);
  int         (*getstack)(void *L, int level, SjOracleDebug *ar);
  int         (*getinfo)(void *L, const char *what, SjOracleDebug *ar);
  const char *(*getlocal)(void *L, const SjOracleDebug *ar, int n);
  const char *(*getupvalue)(void *L, int funcindex, int n);
} SjOracleLuaApi;

/* Fixed-size async-signal-safe ring buffer slot */
typedef struct SjOracleRingSlot {
  uint32_t len;
  char data[SJ_ORACLE_RING_SLOT_MAX];
} SjOracleRingSlot;

typedef struct SjOracleState {
  int initialized;
  int active;
  int has_log;
  int has_dump;
  int hook_enabled;
  int hook_mask;
  int bt_enabled;
  int snap_on_err;
  int overlay_enabled;
  int overlay_exits;
  int flush_each;
  unsigned int mask;
  uint64_t seq;
  uint64_t tick_every;
  uint64_t tick_seq;
  uint64_t stat_pcalls;
  uint64_t stat_calls;
  uint64_t stat_loads;
  uint64_t stat_errs;
  uint64_t rolling_hash;
  FILE *fp;
#ifdef _WIN32
  HANDLE raw_handle;
  PVOID veh_handle;
#else
  int raw_fd;
  int crash_handlers_installed;
  struct sigaction prev_sigsegv;
  struct sigaction prev_sigabrt;
  struct sigaction prev_sigill;
  struct sigaction prev_sigbus;
  struct sigaction prev_sigfpe;
#endif
  /* Flight-recorder ring buffer (active when ring_cap > 0) */
  SjOracleRingSlot *ring_slots;
  uint32_t ring_cap;
  volatile uint64_t ring_write_idx;
  uint64_t ring_flushed_until;
  volatile int crash_flushed;

  char log_path[1024];
  char dump_dir[1024];
  char filter[256];
  char hook_filter[256];
  size_t buf_used;
  char buf[SJ_ORACLE_BUF_SIZE];
#ifdef _WIN32
  SRWLOCK lock;
#else
  pthread_mutex_t lock;
#endif
} SjOracleState;

static SjOracleState g_sj_oracle = {
  .bt_enabled = 1,
  .tick_every = 64ULL,
  .rolling_hash = 14695981039346656037ULL,
#ifdef _WIN32
  .raw_handle = INVALID_HANDLE_VALUE,
  .lock = SRWLOCK_INIT
#else
  .raw_fd = -1,
  .lock = PTHREAD_MUTEX_INITIALIZER
#endif
};

static inline void sj_oracle_lock(void)
{
#ifdef _WIN32
  AcquireSRWLockExclusive(&g_sj_oracle.lock);
#else
  pthread_mutex_lock(&g_sj_oracle.lock);
#endif
}

static inline void sj_oracle_unlock(void)
{
#ifdef _WIN32
  ReleaseSRWLockExclusive(&g_sj_oracle.lock);
#else
  pthread_mutex_unlock(&g_sj_oracle.lock);
#endif
}

/* --- Per-thread nesting & re-entrancy state (zero libwinpthread!) -------- */
/* Packed 64-bit layout on Win64 TLS:
 *   bits  0..15: pcall_depth (16b)
 *   bits 16..23: in_loadbuf  (8b)
 *   bits 24..31: in_loadfile (8b)
 *   bits 32..39: in_trace    (8b)
 *   bits 40..55: call_depth  (16b)
 */
#ifdef _WIN32
static DWORD g_sj_oracle_tls_idx = TLS_OUT_OF_INDEXES;

static inline DWORD sj_oracle_tls_slot(void)
{
  DWORD slot = g_sj_oracle_tls_idx;
  if (slot == TLS_OUT_OF_INDEXES) {
    DWORD alloc = TlsAlloc();
    if (alloc != TLS_OUT_OF_INDEXES) {
      DWORD prev = (DWORD)InterlockedCompareExchange(
          (LONG volatile *)&g_sj_oracle_tls_idx,
          (LONG)alloc, (LONG)TLS_OUT_OF_INDEXES);
      if (prev != TLS_OUT_OF_INDEXES) {
        TlsFree(alloc);
        slot = prev;
      } else {
        slot = alloc;
      }
    }
  }
  return slot;
}

static inline uintptr_t sj_oracle_tls_read_raw(void)
{
  DWORD slot = sj_oracle_tls_slot();
  if (slot == TLS_OUT_OF_INDEXES) return 0;
  return (uintptr_t)TlsGetValue(slot);
}

static inline void sj_oracle_tls_write_raw(uintptr_t v)
{
  DWORD slot = sj_oracle_tls_slot();
  if (slot != TLS_OUT_OF_INDEXES)
    TlsSetValue(slot, (LPVOID)v);
}

static inline int sj_oracle_tls_get_pcall_depth(void)
{
  return (int)(sj_oracle_tls_read_raw() & 0xffffu);
}

static inline int sj_oracle_tls_inc_pcall_depth(void)
{
  uintptr_t v = sj_oracle_tls_read_raw();
  uint32_t d = (uint32_t)(v & 0xffffu);
  if (d < 0xffffu) d++;
  sj_oracle_tls_write_raw((v & ~(uintptr_t)0xffffu) | (uintptr_t)d);
  return (int)d;
}

static inline void sj_oracle_tls_dec_pcall_depth(void)
{
  uintptr_t v = sj_oracle_tls_read_raw();
  uint32_t d = (uint32_t)(v & 0xffffu);
  if (d > 0) d--;
  sj_oracle_tls_write_raw((v & ~(uintptr_t)0xffffu) | (uintptr_t)d);
}

static inline int sj_oracle_tls_get_call_depth(void)
{
  return (int)((sj_oracle_tls_read_raw() >> 40) & 0xffffu);
}

static inline int sj_oracle_tls_inc_call_depth(void)
{
  uintptr_t v = sj_oracle_tls_read_raw();
  uint32_t d = (uint32_t)((v >> 40) & 0xffffu);
  if (d < 0xffffu) d++;
  sj_oracle_tls_write_raw((v & ~((uintptr_t)0xffffu << 40)) | ((uintptr_t)d << 40));
  return (int)d;
}

static inline void sj_oracle_tls_dec_call_depth(void)
{
  uintptr_t v = sj_oracle_tls_read_raw();
  uint32_t d = (uint32_t)((v >> 40) & 0xffffu);
  if (d > 0) d--;
  sj_oracle_tls_write_raw((v & ~((uintptr_t)0xffffu << 40)) | ((uintptr_t)d << 40));
}

static inline int sj_oracle_tls_get_in_loadbuf(void)
{
  return (int)((sj_oracle_tls_read_raw() >> 16) & 0xffu);
}

static inline void sj_oracle_tls_inc_in_loadbuf(void)
{
  uintptr_t v = sj_oracle_tls_read_raw();
  uint32_t c = (uint32_t)((v >> 16) & 0xffu);
  if (c < 0xffu) c++;
  sj_oracle_tls_write_raw((v & ~((uintptr_t)0xffu << 16)) | ((uintptr_t)c << 16));
}

static inline void sj_oracle_tls_dec_in_loadbuf(void)
{
  uintptr_t v = sj_oracle_tls_read_raw();
  uint32_t c = (uint32_t)((v >> 16) & 0xffu);
  if (c > 0) c--;
  sj_oracle_tls_write_raw((v & ~((uintptr_t)0xffu << 16)) | ((uintptr_t)c << 16));
}

static inline int sj_oracle_tls_get_in_loadfile(void)
{
  return (int)((sj_oracle_tls_read_raw() >> 24) & 0xffu);
}

static inline void sj_oracle_tls_inc_in_loadfile(void)
{
  uintptr_t v = sj_oracle_tls_read_raw();
  uint32_t c = (uint32_t)((v >> 24) & 0xffu);
  if (c < 0xffu) c++;
  sj_oracle_tls_write_raw((v & ~((uintptr_t)0xffu << 24)) | ((uintptr_t)c << 24));
}

static inline void sj_oracle_tls_dec_in_loadfile(void)
{
  uintptr_t v = sj_oracle_tls_read_raw();
  uint32_t c = (uint32_t)((v >> 24) & 0xffu);
  if (c > 0) c--;
  sj_oracle_tls_write_raw((v & ~((uintptr_t)0xffu << 24)) | ((uintptr_t)c << 24));
}

static inline int sj_oracle_tls_enter_trace(void)
{
  uintptr_t v = sj_oracle_tls_read_raw();
  if (((v >> 32) & 0xffu) != 0u) return 0;
  sj_oracle_tls_write_raw(v | ((uintptr_t)1u << 32));
  return 1;
}

static inline void sj_oracle_tls_leave_trace(void)
{
  uintptr_t v = sj_oracle_tls_read_raw();
  sj_oracle_tls_write_raw(v & ~((uintptr_t)0xffu << 32));
}
#else
typedef struct SjOracleTls {
  uint16_t pcall_depth;
  uint16_t call_depth;
  uint8_t in_loadbuf;
  uint8_t in_loadfile;
  uint8_t in_trace;
} SjOracleTls;

static __thread SjOracleTls g_sj_oracle_tls = { 0, 0, 0, 0, 0 };

static inline int sj_oracle_tls_get_pcall_depth(void)
{
  return (int)g_sj_oracle_tls.pcall_depth;
}

static inline int sj_oracle_tls_inc_pcall_depth(void)
{
  if (g_sj_oracle_tls.pcall_depth < 0xffffu) g_sj_oracle_tls.pcall_depth++;
  return (int)g_sj_oracle_tls.pcall_depth;
}

static inline void sj_oracle_tls_dec_pcall_depth(void)
{
  if (g_sj_oracle_tls.pcall_depth > 0) g_sj_oracle_tls.pcall_depth--;
}

static inline int sj_oracle_tls_get_call_depth(void)
{
  return (int)g_sj_oracle_tls.call_depth;
}

static inline int sj_oracle_tls_inc_call_depth(void)
{
  if (g_sj_oracle_tls.call_depth < 0xffffu) g_sj_oracle_tls.call_depth++;
  return (int)g_sj_oracle_tls.call_depth;
}

static inline void sj_oracle_tls_dec_call_depth(void)
{
  if (g_sj_oracle_tls.call_depth > 0) g_sj_oracle_tls.call_depth--;
}

static inline int sj_oracle_tls_get_in_loadbuf(void)
{
  return (int)g_sj_oracle_tls.in_loadbuf;
}

static inline void sj_oracle_tls_inc_in_loadbuf(void)
{
  if (g_sj_oracle_tls.in_loadbuf < 0xffu) g_sj_oracle_tls.in_loadbuf++;
}

static inline void sj_oracle_tls_dec_in_loadbuf(void)
{
  if (g_sj_oracle_tls.in_loadbuf > 0) g_sj_oracle_tls.in_loadbuf--;
}

static inline int sj_oracle_tls_get_in_loadfile(void)
{
  return (int)g_sj_oracle_tls.in_loadfile;
}

static inline void sj_oracle_tls_inc_in_loadfile(void)
{
  if (g_sj_oracle_tls.in_loadfile < 0xffu) g_sj_oracle_tls.in_loadfile++;
}

static inline void sj_oracle_tls_dec_in_loadfile(void)
{
  if (g_sj_oracle_tls.in_loadfile > 0) g_sj_oracle_tls.in_loadfile--;
}

static inline int sj_oracle_tls_enter_trace(void)
{
  if (g_sj_oracle_tls.in_trace) return 0;
  g_sj_oracle_tls.in_trace = 1;
  return 1;
}

static inline void sj_oracle_tls_leave_trace(void)
{
  g_sj_oracle_tls.in_trace = 0;
}
#endif

/* --- Hash, type names, path helpers -------------------------------------- */

static inline uint64_t sj_oracle_fnv1a64_step(uint64_t h, const void *data, size_t len)
{
  const uint8_t *p = (const uint8_t *)data;
  size_t i;
  for (i = 0; i < len; i++) {
    h ^= (uint64_t)p[i];
    h *= 1099511628211ULL;
  }
  return h;
}

static inline uint64_t sj_oracle_fnv1a64(const void *data, size_t len)
{
  return sj_oracle_fnv1a64_step(14695981039346656037ULL, data, len);
}

static inline const char *sj_oracle_type_name(int t)
{
  switch (t) {
    case SJ_ORACLE_TNONE:          return "no value";
    case SJ_ORACLE_TNIL:           return "nil";
    case SJ_ORACLE_TBOOLEAN:       return "boolean";
    case SJ_ORACLE_TLIGHTUSERDATA: return "lightuserdata";
    case SJ_ORACLE_TNUMBER:        return "number";
    case SJ_ORACLE_TSTRING:        return "string";
    case SJ_ORACLE_TTABLE:         return "table";
    case SJ_ORACLE_TFUNCTION:      return "function";
    case SJ_ORACLE_TUSERDATA:      return "userdata";
    case SJ_ORACLE_TTHREAD:        return "thread";
    default:                       return "unknown";
  }
}

static inline const char *sj_oracle_type_tag(int t)
{
  switch (t) {
    case SJ_ORACLE_TNONE:          return "<no value>";
    case SJ_ORACLE_TNIL:           return "<nil>";
    case SJ_ORACLE_TBOOLEAN:       return "<boolean>";
    case SJ_ORACLE_TLIGHTUSERDATA: return "<lightuserdata>";
    case SJ_ORACLE_TNUMBER:        return "<number>";
    case SJ_ORACLE_TSTRING:        return "<string>";
    case SJ_ORACLE_TTABLE:         return "<table>";
    case SJ_ORACLE_TFUNCTION:      return "<function>";
    case SJ_ORACLE_TUSERDATA:      return "<userdata>";
    case SJ_ORACLE_TTHREAD:        return "<thread>";
    default:                       return "<unknown>";
  }
}

static inline const char *sj_oracle_gc_what_name(int what)
{
  switch (what) {
    case 0: return "STOP";
    case 1: return "RESTART";
    case 2: return "COLLECT";
    case 3: return "COUNT";
    case 4: return "COUNTB";
    case 5: return "STEP";
    case 6: return "SETPAUSE";
    case 7: return "SETSTEPMUL";
    case 8: return "KLEI_AUTO";
    default: return "OTHER";
  }
}

static inline void sj_oracle_copy_key(const char *src, char *dst, size_t dstsz)
{
  size_t i = 0;
  if (!dst || dstsz == 0) return;
  if (!src) {
    dst[0] = '\0';
    return;
  }
  while (src[i] && i + 1 < dstsz) {
    dst[i] = src[i];
    i++;
  }
  dst[i] = '\0';
}

SJ_ORACLE_UNUSED
static void sj_oracle_mkdir_p(const char *path)
{
  char tmp[1024];
  size_t len, i;
  if (!path || !path[0]) return;
  len = strlen(path);
  if (len >= sizeof(tmp)) len = sizeof(tmp) - 1;
  memcpy(tmp, path, len);
  tmp[len] = '\0';

  for (i = 1; i < len; i++) {
    if (tmp[i] == '/' || tmp[i] == '\\') {
      char saved = tmp[i];
      if (i == 2 && tmp[1] == ':') continue;
      tmp[i] = '\0';
#ifdef _WIN32
      (void)_mkdir(tmp);
#else
      (void)mkdir(tmp, 0755);
#endif
      tmp[i] = saved;
    }
  }
#ifdef _WIN32
  (void)_mkdir(tmp);
#else
  (void)mkdir(tmp, 0755);
#endif
}

static int sj_oracle_ascii_ieq(const char *a, size_t alen, const char *b)
{
  size_t blen = strlen(b);
  size_t i;
  if (alen != blen) return 0;
  for (i = 0; i < alen; i++) {
    if (tolower((unsigned char)a[i]) != tolower((unsigned char)b[i]))
      return 0;
  }
  return 1;
}

static unsigned int sj_oracle_parse_events(const char *csv, int *out_hook_flag)
{
  unsigned int mask = 0u;
  const char *p;
  if (!csv || !csv[0]) return SJ_ORACLE_EV_DEFAULT;
  p = csv;
  while (*p) {
    const char *start;
    size_t len;
    while (*p == ',' || *p == ' ' || *p == '\t') p++;
    if (!*p) break;
    start = p;
    while (*p && *p != ',') p++;
    len = (size_t)(p - start);
    while (len > 0 && (start[len - 1] == ' ' || start[len - 1] == '\t')) len--;
    if (sj_oracle_ascii_ieq(start, len, "load"))         mask |= SJ_ORACLE_EV_LOAD;
    else if (sj_oracle_ascii_ieq(start, len, "pcall"))   mask |= SJ_ORACLE_EV_PCALL;
    else if (sj_oracle_ascii_ieq(start, len, "err") ||
             sj_oracle_ascii_ieq(start, len, "error"))   mask |= SJ_ORACLE_EV_ERR;
    else if (sj_oracle_ascii_ieq(start, len, "call"))    mask |= SJ_ORACLE_EV_CALL;
    else if (sj_oracle_ascii_ieq(start, len, "dump"))    mask |= SJ_ORACLE_EV_DUMP;
    else if (sj_oracle_ascii_ieq(start, len, "field") ||
             sj_oracle_ascii_ieq(start, len, "fields"))  mask |= SJ_ORACLE_EV_FIELD;
    else if (sj_oracle_ascii_ieq(start, len, "compat"))  mask |= SJ_ORACLE_EV_COMPAT;
    else if (sj_oracle_ascii_ieq(start, len, "tick") ||
             sj_oracle_ascii_ieq(start, len, "ticks"))   mask |= SJ_ORACLE_EV_TICK;
    else if (sj_oracle_ascii_ieq(start, len, "overlay")) mask |= SJ_ORACLE_EV_OVERLAY;
    else if (sj_oracle_ascii_ieq(start, len, "hook")) {
      mask |= SJ_ORACLE_EV_HOOK;
      if (out_hook_flag) *out_hook_flag = 1;
    } else if (sj_oracle_ascii_ieq(start, len, "all"))   mask |= SJ_ORACLE_EV_ALL;
  }
  return mask ? mask : SJ_ORACLE_EV_DEFAULT;
}

static int sj_oracle_parse_hook_mask(const char *s)
{
  int m = 0;
  if (!s || !s[0]) return SJ_ORACLE_MASKCALL | SJ_ORACLE_MASKRET;
  while (*s) {
    char c = (char)tolower((unsigned char)*s++);
    if (c == 'c') m |= SJ_ORACLE_MASKCALL;
    else if (c == 'r') m |= SJ_ORACLE_MASKRET;
    else if (c == 'l') m |= SJ_ORACLE_MASKLINE;
  }
  return m ? m : (SJ_ORACLE_MASKCALL | SJ_ORACLE_MASKRET);
}

/* --- Pointer sanitization for deterministic diffing ---------------------- */

static inline int sj_oracle_is_hex(unsigned char c)
{
  return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

static inline int sj_oracle_is_ident(unsigned char c)
{
  return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') ||
         (c >= 'A' && c <= 'Z') || c == '_';
}

SJ_ORACLE_UNUSED
static size_t sj_oracle_sanitize_err(const char *src, char *dst, size_t dstsz)
{
  size_t si = 0, di = 0;
  if (!dst || dstsz == 0) return 0;
  if (!src) {
    dst[0] = '\0';
    return 0;
  }
  while (src[si] && di + 1 < dstsz) {
    if (src[si] == '0' && (src[si + 1] == 'x' || src[si + 1] == 'X') &&
        sj_oracle_is_hex((unsigned char)src[si + 2]) &&
        (si == 0 || !sj_oracle_is_ident((unsigned char)src[si - 1]))) {
      si += 2;
      while (sj_oracle_is_hex((unsigned char)src[si])) si++;
      if (di + 5 < dstsz) {
        memcpy(dst + di, "0xPTR", 5);
        di += 5;
      } else {
        break;
      }
      continue;
    }
    if (si >= 2 && src[si - 2] == ':' && src[si - 1] == ' ' &&
        sj_oracle_is_hex((unsigned char)src[si])) {
      size_t k = si;
      while (sj_oracle_is_hex((unsigned char)src[k])) k++;
      if ((k - si) >= 8 && (k - si) <= 16 &&
          !sj_oracle_is_ident((unsigned char)src[k])) {
        si = k;
        if (di + 5 < dstsz) {
          memcpy(dst + di, "0xPTR", 5);
          di += 5;
        } else {
          break;
        }
        continue;
      }
    }
    dst[di++] = src[si++];
  }
  dst[di] = '\0';
  return di;
}

/* --- Valid-UTF8 JSON line builder ---------------------------------------- */

typedef struct SjOracleJBuf {
  char *data;
  size_t used;
  size_t cap;
} SjOracleJBuf;

static inline void sj_jbuf_putc(SjOracleJBuf *jb, char c)
{
  if (jb->used + 1 < jb->cap) jb->data[jb->used++] = c;
}

static inline void sj_jbuf_puts(SjOracleJBuf *jb, const char *s)
{
  while (*s && jb->used + 1 < jb->cap) jb->data[jb->used++] = *s++;
}

static void sj_jbuf_put_u64(SjOracleJBuf *jb, uint64_t v)
{
  char tmp[32];
  int n = snprintf(tmp, sizeof(tmp), "%llu", (unsigned long long)v);
  if (n > 0) sj_jbuf_puts(jb, tmp);
}

static void sj_jbuf_put_i64(SjOracleJBuf *jb, int64_t v)
{
  char tmp[32];
  int n = snprintf(tmp, sizeof(tmp), "%lld", (long long)v);
  if (n > 0) sj_jbuf_puts(jb, tmp);
}

static void sj_jbuf_put_hex64(SjOracleJBuf *jb, uint64_t v)
{
  char tmp[24];
  int n = snprintf(tmp, sizeof(tmp), "%016llx", (unsigned long long)v);
  if (n > 0) sj_jbuf_puts(jb, tmp);
}

static void sj_jbuf_put_json_str(SjOracleJBuf *jb, const char *s, size_t max_bytes)
{
  static const char hex[] = "0123456789abcdef";
  size_t i = 0, len;
  int truncated = 0;

  sj_jbuf_putc(jb, '"');
  if (!s) {
    sj_jbuf_putc(jb, '"');
    return;
  }
  len = strlen(s);
  if (max_bytes > 0 && len > max_bytes) {
    len = max_bytes;
    truncated = 1;
  }

  while (i < len && jb->used + 12 < jb->cap) {
    unsigned char c = (unsigned char)s[i];
    if (c == '"')       { sj_jbuf_puts(jb, "\\\""); i++; }
    else if (c == '\\') { sj_jbuf_puts(jb, "\\\\"); i++; }
    else if (c == '\n') { sj_jbuf_puts(jb, "\\n");  i++; }
    else if (c == '\r') { sj_jbuf_puts(jb, "\\r");  i++; }
    else if (c == '\t') { sj_jbuf_puts(jb, "\\t");  i++; }
    else if (c == '\b') { sj_jbuf_puts(jb, "\\b");  i++; }
    else if (c == '\f') { sj_jbuf_puts(jb, "\\f");  i++; }
    else if (c < 0x20 || c == 0x7f) {
      char esc[7];
      esc[0] = '\\'; esc[1] = 'u'; esc[2] = '0'; esc[3] = '0';
      esc[4] = hex[(c >> 4) & 0xf]; esc[5] = hex[c & 0xf]; esc[6] = '\0';
      sj_jbuf_puts(jb, esc);
      i++;
    } else if (c < 0x80) {
      sj_jbuf_putc(jb, (char)c);
      i++;
    } else {
      size_t seq_len = 0;
      if ((c & 0xe0) == 0xc0 && c >= 0xc2 && i + 1 < len &&
          (((unsigned char)s[i + 1]) & 0xc0) == 0x80) {
        seq_len = 2;
      } else if ((c & 0xf0) == 0xe0 && i + 2 < len &&
                 (((unsigned char)s[i + 1]) & 0xc0) == 0x80 &&
                 (((unsigned char)s[i + 2]) & 0xc0) == 0x80) {
        unsigned char c1 = (unsigned char)s[i + 1];
        if (!((c == 0xe0 && c1 < 0xa0) || (c == 0xed && c1 >= 0xa0)))
          seq_len = 3;
      } else if ((c & 0xf8) == 0xf0 && c <= 0xf4 && i + 3 < len &&
                 (((unsigned char)s[i + 1]) & 0xc0) == 0x80 &&
                 (((unsigned char)s[i + 2]) & 0xc0) == 0x80 &&
                 (((unsigned char)s[i + 3]) & 0xc0) == 0x80) {
        unsigned char c1 = (unsigned char)s[i + 1];
        if (!((c == 0xf0 && c1 < 0x90) || (c == 0xf4 && c1 >= 0x90)))
          seq_len = 4;
      }
      if (seq_len > 0 && jb->used + seq_len + 8 < jb->cap) {
        size_t k;
        for (k = 0; k < seq_len; k++) sj_jbuf_putc(jb, s[i + k]);
        i += seq_len;
      } else {
        char esc[7];
        esc[0] = '\\'; esc[1] = 'u'; esc[2] = '0'; esc[3] = '0';
        esc[4] = hex[(c >> 4) & 0xf]; esc[5] = hex[c & 0xf]; esc[6] = '\0';
        sj_jbuf_puts(jb, esc);
        i++;
      }
    }
  }
  if (truncated) sj_jbuf_puts(jb, "...");
  sj_jbuf_putc(jb, '"');
}

/* --- Low-level output, ring buffer & crash-safe flush -------------------- */

static void sj_oracle_flush_buf_locked(void)
{
  if (g_sj_oracle.fp && g_sj_oracle.buf_used > 0) {
    (void)fwrite(g_sj_oracle.buf, 1, g_sj_oracle.buf_used, g_sj_oracle.fp);
    g_sj_oracle.buf_used = 0;
  }
  if (g_sj_oracle.fp) (void)fflush(g_sj_oracle.fp);
}

static void sj_oracle_stream_write_locked(const char *line, size_t len, int force_flush)
{
  if (!g_sj_oracle.fp || len == 0) return;
  if (len >= SJ_ORACLE_BUF_SIZE) {
    sj_oracle_flush_buf_locked();
    (void)fwrite(line, 1, len, g_sj_oracle.fp);
    (void)fflush(g_sj_oracle.fp);
    return;
  }
  if (g_sj_oracle.buf_used + len > SJ_ORACLE_BUF_SIZE) {
    sj_oracle_flush_buf_locked();
  }
  memcpy(g_sj_oracle.buf + g_sj_oracle.buf_used, line, len);
  g_sj_oracle.buf_used += len;
  if (force_flush || g_sj_oracle.flush_each || g_sj_oracle.buf_used >= SJ_ORACLE_FLUSH_THRESH) {
    sj_oracle_flush_buf_locked();
  }
}

static void sj_oracle_ring_flush_locked(const char *trigger)
{
  uint64_t end_idx, start_idx, dropped, idx;
  char hdr[256];
  SjOracleJBuf jb;

  if (!g_sj_oracle.ring_slots || g_sj_oracle.ring_cap == 0 || !g_sj_oracle.fp)
    return;

  end_idx = g_sj_oracle.ring_write_idx;
  if (end_idx <= g_sj_oracle.ring_flushed_until) return;

  start_idx = g_sj_oracle.ring_flushed_until;
  dropped = 0;
  if (end_idx > (uint64_t)g_sj_oracle.ring_cap &&
      start_idx < end_idx - (uint64_t)g_sj_oracle.ring_cap) {
    uint64_t clamped = end_idx - (uint64_t)g_sj_oracle.ring_cap;
    dropped = clamped - start_idx;
    start_idx = clamped;
  }

  jb.data = hdr; jb.used = 0; jb.cap = sizeof(hdr);
  sj_jbuf_puts(&jb, "{\"seq\":");
  sj_jbuf_put_u64(&jb, g_sj_oracle.seq);
  sj_jbuf_puts(&jb, ",\"ev\":\"RING_FLUSH\",\"overlay\":true,\"trigger\":");
  sj_jbuf_put_json_str(&jb, trigger ? trigger : "flush", 32);
  sj_jbuf_puts(&jb, ",\"events\":");
  sj_jbuf_put_u64(&jb, end_idx - start_idx);
  sj_jbuf_puts(&jb, ",\"dropped\":");
  sj_jbuf_put_u64(&jb, dropped);
  sj_jbuf_puts(&jb, "}\n");
  sj_oracle_stream_write_locked(jb.data, jb.used, 0);

  for (idx = start_idx; idx < end_idx; idx++) {
    const SjOracleRingSlot *slot = &g_sj_oracle.ring_slots[idx % (uint64_t)g_sj_oracle.ring_cap];
    if (slot->len > 0 && slot->len <= SJ_ORACLE_RING_SLOT_MAX) {
      sj_oracle_stream_write_locked(slot->data, slot->len, 0);
    }
  }
  g_sj_oracle.ring_flushed_until = end_idx;
  sj_oracle_flush_buf_locked();
}

static void sj_oracle_emit_locked(const char *line, size_t len, int is_error_event)
{
  if (!g_sj_oracle.fp || len == 0) return;

  if (g_sj_oracle.ring_slots && g_sj_oracle.ring_cap > 0) {
    uint64_t idx = g_sj_oracle.ring_write_idx;
    SjOracleRingSlot *slot = &g_sj_oracle.ring_slots[idx % (uint64_t)g_sj_oracle.ring_cap];
    size_t copy_len = (len <= SJ_ORACLE_RING_SLOT_MAX) ? len : SJ_ORACLE_RING_SLOT_MAX;
    memcpy(slot->data, line, copy_len);
    if (copy_len == SJ_ORACLE_RING_SLOT_MAX && slot->data[copy_len - 1] != '\n') {
      slot->data[copy_len - 1] = '\n';
    }
    slot->len = (uint32_t)copy_len;
    g_sj_oracle.ring_write_idx = idx + 1ULL;
    if (is_error_event) {
      sj_oracle_ring_flush_locked("error");
    }
    return;
  }

  sj_oracle_stream_write_locked(line, len, is_error_event);
}

/* Async-signal-safe / VEH-safe crash flush of ring buffer or stream buffer */
static void sj_oracle_crash_flush_raw(const char *reason_json)
{
  if (g_sj_oracle.crash_flushed) return;
  g_sj_oracle.crash_flushed = 1;

#ifdef _WIN32
  if (g_sj_oracle.raw_handle == INVALID_HANDLE_VALUE) return;
  {
    DWORD written = 0;
    if (reason_json && reason_json[0]) {
      WriteFile(g_sj_oracle.raw_handle, reason_json, (DWORD)strlen(reason_json), &written, NULL);
    }
    if (g_sj_oracle.ring_slots && g_sj_oracle.ring_cap > 0) {
      uint64_t end_idx = g_sj_oracle.ring_write_idx;
      uint64_t start_idx = g_sj_oracle.ring_flushed_until;
      uint64_t idx;
      if (end_idx > (uint64_t)g_sj_oracle.ring_cap &&
          start_idx < end_idx - (uint64_t)g_sj_oracle.ring_cap) {
        start_idx = end_idx - (uint64_t)g_sj_oracle.ring_cap;
      }
      for (idx = start_idx; idx < end_idx; idx++) {
        const SjOracleRingSlot *slot = &g_sj_oracle.ring_slots[idx % (uint64_t)g_sj_oracle.ring_cap];
        if (slot->len > 0 && slot->len <= SJ_ORACLE_RING_SLOT_MAX) {
          WriteFile(g_sj_oracle.raw_handle, slot->data, (DWORD)slot->len, &written, NULL);
        }
      }
    } else if (g_sj_oracle.buf_used > 0 && g_sj_oracle.buf_used <= SJ_ORACLE_BUF_SIZE) {
      WriteFile(g_sj_oracle.raw_handle, g_sj_oracle.buf, (DWORD)g_sj_oracle.buf_used, &written, NULL);
    }
    FlushFileBuffers(g_sj_oracle.raw_handle);
  }
#else
  if (g_sj_oracle.raw_fd < 0) return;
  {
    ssize_t r;
    if (reason_json && reason_json[0]) {
      r = write(g_sj_oracle.raw_fd, reason_json, strlen(reason_json));
      (void)r;
    }
    if (g_sj_oracle.ring_slots && g_sj_oracle.ring_cap > 0) {
      uint64_t end_idx = g_sj_oracle.ring_write_idx;
      uint64_t start_idx = g_sj_oracle.ring_flushed_until;
      uint64_t idx;
      if (end_idx > (uint64_t)g_sj_oracle.ring_cap &&
          start_idx < end_idx - (uint64_t)g_sj_oracle.ring_cap) {
        start_idx = end_idx - (uint64_t)g_sj_oracle.ring_cap;
      }
      for (idx = start_idx; idx < end_idx; idx++) {
        const SjOracleRingSlot *slot = &g_sj_oracle.ring_slots[idx % (uint64_t)g_sj_oracle.ring_cap];
        if (slot->len > 0 && slot->len <= SJ_ORACLE_RING_SLOT_MAX) {
          r = write(g_sj_oracle.raw_fd, slot->data, slot->len);
          (void)r;
        }
      }
    } else if (g_sj_oracle.buf_used > 0 && g_sj_oracle.buf_used <= SJ_ORACLE_BUF_SIZE) {
      r = write(g_sj_oracle.raw_fd, g_sj_oracle.buf, g_sj_oracle.buf_used);
      (void)r;
    }
  }
#endif
}

#ifdef _WIN32
static LONG CALLBACK sj_oracle_veh_handler(PEXCEPTION_POINTERS ep)
{
  if (ep && ep->ExceptionRecord) {
    DWORD code = ep->ExceptionRecord->ExceptionCode;
    if (code == EXCEPTION_ACCESS_VIOLATION ||
        code == EXCEPTION_STACK_OVERFLOW ||
        code == EXCEPTION_ILLEGAL_INSTRUCTION ||
        code == EXCEPTION_INT_DIVIDE_BY_ZERO ||
        code == EXCEPTION_PRIV_INSTRUCTION) {
      sj_oracle_crash_flush_raw(
          "{\"seq\":0,\"ev\":\"RING_FLUSH\",\"overlay\":true,\"trigger\":\"seh_crash\"}\n");
    }
  }
  return EXCEPTION_CONTINUE_SEARCH;
}
#else
static void sj_oracle_crash_signal(int sig, siginfo_t *si, void *uctx)
{
  const struct sigaction *prev = NULL;
  sj_oracle_crash_flush_raw(
      "{\"seq\":0,\"ev\":\"RING_FLUSH\",\"overlay\":true,\"trigger\":\"signal_crash\"}\n");
  switch (sig) {
    case SIGSEGV: prev = &g_sj_oracle.prev_sigsegv; break;
    case SIGABRT: prev = &g_sj_oracle.prev_sigabrt; break;
    case SIGILL:  prev = &g_sj_oracle.prev_sigill;  break;
    case SIGBUS:  prev = &g_sj_oracle.prev_sigbus;  break;
    case SIGFPE:  prev = &g_sj_oracle.prev_sigfpe;  break;
    default: break;
  }
  if (prev && (prev->sa_flags & SA_SIGINFO) && prev->sa_sigaction) {
    prev->sa_sigaction(sig, si, uctx);
  } else if (prev && prev->sa_handler && prev->sa_handler != SIG_DFL && prev->sa_handler != SIG_IGN) {
    prev->sa_handler(sig);
  }
  signal(sig, SIG_DFL);
  raise(sig);
}
#endif

SJ_ORACLE_UNUSED
static void sj_oracle_flush(void)
{
  if (!g_sj_oracle.initialized || !g_sj_oracle.has_log) return;
  sj_oracle_lock();
  if (g_sj_oracle.ring_slots && g_sj_oracle.ring_cap > 0) {
    sj_oracle_ring_flush_locked("flush");
  } else {
    sj_oracle_flush_buf_locked();
  }
  sj_oracle_unlock();
}

SJ_ORACLE_UNUSED
static void sj_oracle_shutdown(void)
{
  if (!g_sj_oracle.initialized) return;
  sj_oracle_lock();
  if (g_sj_oracle.ring_slots && g_sj_oracle.ring_cap > 0) {
    sj_oracle_ring_flush_locked("exit");
  } else {
    sj_oracle_flush_buf_locked();
  }
#ifdef _WIN32
  if (g_sj_oracle.veh_handle) {
    RemoveVectoredExceptionHandler(g_sj_oracle.veh_handle);
    g_sj_oracle.veh_handle = NULL;
  }
  g_sj_oracle.raw_handle = INVALID_HANDLE_VALUE;
#else
  g_sj_oracle.raw_fd = -1;
#endif
  if (g_sj_oracle.fp) {
    fclose(g_sj_oracle.fp);
    g_sj_oracle.fp = NULL;
  }
  if (g_sj_oracle.ring_slots) {
    free(g_sj_oracle.ring_slots);
    g_sj_oracle.ring_slots = NULL;
    g_sj_oracle.ring_cap = 0;
  }
  g_sj_oracle.has_log = 0;
  g_sj_oracle.active = 0;
  sj_oracle_unlock();
}

static void sj_oracle_init_ex(int is_starvejit_trace)
{
  const char *dis;
  const char *log_env;
  const char *dump_env;
  const char *ev_env;
  const char *flt_env;
  const char *hook_env;
  const char *hmask_env;
  const char *hflt_env;
  const char *snap_env;
  const char *nobt_env;
  const char *ring_env;
  const char *tick_env;
  const char *ov_env;
  const char *ovx_env;
  const char *flush_env;
  int hook_requested = 0;

  if (g_sj_oracle.initialized) return;

  sj_oracle_lock();
  if (g_sj_oracle.initialized) {
    sj_oracle_unlock();
    return;
  }

  dis = getenv("STARVEJIT_ORACLE_DISABLE");
  if (dis && dis[0] && strcmp(dis, "0") != 0) {
    g_sj_oracle.initialized = 1;
    g_sj_oracle.active = 0;
    sj_oracle_unlock();
    return;
  }

  log_env   = getenv("STARVEJIT_ORACLE_LOG");
  dump_env  = getenv("STARVEJIT_ORACLE_DUMP_CHUNKS");
  ev_env    = getenv("STARVEJIT_ORACLE_EVENTS");
  flt_env   = getenv("STARVEJIT_ORACLE_FILTER");
  hook_env  = getenv("STARVEJIT_ORACLE_HOOK");
  hmask_env = getenv("STARVEJIT_ORACLE_HOOK_MASK");
  hflt_env  = getenv("STARVEJIT_ORACLE_HOOK_FILTER");
  snap_env  = getenv("STARVEJIT_ORACLE_SNAP_ON_ERR");
  nobt_env  = getenv("STARVEJIT_ORACLE_NO_BT");
  ring_env  = getenv("STARVEJIT_ORACLE_RING");
  tick_env  = getenv("STARVEJIT_ORACLE_TICK_EVERY");
  ov_env    = getenv("STARVEJIT_ORACLE_OVERLAY");
  ovx_env   = getenv("STARVEJIT_ORACLE_OVERLAY_EXITS");
  flush_env = getenv("STARVEJIT_ORACLE_FLUSH");

  g_sj_oracle.mask = sj_oracle_parse_events(ev_env, &hook_requested);

  if (hook_requested || (hook_env && hook_env[0] && strcmp(hook_env, "0") != 0)) {
    g_sj_oracle.hook_enabled = 1;
    g_sj_oracle.hook_mask = sj_oracle_parse_hook_mask(hmask_env);
    g_sj_oracle.mask |= SJ_ORACLE_EV_HOOK;
  }
  if (hflt_env && hflt_env[0]) {
    snprintf(g_sj_oracle.hook_filter, sizeof(g_sj_oracle.hook_filter), "%s", hflt_env);
  }
  if (snap_env && snap_env[0] && strcmp(snap_env, "0") != 0) {
    g_sj_oracle.snap_on_err = 1;
  }
  if (nobt_env && nobt_env[0] && strcmp(nobt_env, "0") != 0) {
    g_sj_oracle.bt_enabled = 0;
  } else {
    g_sj_oracle.bt_enabled = 1;
  }
  if (is_starvejit_trace) {
    int ov_off = (ov_env && strcmp(ov_env, "0") == 0);
    if (!ov_off) {
      g_sj_oracle.overlay_enabled = 1;
      g_sj_oracle.mask |= SJ_ORACLE_EV_OVERLAY;
    }
    if (ovx_env && ovx_env[0] && strcmp(ovx_env, "0") != 0) {
      g_sj_oracle.overlay_exits = 1;
    }
  }
  if (tick_env && tick_env[0]) {
    unsigned long tv = strtoul(tick_env, NULL, 10);
    if (tv >= 1UL && tv <= 1000000UL) g_sj_oracle.tick_every = (uint64_t)tv;
  }
  if (flush_env && flush_env[0] && strcmp(flush_env, "0") != 0) {
    g_sj_oracle.flush_each = 1;
  }
  if (flt_env && flt_env[0]) {
    snprintf(g_sj_oracle.filter, sizeof(g_sj_oracle.filter), "%s", flt_env);
  }
  if (dump_env && dump_env[0]) {
    snprintf(g_sj_oracle.dump_dir, sizeof(g_sj_oracle.dump_dir), "%s", dump_env);
    sj_oracle_mkdir_p(g_sj_oracle.dump_dir);
    g_sj_oracle.has_dump = 1;
  }
  if (log_env && log_env[0]) {
    const char *slash;
    snprintf(g_sj_oracle.log_path, sizeof(g_sj_oracle.log_path), "%s", log_env);
    slash = strrchr(g_sj_oracle.log_path, '/');
#ifdef _WIN32
    {
      const char *bslash = strrchr(g_sj_oracle.log_path, '\\');
      if (bslash && (!slash || bslash > slash)) slash = bslash;
    }
#endif
    if (slash && slash > g_sj_oracle.log_path) {
      char parent[1024];
      size_t plen = (size_t)(slash - g_sj_oracle.log_path);
      if (plen < sizeof(parent)) {
        memcpy(parent, g_sj_oracle.log_path, plen);
        parent[plen] = '\0';
        sj_oracle_mkdir_p(parent);
      }
    }
    g_sj_oracle.fp = fopen(g_sj_oracle.log_path, "wb");
    if (g_sj_oracle.fp) {
      setvbuf(g_sj_oracle.fp, NULL, _IONBF, 0);
      g_sj_oracle.has_log = 1;
#ifdef _WIN32
      g_sj_oracle.raw_handle = (HANDLE)_get_osfhandle(_fileno(g_sj_oracle.fp));
#else
      g_sj_oracle.raw_fd = fileno(g_sj_oracle.fp);
#endif
    }
  }

  /* Optional flight-recorder ring buffer */
  if (g_sj_oracle.has_log && ring_env && ring_env[0]) {
    unsigned long rn = strtoul(ring_env, NULL, 10);
    if (rn > 0UL) {
      if (rn < SJ_ORACLE_RING_MIN) rn = SJ_ORACLE_RING_MIN;
      if (rn > SJ_ORACLE_RING_MAX) rn = SJ_ORACLE_RING_MAX;
      g_sj_oracle.ring_slots = (SjOracleRingSlot *)calloc((size_t)rn, sizeof(SjOracleRingSlot));
      if (g_sj_oracle.ring_slots) {
        g_sj_oracle.ring_cap = (uint32_t)rn;
#ifdef _WIN32
        g_sj_oracle.veh_handle = AddVectoredExceptionHandler(1, sj_oracle_veh_handler);
#else
        if (!g_sj_oracle.crash_handlers_installed) {
          struct sigaction sa;
          memset(&sa, 0, sizeof(sa));
          sa.sa_sigaction = sj_oracle_crash_signal;
          sa.sa_flags = SA_SIGINFO | SA_RESETHAND;
          sigaction(SIGSEGV, &sa, &g_sj_oracle.prev_sigsegv);
          sigaction(SIGABRT, &sa, &g_sj_oracle.prev_sigabrt);
          sigaction(SIGILL,  &sa, &g_sj_oracle.prev_sigill);
          sigaction(SIGBUS,  &sa, &g_sj_oracle.prev_sigbus);
          sigaction(SIGFPE,  &sa, &g_sj_oracle.prev_sigfpe);
          g_sj_oracle.crash_handlers_installed = 1;
        }
#endif
      }
    }
  }

  g_sj_oracle.active = (g_sj_oracle.has_log || g_sj_oracle.has_dump) ? 1 : 0;
  g_sj_oracle.initialized = 1;
  if (g_sj_oracle.active) {
    atexit(sj_oracle_shutdown);
  }
  sj_oracle_unlock();
}

SJ_ORACLE_UNUSED
static void sj_oracle_init(void)
{
  sj_oracle_init_ex(0);
}

static inline int sj_oracle_is_active(void)
{
  if (!g_sj_oracle.initialized) sj_oracle_init();
  return g_sj_oracle.active;
}

static inline int sj_oracle_wants(unsigned int ev_bit)
{
  return g_sj_oracle.active && g_sj_oracle.has_log && ((g_sj_oracle.mask & ev_bit) != 0u);
}

static inline int sj_oracle_wants_load_or_dump(void)
{
  return g_sj_oracle.active &&
         ((g_sj_oracle.has_log && (g_sj_oracle.mask & SJ_ORACLE_EV_LOAD)) ||
          g_sj_oracle.has_dump);
}

static inline int sj_oracle_wants_dump(void)
{
  return g_sj_oracle.active &&
         ((g_sj_oracle.has_log && (g_sj_oracle.mask & SJ_ORACLE_EV_DUMP)) ||
          g_sj_oracle.has_dump);
}

static inline int sj_oracle_hook_enabled(void)
{
  if (!g_sj_oracle.initialized) sj_oracle_init();
  return g_sj_oracle.active && g_sj_oracle.hook_enabled;
}

static inline int sj_oracle_filter_match2(const char *a, const char *b)
{
  if (g_sj_oracle.filter[0] == '\0') return 1;
  if (a && strstr(a, g_sj_oracle.filter) != NULL) return 1;
  if (b && strstr(b, g_sj_oracle.filter) != NULL) return 1;
  return 0;
}

/* --- Chunk dump writer --------------------------------------------------- */

static void sj_oracle_dump_chunk_file(uint64_t seq, uint64_t hash, int is_bytecode,
                                      const char *suffix, const void *buf, size_t len)
{
  char path[1280];
  FILE *fp;
  if (!g_sj_oracle.has_dump || !g_sj_oracle.dump_dir[0]) return;
  if (suffix && suffix[0]) {
    snprintf(path, sizeof(path), "%s/%06llu_%016llx_%s.%s",
             g_sj_oracle.dump_dir,
             (unsigned long long)seq,
             (unsigned long long)hash,
             suffix,
             is_bytecode ? "luac" : "lua");
  } else {
    snprintf(path, sizeof(path), "%s/%06llu_%016llx.%s",
             g_sj_oracle.dump_dir,
             (unsigned long long)seq,
             (unsigned long long)hash,
             is_bytecode ? "luac" : "lua");
  }
  fp = fopen(path, "wb");
  if (!fp) return;
  if (buf && len > 0) (void)fwrite(buf, 1, len, fp);
  fclose(fp);
}

/* --- Growable tee-reader / dump buffer ----------------------------------- */

typedef struct SjOracleTeeBuf {
  uint8_t inline_buf[4096];
  uint8_t *heap_buf;
  size_t len;
  size_t cap;
  int oom;
} SjOracleTeeBuf;

static inline void sj_oracle_teebuf_init(SjOracleTeeBuf *tb)
{
  tb->heap_buf = NULL;
  tb->len = 0;
  tb->cap = sizeof(tb->inline_buf);
  tb->oom = 0;
}

static inline void sj_oracle_teebuf_append(SjOracleTeeBuf *tb, const void *src, size_t n)
{
  if (tb->oom || !src || n == 0) return;
  if (n > SJ_ORACLE_MAX_TEE_BYTES || tb->len > SJ_ORACLE_MAX_TEE_BYTES - n) {
    tb->oom = 1;
    return;
  }
  if (tb->len + n > tb->cap) {
    size_t new_cap = tb->cap * 2u;
    uint8_t *nb;
    while (new_cap < tb->len + n) {
      if (new_cap >= SJ_ORACLE_MAX_TEE_BYTES) {
        new_cap = SJ_ORACLE_MAX_TEE_BYTES;
        break;
      }
      new_cap *= 2u;
    }
    if (new_cap < tb->len + n) {
      tb->oom = 1;
      return;
    }
    if (tb->heap_buf) {
      nb = (uint8_t *)realloc(tb->heap_buf, new_cap);
    } else {
      nb = (uint8_t *)malloc(new_cap);
      if (nb && tb->len > 0) memcpy(nb, tb->inline_buf, tb->len);
    }
    if (!nb) {
      tb->oom = 1;
      return;
    }
    tb->heap_buf = nb;
    tb->cap = new_cap;
  }
  memcpy((tb->heap_buf ? tb->heap_buf : tb->inline_buf) + tb->len, src, n);
  tb->len += n;
}

static inline const uint8_t *sj_oracle_teebuf_data(const SjOracleTeeBuf *tb)
{
  return tb->heap_buf ? tb->heap_buf : tb->inline_buf;
}

static inline void sj_oracle_teebuf_free(SjOracleTeeBuf *tb)
{
  if (tb->heap_buf) {
    free(tb->heap_buf);
    tb->heap_buf = NULL;
  }
}

/* --- Zero-mutation Lua value formatter & error forensics ----------------- */

static void sj_oracle_fmt_val_safe(void *L, const SjOracleLuaApi *api, int idx,
                                   char *out, size_t outsz)
{
  int t;
  if (!out || outsz == 0) return;
  if (!L || !api || !api->type) {
    snprintf(out, outsz, "<unknown>");
    return;
  }
  t = api->type(L, idx);
  switch (t) {
    case SJ_ORACLE_TNIL:
      snprintf(out, outsz, "nil");
      break;
    case SJ_ORACLE_TBOOLEAN:
      snprintf(out, outsz, "%s", (api->toboolean && api->toboolean(L, idx)) ? "true" : "false");
      break;
    case SJ_ORACLE_TNUMBER:
      if (api->tonumber) {
        double v = api->tonumber(L, idx);
        if (isnan(v)) snprintf(out, outsz, "nan");
        else if (isinf(v)) snprintf(out, outsz, v < 0 ? "-inf" : "inf");
        else snprintf(out, outsz, "%.14g", v);
      } else {
        snprintf(out, outsz, "<number>");
      }
      break;
    case SJ_ORACLE_TSTRING:
      if (api->tolstring) {
        size_t slen = 0;
        const char *s = api->tolstring(L, idx, &slen);
        if (s) {
          char tmp[128];
          size_t n = slen < sizeof(tmp) - 1 ? slen : sizeof(tmp) - 1;
          memcpy(tmp, s, n);
          tmp[n] = '\0';
          sj_oracle_sanitize_err(tmp, out, outsz);
          break;
        }
      }
      snprintf(out, outsz, "<string>");
      break;
    default:
      snprintf(out, outsz, "%s", sj_oracle_type_tag(t));
      break;
  }
}

/* Append ,"bt":[...] and (if STARVEJIT_ORACLE_SNAP_ON_ERR=1) ,"locals":{...},"upvals":{...}
   STRICTLY preserving Lua stack top and never mutating Lua values! */
static void sj_oracle_append_forensics(SjOracleJBuf *jb, void *L, const SjOracleLuaApi *api)
{
  SjOracleDebug ar;
  int lvl;
  int has_lua_frame = 0;
  SjOracleDebug top_lua_ar;

  if (!L || !api || !api->getstack || !api->getinfo) return;

  if (g_sj_oracle.bt_enabled) {
    sj_jbuf_puts(jb, ",\"bt\":[");
    for (lvl = 0; lvl < SJ_ORACLE_MAX_BT_FRAMES; lvl++) {
      char san_src[128];
      char san_name[128];
      memset(&ar, 0, sizeof(ar));
      if (!api->getstack(L, lvl, &ar)) break;
      if (!api->getinfo(L, "nSl", &ar)) break;
      if (!has_lua_frame && ar.what && (strcmp(ar.what, "Lua") == 0 || strcmp(ar.what, "main") == 0)) {
        top_lua_ar = ar;
        has_lua_frame = 1;
      }
      if (lvl > 0) sj_jbuf_putc(jb, ',');
      sj_oracle_sanitize_err(ar.short_src[0] ? ar.short_src : (ar.source ? ar.source : "?"),
                             san_src, sizeof(san_src));
      sj_oracle_sanitize_err(ar.name ? ar.name : "", san_name, sizeof(san_name));
      sj_jbuf_puts(jb, "{\"src\":");
      sj_jbuf_put_json_str(jb, san_src, 96);
      sj_jbuf_puts(jb, ",\"line\":");
      sj_jbuf_put_i64(jb, (int64_t)ar.currentline);
      sj_jbuf_puts(jb, ",\"name\":");
      sj_jbuf_put_json_str(jb, san_name, 64);
      sj_jbuf_puts(jb, ",\"what\":");
      sj_jbuf_put_json_str(jb, ar.what ? ar.what : "", 16);
      sj_jbuf_putc(jb, '}');
    }
    sj_jbuf_putc(jb, ']');
  } else if (g_sj_oracle.snap_on_err) {
    for (lvl = 0; lvl < SJ_ORACLE_MAX_BT_FRAMES; lvl++) {
      memset(&ar, 0, sizeof(ar));
      if (!api->getstack(L, lvl, &ar)) break;
      if (!api->getinfo(L, "S", &ar)) break;
      if (ar.what && (strcmp(ar.what, "Lua") == 0 || strcmp(ar.what, "main") == 0)) {
        top_lua_ar = ar;
        has_lua_frame = 1;
        break;
      }
    }
  }

  if (g_sj_oracle.snap_on_err && has_lua_frame && api->gettop && api->settop) {
    int saved_top = api->gettop(L);
    if (api->getlocal) {
      int n, emitted = 0;
      sj_jbuf_puts(jb, ",\"locals\":{");
      for (n = 1; n <= SJ_ORACLE_MAX_SNAP_VARS; n++) {
        const char *vname = api->getlocal(L, &top_lua_ar, n);
        if (!vname) break;
        if (vname[0] != '(') {
          char vbuf[160];
          sj_oracle_fmt_val_safe(L, api, -1, vbuf, sizeof(vbuf));
          if (emitted > 0) sj_jbuf_putc(jb, ',');
          sj_jbuf_put_json_str(jb, vname, 64);
          sj_jbuf_putc(jb, ':');
          sj_jbuf_put_json_str(jb, vbuf, 128);
          emitted++;
        }
        api->settop(L, saved_top);
      }
      sj_jbuf_putc(jb, '}');
    }

    if (api->getupvalue && api->getinfo(L, "f", &top_lua_ar)) {
      int func_idx = api->gettop(L);
      int n, emitted = 0;
      sj_jbuf_puts(jb, ",\"upvals\":{");
      for (n = 1; n <= SJ_ORACLE_MAX_SNAP_VARS; n++) {
        const char *uname = api->getupvalue(L, func_idx, n);
        if (!uname) break;
        {
          char vbuf[160];
          sj_oracle_fmt_val_safe(L, api, -1, vbuf, sizeof(vbuf));
          if (emitted > 0) sj_jbuf_putc(jb, ',');
          sj_jbuf_put_json_str(jb, uname, 64);
          sj_jbuf_putc(jb, ':');
          sj_jbuf_put_json_str(jb, vbuf, 128);
          emitted++;
        }
        api->settop(L, func_idx);
      }
      sj_jbuf_putc(jb, '}');
      api->settop(L, saved_top);
    } else {
      api->settop(L, saved_top);
    }
  }
}

/* --- Rolling checksum & TICK checkpoint emitter -------------------------- */

static void sj_oracle_fold_tick_locked(uint64_t tag, uint64_t a, uint64_t b)
{
  uint64_t triple[3];
  triple[0] = tag;
  triple[1] = a;
  triple[2] = b;
  g_sj_oracle.rolling_hash = sj_oracle_fnv1a64_step(g_sj_oracle.rolling_hash,
                                                    triple, sizeof(triple));
}

static void sj_oracle_emit_tick_locked(const char *reason)
{
  char line[512];
  SjOracleJBuf jb;
  uint64_t seq;
  if (!sj_oracle_wants(SJ_ORACLE_EV_TICK)) return;
  if (g_sj_oracle.filter[0] != '\0') return;
  seq = ++g_sj_oracle.seq;
  g_sj_oracle.tick_seq++;
  jb.data = line; jb.used = 0; jb.cap = sizeof(line);
  sj_jbuf_puts(&jb, "{\"seq\":");
  sj_jbuf_put_u64(&jb, seq);
  sj_jbuf_puts(&jb, ",\"ev\":\"TICK\",\"tick\":");
  sj_jbuf_put_u64(&jb, g_sj_oracle.tick_seq);
  sj_jbuf_puts(&jb, ",\"reason\":");
  sj_jbuf_put_json_str(&jb, reason ? reason : "pcall", 24);
  sj_jbuf_puts(&jb, ",\"pcalls\":");
  sj_jbuf_put_u64(&jb, g_sj_oracle.stat_pcalls);
  sj_jbuf_puts(&jb, ",\"loads\":");
  sj_jbuf_put_u64(&jb, g_sj_oracle.stat_loads);
  sj_jbuf_puts(&jb, ",\"errs\":");
  sj_jbuf_put_u64(&jb, g_sj_oracle.stat_errs);
  sj_jbuf_puts(&jb, ",\"checksum\":\"");
  sj_jbuf_put_hex64(&jb, g_sj_oracle.rolling_hash);
  sj_jbuf_puts(&jb, "\"}\n");
  sj_oracle_emit_locked(jb.data, jb.used, 0);
}

/* --- Public normalized event writers ------------------------------------- */

SJ_ORACLE_UNUSED
static void sj_oracle_log_loadbuf(const char *name, const void *buf, size_t len,
                                  int rc, const char *err)
{
  uint64_t hash;
  int is_bc;
  char san_err[SJ_ORACLE_MAX_ERR_LOG];
  char line[6144];
  SjOracleJBuf jb;
  uint64_t seq;
  int want_log, want_dump;

  if (!g_sj_oracle.active) return;
  want_log = sj_oracle_wants(SJ_ORACLE_EV_LOAD);
  want_dump = g_sj_oracle.has_dump;
  if (!want_log && !want_dump) return;

  san_err[0] = '\0';
  if (rc != 0 && err) {
    sj_oracle_sanitize_err(err, san_err, sizeof(san_err));
  }
  if (!sj_oracle_filter_match2(name, (rc != 0) ? san_err : NULL)) return;

  hash = sj_oracle_fnv1a64(buf ? buf : "", buf ? len : 0u);
  is_bc = (buf && len >= 4u && memcmp(buf, "\x1bLua", 4) == 0) ? 1 : 0;

  sj_oracle_lock();
  g_sj_oracle.stat_loads++;
  sj_oracle_fold_tick_locked(1ULL, hash, (uint64_t)(uint32_t)rc);
  seq = ++g_sj_oracle.seq;
  if (want_log) {
    jb.data = line; jb.used = 0; jb.cap = sizeof(line);
    sj_jbuf_puts(&jb, "{\"seq\":");
    sj_jbuf_put_u64(&jb, seq);
    sj_jbuf_puts(&jb, ",\"ev\":\"LOADBUF\",\"name\":");
    sj_jbuf_put_json_str(&jb, name ? name : "?", SJ_ORACLE_MAX_NAME_LOG);
    sj_jbuf_puts(&jb, ",\"len\":");
    sj_jbuf_put_u64(&jb, (uint64_t)len);
    sj_jbuf_puts(&jb, ",\"hash\":\"");
    sj_jbuf_put_hex64(&jb, hash);
    sj_jbuf_puts(&jb, "\",\"is_bytecode\":");
    sj_jbuf_puts(&jb, is_bc ? "true" : "false");
    sj_jbuf_puts(&jb, ",\"rc\":");
    sj_jbuf_put_i64(&jb, (int64_t)rc);
    if (rc != 0) {
      sj_jbuf_puts(&jb, ",\"err\":");
      sj_jbuf_put_json_str(&jb, san_err[0] ? san_err : "<unknown>", SJ_ORACLE_MAX_ERR_LOG);
    }
    sj_jbuf_puts(&jb, "}\n");
    sj_oracle_emit_locked(jb.data, jb.used, rc != 0);
  }
  sj_oracle_unlock();

  if (want_dump) {
    sj_oracle_dump_chunk_file(seq, hash, is_bc, NULL, buf, len);
  }
}

SJ_ORACLE_UNUSED
static void sj_oracle_log_loadfile(const char *filename, int rc, const char *err)
{
  char san_err[SJ_ORACLE_MAX_ERR_LOG];
  char line[6144];
  SjOracleJBuf jb;
  uint64_t seq;

  if (!sj_oracle_wants(SJ_ORACLE_EV_LOAD)) return;

  san_err[0] = '\0';
  if (rc != 0 && err) {
    sj_oracle_sanitize_err(err, san_err, sizeof(san_err));
  }
  if (!sj_oracle_filter_match2(filename, (rc != 0) ? san_err : NULL)) return;

  sj_oracle_lock();
  g_sj_oracle.stat_loads++;
  sj_oracle_fold_tick_locked(2ULL,
      sj_oracle_fnv1a64(filename ? filename : "", filename ? strlen(filename) : 0u),
      (uint64_t)(uint32_t)rc);
  seq = ++g_sj_oracle.seq;
  jb.data = line; jb.used = 0; jb.cap = sizeof(line);
  sj_jbuf_puts(&jb, "{\"seq\":");
  sj_jbuf_put_u64(&jb, seq);
  sj_jbuf_puts(&jb, ",\"ev\":\"LOADFILE\",\"filename\":");
  sj_jbuf_put_json_str(&jb, filename ? filename : "<stdin>", SJ_ORACLE_MAX_NAME_LOG);
  sj_jbuf_puts(&jb, ",\"rc\":");
  sj_jbuf_put_i64(&jb, (int64_t)rc);
  if (rc != 0) {
    sj_jbuf_puts(&jb, ",\"err\":");
    sj_jbuf_put_json_str(&jb, san_err[0] ? san_err : "<unknown>", SJ_ORACLE_MAX_ERR_LOG);
  }
  sj_jbuf_puts(&jb, "}\n");
  sj_oracle_emit_locked(jb.data, jb.used, rc != 0);
  sj_oracle_unlock();
}

SJ_ORACLE_UNUSED
static void sj_oracle_log_pcall_in(int depth, int nargs, int nresults, int errfunc)
{
  char line[256];
  SjOracleJBuf jb;
  uint64_t seq;

  if (!sj_oracle_wants(SJ_ORACLE_EV_PCALL)) return;
  if (g_sj_oracle.filter[0] != '\0') return;

  sj_oracle_lock();
  seq = ++g_sj_oracle.seq;
  jb.data = line; jb.used = 0; jb.cap = sizeof(line);
  sj_jbuf_puts(&jb, "{\"seq\":");
  sj_jbuf_put_u64(&jb, seq);
  sj_jbuf_puts(&jb, ",\"ev\":\"PCALL_IN\",\"depth\":");
  sj_jbuf_put_i64(&jb, (int64_t)depth);
  sj_jbuf_puts(&jb, ",\"nargs\":");
  sj_jbuf_put_i64(&jb, (int64_t)nargs);
  sj_jbuf_puts(&jb, ",\"nresults\":");
  sj_jbuf_put_i64(&jb, (int64_t)nresults);
  sj_jbuf_puts(&jb, ",\"errfunc\":");
  sj_jbuf_put_i64(&jb, (int64_t)errfunc);
  sj_jbuf_puts(&jb, "}\n");
  sj_oracle_emit_locked(jb.data, jb.used, 0);
  sj_oracle_unlock();
}

SJ_ORACLE_UNUSED
static void sj_oracle_log_pcall_out_ex(void *L, const SjOracleLuaApi *api,
                                       int depth, int nargs, int nresults, int errfunc,
                                       int rc, const char *err, int top_ret_type)
{
  char san_err[SJ_ORACLE_MAX_ERR_LOG];
  char line[8192];
  SjOracleJBuf jb;
  uint64_t seq;
  int want_pcall = sj_oracle_wants(SJ_ORACLE_EV_PCALL);
  int want_tick = sj_oracle_wants(SJ_ORACLE_EV_TICK);

  if (!want_pcall && !want_tick) return;

  san_err[0] = '\0';
  if (rc != 0 && err) {
    sj_oracle_sanitize_err(err, san_err, sizeof(san_err));
  }

  /* Fold rolling state checksum on top-level pcall completion for TICK checkpoints */
  if (want_tick && depth == 1) {
    uint64_t ret_sig = (uint64_t)(uint32_t)(top_ret_type + 16);
    if (rc == 0 && L && api && api->gettop && api->gettop(L) > 0) {
      if (top_ret_type == SJ_ORACLE_TBOOLEAN && api->toboolean) {
        ret_sig = (ret_sig << 8) | (uint64_t)(api->toboolean(L, -1) ? 1u : 0u);
      } else if (top_ret_type == SJ_ORACLE_TSTRING && api->tolstring) {
        size_t slen = 0;
        const char *s = api->tolstring(L, -1, &slen);
        if (s) ret_sig ^= sj_oracle_fnv1a64(s, slen);
      } else if (top_ret_type == SJ_ORACLE_TNUMBER && api->tonumber) {
        double dv = api->tonumber(L, -1);
        uint64_t bits = 0;
        if (dv == 0.0) dv = 0.0; /* normalize -0.0 */
        memcpy(&bits, &dv, sizeof(bits));
        ret_sig ^= bits;
      }
    }
    sj_oracle_lock();
    g_sj_oracle.stat_pcalls++;
    sj_oracle_fold_tick_locked(3ULL,
        ((uint64_t)(uint32_t)rc << 32) | (uint64_t)(uint32_t)nargs, ret_sig);
    if (g_sj_oracle.tick_every > 0 &&
        (g_sj_oracle.stat_pcalls % g_sj_oracle.tick_every) == 0ULL) {
      sj_oracle_emit_tick_locked("pcall");
    }
    sj_oracle_unlock();
  }

  if (!want_pcall) return;
  if (g_sj_oracle.filter[0] != '\0') {
    if (rc == 0 || !sj_oracle_filter_match2(san_err, NULL)) return;
  }

  /* Format bt/locals BEFORE taking g_sj_oracle.lock so Lua API never runs under lock. */
  {
    char forensics[4096];
    SjOracleJBuf fjb;
    fjb.data = forensics; fjb.used = 0; fjb.cap = sizeof(forensics);
    if (rc != 0 && L && api) {
      sj_oracle_append_forensics(&fjb, L, api);
    }
    forensics[fjb.used] = '\0';

    sj_oracle_lock();
    seq = ++g_sj_oracle.seq;
    jb.data = line; jb.used = 0; jb.cap = sizeof(line);
    sj_jbuf_puts(&jb, "{\"seq\":");
    sj_jbuf_put_u64(&jb, seq);
    sj_jbuf_puts(&jb, ",\"ev\":\"PCALL_OUT\",\"depth\":");
    sj_jbuf_put_i64(&jb, (int64_t)depth);
    sj_jbuf_puts(&jb, ",\"nargs\":");
    sj_jbuf_put_i64(&jb, (int64_t)nargs);
    sj_jbuf_puts(&jb, ",\"nresults\":");
    sj_jbuf_put_i64(&jb, (int64_t)nresults);
    sj_jbuf_puts(&jb, ",\"errfunc\":");
    sj_jbuf_put_i64(&jb, (int64_t)errfunc);
    sj_jbuf_puts(&jb, ",\"rc\":");
    sj_jbuf_put_i64(&jb, (int64_t)rc);
    if (rc != 0) {
      sj_jbuf_puts(&jb, ",\"err\":");
      sj_jbuf_put_json_str(&jb, san_err[0] ? san_err : "<unknown>", SJ_ORACLE_MAX_ERR_LOG);
      if (fjb.used > 0) sj_jbuf_puts(&jb, forensics);
    }
    sj_jbuf_puts(&jb, "}\n");
    sj_oracle_emit_locked(jb.data, jb.used, rc != 0);
    sj_oracle_unlock();
  }
}

SJ_ORACLE_UNUSED
static void sj_oracle_log_error_ex(void *L, const SjOracleLuaApi *api,
                                   int depth, const char *msg)
{
  char san_msg[SJ_ORACLE_MAX_ERR_LOG];
  char forensics[4096];
  char line[8192];
  SjOracleJBuf jb, fjb;
  uint64_t seq;

  if (!sj_oracle_wants(SJ_ORACLE_EV_ERR)) return;

  san_msg[0] = '\0';
  if (msg) sj_oracle_sanitize_err(msg, san_msg, sizeof(san_msg));
  if (!sj_oracle_filter_match2(san_msg, NULL)) return;

  fjb.data = forensics; fjb.used = 0; fjb.cap = sizeof(forensics);
  if (L && api) sj_oracle_append_forensics(&fjb, L, api);
  forensics[fjb.used] = '\0';

  sj_oracle_lock();
  g_sj_oracle.stat_errs++;
  sj_oracle_fold_tick_locked(4ULL, (uint64_t)(uint32_t)depth,
      sj_oracle_fnv1a64(san_msg, strlen(san_msg)));
  seq = ++g_sj_oracle.seq;
  jb.data = line; jb.used = 0; jb.cap = sizeof(line);
  sj_jbuf_puts(&jb, "{\"seq\":");
  sj_jbuf_put_u64(&jb, seq);
  sj_jbuf_puts(&jb, ",\"ev\":\"ERROR\",\"depth\":");
  sj_jbuf_put_i64(&jb, (int64_t)depth);
  sj_jbuf_puts(&jb, ",\"msg\":");
  sj_jbuf_put_json_str(&jb, san_msg[0] ? san_msg : "<non-string>", SJ_ORACLE_MAX_ERR_LOG);
  if (fjb.used > 0) sj_jbuf_puts(&jb, forensics);
  sj_jbuf_puts(&jb, "}\n");
  sj_oracle_emit_locked(jb.data, jb.used, 1);
  sj_oracle_unlock();
}

SJ_ORACLE_UNUSED
static void sj_oracle_log_call(int is_out, int depth, int nargs, int nresults)
{
  char line[256];
  SjOracleJBuf jb;
  uint64_t seq;

  if (!sj_oracle_wants(SJ_ORACLE_EV_CALL)) return;
  if (g_sj_oracle.filter[0] != '\0') return;

  sj_oracle_lock();
  if (!is_out) g_sj_oracle.stat_calls++;
  seq = ++g_sj_oracle.seq;
  jb.data = line; jb.used = 0; jb.cap = sizeof(line);
  sj_jbuf_puts(&jb, "{\"seq\":");
  sj_jbuf_put_u64(&jb, seq);
  sj_jbuf_puts(&jb, is_out ? ",\"ev\":\"CALL_OUT\",\"depth\":" : ",\"ev\":\"CALL_IN\",\"depth\":");
  sj_jbuf_put_i64(&jb, (int64_t)depth);
  sj_jbuf_puts(&jb, ",\"nargs\":");
  sj_jbuf_put_i64(&jb, (int64_t)nargs);
  sj_jbuf_puts(&jb, ",\"nresults\":");
  sj_jbuf_put_i64(&jb, (int64_t)nresults);
  sj_jbuf_puts(&jb, "}\n");
  sj_oracle_emit_locked(jb.data, jb.used, 0);
  sj_oracle_unlock();
}

SJ_ORACLE_UNUSED
static void sj_oracle_log_dump(const void *buf, size_t len, int rc)
{
  uint64_t hash;
  char line[512];
  SjOracleJBuf jb;
  uint64_t seq;
  int want_log = sj_oracle_wants(SJ_ORACLE_EV_DUMP);
  int want_dump = g_sj_oracle.has_dump;

  if (!want_log && !want_dump) return;
  hash = sj_oracle_fnv1a64(buf ? buf : "", buf ? len : 0u);

  sj_oracle_lock();
  seq = ++g_sj_oracle.seq;
  if (want_log && g_sj_oracle.filter[0] == '\0') {
    jb.data = line; jb.used = 0; jb.cap = sizeof(line);
    sj_jbuf_puts(&jb, "{\"seq\":");
    sj_jbuf_put_u64(&jb, seq);
    sj_jbuf_puts(&jb, ",\"ev\":\"DUMP\",\"len\":");
    sj_jbuf_put_u64(&jb, (uint64_t)len);
    sj_jbuf_puts(&jb, ",\"hash\":\"");
    sj_jbuf_put_hex64(&jb, hash);
    sj_jbuf_puts(&jb, "\",\"rc\":");
    sj_jbuf_put_i64(&jb, (int64_t)rc);
    sj_jbuf_puts(&jb, "}\n");
    sj_oracle_emit_locked(jb.data, jb.used, 0);
  }
  sj_oracle_unlock();

  if (want_dump && rc == 0 && buf && len > 0 && g_sj_oracle.filter[0] == '\0') {
    sj_oracle_dump_chunk_file(seq, hash, 1, "dump", buf, len);
  }
}

SJ_ORACLE_UNUSED
static void sj_oracle_log_field(int is_set, const char *key, int lua_type_id)
{
  char line[1024];
  SjOracleJBuf jb;
  uint64_t seq;

  if (!sj_oracle_wants(SJ_ORACLE_EV_FIELD)) return;
  if (!sj_oracle_filter_match2(key, NULL)) return;

  sj_oracle_lock();
  seq = ++g_sj_oracle.seq;
  jb.data = line; jb.used = 0; jb.cap = sizeof(line);
  sj_jbuf_puts(&jb, "{\"seq\":");
  sj_jbuf_put_u64(&jb, seq);
  sj_jbuf_puts(&jb, is_set ? ",\"ev\":\"SETFIELD\",\"key\":" : ",\"ev\":\"GETFIELD\",\"key\":");
  sj_jbuf_put_json_str(&jb, key ? key : "", SJ_ORACLE_MAX_KEY_LOG);
  sj_jbuf_puts(&jb, ",\"val_type\":\"");
  sj_jbuf_puts(&jb, sj_oracle_type_name(lua_type_id));
  sj_jbuf_puts(&jb, "\"}\n");
  sj_oracle_emit_locked(jb.data, jb.used, 0);
  sj_oracle_unlock();
}

SJ_ORACLE_UNUSED
static void sj_oracle_log_compat_fenv(int is_set, int target_type, int rc)
{
  char line[256];
  SjOracleJBuf jb;
  uint64_t seq;

  if (!sj_oracle_wants(SJ_ORACLE_EV_COMPAT)) return;
  if (g_sj_oracle.filter[0] != '\0') return;

  sj_oracle_lock();
  seq = ++g_sj_oracle.seq;
  jb.data = line; jb.used = 0; jb.cap = sizeof(line);
  sj_jbuf_puts(&jb, "{\"seq\":");
  sj_jbuf_put_u64(&jb, seq);
  sj_jbuf_puts(&jb, is_set ? ",\"ev\":\"SETFENV\",\"target_type\":\"" : ",\"ev\":\"GETFENV\",\"target_type\":\"");
  sj_jbuf_puts(&jb, sj_oracle_type_name(target_type));
  sj_jbuf_puts(&jb, "\",\"rc\":");
  sj_jbuf_put_i64(&jb, (int64_t)rc);
  sj_jbuf_puts(&jb, "}\n");
  sj_oracle_emit_locked(jb.data, jb.used, 0);
  sj_oracle_unlock();
}

SJ_ORACLE_UNUSED
static void sj_oracle_log_compat_mt(int is_set, int target_type, int rc)
{
  char line[256];
  SjOracleJBuf jb;
  uint64_t seq;

  if (!sj_oracle_wants(SJ_ORACLE_EV_COMPAT)) return;
  if (g_sj_oracle.filter[0] != '\0') return;

  sj_oracle_lock();
  seq = ++g_sj_oracle.seq;
  jb.data = line; jb.used = 0; jb.cap = sizeof(line);
  sj_jbuf_puts(&jb, "{\"seq\":");
  sj_jbuf_put_u64(&jb, seq);
  sj_jbuf_puts(&jb, is_set ? ",\"ev\":\"SETMT\",\"target_type\":\"" : ",\"ev\":\"GETMT\",\"target_type\":\"");
  sj_jbuf_puts(&jb, sj_oracle_type_name(target_type));
  sj_jbuf_puts(&jb, "\",\"rc\":");
  sj_jbuf_put_i64(&jb, (int64_t)rc);
  sj_jbuf_puts(&jb, "}\n");
  sj_oracle_emit_locked(jb.data, jb.used, 0);
  sj_oracle_unlock();
}

SJ_ORACLE_UNUSED
static void sj_oracle_log_compat_resume(int is_out, int nargs, int rc, const char *err)
{
  char san_err[SJ_ORACLE_MAX_ERR_LOG];
  char line[3072];
  SjOracleJBuf jb;
  uint64_t seq;

  if (!sj_oracle_wants(SJ_ORACLE_EV_COMPAT)) return;
  san_err[0] = '\0';
  if (is_out && rc > 1 && err) sj_oracle_sanitize_err(err, san_err, sizeof(san_err));
  if (g_sj_oracle.filter[0] != '\0') {
    if (!is_out || rc <= 1 || !sj_oracle_filter_match2(san_err, NULL)) return;
  }

  sj_oracle_lock();
  seq = ++g_sj_oracle.seq;
  jb.data = line; jb.used = 0; jb.cap = sizeof(line);
  sj_jbuf_puts(&jb, "{\"seq\":");
  sj_jbuf_put_u64(&jb, seq);
  sj_jbuf_puts(&jb, is_out ? ",\"ev\":\"RESUME_OUT\",\"nargs\":" : ",\"ev\":\"RESUME_IN\",\"nargs\":");
  sj_jbuf_put_i64(&jb, (int64_t)nargs);
  if (is_out) {
    sj_jbuf_puts(&jb, ",\"rc\":");
    sj_jbuf_put_i64(&jb, (int64_t)rc);
    if (rc > 1) {
      sj_jbuf_puts(&jb, ",\"err\":");
      sj_jbuf_put_json_str(&jb, san_err[0] ? san_err : "<unknown>", SJ_ORACLE_MAX_ERR_LOG);
    }
  }
  sj_jbuf_puts(&jb, "}\n");
  sj_oracle_emit_locked(jb.data, jb.used, is_out && rc > 1);
  sj_oracle_unlock();
}

SJ_ORACLE_UNUSED
static void sj_oracle_log_compat_gc(int what, int data, int rc)
{
  char line[256];
  SjOracleJBuf jb;
  uint64_t seq;
  int want_compat = sj_oracle_wants(SJ_ORACLE_EV_COMPAT);
  int want_tick = sj_oracle_wants(SJ_ORACLE_EV_TICK);

  if (want_tick && what == 2 /* LUA_GCCOLLECT */) {
    sj_oracle_lock();
    sj_oracle_emit_tick_locked("gc_collect");
    sj_oracle_unlock();
  }

  if (!want_compat) return;
  if (g_sj_oracle.filter[0] != '\0') return;
  /* Skip high-frequency LUA_GCSTEP/COUNT noise unless explicit, keep state transitions */
  if (what == 3 || what == 4) return;

  sj_oracle_lock();
  seq = ++g_sj_oracle.seq;
  jb.data = line; jb.used = 0; jb.cap = sizeof(line);
  sj_jbuf_puts(&jb, "{\"seq\":");
  sj_jbuf_put_u64(&jb, seq);
  sj_jbuf_puts(&jb, ",\"ev\":\"GC\",\"what\":\"");
  sj_jbuf_puts(&jb, sj_oracle_gc_what_name(what));
  sj_jbuf_puts(&jb, "\",\"data\":");
  sj_jbuf_put_i64(&jb, (int64_t)data);
  sj_jbuf_puts(&jb, ",\"rc\":");
  sj_jbuf_put_i64(&jb, (int64_t)rc);
  sj_jbuf_puts(&jb, "}\n");
  sj_oracle_emit_locked(jb.data, jb.used, 0);
  sj_oracle_unlock();
}

SJ_ORACLE_UNUSED
static void sj_oracle_log_compat_require(const char *modname, int ret_type)
{
  char line[1024];
  SjOracleJBuf jb;
  uint64_t seq;

  if (!sj_oracle_wants(SJ_ORACLE_EV_COMPAT)) return;
  if (!sj_oracle_filter_match2(modname, NULL)) return;

  sj_oracle_lock();
  seq = ++g_sj_oracle.seq;
  jb.data = line; jb.used = 0; jb.cap = sizeof(line);
  sj_jbuf_puts(&jb, "{\"seq\":");
  sj_jbuf_put_u64(&jb, seq);
  sj_jbuf_puts(&jb, ",\"ev\":\"REQUIRE\",\"name\":");
  sj_jbuf_put_json_str(&jb, modname ? modname : "?", SJ_ORACLE_MAX_NAME_LOG);
  sj_jbuf_puts(&jb, ",\"ret_type\":\"");
  sj_jbuf_puts(&jb, sj_oracle_type_name(ret_type));
  sj_jbuf_puts(&jb, "\"}\n");
  sj_oracle_emit_locked(jb.data, jb.used, 0);
  sj_oracle_unlock();
}

SJ_ORACLE_UNUSED
static void sj_oracle_log_hook(const char *what, const char *src, int line_no, const char *name)
{
  char line[1024];
  SjOracleJBuf jb;
  uint64_t seq;

  if (!sj_oracle_wants(SJ_ORACLE_EV_HOOK)) return;
  if (g_sj_oracle.hook_filter[0] != '\0') {
    if (!src || strstr(src, g_sj_oracle.hook_filter) == NULL) return;
  } else if (g_sj_oracle.filter[0] != '\0') {
    if (!src || strstr(src, g_sj_oracle.filter) == NULL) return;
  }

  sj_oracle_lock();
  seq = ++g_sj_oracle.seq;
  jb.data = line; jb.used = 0; jb.cap = sizeof(line);
  sj_jbuf_puts(&jb, "{\"seq\":");
  sj_jbuf_put_u64(&jb, seq);
  sj_jbuf_puts(&jb, ",\"ev\":\"HOOK\",\"what\":");
  sj_jbuf_put_json_str(&jb, what ? what : "?", 16);
  sj_jbuf_puts(&jb, ",\"src\":");
  sj_jbuf_put_json_str(&jb, src ? src : "?", SJ_ORACLE_MAX_NAME_LOG);
  sj_jbuf_puts(&jb, ",\"line\":");
  sj_jbuf_put_i64(&jb, (int64_t)line_no);
  if (name && name[0]) {
    sj_jbuf_puts(&jb, ",\"name\":");
    sj_jbuf_put_json_str(&jb, name, 64);
  }
  sj_jbuf_puts(&jb, "}\n");
  sj_oracle_emit_locked(jb.data, jb.used, 0);
  sj_oracle_unlock();
}

/* --- StarveJIT-side Diagnostic Overlay Channel (always overlay:true) ----- */

SJ_ORACLE_UNUSED
static void sj_oracle_log_overlay_reentry(const char *api_name, uint32_t last_trace,
                                          const char *last_loc, void *L,
                                          const SjOracleLuaApi *api)
{
  static uint32_t s_prev_trace = 0xffffffffu;
  static uint32_t s_repeat_cnt = 0u;
  char forensics[2048];
  char line[4096];
  SjOracleJBuf jb, fjb;
  uint64_t seq;

  if (!sj_oracle_wants(SJ_ORACLE_EV_OVERLAY)) return;

  /* Deduplicate rapid bursts from the same trace while always recording every
     distinct trace re-entrancy (and first occurrence of each). */
  sj_oracle_lock();
  if (last_trace == s_prev_trace) {
    s_repeat_cnt++;
    if (s_repeat_cnt > 2u) {
      sj_oracle_unlock();
      return;
    }
  } else {
    s_prev_trace = last_trace;
    s_repeat_cnt = 1u;
  }
  sj_oracle_unlock();

  fjb.data = forensics; fjb.used = 0; fjb.cap = sizeof(forensics);
  if (L && api) sj_oracle_append_forensics(&fjb, L, api);
  forensics[fjb.used] = '\0';

  sj_oracle_lock();
  seq = ++g_sj_oracle.seq;
  jb.data = line; jb.used = 0; jb.cap = sizeof(line);
  sj_jbuf_puts(&jb, "{\"seq\":");
  sj_jbuf_put_u64(&jb, seq);
  sj_jbuf_puts(&jb, ",\"ev\":\"SJ_REENTRY\",\"overlay\":true,\"api\":");
  sj_jbuf_put_json_str(&jb, api_name ? api_name : "?", 32);
  sj_jbuf_puts(&jb, ",\"last_trace\":");
  sj_jbuf_put_u64(&jb, (uint64_t)last_trace);
  sj_jbuf_puts(&jb, ",\"last_loc\":");
  sj_jbuf_put_json_str(&jb, last_loc ? last_loc : "", 128);
  if (fjb.used > 0) sj_jbuf_puts(&jb, forensics);
  sj_jbuf_puts(&jb, "}\n");
  sj_oracle_emit_locked(jb.data, jb.used, 0);
  sj_oracle_unlock();
}

SJ_ORACLE_UNUSED
static void sj_oracle_log_overlay_trace(const char *kind, int traceno,
                                        const char *src, int line_no,
                                        const char *detail)
{
  char line[1024];
  SjOracleJBuf jb;
  uint64_t seq;

  if (!sj_oracle_wants(SJ_ORACLE_EV_OVERLAY)) return;

  sj_oracle_lock();
  seq = ++g_sj_oracle.seq;
  jb.data = line; jb.used = 0; jb.cap = sizeof(line);
  sj_jbuf_puts(&jb, "{\"seq\":");
  sj_jbuf_put_u64(&jb, seq);
  sj_jbuf_puts(&jb, ",\"ev\":\"SJ_JIT_TRACE\",\"overlay\":true,\"kind\":");
  sj_jbuf_put_json_str(&jb, kind ? kind : "?", 24);
  sj_jbuf_puts(&jb, ",\"trace\":");
  sj_jbuf_put_i64(&jb, (int64_t)traceno);
  if (src && src[0]) {
    sj_jbuf_puts(&jb, ",\"src\":");
    sj_jbuf_put_json_str(&jb, src, 128);
    sj_jbuf_puts(&jb, ",\"line\":");
    sj_jbuf_put_i64(&jb, (int64_t)line_no);
  }
  if (detail && detail[0]) {
    sj_jbuf_puts(&jb, ",\"detail\":");
    sj_jbuf_put_json_str(&jb, detail, 128);
  }
  sj_jbuf_puts(&jb, "}\n");
  sj_oracle_emit_locked(jb.data, jb.used, 0);
  sj_oracle_unlock();
}

SJ_ORACLE_UNUSED
static void sj_oracle_log_overlay_exit(int traceno, int exitno)
{
  char line[256];
  SjOracleJBuf jb;
  uint64_t seq;

  if (!sj_oracle_wants(SJ_ORACLE_EV_OVERLAY) || !g_sj_oracle.overlay_exits) return;

  sj_oracle_lock();
  seq = ++g_sj_oracle.seq;
  jb.data = line; jb.used = 0; jb.cap = sizeof(line);
  sj_jbuf_puts(&jb, "{\"seq\":");
  sj_jbuf_put_u64(&jb, seq);
  sj_jbuf_puts(&jb, ",\"ev\":\"SJ_JIT_EXIT\",\"overlay\":true,\"trace\":");
  sj_jbuf_put_i64(&jb, (int64_t)traceno);
  sj_jbuf_puts(&jb, ",\"exit\":");
  sj_jbuf_put_i64(&jb, (int64_t)exitno);
  sj_jbuf_puts(&jb, "}\n");
  sj_oracle_emit_locked(jb.data, jb.used, 0);
  sj_oracle_unlock();
}

#endif /* STARVEJIT_DST_ORACLE_TRACE_H */
