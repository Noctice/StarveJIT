/* Save a possible hardware fault for the no-dump case. First-chance
 * exceptions may be handled by DST. They are never evidence of a crash
 * unless the observer also sees the process exit with this status. */
#ifndef SJ_WIN_CRASH_H
#define SJ_WIN_CRASH_H
#include <windows.h>
#include "sj_telemetry.h"

static SJSharedTelemetry *g_sj_telem;
static PVOID g_sj_exception_observer;

static LONG CALLBACK sj_observe_exception(EXCEPTION_POINTERS *ep)
{
  static volatile LONG busy;
  SJSharedTelemetry *t = g_sj_telem;
  DWORD code;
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
  if (!InterlockedExchange(&busy, 1)) {
    t->crash_recorded = 0;
    t->crash_signal = code;
    t->crash_rip = ep->ContextRecord->Rip;
    t->crash_rsp = ep->ContextRecord->Rsp;
    t->crash_rbp = ep->ContextRecord->Rbp;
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
    MemoryBarrier();
    t->crash_recorded = 1;
    InterlockedExchange(&busy, 0);
  }
  return EXCEPTION_CONTINUE_SEARCH;
}
#endif
