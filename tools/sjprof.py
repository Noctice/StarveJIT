#!/usr/bin/env python3
"""StarveJIT Advanced Profiler (SJProf) — Analyzer, Exporter, HTML UI & Live DST Driver.

Subcommands:
  report     <file.sjprof ...>   Print detailed CLI root-cause report (zones, spikes, Lua, JIT, GC, alloc)
  perfetto   <file.sjprof ...>   Export Chrome Trace / Perfetto JSON (supports Server+Client merge!)
  tracy      <file.sjprof ...>   Export native Tracy v0.15.0 (.tracy) capture via tracy-import-chrome
  flamegraph <file.sjprof ...>   Export offline interactive SVG flamegraph (lua, zones, or alloc)
  speedscope <file.sjprof>       Export Speedscope flamegraph JSON (sampled Lua + evented zones)
  html       <file.sjprof ...>   Generate self-contained interactive HTML5 timeline + flamegraph report
  run        <script.lua>        Profile a standalone Lua script via StarveJIT and analyze
  capture    [server|client|both] Live timed capture from DST via dst-debugger (dstd)
"""
from __future__ import annotations

from pathlib import Path
import sys

_TOOLS_DIR = str(Path(__file__).resolve().parent)
if _TOOLS_DIR not in sys.path:
    sys.path.insert(0, _TOOLS_DIR)

import sjprof_lib as _sjprof_lib  # noqa: E402
from sjprof_lib import (  # noqa: E402, F401
    ALLOC_TYPE_NAMES, CAT_NAMES, EVICT_STAGE_NAMES, EXIT_STATE_NAMES,
    FLUSH_REASON_NAMES, REC_OUTCOME_NAMES, ROOT_DIR, SJ_PROF_FLAG_COARSE_CPU,
    TRLINK_NAMES, VIRTUAL_TID_ALLOC_SAMP, VIRTUAL_TID_JIT_RECORD,
    VIRTUAL_TID_LUA_SAMPLER, VM_BUCKETS,
    AbortEntry, AllocSample, AsyncZone, Event, EvictRecord, FlushRecord,
    FrameRecord, JitRecSpan, ProfileData, Sample, TExitEntry, ThreadData,
    TraceMeta, ZoneStat,
    analyze_allocs, analyze_frames, analyze_samples, classify_lua_bucket,
    merge_zone_stats, parse_sjprof, format_report,
    export_flamegraph, export_html, export_perfetto, export_speedscope,
    export_tracy, find_tracy_import_chrome,
    _lua_quote, cmd_capture, cmd_run, main,
)

__all__ = _sjprof_lib.__all__

if __name__ == "__main__":
    raise SystemExit(main())
