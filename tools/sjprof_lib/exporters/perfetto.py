"""Perfetto / Chrome Trace JSON & native Tracy v0.15.0 (.tracy) exporters."""
from __future__ import annotations

import json
import math
import os
import re
import shutil
import struct
import subprocess
import tempfile
from pathlib import Path
from typing import Any

from ..models import (
    CAT_NAMES,
    ProfileData,
    REC_OUTCOME_NAMES,
    ROOT_DIR,
    VIRTUAL_TID_JIT_RECORD,
    VIRTUAL_TID_LUA_SAMPLER,
)

# ---- Perfetto / Chrome Trace JSON Exporter (Single or Multi-Process) ------

def _safe_u32_tid(raw_tid: int, fallback: int) -> int:
    t = raw_tid if raw_tid > 0 else fallback
    if t >= 0x70000000:
        t = (t & 0x6FFFFFFF) or fallback
    return t


def export_perfetto(
    profs: list[ProfileData],
    out_path: str | Path,
    max_events: int = 500000,
    for_tracy: bool = False,
) -> dict[str, int]:
    """Export one or more captures onto a synchronized Perfetto/Chrome Trace timeline.

    When ``for_tracy=True``, applies upstream Tracy v0.15.0 ``tracy-import-chrome``
    optimizations: strictly well-nested B/E pairs, uint32-safe tids, <32k unique
    SourceLocation capping, continuous FrameSet marking, memory ``_bytes`` plots,
    and process-prefixed thread/plot labels for multi-process captures.
    """
    valid_rt = [p.start_realtime_ns for p in profs if p.start_realtime_ns > 0]
    epoch_ns = min(valid_rt) if valid_rt else 0
    multi_proc = len(profs) > 1

    trace_events: list[dict[str, Any]] = []
    emitted_zones = 0
    tracy_loc_names: set[str] = set()
    TRACY_MAX_LOCS = 20000

    for pidx, prof in enumerate(profs, start=1):
        pid = pidx
        proc_tag = (prof.label or prof.proc_name or f"P{pidx}").strip()
        pfx = f"[{proc_tag}] " if (for_tracy and multi_proc) else ""
        base_off_ns = (prof.start_realtime_ns - epoch_ns) if (epoch_ns and prof.start_realtime_ns >= epoch_ns) else 0
        # Guard against wildly skewed clocks (>1 hour apart -> align to 0)
        if base_off_ns > 3600_000_000_000:
            base_off_ns = 0

        trace_events.append({
            "name": "process_name", "ph": "M", "pid": pid, "tid": 0,
            "args": {"name": prof.display_name},
        })
        trace_events.append({
            "name": "process_sort_index", "ph": "M", "pid": pid, "tid": 0,
            "args": {"sort_index": pidx},
        })

        # Determine event thinning threshold if total events exceed max_events
        total_raw = sum(len(th.events) for th in prof.threads)
        min_dur_ns = 0
        if total_raw > max_events:
            durs = sorted(e.dur_ns for th in prof.threads for e in th.events if e.kind == 1)
            if len(durs) > max_events:
                min_dur_ns = durs[len(durs) - max_events]

        main_tid = 1
        used_tids: set[int] = set()
        for tidx, th in enumerate(prof.threads):
            tid = _safe_u32_tid(th.tid, tidx + 1) if for_tracy else (th.tid or (tidx + 1))
            while for_tracy and tid in used_tids:
                tid += 1
            used_tids.add(tid)
            if th.is_main:
                main_tid = tid
            th_label = f"{pfx}{'Main/Sim' if th.is_main else th.name}"
            trace_events.append({
                "name": "thread_name", "ph": "M", "pid": pid, "tid": tid,
                "args": {"name": th_label},
            })
            trace_events.append({
                "name": "thread_sort_index", "ph": "M", "pid": pid, "tid": tid,
                "args": {"sort_index": 0 if th.is_main else (tidx + 10)},
            })

            if for_tracy:
                # Strictly well-nested B/E stream prevents Tracy LIFO inversion on equal timestamps
                z_evs = [
                    ev for ev in th.events
                    if ev.kind == 1 and ev.dur_ns > 0 and not (ev.dur_ns < min_dur_ns and ev.depth > 1)
                ]
                z_evs.sort(key=lambda e: (e.ts_ns, -e.dur_ns, e.depth))
                active_stack: list[tuple[int, str, str]] = []  # (end_ns, name, cat)
                for ev in z_evs:
                    s_ns = base_off_ns + ev.ts_ns
                    e_ns = s_ns + ev.dur_ns
                    while active_stack and active_stack[-1][0] <= s_ns:
                        a_end, a_nm, a_cat = active_stack.pop()
                        trace_events.append({
                            "name": a_nm, "cat": a_cat, "ph": "E",
                            "pid": pid, "tid": tid, "ts": round(a_end / 1000.0, 3),
                        })
                    if active_stack and e_ns > active_stack[-1][0]:
                        e_ns = active_stack[-1][0]
                    if e_ns <= s_ns:
                        continue
                    name = prof.s(ev.name_id) or "<zone>"
                    cat = CAT_NAMES.get(ev.cat, "other")
                    if name not in tracy_loc_names:
                        if len(tracy_loc_names) < TRACY_MAX_LOCS:
                            tracy_loc_names.add(name)
                        else:
                            name = "[zone:other]"
                    args: dict[str, Any] = {}
                    if ev.arg_id:
                        args["detail"] = prof.s(ev.arg_id)
                    if ev.aux:
                        args["aux"] = ev.aux
                    b_obj: dict[str, Any] = {
                        "name": name, "cat": cat, "ph": "B",
                        "pid": pid, "tid": tid, "ts": round(s_ns / 1000.0, 3),
                    }
                    if args:
                        b_obj["args"] = args
                    trace_events.append(b_obj)
                    active_stack.append((e_ns, name, cat))
                    emitted_zones += 1
                while active_stack:
                    a_end, a_nm, a_cat = active_stack.pop()
                    trace_events.append({
                        "name": a_nm, "cat": a_cat, "ph": "E",
                        "pid": pid, "tid": tid, "ts": round(a_end / 1000.0, 3),
                    })
                # Emit non-zone instants & counters
                for ev in th.events:
                    ts_us = (base_off_ns + ev.ts_ns) / 1000.0
                    name = prof.s(ev.name_id)
                    cat = CAT_NAMES.get(ev.cat, "other")
                    if ev.kind == 2:
                        # Avoid accidental FrameMark creation by scrubbing 'frame' from the entire message
                        raw_msg = f"{pfx}{name or 'mark'}"
                        if ev.arg_id:
                            raw_msg = f"{raw_msg}: {prof.s(ev.arg_id)}"
                        msg = re.sub(r"(?i)frame", "tick", raw_msg)
                        trace_events.append({
                            "name": msg, "cat": cat, "ph": "i", "s": "t",
                            "pid": pid, "tid": tid, "ts": round(ts_us, 3),
                        })
                    elif ev.kind == 3:
                        val = struct.unpack("<f", struct.pack("<I", ev.aux))[0]
                        safe_val = round(val, 4) if math.isfinite(val) else 0.0
                        ckey = f"{pfx}{name}" if name else f"{pfx}counter"
                        trace_events.append({
                            "name": ckey, "cat": cat, "ph": "C",
                            "pid": pid, "ts": round(ts_us, 3),
                            "args": {ckey: safe_val},
                        })
            else:
                for ev in th.events:
                    ts_us = (base_off_ns + ev.ts_ns) / 1000.0
                    name = prof.s(ev.name_id)
                    cat = CAT_NAMES.get(ev.cat, "other")
                    if ev.kind == 1:
                        if ev.dur_ns < min_dur_ns and ev.depth > 1:
                            continue
                        dur_us = ev.dur_ns / 1000.0
                        cpu_us = ev.cpu_ns / 1000.0
                        obj: dict[str, Any] = {
                            "name": name, "cat": cat, "ph": "X",
                            "pid": pid, "tid": tid,
                            "ts": round(ts_us, 3), "dur": round(dur_us, 3),
                        }
                        if not prof.coarse_cpu:
                            obj["tdur"] = round(cpu_us, 3)
                        args = {}
                        if ev.arg_id:
                            args["detail"] = prof.s(ev.arg_id)
                        if ev.aux:
                            args["aux"] = ev.aux
                        if not prof.coarse_cpu and ev.dur_ns > ev.cpu_ns + 500_000:
                            args["wait_ms"] = round((ev.dur_ns - ev.cpu_ns) / 1e6, 3)
                        if args:
                            obj["args"] = args
                        trace_events.append(obj)
                        emitted_zones += 1
                    elif ev.kind == 2:
                        obj = {
                            "name": name, "cat": cat, "ph": "i", "s": "t",
                            "pid": pid, "tid": tid, "ts": round(ts_us, 3),
                        }
                        if ev.arg_id or ev.aux:
                            obj["args"] = {}
                            if ev.arg_id:
                                obj["args"]["detail"] = prof.s(ev.arg_id)
                            if ev.aux:
                                obj["args"]["aux"] = ev.aux
                        trace_events.append(obj)
                    elif ev.kind == 3:
                        val = struct.unpack("<f", struct.pack("<I", ev.aux))[0]
                        safe_val = round(val, 4) if math.isfinite(val) else 0.0
                        trace_events.append({
                            "name": name, "cat": cat, "ph": "C",
                            "pid": pid, "ts": round(ts_us, 3),
                            "args": {"value": safe_val},
                        })

        # Independent JIT:record virtual track (never overlaps Main/Sim!)
        if prof.rec_spans:
            rec_tid = VIRTUAL_TID_JIT_RECORD
            trace_events.append({
                "name": "thread_name", "ph": "M", "pid": pid, "tid": rec_tid,
                "args": {"name": f"{pfx}JIT:record"},
            })
            trace_events.append({
                "name": "thread_sort_index", "ph": "M", "pid": pid, "tid": rec_tid,
                "args": {"sort_index": 2},
            })
            prev_rec_end_us = 0.0
            for rs in prof.rec_spans:
                rname = REC_OUTCOME_NAMES[rs.outcome] if 0 <= rs.outcome < len(REC_OUTCOME_NAMES) else "JIT:record"
                ts_us = (base_off_ns + rs.ts_ns) / 1000.0
                dur_us = max(rs.dur_ns / 1000.0, 0.001 if for_tracy else 0.0)
                if for_tracy and ts_us < prev_rec_end_us:
                    ts_us = prev_rec_end_us
                prev_rec_end_us = ts_us + dur_us
                rargs: dict[str, Any] = {
                    "detail": prof.s(rs.loc_str_id),
                    "work_ms": round(rs.work_ns / 1e6, 4),
                    "ir": rs.nins,
                    "snap": rs.nsnap,
                    "bc": rs.bc_count,
                    "retries": rs.retries,
                    "traceno": rs.traceno,
                }
                if rs.reason_str_id:
                    rargs["reason"] = prof.s(rs.reason_str_id)
                if rs.parent:
                    rargs["parent"] = rs.parent
                    rargs["exitno"] = rs.exitno
                if for_tracy:
                    trace_events.append({
                        "name": rname, "cat": "vm_jit", "ph": "B",
                        "pid": pid, "tid": rec_tid, "ts": round(ts_us, 3), "args": rargs,
                    })
                    trace_events.append({
                        "name": rname, "cat": "vm_jit", "ph": "E",
                        "pid": pid, "tid": rec_tid, "ts": round(ts_us + dur_us, 3),
                    })
                else:
                    trace_events.append({
                        "name": rname, "cat": "vm_jit", "ph": "X",
                        "pid": pid, "tid": rec_tid,
                        "ts": round(ts_us, 3), "dur": round(dur_us, 3),
                        "args": rargs,
                    })

        # Synthetic Lua Sampler track aligned right under Main/Sim
        if prof.samples:
            samp_tid = VIRTUAL_TID_LUA_SAMPLER
            trace_events.append({
                "name": "thread_name", "ph": "M", "pid": pid, "tid": samp_tid,
                "args": {"name": f"{pfx}Lua Sampler ({prof.sample_interval_us}us)"},
            })
            trace_events.append({
                "name": "thread_sort_index", "ph": "M", "pid": pid, "tid": samp_tid,
                "args": {"sort_index": 1},
            })
            step_us = max(prof.sample_interval_us, 250)
            prev_end_us = 0.0
            for sp in prof.samples:
                if not sp.frames:
                    continue
                leaf = prof.s(sp.frames[-1]) or "<unknown>"
                stack_str = " <- ".join(prof.s(f) for f in reversed(sp.frames[-8:]))
                dur_us = min(sp.weight * step_us, 50_000)
                end_us = (base_off_ns + sp.ts_ns) / 1000.0
                ts_us = max(prev_end_us, end_us - dur_us)
                if end_us > ts_us:
                    dur_us = end_us - ts_us
                else:
                    dur_us = min(dur_us, 100.0)
                if dur_us <= 0.0:
                    dur_us = 1.0
                prev_end_us = ts_us + dur_us
                ev_name = leaf
                sargs: dict[str, Any] = {
                    "vmstate": sp.vmstate,
                    "weight": sp.weight,
                    "trace": sp.traceno,
                    "cpp_zone": prof.s(sp.cpp_zone_id),
                    "stack": stack_str,
                }
                if for_tracy:
                    if ev_name not in tracy_loc_names:
                        if len(tracy_loc_names) < TRACY_MAX_LOCS:
                            tracy_loc_names.add(ev_name)
                        else:
                            sargs["leaf"] = leaf
                            ev_name = "[Lua:other]"
                    trace_events.append({
                        "name": ev_name, "cat": f"lua_sample_{sp.vmstate}", "ph": "B",
                        "pid": pid, "tid": samp_tid, "ts": round(ts_us, 3), "args": sargs,
                    })
                    trace_events.append({
                        "name": ev_name, "cat": f"lua_sample_{sp.vmstate}", "ph": "E",
                        "pid": pid, "tid": samp_tid, "ts": round(ts_us + dur_us, 3),
                    })
                else:
                    trace_events.append({
                        "name": ev_name, "cat": f"lua_sample_{sp.vmstate}", "ph": "X",
                        "pid": pid, "tid": samp_tid,
                        "ts": round(ts_us, 3), "dur": round(dur_us, 3),
                        "args": sargs,
                    })

        # Frame counter tracks + spike & inter-frame gap markers
        has_alloc_frames = any(f.alloc_bytes > 0 or f.rec_abort_ns > 0 or f.rec_work_ns > 0 for f in prof.frames)
        safe_pfx = re.sub(r"(?i)frame", "tick", pfx) if pfx else ""
        prev_end_ns = None
        for idx, fr in enumerate(prof.frames):
            ts_us = (base_off_ns + fr.ts_ns) / 1000.0
            dt_ns = (fr.ts_ns - prev_end_ns) if (prev_end_ns is not None and fr.ts_ns >= prev_end_ns) else fr.wall_ns
            gap_ns = max(0, dt_ns - fr.wall_ns) if prev_end_ns is not None else 0
            if for_tracy:
                # Continuous FrameSet marker in Tracy (consistent name containing 'Frame')
                trace_events.append({
                    "name": f"{pfx}Frame", "cat": "frame", "ph": "i", "s": "p",
                    "pid": pid, "tid": main_tid, "ts": round(ts_us, 3),
                })
                mspt_args: dict[str, Any] = {
                    f"{pfx}wall_ms": round(fr.wall_ns / 1e6, 3),
                    f"{pfx}dt_ms": round(dt_ns / 1e6, 3),
                    f"{pfx}gap_ms": round(gap_ns / 1e6, 3),
                    f"{pfx}lua_ms": round(fr.lua_wall_ns / 1e6, 3),
                    f"{pfx}gc_ms": round(fr.gc_wall_ns / 1e6, 3),
                    f"{pfx}jit_ms": round(fr.jit_wall_ns / 1e6, 3),
                }
                if not prof.coarse_cpu:
                    mspt_args[f"{pfx}cpu_ms"] = round(fr.cpu_ns / 1e6, 3)
                trace_events.append({
                    "name": f"{pfx}Frame MSPT", "ph": "C", "pid": pid, "ts": round(ts_us, 3),
                    "args": mspt_args,
                })
                # Memory plots ending in '_bytes' are auto-formatted as KB/MB Memory by tracy-import-chrome!
                mem_args: dict[str, Any] = {
                    f"{pfx}heap_total_bytes": fr.heap_bytes,
                    f"{pfx}heap_old_bytes": fr.old_bytes,
                    f"{pfx}mcode_bytes": fr.mcode_bytes,
                }
                if has_alloc_frames:
                    mem_args[f"{pfx}alloc_bytes"] = fr.alloc_bytes
                trace_events.append({
                    "name": f"{pfx}Memory", "ph": "C", "pid": pid, "ts": round(ts_us, 3),
                    "args": mem_args,
                })
                jit_args: dict[str, Any] = {
                    f"{pfx}active_traces": fr.active_traces,
                    f"{pfx}texits": fr.texits,
                }
                if has_alloc_frames:
                    jit_args[f"{pfx}rec_abort_ms"] = round(fr.rec_abort_ns / 1e6, 3)
                    jit_args[f"{pfx}rec_work_ms"] = round(fr.rec_work_ns / 1e6, 3)
                trace_events.append({
                    "name": f"{pfx}JIT", "ph": "C", "pid": pid, "ts": round(ts_us, 3),
                    "args": jit_args,
                })
                # Spike/gap messages MUST NOT contain 'frame' (case-insensitive) in Tracy!
                if fr.wall_ns >= 50_000_000:
                    trace_events.append({
                        "name": f"{safe_pfx}Spike #{idx+1} ({fr.wall_ns/1e6:.1f}ms, gc={fr.gc_wall_ns/1e6:.1f}ms, jit={fr.jit_wall_ns/1e6:.1f}ms)",
                        "cat": "spike", "ph": "i", "s": "t",
                        "pid": pid, "tid": main_tid, "ts": round(ts_us, 3),
                    })
                if gap_ns >= 50_000_000 and prev_end_ns is not None:
                    gap_ts_us = (base_off_ns + prev_end_ns) / 1000.0
                    trace_events.append({
                        "name": f"{safe_pfx}Inter-Tick Gap #{idx}->#{idx+1} ({gap_ns/1e6:.1f}ms)",
                        "cat": "spike", "ph": "i", "s": "t",
                        "pid": pid, "tid": main_tid, "ts": round(gap_ts_us, 3),
                    })
            else:
                mspt_args = {
                    "wall_ms": round(fr.wall_ns / 1e6, 3),
                    "dt_ms": round(dt_ns / 1e6, 3),
                    "gap_ms": round(gap_ns / 1e6, 3),
                    "lua_ms": round(fr.lua_wall_ns / 1e6, 3),
                    "gc_ms": round(fr.gc_wall_ns / 1e6, 3),
                    "jit_ms": round(fr.jit_wall_ns / 1e6, 3),
                }
                if not prof.coarse_cpu:
                    mspt_args["cpu_ms"] = round(fr.cpu_ns / 1e6, 3)
                trace_events.append({
                    "name": "Frame MSPT", "ph": "C", "pid": pid, "ts": round(ts_us, 3),
                    "args": mspt_args,
                })
                trace_events.append({
                    "name": "Lua Heap (KB)", "ph": "C", "pid": pid, "ts": round(ts_us, 3),
                    "args": {
                        "total_kb": round(fr.heap_bytes / 1024.0, 1),
                        "old_kb": round(fr.old_bytes / 1024.0, 1),
                    },
                })
                trace_events.append({
                    "name": "JIT Activity", "ph": "C", "pid": pid, "ts": round(ts_us, 3),
                    "args": {
                        "active_traces": fr.active_traces,
                        "mcode_kb": round(fr.mcode_bytes / 1024.0, 1),
                        "exits": fr.texits,
                    },
                })
                if has_alloc_frames:
                    trace_events.append({
                        "name": "Lua Alloc (KB)", "ph": "C", "pid": pid, "ts": round(ts_us, 3),
                        "args": {
                            "alloc_kb": round(fr.alloc_bytes / 1024.0, 1),
                            "rec_abort_ms": round(fr.rec_abort_ns / 1e6, 3),
                            "rec_work_ms": round(fr.rec_work_ns / 1e6, 3),
                        },
                    })
                if fr.wall_ns >= 50_000_000:
                    sp_args = {
                        "wall_ms": round(fr.wall_ns / 1e6, 2),
                        "dt_ms": round(dt_ns / 1e6, 2),
                    }
                    if not prof.coarse_cpu:
                        sp_args["cpu_ms"] = round(fr.cpu_ns / 1e6, 2)
                        sp_args["wait_ms"] = round(max(0, fr.wall_ns - fr.cpu_ns) / 1e6, 2)
                    trace_events.append({
                        "name": f"Frame Spike #{idx+1} ({fr.wall_ns/1e6:.1f}ms)",
                        "cat": "frame", "ph": "i", "s": "p",
                        "pid": pid, "tid": main_tid, "ts": round(ts_us, 3),
                        "args": sp_args,
                    })
                if gap_ns >= 50_000_000 and prev_end_ns is not None:
                    gap_ts_us = (base_off_ns + prev_end_ns) / 1000.0
                    trace_events.append({
                        "name": f"Inter-Frame Gap #{idx}->#{idx+1} ({gap_ns/1e6:.1f}ms)",
                        "cat": "frame", "ph": "i", "s": "p",
                        "pid": pid, "tid": main_tid, "ts": round(gap_ts_us, 3),
                        "args": {
                            "gap_ms": round(gap_ns / 1e6, 2),
                            "dt_ms": round(dt_ns / 1e6, 2),
                        },
                    })
            prev_end_ns = fr.ts_ns

    out = {"displayTimeUnit": "ms", "traceEvents": trace_events}
    Path(out_path).parent.mkdir(parents=True, exist_ok=True)
    with open(out_path, "w", encoding="utf-8") as fp:
        json.dump(out, fp, separators=(",", ":"), allow_nan=False)
    return {"total_events": len(trace_events), "zone_events": emitted_zones}


# ---- Native Tracy v0.15.0 (.tracy) Exporter -------------------------------

def find_tracy_import_chrome(explicit: str | None = None) -> Path:
    if explicit:
        p = Path(explicit)
        if p.is_file() and os.access(p, os.X_OK):
            return p
        raise FileNotFoundError(f"tracy-import-chrome not found or not executable: {explicit}")
    env_p = os.environ.get("SJPROF_TRACY_IMPORT")
    if env_p:
        p = Path(env_p)
        if p.is_file() and os.access(p, os.X_OK):
            return p
    which_p = shutil.which("tracy-import-chrome")
    if which_p:
        return Path(which_p)
    candidates = [
        ROOT_DIR / "tools" / "tracy-import-chrome",
        ROOT_DIR / "bin" / "tracy-import-chrome",
        Path.home() / ".local" / "bin" / "tracy-import-chrome",
    ]
    for cand in candidates:
        if cand.is_file() and os.access(cand, os.X_OK):
            return cand
    raise FileNotFoundError(
        "cannot locate 'tracy-import-chrome' (checked --tracy-import, $SJPROF_TRACY_IMPORT, PATH, "
        "tools/, bin/, ~/.local/bin/)"
    )


def export_tracy(
    profs: list[ProfileData],
    out_path: str | Path,
    tracy_import: str | None = None,
    max_events: int = 500000,
) -> dict[str, Any]:
    """Export one or more captures directly to a native Tracy (.tracy) file."""
    imp_bin = find_tracy_import_chrome(tracy_import)
    out_p = Path(out_path)
    out_p.parent.mkdir(parents=True, exist_ok=True)
    scratch_base = Path(os.environ.get("TMPDIR") or tempfile.gettempdir())
    if not scratch_base.is_dir():
        scratch_base = out_p.parent
    tmp_fd, tmp_name = tempfile.mkstemp(prefix="sjprof_tracy_", suffix=".json", dir=str(scratch_base))
    os.close(tmp_fd)
    tmp_json = Path(tmp_name)
    try:
        info = export_perfetto(profs, tmp_json, max_events=max_events, for_tracy=True)
        res = subprocess.run(
            [str(imp_bin), str(tmp_json), str(out_p)],
            capture_output=True,
            text=True,
            timeout=180,
        )
        if res.returncode != 0:
            raise RuntimeError(
                f"tracy-import-chrome failed (rc={res.returncode}): "
                f"{res.stderr.strip()} {res.stdout.strip()}"
            )
        if not out_p.is_file() or out_p.stat().st_size == 0:
            raise RuntimeError(f"tracy-import-chrome did not produce a valid file: {out_p}")
        return {
            "total_events": info["total_events"],
            "zone_events": info["zone_events"],
            "tracy_bytes": out_p.stat().st_size,
            "importer": str(imp_bin),
        }
    finally:
        try:
            tmp_json.unlink()
        except OSError:
            pass

__all__ = [
    "export_perfetto",
    "find_tracy_import_chrome",
    "export_tracy",
]
