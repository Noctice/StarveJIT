"""Self-contained interactive HTML5 profiler report exporter."""
from __future__ import annotations

import html as html_mod
import json
from pathlib import Path
from typing import Any

from ..analytics import analyze_allocs, analyze_frames, analyze_samples, merge_zone_stats
from ..models import (
    EXIT_STATE_NAMES,
    ProfileData,
    REC_OUTCOME_NAMES,
    TRLINK_NAMES,
    VIRTUAL_TID_JIT_RECORD,
    VM_BUCKETS,
)

# ---- Self-Contained Interactive HTML5 Profiler UI -------------------------

def _build_flame_tree(collapsed: dict[tuple[str, ...], int], limit_children: int = 80) -> dict[str, Any]:
    root: dict[str, Any] = {"n": "root", "v": 0, "c": {}}
    for stack, w in collapsed.items():
        root["v"] += w
        cur = root
        for fn in stack:
            ch = cur["c"].get(fn)
            if ch is None:
                ch = {"n": fn, "v": 0, "c": {}}
                cur["c"][fn] = ch
            ch["v"] += w
            cur = ch

    def pack(node: dict[str, Any]) -> dict[str, Any]:
        kids = sorted(node["c"].values(), key=lambda x: -x["v"])[:limit_children]
        out: dict[str, Any] = {"n": node["n"], "v": node["v"]}
        if kids:
            out["c"] = [pack(k) for k in kids]
        return out

    return pack(root)


def export_html(profs: list[ProfileData], out_path: str | Path, max_timeline_events: int = 45000) -> None:
    valid_rt = [p.start_realtime_ns for p in profs if p.start_realtime_ns > 0]
    epoch_ns = min(valid_rt) if valid_rt else 0

    payload_profs = []
    for p in profs:
        base_off_ms = ((p.start_realtime_ns - epoch_ns) / 1e6) if (epoch_ns and p.start_realtime_ns >= epoch_ns) else 0.0
        if base_off_ms > 3_600_000.0:
            base_off_ms = 0.0

        fr = analyze_frames(p, top_spikes=12)
        sa = analyze_samples(p)
        aa = analyze_allocs(p)
        zones = merge_zone_stats(p)
        zones.sort(key=lambda z: -z["self_wall_ns"])

        # Prepare compact timeline tracks (downsample ultra-short inner events if needed)
        total_raw = sum(len(th.events) for th in p.threads)
        min_dur_ns = 0
        if total_raw > max_timeline_events:
            durs = sorted(e.dur_ns for th in p.threads for e in th.events if e.kind == 1)
            if len(durs) > max_timeline_events:
                min_dur_ns = durs[len(durs) - max_timeline_events]

        str_table: list[str] = []
        str_idx: dict[str, int] = {}

        def si(s: str) -> int:
            idx = str_idx.get(s)
            if idx is None:
                idx = len(str_table)
                str_idx[s] = idx
                str_table.append(s)
            return idx

        tracks = []
        for th in p.threads:
            evs = []
            max_d = 0
            for e in th.events:
                if e.kind == 1:
                    if e.dur_ns < min_dur_ns and e.depth > 1:
                        continue
                    if e.depth > max_d:
                        max_d = e.depth
                    # [ts_ms, dur_ms, cpu_ms, depth, cat, name_idx, detail_idx]
                    evs.append([
                        round(base_off_ms + e.ts_ns / 1e6, 3),
                        round(e.dur_ns / 1e6, 3),
                        round(e.cpu_ns / 1e6, 3),
                        e.depth,
                        e.cat,
                        si(p.s(e.name_id)),
                        si(p.s(e.arg_id)) if e.arg_id else -1,
                    ])
            tracks.append({
                "name": "Main/Sim" if th.is_main else th.name,
                "is_main": th.is_main,
                "tid": th.tid,
                "max_depth": max_d + 1,
                "events": evs,
            })

        # Independent JIT:record virtual track in HTML timeline (zero overlap with Main/Sim!)
        if p.rec_spans:
            rec_evs = []
            for rs in p.rec_spans[:max_timeline_events]:
                rname = REC_OUTCOME_NAMES[rs.outcome] if 0 <= rs.outcome < len(REC_OUTCOME_NAMES) else "JIT:record"
                det_parts = [p.s(rs.loc_str_id)]
                if rs.reason_str_id:
                    det_parts.append(f"reason={p.s(rs.reason_str_id)}")
                det_parts.append(f"work={rs.work_ns/1e6:.3f}ms ir={rs.nins} snap={rs.nsnap} bc={rs.bc_count}")
                rec_evs.append([
                    round(base_off_ms + rs.ts_ns / 1e6, 3),
                    round(max(rs.dur_ns, 1000) / 1e6, 3),
                    round(rs.work_ns / 1e6, 3),
                    0,
                    3,
                    si(rname),
                    si(" | ".join(det_parts)),
                ])
            tracks.append({
                "name": "JIT:record",
                "is_main": False,
                "tid": VIRTUAL_TID_JIT_RECORD,
                "max_depth": 1,
                "events": rec_evs,
            })

        sm = p.summary
        dur_ms = p.duration_wall_ns / 1e6
        cpu_ms = p.duration_cpu_ns / 1e6
        dts_ms = fr.pop("frame_dts_ms", [])
        gaps_ms = fr.pop("frame_gaps_ms", [])
        payload_profs.append({
            "name": p.display_name,
            "os": "Win64/Proton" if p.is_windows else "Linux x64",
            "coarse_cpu": p.coarse_cpu,
            "pid": p.pid,
            "jit_enabled": p.jit_enabled,
            "base_off_ms": round(base_off_ms, 3),
            "dur_ms": round(dur_ms, 2),
            "cpu_ms": round(cpu_ms, 2),
            "cpu_pct": round((cpu_ms * 100.0 / dur_ms) if dur_ms else 0.0, 1),
            "sample_us": p.sample_interval_us,
            "sample_mode": p.sample_mode,
            "num_samples": len(p.samples),
            "dropped_events": sum(th.dropped_events for th in p.threads),
            "vm_ticks": sm["async_vm_ticks"],
            "gc": {
                "total_ms": round(sm["gc_total_wall_ns"] / 1e6, 2),
                "minor_count": sm["gc_minor_count"],
                "minor_ms": round(sm["gc_minor_wall_ns"] / 1e6, 2),
                "minor_max_ms": round(sm["gc_minor_max_ns"] / 1e6, 2),
                "minor_freed_kb": round(sm["gc_minor_freed"] / 1024.0, 1),
                "minor_nursery_scanned": sm.get("gc_minor_nursery_scanned", 0),
                "minor_remset_scanned": sm.get("gc_minor_remset_scanned", 0),
                "minor_promoted_kb": round(sm.get("gc_minor_promoted_bytes", 0) / 1024.0, 1),
                "minor_freed_exact_kb": round(sm.get("gc_minor_freed_bytes", 0) / 1024.0, 1),
                "major_step_count": sm["gc_major_step_count"],
                "major_step_ms": round(sm["gc_major_step_wall_ns"] / 1e6, 2),
                "atomic_count": sm["gc_atomic_count"],
                "atomic_ms": round(sm["gc_atomic_wall_ns"] / 1e6, 2),
                "atomic_max_ms": round(sm["gc_atomic_max_ns"] / 1e6, 2),
                "full_count": sm["gc_full_count"],
                "full_ms": round(sm["gc_full_wall_ns"] / 1e6, 2),
                "start_kb": round(sm["gc_start_bytes"] / 1024.0, 1),
                "peak_kb": round(sm["gc_peak_bytes"] / 1024.0, 1),
                "end_kb": round(sm["gc_end_bytes"] / 1024.0, 1),
            },
            "jit": {
                "compiles": sm["jit_compiles"],
                "side_traces": sm["jit_side_traces"],
                "compile_ms": round(sm["jit_compile_wall_ns"] / 1e6, 2),
                "compile_max_ms": round(sm["jit_compile_max_ns"] / 1e6, 2),
                "aborts": sm["jit_aborts"],
                "flushes": sm["jit_flushes"],
                "evicts": sm["jit_evicts"],
                "evicted_traces": sm["jit_evicted_traces"],
                "evicted_mcode_kb": round(sm["jit_evicted_mcode_bytes"] / 1024.0, 1),
                "total_exits": sm["jit_total_exits"],
                "active_traces": sm["jit_active_traces"],
                "rec_ok_count": sm.get("jit_rec_ok_count", 0),
                "rec_ok_work_ms": round(sm.get("jit_rec_ok_work_ns", 0) / 1e6, 2),
                "rec_abort_count": sm.get("jit_rec_abort_count", 0),
                "rec_abort_ms": round(sm.get("jit_rec_abort_wall_ns", 0) / 1e6, 2),
                "rec_abort_work_ms": round(sm.get("jit_rec_abort_work_ns", 0) / 1e6, 2),
                "rec_retries": sm.get("jit_rec_retries", 0),
                "pic_armed": sm.get("jit_pic_armed", 0),
                "pic_promoted": sm.get("jit_pic_promoted", 0),
                "pic_full_exits": sm.get("jit_pic_full_exits", 0),
                "pic_miss_exits": sm.get("jit_pic_miss_exits", 0),
                "evict_attempts": sm.get("jit_evict_attempts", 0),
                "evict_failures": sm.get("jit_evict_failures", 0),
                "evict_blk_exitstub": sm.get("jit_evict_blk_exitstub", 0),
                "evict_blk_pinned": sm.get("jit_evict_blk_pinned", 0),
                "evict_blk_pic_stub": sm.get("jit_evict_blk_pic_stub", 0),
                "evict_blk_cross_link": sm.get("jit_evict_blk_cross_link", 0),
            },
            "alloc": {
                "interval_bytes": aa["interval_bytes"],
                "total_kb": round(aa["total_bytes"] / 1024.0, 1),
                "samples": aa["total_samples"],
                "by_type": [
                    {"type": t["type"], "kb": round(t["kb"], 1), "pct": round(t["pct"], 1), "samples": t["samples"]}
                    for t in aa["by_type"]
                ],
                "hot_sites": [
                    {
                        "name": s["name"], "kb": round(s["kb"], 1), "pct": round(s["pct"], 1),
                        "samples": s["samples"], "dom_type": s["dom_type"],
                    }
                    for s in aa["hot_sites"][:80]
                ],
            },
            "frame_stats": fr,
            "frames": [
                [
                    round(base_off_ms + f.ts_ns / 1e6, 2),
                    round(f.wall_ns / 1e6, 3),
                    round(f.cpu_ns / 1e6, 3),
                    round(f.lua_wall_ns / 1e6, 3),
                    round(f.gc_wall_ns / 1e6, 3),
                    round(f.jit_wall_ns / 1e6, 3),
                    round(f.heap_bytes / 1024.0, 1),
                    round(f.mcode_bytes / 1024.0, 1),
                    f.active_traces,
                    f.compiles,
                    f.aborts,
                    f.flushes,
                    f.texits,
                    dts_ms[idx] if idx < len(dts_ms) else round(f.wall_ns / 1e6, 3),
                    gaps_ms[idx] if idx < len(gaps_ms) else 0.0,
                ]
                for idx, f in enumerate(p.frames)
            ],
            "zones": [
                {
                    "name": z["name"],
                    "cat": z["cat"],
                    "threads": ", ".join(z["threads"]),
                    "calls": z["calls"],
                    "total_ms": round(z["total_wall_ns"] / 1e6, 3),
                    "self_ms": round(z["self_wall_ns"] / 1e6, 3),
                    "self_pct": round((z["self_wall_ns"] / 1e6) * 100.0 / dur_ms, 2) if dur_ms else 0.0,
                    "cpu_ms": None if p.coarse_cpu else round(z["total_cpu_ns"] / 1e6, 3),
                    "cpu_ratio": None if p.coarse_cpu else round((z["total_cpu_ns"] * 100.0 / z["total_wall_ns"]) if z["total_wall_ns"] else 100.0, 1),
                    "avg_us": round((z["total_wall_ns"] / z["calls"]) / 1000.0, 2) if z["calls"] else 0.0,
                    "max_ms": round(z["max_wall_ns"] / 1e6, 3),
                }
                for z in zones[:250]
            ],
            "hot_lua": sa["hot_funcs"][:150],
            "modules": sa["by_module"][:120],
            "flame": _build_flame_tree(sa["collapsed_stacks"]),
            "traces": [
                {
                    "tr": t.traceno,
                    "hits": t.timer_hits,
                    "exits": t.total_exits,
                    "nins": t.nins,
                    "mc": t.szmcode,
                    "link": TRLINK_NAMES.get(t.linktype, str(t.linktype)),
                    "pic": t.pic_hub,
                    "loc": p.s(t.loc_str_id),
                }
                for t in sorted(p.traces.values(), key=lambda x: (-x.timer_hits, -x.total_exits))[:80]
                if t.timer_hits > 0 or t.total_exits > 0
            ],
            "aborts": [
                {
                    "count": a.count, "reason": p.s(a.reason_str_id), "loc": p.s(a.loc_str_id),
                    "work_ms": round(a.wasted_work_ns / 1e6, 2), "ir": a.wasted_ir, "retries": a.retries,
                }
                for a in sorted(p.aborts, key=lambda x: -x.count)[:80]
            ],
            "texits": [
                {
                    "count": te.count, "tr": te.traceno, "ex": te.exitno,
                    "state": EXIT_STATE_NAMES[te.exit_state] if 0 <= te.exit_state < len(EXIT_STATE_NAMES) else "",
                    "pic": te.pic_count,
                    "keys": te.distinct_keys,
                    "last_abort": p.s(te.last_abort_reason_id) if te.last_abort_reason_id else "",
                    "loc": p.s(te.snap_loc_str_id) or (p.s(p.traces[te.traceno].loc_str_id) if te.traceno in p.traces else ""),
                }
                for te in sorted(p.texits, key=lambda x: -x.count)[:80]
            ],
            "async_zones": [
                {"name": p.s(az.zone_str_id) or "(no zone)", "vm": VM_BUCKETS[az.vm_bucket], "ticks": az.ticks}
                for az in sorted(p.async_zones, key=lambda x: -x.ticks)[:40]
            ],
            "tl_strings": str_table,
            "tracks": tracks,
        })

    data_json = (
        json.dumps({"profiles": payload_profs, "vm_buckets": VM_BUCKETS}, separators=(",", ":"), allow_nan=False)
        .replace("</", "<\\/")
        .replace("\u2028", "\\u2028")
        .replace("\u2029", "\\u2029")
    )
    title = html_mod.escape(" & ".join(p.display_name for p in profs))

    html_text = _HTML_TEMPLATE.replace("__TITLE__", title).replace("__DATA_JSON__", data_json)
    Path(out_path).parent.mkdir(parents=True, exist_ok=True)
    Path(out_path).write_text(html_text, encoding="utf-8")


_HTML_TEMPLATE = r"""<!DOCTYPE html>
<html lang="en">
<head>
<meta charset="utf-8"/>
<meta name="viewport" content="width=device-width,initial-scale=1"/>
<title>StarveJIT Profiler — __TITLE__</title>
<style>
:root{--bg:#0d1117;--panel:#161b22;--border:#30363d;--text:#e6edf3;--muted:#8b949e;--accent:#58a6ff;--green:#3fb950;--yellow:#d29922;--red:#f85149;--purple:#a371f7;--cyan:#39c5cf;}
*{box-sizing:border-box;margin:0;padding:0}
body{background:var(--bg);color:var(--text);font:13px/1.45 -apple-system,BlinkMacSystemFont,"Segoe UI",Roboto,monospace;padding:16px}
header{display:flex;flex-wrap:wrap;align-items:center;justify-content:space-between;gap:12px;border-bottom:1px solid var(--border);padding-bottom:12px;margin-bottom:14px}
h1{font-size:18px;font-weight:700;color:var(--accent)}
.tabs,.pselect{display:flex;gap:6px;flex-wrap:wrap}
button{background:var(--panel);color:var(--text);border:1px solid var(--border);padding:6px 12px;border-radius:6px;cursor:pointer;font:inherit}
button:hover{border-color:var(--accent)}
button.active{background:var(--accent);color:#0d1117;border-color:var(--accent);font-weight:700}
.kpis{display:grid;grid-template-columns:repeat(auto-fit,minmax(160px,1fr));gap:10px;margin-bottom:14px}
.kpi{background:var(--panel);border:1px solid var(--border);border-radius:8px;padding:10px 12px}
.kpi .lbl{color:var(--muted);font-size:11px;text-transform:uppercase;letter-spacing:.4px}
.kpi .val{font-size:20px;font-weight:700;margin-top:2px}
.kpi .sub{color:var(--muted);font-size:11px;margin-top:2px}
.card{background:var(--panel);border:1px solid var(--border);border-radius:8px;padding:12px;margin-bottom:14px}
.card h2{font-size:14px;margin-bottom:8px;color:var(--text);display:flex;justify-content:space-between;align-items:center}
.bar-row{display:flex;height:20px;border-radius:4px;overflow:hidden;margin:6px 0;background:#21262d}
.legend{display:flex;flex-wrap:wrap;gap:12px;font-size:11px;color:var(--muted);margin-top:4px}
.dot{display:inline-block;width:10px;height:10px;border-radius:2px;margin-right:4px;vertical-align:middle}
canvas{width:100%;display:block;border-radius:4px;background:#0a0e14;cursor:crosshair}
.controls{display:flex;gap:8px;align-items:center;flex-wrap:wrap;margin-bottom:8px}
input[type=text]{background:#0a0e14;color:var(--text);border:1px solid var(--border);border-radius:6px;padding:5px 10px;font:inherit;min-width:220px}
table{width:100%;border-collapse:collapse;font-size:12px}
th,td{padding:5px 8px;border-bottom:1px solid #21262d;text-align:left;white-space:nowrap}
th{color:var(--muted);cursor:pointer;user-select:none;position:sticky;top:0;background:var(--panel)}
th:hover{color:var(--accent)}
td.num,th.num{text-align:right;font-variant-numeric:tabular-nums}
tr:hover td{background:#1c2330}
.warn{color:var(--yellow);font-weight:700}
.bad{color:var(--red);font-weight:700}
.good{color:var(--green)}
.tbl-wrap{max-height:520px;overflow:auto}
.tl-wrap{max-height:680px;overflow-y:auto;border-radius:4px}
#tooltip{position:fixed;pointer-events:none;background:#0b1018ee;border:1px solid var(--accent);border-radius:6px;padding:8px 10px;font-size:12px;z-index:99;display:none;max-width:480px;word-break:break-word;box-shadow:0 6px 24px #000a}
.hidden{display:none}
.grid2{display:grid;grid-template-columns:1fr 1fr;gap:14px}
@media(max-width:960px){.grid2{grid-template-columns:1fr}}
</style>
</head>
<body>
<header>
  <div>
    <h1>StarveJIT Advanced Profiler</h1>
    <div id="subtitle" style="color:var(--muted);font-size:12px"></div>
  </div>
  <div class="pselect" id="pselect"></div>
  <div class="tabs" id="tabs">
    <button class="active" data-tab="overview">Overview & Spikes</button>
    <button data-tab="timeline">Timeline</button>
    <button data-tab="flame">Flamegraph</button>
    <button data-tab="zones">Zones</button>
    <button data-tab="hotlua">Lua & JIT / GC</button>
  </div>
</header>

<div id="tab-overview">
  <div class="kpis" id="kpis"></div>
  <div class="card">
    <h2>VM State & Engine Wall-Clock Breakdown (Async Timer)</h2>
    <div class="bar-row" id="vm-bar"></div>
    <div class="legend" id="vm-legend"></div>
  </div>
  <div class="card">
    <h2>
      <span>Frame MSPT & Cadence Timeline</span>
      <span style="display:flex;gap:8px;align-items:center">
        <button id="fr-mode" style="padding:3px 9px;font-size:11px">Mode: Update MSPT</button>
        <span style="font-size:11px;color:var(--muted)">Click any bar to inspect spike</span>
      </span>
    </h2>
    <canvas id="cv-frames" height="190"></canvas>
    <div id="spike-detail" style="margin-top:8px;font-size:12px;color:var(--muted)"></div>
  </div>
  <div class="card">
    <h2>Top Worst Spike Frames (Update + Correlated Zones & Lua Stacks)</h2>
    <div class="tbl-wrap"><table id="tbl-spikes"></table></div>
  </div>
  <div class="grid2">
    <div class="card">
      <h2>Worst Inter-Frame Stalls (&gt;33.3ms Outside Update)</h2>
      <div class="tbl-wrap"><table id="tbl-gaps"></table></div>
    </div>
    <div class="card">
      <h2>Async Active Zones (Wall Stall Detector)</h2>
      <div class="tbl-wrap"><table id="tbl-azones"></table></div>
    </div>
  </div>
</div>

<div id="tab-timeline" class="hidden">
  <div class="card">
    <div class="controls">
      <input type="text" id="tl-search" placeholder="Highlight zone name..."/>
      <button id="tl-reset">Reset Zoom</button>
      <button id="tl-all">All Processes</button>
      <span id="tl-info" style="color:var(--muted);font-size:12px">Wheel = zoom, Drag = pan</span>
    </div>
    <div class="tl-wrap"><canvas id="cv-tl" height="520"></canvas></div>
  </div>
</div>

<div id="tab-flame" class="hidden">
  <div class="card">
    <div class="controls">
      <input type="text" id="fl-search" placeholder="Highlight Lua function / trace..."/>
      <button id="fl-reset">Reset Zoom</button>
      <span id="fl-info" style="color:var(--muted);font-size:12px">Click any frame to zoom in</span>
    </div>
    <canvas id="cv-flame" height="500"></canvas>
  </div>
</div>

<div id="tab-zones" class="hidden">
  <div class="card">
    <div class="controls"><input type="text" id="z-filter" placeholder="Filter zones..."/></div>
    <div class="tbl-wrap"><table id="tbl-zones"></table></div>
  </div>
</div>

<div id="tab-hotlua" class="hidden">
  <div class="card">
    <h2>Per-Mod / Per-Subsystem Lua Attribution</h2>
    <div class="controls"><input type="text" id="m-filter" placeholder="Filter mod, component, prefab, widget..."/></div>
    <div class="tbl-wrap"><table id="tbl-modules"></table></div>
  </div>
  <div class="grid2">
    <div class="card">
      <h2>Hot Sampled Lua / C / JIT Functions</h2>
      <div class="tbl-wrap"><table id="tbl-lua"></table></div>
    </div>
    <div class="card">
      <h2>Top JIT Aborts</h2>
      <div class="tbl-wrap"><table id="tbl-aborts"></table></div>
    </div>
  </div>
  <div class="grid2">
    <div class="card">
      <h2>Top Hot JIT Traces</h2>
      <div class="tbl-wrap"><table id="tbl-traces"></table></div>
    </div>
    <div class="card">
      <h2>Top Trace Exits &amp; SJPIC State</h2>
      <div class="tbl-wrap"><table id="tbl-texits"></table></div>
    </div>
  </div>
  <div class="grid2">
    <div class="card">
      <h2>Sampled Lua Allocations by Site</h2>
      <div class="tbl-wrap"><table id="tbl-alloc-sites"></table></div>
    </div>
    <div class="card">
      <h2>Sampled Lua Allocations by Object Type</h2>
      <div class="tbl-wrap"><table id="tbl-alloc-types"></table></div>
    </div>
  </div>
</div>

<div id="tooltip"></div>
<script>
const DATA = __DATA_JSON__;
const CAT_COLORS = ["#3b82f6","#10b981","#ef4444","#a855f7","#f59e0b","#06b6d4"];
const VM_COLORS = ["#3fb950","#d29922","#58a6ff","#f85149","#a371f7","#6e7681"];
let curIdx = 0, curTab = "overview", tlAllProcs = DATA.profiles.length > 1, frCadenceMode = false;
const tip = document.getElementById("tooltip");
function showTip(ev, html){ tip.innerHTML = html; tip.style.display = "block"; tip.style.left = Math.min(window.innerWidth-360, ev.clientX+14)+"px"; tip.style.top = Math.min(window.innerHeight-180, ev.clientY+14)+"px"; }
function hideTip(){ tip.style.display = "none"; }
function esc(s){ return String(s).replace(/[&<>"]/g, c => ({"&":"&amp;","<":"&lt;",">":"&gt;",'"':"&quot;"}[c])); }

// Process switcher
const psel = document.getElementById("pselect");
DATA.profiles.forEach((p, i) => {
  const b = document.createElement("button");
  b.textContent = p.name;
  if(i===0) b.className = "active";
  b.onclick = () => {
    curIdx = i;
    [...psel.children].forEach((c,j)=>c.classList.toggle("active",j===i));
    renderAll();
  };
  psel.appendChild(b);
});

// Tabs
document.querySelectorAll("#tabs button").forEach(b => {
  b.onclick = () => {
    curTab = b.dataset.tab;
    document.querySelectorAll("#tabs button").forEach(x => x.classList.toggle("active", x===b));
    ["overview","timeline","flame","zones","hotlua"].forEach(t => document.getElementById("tab-"+t).classList.toggle("hidden", t!==curTab));
    if(curTab==="timeline") renderTimeline();
    if(curTab==="flame") renderFlame();
    if(curTab==="overview") renderFramesChart();
  };
});

document.getElementById("fr-mode").onclick = () => {
  frCadenceMode = !frCadenceMode;
  document.getElementById("fr-mode").textContent = frCadenceMode ? "Mode: Cadence dt (Update + Gap)" : "Mode: Update MSPT";
  document.getElementById("fr-mode").classList.toggle("active", frCadenceMode);
  renderFramesChart();
};

function renderTable(el, cols, rows, defaultSortIdx, desc=true){
  let sIdx = defaultSortIdx, sDesc = desc;
  function draw(){
    const sorted = [...rows].sort((a,b)=>{
      const av = a[cols[sIdx].k], bv = b[cols[sIdx].k];
      if(av == null && bv == null) return 0;
      if(av == null) return 1;
      if(bv == null) return -1;
      if(typeof av === "number" && typeof bv === "number") return sDesc ? bv - av : av - bv;
      return sDesc ? String(bv).localeCompare(String(av)) : String(av).localeCompare(String(bv));
    });
    let h = "<thead><tr>" + cols.map((c,i)=>`<th class="${c.num?'num':''}" data-i="${i}">${esc(c.l)}${i===sIdx?(sDesc?' ▼':' ▲'):''}</th>`).join("") + "</tr></thead><tbody>";
    for(const r of sorted){
      h += "<tr>" + cols.map(c => `<td class="${c.num?'num':''} ${c.cls?c.cls(r):''}">${c.fmt?c.fmt(r[c.k],r):esc(r[c.k] == null ? "" : r[c.k])}</td>`).join("") + "</tr>";
    }
    h += "</tbody>";
    el.innerHTML = h;
    el.querySelectorAll("th").forEach(th => th.onclick = () => {
      const i = +th.dataset.i;
      if(sIdx===i) sDesc=!sDesc; else { sIdx=i; sDesc=!!cols[i].num; }
      draw();
    });
  }
  draw();
}

function renderOverview(){
  const p = DATA.profiles[curIdx];
  const cpuClockTag = p.coarse_cpu ? " | CPU Clock: Coarse 10ms (per-zone CPU n/a)" : "";
  document.getElementById("subtitle").textContent = `${p.os} | PID ${p.pid} | JIT ${p.jit_enabled?'ON':'OFF'} | Sample ${p.sample_us}us (${p.sample_mode}) | Dropped events: ${p.dropped_events}${cpuClockTag}`;
  const fs = p.frame_stats || {};
  const cad = fs.cadence || {};
  const kpis = [
    ["Wall / CPU", `${p.dur_ms.toFixed(1)} ms`, `CPU ${p.cpu_ms.toFixed(1)} ms (${p.cpu_pct}%)`],
    ["Update MSPT", fs.count ? `${fs.avg_ms.toFixed(2)} ms` : "n/a", fs.count ? `P95 ${fs.p95_ms.toFixed(1)} | Max ${fs.max_ms.toFixed(1)} ms` : "No frame zones"],
    ["Cadence / FPS", cad.intervals ? `${cad.fps_avg.toFixed(1)} FPS` : "n/a", cad.intervals ? `dt P95 ${cad.dt_p95_ms.toFixed(1)}ms | Max gap ${cad.gap_max_ms.toFixed(1)}ms` : "Need >=2 frames"],
    ["GC Total", `${p.gc.total_ms.toFixed(2)} ms`, `Minor ${p.gc.minor_count}x (max ${p.gc.minor_max_ms}ms) | Peak ${p.gc.peak_kb.toFixed(0)} KB`],
    ["JIT Compile", `${p.jit.compile_ms.toFixed(2)} ms`, `${p.jit.compiles} traces (${p.jit.aborts} aborts, ${p.jit.flushes} flush)`],
    ["Trace Exits", p.jit.total_exits.toLocaleString(), `Active ${p.jit.active_traces} | Evicted ${p.jit.evicted_traces}`],
    ["Lua Samples", p.num_samples.toLocaleString(), `${p.sample_us}us mode='${esc(p.sample_mode)}'`],
  ];
  document.getElementById("kpis").innerHTML = kpis.map(([l,v,s])=>`<div class="kpi"><div class="lbl">${esc(l)}</div><div class="val">${esc(v)}</div><div class="sub">${s}</div></div>`).join("");

  const tot = p.vm_ticks.reduce((a,b)=>a+b,0);
  const bar = document.getElementById("vm-bar"), leg = document.getElementById("vm-legend");
  if(tot > 0){
    bar.innerHTML = p.vm_ticks.map((v,i)=> v ? `<div style="width:${(v*100/tot).toFixed(2)}%;background:${VM_COLORS[i]}" title="${esc(DATA.vm_buckets[i])}: ${(v*100/tot).toFixed(1)}%"></div>` : "").join("");
    leg.innerHTML = p.vm_ticks.map((v,i)=> v ? `<span><span class="dot" style="background:${VM_COLORS[i]}"></span>${esc(DATA.vm_buckets[i])}: <b>${(v*100/tot).toFixed(1)}%</b> (${v})</span>` : "").join("");
  } else {
    bar.innerHTML = ""; leg.textContent = "No async timer samples collected.";
  }

  document.getElementById("spike-detail").textContent = "";
  renderFramesChart();
  renderTable(document.getElementById("tbl-spikes"), [
    {k:"frame_idx",l:"#",num:true},
    {k:"t_ms",l:"Time ms",num:true,fmt:v=>v.toFixed(1)},
    {k:"wall_ms",l:"Wall ms",num:true,fmt:v=>v.toFixed(2),cls:r=>r.wall_ms>=100?"bad":r.wall_ms>=33.3?"warn":""},
    {k:"cpu_ms",l:"CPU ms",num:true,fmt:v=>v==null?"n/a":(p.coarse_cpu?"~"+v.toFixed(1):v.toFixed(2))},
    {k:"wait_ms",l:"Wait ms",num:true,fmt:v=>v==null?"n/a":(p.coarse_cpu?"~"+v.toFixed(1):v.toFixed(2)),cls:r=>{
      if(r.wait_ms==null) return "";
      if(p.coarse_cpu) return (r.wall_ms>=50 && r.wait_ms>=30 && r.wait_ms>r.wall_ms*0.4)?"bad":"";
      return r.wait_ms>=20?"bad":"";
    }},
    {k:"lua_ms",l:"Lua ms",num:true,fmt:v=>v.toFixed(2)},
    {k:"gc_ms",l:"GC ms",num:true,fmt:v=>v.toFixed(2)},
    {k:"inside_zones",l:"Top Inside Zones",fmt:zs=>(zs||[]).slice(0,3).map(z=>`${esc(z.name)}=${z.wall_ms.toFixed(1)}ms`).join(", ")},
    {k:"top_lua",l:"Top Sampled Lua / C / JIT",fmt:(ls,r)=>{
      if(!ls || !ls.length) return `<span style="color:var(--muted)">—</span>`;
      return ls.slice(0,2).map(x=>`${esc(x.name)} (${x.pct.toFixed(0)}%)`).join(", ") + ` <span style="color:var(--muted)">[${r.sample_weight||0}]</span>`;
    }},
  ], fs.spikes || [], 2, true);

  renderTable(document.getElementById("tbl-gaps"), [
    {k:"after_frame",l:"Between",fmt:(v,r)=>`#${r.after_frame}->#${r.before_frame}`},
    {k:"t_start_ms",l:"Start ms",num:true,fmt:v=>v.toFixed(1)},
    {k:"gap_ms",l:"Gap ms",num:true,fmt:v=>v.toFixed(2),cls:r=>r.gap_ms>=100?"bad":r.gap_ms>=33.3?"warn":""},
    {k:"dt_ms",l:"dt ms",num:true,fmt:v=>v.toFixed(2)},
    {k:"zones",l:"Active Zones (All Threads)",fmt:zs=>zs&&zs.length?zs.slice(0,3).map(z=>`[${esc(z.thread)}]${esc(z.name)}=${z.wall_ms.toFixed(1)}ms`).join(", "):`<span style="color:var(--muted)">(uninstrumented wait / OS / GPU)</span>`},
    {k:"top_lua",l:"Sampled Lua",fmt:ls=>ls&&ls.length?ls.slice(0,2).map(x=>`${esc(x.name)} (${x.pct.toFixed(0)}%)`).join(", "):`<span style="color:var(--muted)">—</span>`},
  ], fs.gap_stalls || [], 2, true);

  renderTable(document.getElementById("tbl-azones"), [
    {k:"name",l:"Active Zone"},
    {k:"vm",l:"VM State"},
    {k:"ticks",l:"Ticks",num:true},
  ], p.async_zones, 2, true);
}

function renderFramesChart(){
  const p = DATA.profiles[curIdx];
  const cv = document.getElementById("cv-frames");
  const w = Math.max(200, cv.clientWidth || 800), h = 190;
  cv.width = w * devicePixelRatio; cv.height = h * devicePixelRatio;
  const ctx = cv.getContext("2d"); ctx.scale(devicePixelRatio, devicePixelRatio);
  ctx.clearRect(0,0,w,h);
  const frames = p.frames;
  if(!frames.length){ ctx.fillStyle="#8b949e"; ctx.fillText("No frame boundary records in this capture.", 12, 30); return; }
  const valOf = f => frCadenceMode ? (f[13] != null ? f[13] : f[1]) : f[1];
  let maxMs = 40;
  for(const f of frames){ const v = valOf(f); if(v > maxMs) maxMs = v; }
  const plotW = Math.max(80, w - 52);
  // Guide lines 16.7ms and 33.3ms
  for(const ref of [16.67, 33.33]){
    const y = h - 22 - (ref / maxMs) * (h - 34);
    if(y > 10){
      ctx.strokeStyle = "#30363d"; ctx.setLineDash([4,4]); ctx.beginPath(); ctx.moveTo(42, y); ctx.lineTo(w, y); ctx.stroke(); ctx.setLineDash([]);
      ctx.fillStyle="#8b949e"; ctx.font="10px monospace"; ctx.fillText(ref.toFixed(0)+"ms", 4, y+3);
    }
  }
  function drawBar(f, x, barW){
    const primary = valOf(f);
    const totH = (primary / maxMs) * (h - 34);
    if(frCadenceMode){
      const updH = Math.min(totH, (f[1] / maxMs) * (h - 34));
      ctx.fillStyle = primary >= 100 ? "#f8514977" : primary >= 33.3 ? "#a371f777" : "#58a6ff55";
      ctx.fillRect(x, h - 22 - totH, barW, totH);
      ctx.fillStyle = f[1] >= 100 ? "#f85149" : f[1] >= 33.3 ? "#d29922" : "#3fb950";
      ctx.fillRect(x, h - 22 - updH, barW, updH);
    } else if(p.coarse_cpu){
      ctx.fillStyle = f[1] >= 100 ? "#f85149" : f[1] >= 33.3 ? "#d29922" : "#3fb950";
      ctx.fillRect(x, h - 22 - totH, barW, totH);
    } else {
      const cpuH = Math.min(totH, (f[2] / maxMs) * (h - 34));
      ctx.fillStyle = f[1] >= 100 ? "#f8514955" : f[1] >= 33.3 ? "#d2992255" : "#3fb95044";
      ctx.fillRect(x, h - 22 - totH, barW, totH);
      ctx.fillStyle = f[1] >= 100 ? "#f85149" : f[1] >= 33.3 ? "#d29922" : "#3fb950";
      ctx.fillRect(x, h - 22 - cpuH, barW, cpuH);
    }
  }
  // Map every frame into [44, 44+plotW] (peak-preserving column binning when frames > plotW)
  const colPeakIdx = [];
  if(frames.length <= plotW){
    const bw = plotW / frames.length;
    const barW = Math.max(1, bw - (bw >= 3 ? 1 : 0));
    frames.forEach((f, i) => drawBar(f, 44 + i * bw, barW));
  } else {
    const nCols = Math.floor(plotW);
    for(let c = 0; c < nCols; c++){
      const i0 = Math.floor((c * frames.length) / nCols);
      const i1 = Math.max(i0 + 1, Math.floor(((c + 1) * frames.length) / nCols));
      let best = i0;
      for(let i = i0 + 1; i < i1 && i < frames.length; i++) if(valOf(frames[i]) > valOf(frames[best])) best = i;
      colPeakIdx[c] = best;
      drawBar(frames[best], 44 + c, 1);
    }
  }
  function hitFrame(clientX){
    const r = cv.getBoundingClientRect();
    const px = clientX - r.left - 44;
    if(px < 0 || px >= plotW) return -1;
    if(frames.length <= plotW) return Math.min(frames.length - 1, Math.floor((px / plotW) * frames.length));
    const col = Math.min(colPeakIdx.length - 1, Math.floor(px));
    return col >= 0 ? colPeakIdx[col] : -1;
  }
  const spikeByIdx = new Map(((p.frame_stats && p.frame_stats.spikes) || []).map(s => [s.frame_idx - 1, s]));
  const gapByIdx = new Map(((p.frame_stats && p.frame_stats.gap_stalls) || []).map(g => [g.before_frame - 1, g]));
  cv.onmousemove = ev => {
    const idx = hitFrame(ev.clientX);
    if(idx >= 0 && idx < frames.length){
      const f = frames[idx];
      const dt = f[13] != null ? f[13] : f[1];
      const gap = f[14] != null ? f[14] : 0;
      const fps = dt > 0 ? (1000 / dt).toFixed(1) : "n/a";
      const cpuPart = p.coarse_cpu
        ? (f[1] >= 50 ? `CPU: ~${Math.min(f[2],f[1]).toFixed(1)}ms` : `CPU: n/a (coarse)`)
        : `CPU: ${f[2]}ms | Wait: ${Math.max(0,f[1]-f[2]).toFixed(2)}ms`;
      showTip(ev, `<b>Frame #${idx+1}</b> @ ${f[0]}ms<br>Update Wall: <b>${f[1]}ms</b> | ${cpuPart}<br>Cadence dt: <b>${dt}ms</b> (${fps} FPS) | Inter-Frame Gap: <b>${gap}ms</b><br>Lua: ${f[3]}ms | GC: ${f[4]}ms | JIT: ${f[5]}ms<br>Heap: ${f[6]}KB | Traces: ${f[8]} | Exits: ${f[12]}`);
    } else hideTip();
  };
  cv.onmouseleave = hideTip;
  cv.onclick = ev => {
    const idx = hitFrame(ev.clientX);
    if(idx >= 0 && idx < frames.length){
      const f = frames[idx];
      const dt = f[13] != null ? f[13] : f[1];
      const gap = f[14] != null ? f[14] : 0;
      const cpuPart = p.coarse_cpu
        ? (f[1] >= 50 ? `CPU: ~${Math.min(f[2],f[1]).toFixed(1)}ms` : `CPU: n/a`)
        : `CPU: <b>${f[2]}ms</b>, Wait: <b>${Math.max(0,f[1]-f[2]).toFixed(2)}ms</b>`;
      let extra = "";
      const sp = spikeByIdx.get(idx);
      if(sp){
        if(sp.inside_zones && sp.inside_zones.length)
          extra += `<br>Inside zones: ${sp.inside_zones.slice(0,5).map(z=>`<b>${esc(z.name)}</b>=${z.wall_ms.toFixed(1)}ms`).join(", ")}`;
        if(sp.top_lua && sp.top_lua.length)
          extra += `<br>Sampled Lua: ${sp.top_lua.slice(0,4).map(l=>`<b>${esc(l.name)}</b> (${l.pct.toFixed(0)}%)`).join(", ")} [${sp.sample_weight||0} samples]`;
        if(sp.top_paths && sp.top_paths.length)
          extra += `<br>Hot call path: <code>${esc(sp.top_paths[0].path)}</code> (${sp.top_paths[0].pct.toFixed(0)}%)`;
      }
      const gs = gapByIdx.get(idx);
      if(gs){
        const gzTxt = (gs.zones && gs.zones.length)
          ? gs.zones.slice(0,4).map(z=>`[${esc(z.thread)}]<b>${esc(z.name)}</b>=${z.wall_ms.toFixed(1)}ms`).join(", ")
          : `(uninstrumented wait / OS / GPU)`;
        extra += `<br>Preceding inter-frame gap (#${gs.after_frame}->#${gs.before_frame}, <b>${gs.gap_ms.toFixed(2)}ms</b>): ${gzTxt}`;
        if(gs.top_lua && gs.top_lua.length)
          extra += `<br>Gap sampled Lua: ${gs.top_lua.slice(0,3).map(l=>`<b>${esc(l.name)}</b> (${l.pct.toFixed(0)}%)`).join(", ")}`;
      }
      document.getElementById("spike-detail").innerHTML =
        `Selected <b>Frame #${idx+1}</b> @ t=${f[0]}ms — Wall: <b>${f[1]}ms</b>, dt: <b>${dt}ms</b>, Gap: <b>${gap}ms</b>, ${cpuPart}, Lua: ${f[3]}ms, GC: ${f[4]}ms, JIT: ${f[5]}ms, Heap: ${f[6]}KB, Compiles: ${f[9]}, Aborts: ${f[10]}, Flushes: ${f[11]}${extra}`;
    }
  };
}

// Zoomable Timeline
let tlMin = 0, tlMax = 100, tlDrag = null, tlHitBoxes = [];
function resetTlRange(){
  const list = tlAllProcs ? DATA.profiles : [DATA.profiles[curIdx]];
  tlMin = Math.min(...list.map(p=>p.base_off_ms));
  tlMax = Math.max(...list.map(p=>p.base_off_ms + Math.max(p.dur_ms, 1)));
}
function renderTimeline(){
  const cv = document.getElementById("cv-tl");
  const list = tlAllProcs ? DATA.profiles : [DATA.profiles[curIdx]];
  const rowH = 18, hdrH = 22;
  let totalRows = 0;
  for(const p of list) for(const tr of p.tracks) totalRows += Math.min(tr.max_depth, 18) + 1.5;
  const Hcss = Math.max(420, Math.min(6000, Math.ceil(totalRows * rowH + 40)));
  cv.style.height = Hcss + "px";
  const W = Math.max(200, cv.clientWidth || 800);
  cv.width = W * devicePixelRatio; cv.height = Hcss * devicePixelRatio;
  const ctx = cv.getContext("2d"); ctx.scale(devicePixelRatio, devicePixelRatio);
  ctx.clearRect(0,0,W,Hcss);
  const span = Math.max(0.01, tlMax - tlMin);
  const q = document.getElementById("tl-search").value.trim().toLowerCase();
  tlHitBoxes = [];

  // Time ruler
  ctx.fillStyle = "#161b22"; ctx.fillRect(0,0,W,20);
  ctx.fillStyle = "#8b949e"; ctx.font = "11px monospace";
  for(let i=0;i<=8;i++){
    const t = tlMin + span * (i/8), x = (i/8)*W;
    ctx.strokeStyle="#21262d"; ctx.beginPath(); ctx.moveTo(x,20); ctx.lineTo(x,Hcss); ctx.stroke();
    ctx.fillText(t.toFixed(span<20?2:1)+"ms", x+3, 14);
  }

  let y = 24;
  for(const p of list){
    const strs = p.tl_strings;
    for(const tr of p.tracks){
      ctx.fillStyle = "#161b22"; ctx.fillRect(0, y, W, hdrH);
      ctx.fillStyle = "#58a6ff"; ctx.font = "bold 11px monospace";
      ctx.fillText(`${p.name} — ${tr.name} (tid ${tr.tid})`, 8, y + 14);
      y += hdrH + 2;
      const maxD = Math.min(tr.max_depth, 18);
      for(const ev of tr.events){
        const ts = ev[0], dur = ev[1], d = ev[3];
        if(d >= maxD || ts + dur < tlMin || ts > tlMax) continue;
        const rawW = (dur / span) * W;
        if(rawW < 0.7 && d > 1) continue;
        const x1 = ((ts - tlMin) / span) * W;
        const bw = Math.max(1.2, rawW);
        const cx1 = Math.max(0, x1), cx2 = Math.min(W, x1 + bw), cbw = cx2 - cx1;
        if(cbw <= 0) continue;
        const ey = y + d * rowH;
        const name = strs[ev[5]] || "";
        const hi = q && name.toLowerCase().includes(q);
        ctx.fillStyle = hi ? "#fde047" : (CAT_COLORS[ev[4]] || "#58a6ff");
        ctx.globalAlpha = q && !hi ? 0.25 : 0.88;
        ctx.fillRect(cx1, ey, cbw, rowH - 2);
        // CPU portion bright bottom strip (only when high-res per-zone CPU clock is available)
        if(!p.coarse_cpu && cbw >= 4 && ev[2] < dur * 0.85){
          ctx.fillStyle = "#ffffffaa";
          ctx.fillRect(cx1, ey + rowH - 4, Math.max(1, (ev[2]/Math.max(dur,0.001))*cbw), 2);
        }
        ctx.globalAlpha = 1;
        if(cbw > 34){
          ctx.fillStyle = hi ? "#000" : "#fff";
          ctx.font = "11px monospace";
          ctx.save(); ctx.beginPath(); ctx.rect(cx1+2, ey, cbw-4, rowH-2); ctx.clip();
          ctx.fillText(name, cx1+3, ey+12);
          ctx.restore();
        }
        if(cbw >= 1.2 && tlHitBoxes.length < 30000) tlHitBoxes.push([cx1, ey, cbw, rowH-2, name, ev, strs, p.name, !!p.coarse_cpu]);
      }
      y += maxD * rowH + 8;
    }
  }
  document.getElementById("tl-info").textContent = `Window: ${tlMin.toFixed(2)}ms .. ${tlMax.toFixed(2)}ms (${span.toFixed(2)}ms) | Wheel=zoom, Drag=pan`;
}

const cvTl = document.getElementById("cv-tl");
cvTl.onwheel = ev => {
  ev.preventDefault();
  const r = cvTl.getBoundingClientRect(), frac = (ev.clientX - r.left) / r.width;
  const span = tlMax - tlMin, mid = tlMin + frac * span;
  const factor = ev.deltaY > 0 ? 1.35 : 0.72;
  const nspan = Math.max(0.05, span * factor);
  tlMin = mid - frac * nspan; tlMax = tlMin + nspan;
  renderTimeline();
};
cvTl.onmousedown = ev => { tlDrag = {x: ev.clientX, min: tlMin, max: tlMax}; };
window.addEventListener("mouseup", () => { tlDrag = null; });
cvTl.onmousemove = ev => {
  if(tlDrag){
    const dx = ev.clientX - tlDrag.x, span = tlDrag.max - tlDrag.min;
    const shift = -(dx / Math.max(1, cvTl.clientWidth)) * span;
    tlMin = tlDrag.min + shift; tlMax = tlDrag.max + shift;
    renderTimeline(); return;
  }
  const r = cvTl.getBoundingClientRect(), mx = ev.clientX - r.left, my = ev.clientY - r.top;
  for(let i = tlHitBoxes.length - 1; i >= 0; i--){
    const b = tlHitBoxes[i];
    if(mx >= b[0]-1 && mx <= b[0]+b[2]+1 && my >= b[1] && my <= b[1]+b[3]){
      const e = b[5], det = e[6] >= 0 ? `<br>Detail: ${esc(b[6][e[6]])}` : "";
      const cpuTxt = b[8]
        ? `CPU: n/a (coarse OS clock)`
        : `CPU: ${e[2]}ms | Wait: ${Math.max(0, e[1]-e[2]).toFixed(3)}ms`;
      showTip(ev, `<b>${esc(b[4])}</b> (${esc(b[7])})<br>Start: ${e[0]}ms | Wall: <b>${e[1]}ms</b> | ${cpuTxt}${det}`);
      return;
    }
  }
  hideTip();
};
cvTl.onmouseleave = hideTip;
document.getElementById("tl-reset").onclick = () => { resetTlRange(); renderTimeline(); };
document.getElementById("tl-all").onclick = () => { tlAllProcs = !tlAllProcs; document.getElementById("tl-all").classList.toggle("active", tlAllProcs); resetTlRange(); renderTimeline(); };
document.getElementById("tl-search").oninput = renderTimeline;

// Interactive Flamegraph
let flZoomNode = null, flBoxes = [];
function flColor(name){
  if(name.startsWith("[JIT")) return "#2ea043";
  if(name.startsWith("[C]")) return "#1f6feb";
  if(name.startsWith("[builtin")) return "#8957e5";
  let h=0; for(let i=0;i<name.length;i++) h=(h*31+name.charCodeAt(i))>>>0;
  return `hsl(${(h%50)+15},72%,42%)`;
}
function renderFlame(){
  const p = DATA.profiles[curIdx];
  const root = flZoomNode || p.flame;
  const cv = document.getElementById("cv-flame");
  const W = Math.max(200, cv.clientWidth || 800), rowH = 20;
  function depthOf(n){
    if(!n || !n.c || !n.c.length) return 1;
    let m = 0;
    for(const ch of n.c){ const d = depthOf(ch); if(d > m) m = d; }
    return 1 + m;
  }
  const maxD = Math.max(6, depthOf(root));
  const Hcss = Math.max(320, maxD * rowH + 24);
  cv.style.height = Hcss + "px";
  cv.width = W * devicePixelRatio; cv.height = Hcss * devicePixelRatio;
  const ctx = cv.getContext("2d"); ctx.scale(devicePixelRatio, devicePixelRatio);
  ctx.clearRect(0,0,W,Hcss);
  flBoxes = [];
  const flInfo = document.getElementById("fl-info");
  flInfo.textContent = flZoomNode ? `Zoomed: ${flZoomNode.n} (${(flZoomNode.v*100/(p.flame.v||1)).toFixed(1)}% of root) — Click Reset Zoom to return` : "Click any frame to zoom in";
  if(!root || !root.v){ ctx.fillStyle="#8b949e"; ctx.fillText("No Lua stack samples collected.", 12, 30); return; }
  const q = document.getElementById("fl-search").value.trim().toLowerCase();
  const rootTot = p.flame.v || 1;
  const zoomTot = root.v || 1;
  function drawNode(node, x, w, depth){
    if(w < 0.8) return;
    const y = depth * rowH + 4;
    const hi = q && node.n.toLowerCase().includes(q);
    ctx.fillStyle = hi ? "#fde047" : (depth===0 ? "#30363d" : flColor(node.n));
    ctx.globalAlpha = q && !hi ? 0.25 : 0.92;
    ctx.fillRect(x, y, Math.max(1, w - 1), rowH - 2);
    ctx.globalAlpha = 1;
    if(w > 32){
      ctx.fillStyle = hi ? "#000" : "#fff"; ctx.font = "11px monospace";
      ctx.save(); ctx.beginPath(); ctx.rect(x+2, y, w-5, rowH-2); ctx.clip();
      ctx.fillText(node.n, x+3, y+13); ctx.restore();
    }
    flBoxes.push([x, y, w, rowH-2, node]);
    if(node.c){
      let cx = x;
      for(const ch of node.c){
        const cw = (ch.v / node.v) * w;
        drawNode(ch, cx, cw, depth + 1);
        cx += cw;
      }
    }
  }
  drawNode(root, 0, W, 0);
  cv.onmousemove = ev => {
    const r = cv.getBoundingClientRect(), mx = ev.clientX-r.left, my = ev.clientY-r.top;
    for(const b of flBoxes){
      if(mx>=b[0] && mx<=b[0]+b[2] && my>=b[1] && my<=b[1]+b[3]){
        const nd = b[4];
        const kidsV = nd.c ? nd.c.reduce((a,k)=>a+k.v, 0) : 0;
        const selfV = Math.max(0, nd.v - kidsV);
        const zInfo = flZoomNode ? ` | Zoomed: ${(nd.v*100/zoomTot).toFixed(1)}%` : "";
        showTip(ev, `<b>${esc(nd.n)}</b><br>Total: <b>${(nd.v*100/rootTot).toFixed(2)}%</b> (${nd.v})${zInfo}<br>Self: <b>${(selfV*100/rootTot).toFixed(2)}%</b> (${selfV} samples)`);
        return;
      }
    }
    hideTip();
  };
  cv.onmouseleave = hideTip;
  cv.onclick = ev => {
    const r = cv.getBoundingClientRect(), mx = ev.clientX-r.left, my = ev.clientY-r.top;
    for(const b of flBoxes){
      if(mx>=b[0] && mx<=b[0]+b[2] && my>=b[1] && my<=b[1]+b[3]){ flZoomNode = b[4]; renderFlame(); return; }
    }
  };
}
document.getElementById("fl-reset").onclick = () => { flZoomNode = null; renderFlame(); };
document.getElementById("fl-search").oninput = renderFlame;

function renderZones(){
  const p = DATA.profiles[curIdx];
  const q = document.getElementById("z-filter").value.trim().toLowerCase();
  const rows = q ? p.zones.filter(z => z.name.toLowerCase().includes(q) || z.cat.includes(q)) : p.zones;
  renderTable(document.getElementById("tbl-zones"), [
    {k:"name",l:"Zone"},
    {k:"cat",l:"Cat"},
    {k:"threads",l:"Thread"},
    {k:"calls",l:"Calls",num:true},
    {k:"self_ms",l:"Self ms",num:true,fmt:v=>v.toFixed(2)},
    {k:"self_pct",l:"Self%",num:true,fmt:v=>v.toFixed(1)+"%"},
    {k:"total_ms",l:"Total ms",num:true,fmt:v=>v.toFixed(2)},
    {k:"cpu_ms",l:"CPU ms",num:true,fmt:v=>v==null?"n/a":v.toFixed(2)},
    {k:"cpu_ratio",l:"CPU/W%",num:true,fmt:v=>v==null?"n/a":v.toFixed(0)+"%",cls:r=>(r.cpu_ratio!=null&&r.cpu_ratio<70&&r.total_ms>=2)?"bad":""},
    {k:"avg_us",l:"Avg us",num:true,fmt:v=>v.toFixed(1)},
    {k:"max_ms",l:"Max ms",num:true,fmt:v=>v.toFixed(2)},
  ], rows, 4, true);
}
document.getElementById("z-filter").oninput = renderZones;

function renderModules(){
  const p = DATA.profiles[curIdx];
  const q = document.getElementById("m-filter").value.trim().toLowerCase();
  const mods = p.modules || [];
  const rows = q ? mods.filter(m => m.bucket.toLowerCase().includes(q) || m.type.toLowerCase().includes(q) || m.top_func.toLowerCase().includes(q)) : mods;
  renderTable(document.getElementById("tbl-modules"), [
    {k:"type",l:"Type"},
    {k:"bucket",l:"Mod / Subsystem"},
    {k:"self_pct",l:"Self%",num:true,fmt:v=>v.toFixed(1)+"%"},
    {k:"total_pct",l:"Incl%",num:true,fmt:v=>v.toFixed(1)+"%"},
    {k:"self_w",l:"Self",num:true},
    {k:"total_w",l:"Incl",num:true},
    {k:"top_func",l:"Top Function"},
  ], rows, 2, true);
}
document.getElementById("m-filter").oninput = renderModules;

function renderHotLua(){
  const p = DATA.profiles[curIdx];
  renderModules();
  renderTable(document.getElementById("tbl-lua"), [
    {k:"self_pct",l:"Self%",num:true,fmt:v=>v.toFixed(1)+"%"},
    {k:"total_pct",l:"Tot%",num:true,fmt:v=>v.toFixed(1)+"%"},
    {k:"self_w",l:"Self",num:true},
    {k:"name",l:"Function / Trace"},
  ], p.hot_lua, 0, true);
  renderTable(document.getElementById("tbl-aborts"), [
    {k:"count",l:"Count",num:true},
    {k:"work_ms",l:"Work ms",num:true,fmt:v=>(v||0).toFixed(2)},
    {k:"ir",l:"Wasted IR",num:true},
    {k:"reason",l:"Abort Reason"},
    {k:"loc",l:"Location"},
  ], p.aborts, 0, true);
  renderTable(document.getElementById("tbl-traces"), [
    {k:"tr",l:"Trace",num:true},
    {k:"hits",l:"Hits",num:true},
    {k:"exits",l:"Exits",num:true},
    {k:"nins",l:"IR",num:true},
    {k:"mc",l:"MC B",num:true},
    {k:"link",l:"Link"},
    {k:"loc",l:"Location"},
  ], p.traces, 1, true);
  renderTable(document.getElementById("tbl-texits"), [
    {k:"count",l:"Exits",num:true},
    {k:"tr",l:"Trace",num:true},
    {k:"ex",l:"Exit#",num:true},
    {k:"state",l:"State"},
    {k:"keys",l:"Keys",num:true},
    {k:"last_abort",l:"Last Abort"},
    {k:"loc",l:"Snapshot Location"},
  ], p.texits, 0, true);
  const al = p.alloc || {};
  renderTable(document.getElementById("tbl-alloc-sites"), [
    {k:"pct",l:"Share%",num:true,fmt:v=>v.toFixed(1)+"%"},
    {k:"kb",l:"Alloc KB",num:true,fmt:v=>v.toFixed(1)},
    {k:"samples",l:"Samples",num:true},
    {k:"dom_type",l:"Type"},
    {k:"name",l:"Allocation Site"},
  ], al.hot_sites || [], 1, true);
  renderTable(document.getElementById("tbl-alloc-types"), [
    {k:"type",l:"Object Type"},
    {k:"kb",l:"Alloc KB",num:true,fmt:v=>v.toFixed(1)},
    {k:"pct",l:"Share%",num:true,fmt:v=>v.toFixed(1)+"%"},
    {k:"samples",l:"Samples",num:true},
  ], al.by_type || [], 1, true);
}

function renderAll(){
  flZoomNode = null;
  const tlAllBtn = document.getElementById("tl-all");
  tlAllBtn.classList.toggle("hidden", DATA.profiles.length <= 1);
  tlAllBtn.classList.toggle("active", tlAllProcs);
  resetTlRange();
  renderOverview();
  renderZones();
  renderHotLua();
  if(curTab==="timeline") renderTimeline();
  if(curTab==="flame") renderFlame();
}
let resizeTimer = null;
window.addEventListener("resize", () => {
  clearTimeout(resizeTimer);
  resizeTimer = setTimeout(() => {
    if(curTab==="overview") renderFramesChart();
    if(curTab==="timeline") renderTimeline();
    if(curTab==="flame") renderFlame();
  }, 80);
});
renderAll();
</script>
</body>
</html>
"""

__all__ = ["export_html"]
