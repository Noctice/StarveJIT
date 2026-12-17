/* Save a possible hardware fault for the no-dump case. First-chance
 * exceptions may be handled by DST. They are never evidence of a crash
 * unless the observer also sees the process exit with this status. */
#ifndef SJ_WIN_CRASH_H
#define SJ_WIN_CRASH_H
#include <windows.h>
#include "sj_telemetry.h"

static SJSharedTelemetry *g_sj_telem;
static PVOID g_sj_exception_observer;

typedef uint32_t (*sj_trace_lookup_fn)(uint64_t pc, char *loc, size_t loc_sz);
static sj_trace_lookup_fn g_sj_trace_lookup;

static void sj_format_event_name(wchar_t *out, const wchar_t *prefix, DWORD pid)
{
  size_t i = 0;
  wchar_t digits[16];
  size_t nd = 0;
  while (prefix[i]) {
    out[i] = prefix[i];
    i++;
  }
  if (!pid) {
    digits[nd++] = L'0';
  } else {
    while (pid && nd < 16) {
      digits[nd++] = (wchar_t)(L'0' + (pid % 10u));
      pid /= 10u;
    }
  }
  while (nd > 0) out[i++] = digits[--nd];
  out[i] = 0;
}

static void sj_capture_rip_mcode(SJSharedTelemetry *t)
{
  MEMORY_BASIC_INFORMATION mbi;
  uintptr_t rip = (uintptr_t)t->crash_rip;
  t->crash_mcode_len = 0;
  t->crash_mcode_off = 0;
  if (rip < 0x10000u) return;
  if (VirtualQuery((LPCVOID)rip, &mbi, sizeof(mbi)) != sizeof(mbi)) return;
  if (mbi.State != MEM_COMMIT || (mbi.Protect & (PAGE_GUARD | PAGE_NOACCESS))) return;
  {
    DWORD p = mbi.Protect & 0xffu;
    if (p != PAGE_EXECUTE_READ && p != PAGE_EXECUTE_READWRITE &&
        p != PAGE_EXECUTE_WRITECOPY && p != PAGE_READONLY &&
        p != PAGE_READWRITE && p != PAGE_WRITECOPY)
      return;
  }
  {
    uintptr_t rbase = (uintptr_t)mbi.BaseAddress;
    uintptr_t rend = rbase + mbi.RegionSize;
    uintptr_t lo = (rip > rbase + 16u) ? (rip - 16u) : rbase;
    uintptr_t hi = (rend > rip + 16u) ? (rip + 16u) : rend;
    if (hi > lo) {
      size_t avail = hi - lo;
      if (avail > SJ_TELEMETRY_MAX_MCODE) avail = SJ_TELEMETRY_MAX_MCODE;
      memcpy(t->crash_mcode, (const void *)lo, avail);
      t->crash_mcode_len = (uint32_t)avail;
      t->crash_mcode_off = (int32_t)((intptr_t)lo - (intptr_t)rip);
    }
  }
}

static LONG CALLBACK sj_observe_exception(EXCEPTION_POINTERS *ep)
{
  static volatile LONG busy;
  static volatile LONG crash_claimed;
  static volatile LONG jit_dump_requested;
  static volatile ULONGLONG first_fault_tick;
  SJSharedTelemetry *t = g_sj_telem;
  DWORD code;
  uint32_t rkind = 0;
  ULONGLONG now_tick;
  if (!t || !ep || !ep->ExceptionRecord || !ep->ContextRecord)
    return EXCEPTION_CONTINUE_SEARCH;
  code = ep->ExceptionRecord->ExceptionCode;
  switch (code) {
  case EXCEPTION_ACCESS_VIOLATION:
  case EXCEPTION_IN_PAGE_ERROR:
  case EXCEPTION_ILLEGAL_INSTRUCTION:
  case EXCEPTION_PRIV_INSTRUCTION:
  case EXCEPTION_INT_DIVIDE_BY_ZERO:
  case EXCEPTION_FLT_DIVIDE_BY_ZERO:
  case EXCEPTION_STACK_OVERFLOW:
    break;
  default:
    return EXCEPTION_CONTINUE_SEARCH;
  }
  if (InterlockedCompareExchange(&busy, 1, 0) != 0)
    return EXCEPTION_CONTINUE_SEARCH;
  /* Preserve the first fatal exception if a secondary/nested fault fires
   * during SEH unwind or teardown (e.g. recursive AV). Never clear
   * t->crash_recorded back to 0 once set. Only allow replacement if an
   * earlier non-JIT first-chance exception was genuinely recovered and
   * the process kept running for >5s. */
  now_tick = GetTickCount64();
  if (InterlockedCompareExchange(&crash_claimed, 1, 0) != 0) {
    if (jit_dump_requested || (now_tick - first_fault_tick) < 5000ULL) {
      InterlockedExchange(&busy, 0);
      return EXCEPTION_CONTINUE_SEARCH;
    }
  }
  first_fault_tick = now_tick;
  {
    const CONTEXT *c = ep->ContextRecord;
    t->crash_signal = code;
    if ((code == EXCEPTION_ACCESS_VIOLATION || code == EXCEPTION_IN_PAGE_ERROR) &&
        ep->ExceptionRecord->NumberParameters >= 2) {
      t->crash_si_code = (int32_t)ep->ExceptionRecord->ExceptionInformation[0];
      t->crash_fault_addr = (uint64_t)ep->ExceptionRecord->ExceptionInformation[1];
    } else {
      t->crash_si_code = -1;
      t->crash_fault_addr = 0;
    }
    t->crash_rip = c->Rip;
    t->crash_rsp = c->Rsp;
    t->crash_rbp = c->Rbp;
    t->crash_tid = GetCurrentThreadId();
    t->crash_ep = (uint64_t)(uintptr_t)ep;
    t->crash_regs[0]  = c->Rax;
    t->crash_regs[1]  = c->Rbx;
    t->crash_regs[2]  = c->Rcx;
    t->crash_regs[3]  = c->Rdx;
    t->crash_regs[4]  = c->Rsi;
    t->crash_regs[5]  = c->Rdi;
    t->crash_regs[6]  = c->R8;
    t->crash_regs[7]  = c->R9;
    t->crash_regs[8]  = c->R10;
    t->crash_regs[9]  = c->R11;
    t->crash_regs[10] = c->R12;
    t->crash_regs[11] = c->R13;
    t->crash_regs[12] = c->R14;
    t->crash_regs[13] = c->R15;
    t->crash_has_regs = 1;
    t->crash_trace_no = 0;
    t->crash_trace_loc[0] = '\0';
    if (code != EXCEPTION_STACK_OVERFLOW)
      sj_capture_rip_mcode(t);
    else {
      t->crash_mcode_len = 0;
      t->crash_mcode_off = 0;
    }
    t->crash_bt[0] = t->crash_rip;
    t->crash_bt_len = 1;
    /* Some runtimes unwind across KiUserExceptionDispatcher. Never
     * include frames from the observer or guess an arbitrary stack slot. */
    if (code != EXCEPTION_STACK_OVERFLOW) {
      void *frames[SJ_TELEMETRY_MAX_BT + 8];
      USHORT n = CaptureStackBackTrace(0, SJ_TELEMETRY_MAX_BT + 8, frames, NULL);
      USHORT i = 0;
      while (i < n && (uintptr_t)frames[i] != t->crash_rip) ++i;
      while (++i < n && t->crash_bt_len < SJ_TELEMETRY_MAX_BT)
        t->crash_bt[t->crash_bt_len++] = (uintptr_t)frames[i];
    }
    /* Publish core crash telemetry before optional JIT trace enrichment so
     * crash_rip/regs/bt are never lost if a corrupted heap faults during lookup. */
    MemoryBarrier();
    sj_telem_store_release_u32(&t->crash_recorded, 1u);

    rkind = sj_telemetry_range_kind(t, t->crash_rip);
    if ((rkind == 0 || rkind == SJ_RANGE_TRACE_MCODE || rkind == SJ_RANGE_ESTUB) &&
        g_sj_trace_lookup && code != EXCEPTION_STACK_OVERFLOW) {
      MEMORY_BASIC_INFORMATION mbi;
      int allow_lookup = (rkind != 0);
      int has_mbi = 0;
      /* Gate unknown-range lookup on MEM_PRIVATE committed pages (JIT mcode slabs)
       * so ordinary DLL/EXE faults never inspect LuaJIT trace tables. */
      if (rkind == 0 && (uintptr_t)t->crash_rip >= 0x10000u &&
          VirtualQuery((LPCVOID)(uintptr_t)t->crash_rip, &mbi, sizeof(mbi)) == sizeof(mbi) &&
          mbi.State == MEM_COMMIT && mbi.Type == MEM_PRIVATE) {
        allow_lookup = 1;
        has_mbi = 1;
      }
      if (allow_lookup) {
        uint32_t tno = g_sj_trace_lookup(t->crash_rip, t->crash_trace_loc,
                                         sizeof(t->crash_trace_loc));
        t->crash_trace_no = tno;
        if (rkind == 0 && tno != 0) {
          /* Sessions >8 MiB (>64 slabs) can overflow SJ_TELEMETRY_MAX_RANGES.
           * Promote matched trace PCs so out-of-proc minidump + region work. */
          rkind = SJ_RANGE_TRACE_MCODE;
          if (has_mbi && mbi.RegionSize) {
            uint32_t slot = t->num_ranges;
            int append = (slot < SJ_TELEMETRY_MAX_RANGES);
            if (!append) slot = SJ_TELEMETRY_MAX_RANGES - 1u;
            t->ranges[slot].base = (uint64_t)(uintptr_t)mbi.BaseAddress;
            t->ranges[slot].size = (uint64_t)mbi.RegionSize;
            t->ranges[slot].kind = SJ_RANGE_TRACE_MCODE;
            t->ranges[slot].pad = 0;
            if (append) sj_telem_store_release_u32(&t->num_ranges, slot + 1u);
          }
        }
        MemoryBarrier();
      }
    }
    /* JIT/trampoline mcode lacks .pdata unwind info, so Windows x64 SEH often
     * terminates without invoking Klei's SEH handler to write a .dmp. Ask the
     * out-of-process reporter to capture a live minidump before returning
     * EXCEPTION_CONTINUE_SEARCH (never replacing Klei's SEH handler). */
    if (rkind != 0 && code != EXCEPTION_STACK_OVERFLOW &&
        !InterlockedExchange(&jit_dump_requested, 1)) {
      wchar_t req_name[64], ack_name[64];
      DWORD pid = GetCurrentProcessId();
      HANDLE req;
      sj_format_event_name(req_name, L"Local\\StarveJITCrashReq_", pid);
      req = OpenEventW(EVENT_MODIFY_STATE, FALSE, req_name);
      if (req) {
        HANDLE ack;
        sj_format_event_name(ack_name, L"Local\\StarveJITCrashAck_", pid);
        ack = OpenEventW(SYNCHRONIZE, FALSE, ack_name);
        SetEvent(req);
        if (ack) {
          WaitForSingleObject(ack, 2000);
          CloseHandle(ack);
        }
        CloseHandle(req);
      }
    }
  }
  InterlockedExchange(&busy, 0);
  return EXCEPTION_CONTINUE_SEARCH;
}
#endif
