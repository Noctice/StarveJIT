/* Cold-path telemetry shared by the Linux and Windows injectors.
 * The platform owns the lifetime of g_sj_telem. */
#ifndef SJ_TELEMETRY_VM_H
#define SJ_TELEMETRY_VM_H
#include "luajit.h"
#include "sj_telemetry.h"

static uint64_t g_sj_gc_ticks;

static void sj_telemetry_on_code_range(uint64_t base, uint64_t size, uint32_t kind)
{
  if (g_sj_telem)
    sj_telemetry_add_range(g_sj_telem, base, size, kind);
}

static void sj_telemetry_sync_lua(lua_State *L)
{
  SJRuntimeSnapshot snap;
  uint32_t i;
  if (!g_sj_telem || !L) return;
  if (!starvejit_get_runtime_snapshot(L, &snap)) return;
  g_sj_telem->gc_total_bytes = snap.gc_total_bytes;
  g_sj_telem->mcode_total_bytes = snap.mcode_total_bytes;
  g_sj_telem->mcode_free_bytes = snap.mcode_free_bytes;
  g_sj_telem->traces_compiled = snap.traces_compiled;
  g_sj_telem->traces_aborted = snap.traces_aborted;
  g_sj_telem->traces_flushed = snap.traces_flushed;
  g_sj_telem->live_traces = snap.live_traces;
  g_sj_telem->jit_flags = snap.jit_flags;
  g_sj_telem->mjit_enabled = snap.mjit_enabled;
  g_sj_telem->mjit_active = snap.mjit_active;
  g_sj_telem->mjit_compiled_funcs = snap.mjit_compiled_funcs;
  g_sj_telem->mjit_failed_funcs = snap.mjit_failed_funcs;
  g_sj_telem->mjit_mcode_bytes = snap.mjit_mcode_bytes;
  g_sj_telem->mjit_arenas = snap.mjit_arenas;
  g_sj_telem->last_trace_no = snap.last_trace_no;
  g_sj_telem->last_abort_code = snap.last_abort_code;
  sj_telemetry_copy_str(g_sj_telem->last_trace_loc,
                        sizeof(g_sj_telem->last_trace_loc),
                        snap.last_trace_loc);
  for (i = 0; i < snap.num_code_ranges && i < SJ_MAX_CODE_RANGES; i++) {
    sj_telemetry_add_range(g_sj_telem,
                           snap.code_ranges[i].base,
                           snap.code_ranges[i].size,
                           snap.code_ranges[i].kind);
  }
}

static void sj_telemetry_on_gc_tick(lua_State *L)
{
  uint64_t ticks;
  if (!g_sj_telem) return;
  ticks = ++g_sj_gc_ticks;
  g_sj_telem->tick_count = ticks;
  if ((ticks & 63ULL) == 1ULL)
    sj_telemetry_sync_lua(L);
}

static void sj_telemetry_record_panic(lua_State *L, const char *msg)
{
  if (!g_sj_telem) return;
  sj_telemetry_copy_str(g_sj_telem->panic_msg, sizeof(g_sj_telem->panic_msg),
                        msg ? msg : "(non-string)");
  sj_telemetry_sync_lua(L);
}

#endif
