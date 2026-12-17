"""CLI diagnostic report formatter for StarveJIT SJProf."""
from __future__ import annotations

import collections

from .analytics import analyze_allocs, analyze_frames, analyze_samples, merge_zone_stats
from .models import (
    EVICT_STAGE_NAMES,
    EXIT_STATE_NAMES,
    FLUSH_REASON_NAMES,
    ProfileData,
    TRLINK_NAMES,
    VM_BUCKETS,
)

# ---- CLI Report Formatter -------------------------------------------------

def format_report(prof: ProfileData, top_n: int = 20, sort_by: str = "self", top_spikes: int = 8) -> str:
    lines: list[str] = []
    dur_ms = prof.duration_wall_ns / 1e6
    cpu_ms = prof.duration_cpu_ns / 1e6
    cpu_pct = (cpu_ms * 100.0 / dur_ms) if dur_ms > 0 else 0.0
    wait_ms = max(0.0, dur_ms - cpu_ms)
    tot_ev = sum(len(th.events) for th in prof.threads)
    tot_drop = sum(th.dropped_events for th in prof.threads)
    sm = prof.summary

    lines.append("=" * 88)
    lines.append(f"  STARVEJIT ADVANCED PROFILER REPORT — {prof.display_name}")
    lines.append("=" * 88)
    lines.append(
        f"  File: {prof.path} | OS: {'Win64/Proton' if prof.is_windows else 'Linux x64'} | "
        f"PID: {prof.pid} | JIT: {'ON' if prof.jit_enabled else 'OFF'}"
    )
    cpu_note = " [coarse 10ms OS clock]" if prof.coarse_cpu else ""
    lines.append(
        f"  Wall: {dur_ms:,.1f} ms | Main CPU: {cpu_ms:,.1f} ms ({cpu_pct:.1f}%) | "
        f"Wait/Blocked: {wait_ms:,.1f} ms ({max(0.0, 100.0 - cpu_pct):.1f}%){cpu_note}"
    )
    alloc_info = ""
    if prof.version >= 2 and (prof.alloc_interval_bytes > 0 or sm.get("alloc_total_bytes", 0) > 0):
        alloc_info = (
            f" | Alloc: {sm.get('alloc_total_bytes', 0)/1024.0:,.1f}KB "
            f"({len(prof.alloc_samples):,}@{prof.alloc_interval_bytes//1024}KB)"
        )
    lines.append(
        f"  Threads: {len(prof.threads)} | Events: {tot_ev:,} (dropped: {tot_drop:,}) | "
        f"Frames: {len(prof.frames):,} | Samples: {len(prof.samples):,} "
        f"(interval={prof.sample_interval_us}us, mode='{prof.sample_mode}'){alloc_info}"
    )

    # 1. Frames, Cadence & Spike Inspector
    fr = analyze_frames(prof, top_spikes=top_spikes)
    if fr["count"] > 0:
        lines.append("")
        lines.append("-- 1. Frame Pacing (MSPT), Cadence & Spike Inspector " + "-" * 35)
        if prof.coarse_cpu:
            avg_cpu_txt = f"~{min(fr['avg_cpu_ms'], fr['avg_ms']):.2f}ms" if fr["count"] >= 20 else "n/a"
        else:
            avg_cpu_txt = f"{fr['avg_cpu_ms']:.2f}ms"
        lines.append(
            f"  Update MSPT: {fr['count']} frames | Avg: {fr['avg_ms']:.2f}ms (CPU {avg_cpu_txt}, "
            f"Lua {fr['avg_lua_ms']:.2f}ms, GC {fr['avg_gc_ms']:.2f}ms, JIT {fr['avg_jit_ms']:.2f}ms)"
        )
        lines.append(
            f"  Update P50: {fr['p50_ms']:.2f}ms | P90: {fr['p90_ms']:.2f}ms | P95: {fr['p95_ms']:.2f}ms | "
            f"P99: {fr['p99_ms']:.2f}ms | Max: {fr['max_ms']:.2f}ms | "
            f">=30ms: {fr['over_30ms']} | >=33.333ms: {fr['over_33ms']} | >=50ms: {fr['over_50ms']} | >=100ms: {fr['over_100ms']}"
        )
        cad = fr.get("cadence") or {}
        if cad.get("intervals", 0) > 0:
            lines.append(
                f"  Cadence (dt): {cad['fps_avg']:.1f} FPS avg | dt Avg: {cad['dt_avg_ms']:.2f}ms | "
                f"P50: {cad['dt_p50_ms']:.2f}ms | P95: {cad['dt_p95_ms']:.2f}ms | "
                f"P99: {cad['dt_p99_ms']:.2f}ms | Max: {cad['dt_max_ms']:.2f}ms | "
                f">=30ms: {cad['dt_over_30ms']} | >=33.333ms: {cad['dt_over_33ms']} | >=50ms: {cad['dt_over_50ms']} | >=100ms: {cad['dt_over_100ms']}"
            )
            lines.append(
                f"  Inter-Frame Gap (outside Update): Avg: {cad['gap_avg_ms']:.2f}ms | "
                f"P95: {cad['gap_p95_ms']:.2f}ms | Max: {cad['gap_max_ms']:.2f}ms | "
                f">=30ms: {cad['gap_over_30ms']} | >=33.333ms: {cad['gap_over_33ms']} | >=50ms: {cad['gap_over_50ms']} | >=100ms: {cad['gap_over_100ms']}"
            )
        lines.append("  Worst Spike Frames (Update duration):")
        for sp in fr["spikes"]:
            flags = []
            if prof.coarse_cpu:
                if sp["cpu_ms"] is not None:
                    eff_cpu = sp["cpu_ms"]
                    eff_wait = sp["wait_ms"] or 0.0
                    cpu_s = f"~{eff_cpu:5.1f}ms"
                    if eff_wait >= 30.0 and eff_wait > sp["wall_ms"] * 0.4:
                        flags.append(f"WAIT~{eff_wait:.1f}ms")
                else:
                    cpu_s = "    n/a"
            else:
                cpu_s = f"{sp['cpu_ms']:6.2f}ms"
                if (sp["wait_ms"] or 0.0) >= 5.0 and (sp["wait_ms"] or 0.0) > sp["wall_ms"] * 0.3:
                    flags.append(f"WAIT={sp['wait_ms']:.1f}ms")
            if sp["flushes"]:
                flags.append(f"FLUSH={sp['flushes']}")
            if sp["evictions"]:
                flags.append(f"EVICT={sp['evictions']}")
            if sp["compiles"]:
                flags.append(f"cmp={sp['compiles']}")
            if sp["aborts"]:
                flags.append(f"abt={sp['aborts']}")
            flag_s = (" [" + " ".join(flags) + "]") if flags else ""
            lines.append(
                f"    #{sp['frame_idx']:<4d} @ t={sp['t_ms']:7.1f}ms: wall={sp['wall_ms']:7.2f}ms "
                f"cpu={cpu_s} lua={sp['lua_ms']:6.2f}ms gc={sp['gc_ms']:5.2f}ms "
                f"jit={sp['jit_ms']:5.2f}ms heap={sp['heap_kb']:,.0f}KB{flag_s}"
            )
            if sp["inside_zones"]:
                parts = [f"{z['name']}={z['wall_ms']:.1f}ms" for z in sp["inside_zones"][:5]]
                lines.append(f"          inside: {', '.join(parts)}")
            if sp.get("top_lua"):
                lparts = [f"{lf['name']} ({lf['pct']:.0f}%)" for lf in sp["top_lua"][:3]]
                lines.append(f"          lua   : {', '.join(lparts)} [{sp['sample_weight']} samples]")
        if fr.get("gap_stalls"):
            lines.append("  Worst Inter-Frame Gap Stalls (>33.3ms outside Update):")
            for gs in fr["gap_stalls"]:
                lines.append(
                    f"    #{gs['after_frame']}->#{gs['before_frame']} "
                    f"@ t={gs['t_start_ms']:7.1f}..{gs['t_end_ms']:7.1f}ms: "
                    f"gap={gs['gap_ms']:7.2f}ms (dt={gs['dt_ms']:7.2f}ms, next_upd={gs['next_wall_ms']:.2f}ms)"
                )
                if gs["zones"]:
                    zparts = [
                        f"[{z['thread']}]{z['name']}={z['wall_ms']:.1f}ms"
                        for z in gs["zones"][:5]
                    ]
                    lines.append(f"          zones : {', '.join(zparts)}")
                else:
                    lines.append("          zones : (no instrumented zones — OS sleep / SwapBuffers / GPU / driver stall)")
                if gs.get("top_lua"):
                    lparts = [f"{lf['name']} ({lf['pct']:.0f}%)" for lf in gs["top_lua"][:3]]
                    lines.append(f"          lua   : {', '.join(lparts)} [{gs['sample_weight']} samples]")

    # 2. Async Wall-Clock VM State & Stall Zones
    vm_ticks = sm["async_vm_ticks"]
    tot_ticks = sum(vm_ticks)
    if tot_ticks > 0:
        lines.append("")
        lines.append("-- 2. VM State & Engine Wall-Clock Attribution (Async Timer) " + "-" * 27)
        bar_parts = []
        for idx, bname in enumerate(VM_BUCKETS):
            pct = vm_ticks[idx] * 100.0 / tot_ticks
            if vm_ticks[idx] > 0:
                bar_parts.append(f"{bname}: {pct:.1f}% ({vm_ticks[idx]})")
        lines.append("  " + " | ".join(bar_parts))
        if prof.async_zones:
            az_by_name: dict[str, list[int]] = collections.defaultdict(lambda: [0] * 7)
            for az in prof.async_zones:
                nm = prof.s(az.zone_str_id) or "(no active zone)"
                az_by_name[nm][az.vm_bucket] += az.ticks
                az_by_name[nm][6] += az.ticks
            top_az = sorted(az_by_name.items(), key=lambda kv: -kv[1][6])[:10]
            lines.append("  Top Active Zones at Async Timer Ticks (catches blocking C++ stalls!):")
            for nm, arr in top_az:
                pct = arr[6] * 100.0 / tot_ticks
                dom = max(range(6), key=lambda i: arr[i])
                lines.append(f"    {pct:5.1f}% ({arr[6]:5d} ticks)  {nm:<40s}  [{VM_BUCKETS[dom]}]")

    # 3. Zones Table
    zones = merge_zone_stats(prof)
    if zones:
        eff_sort = "self" if (prof.coarse_cpu and sort_by == "cpu") else sort_by
        sort_key = {
            "self": lambda z: -z["self_wall_ns"],
            "total": lambda z: -z["total_wall_ns"],
            "cpu": lambda z: -z["total_cpu_ns"],
            "max": lambda z: -z["max_wall_ns"],
            "calls": lambda z: -z["calls"],
        }.get(eff_sort, lambda z: -z["self_wall_ns"])
        zones.sort(key=sort_key)
        lines.append("")
        sort_note = f"{eff_sort} (cpu unavailable on coarse clock)" if (prof.coarse_cpu and sort_by == "cpu") else eff_sort
        lines.append(f"-- 3. Native C++ & Lua Zones (top {min(top_n, len(zones))}, sorted by {sort_note}) " + "-" * 32)
        lines.append(
            f"  {'Zone':<34s} {'Cat':<7s} {'Calls':>7s} {'Self ms':>8s} {'Self%':>6s} "
            f"{'Tot ms':>8s} {'CPU ms':>8s} {'CPU/W':>6s} {'Max ms':>7s}"
        )
        for z in zones[:top_n]:
            tw = z["total_wall_ns"] / 1e6
            sw = z["self_wall_ns"] / 1e6
            tc = z["total_cpu_ns"] / 1e6
            mx = z["max_wall_ns"] / 1e6
            spct = (sw * 100.0 / dur_ms) if dur_ms > 0 else 0.0
            if prof.coarse_cpu:
                cpu_s = f"{'n/a':>8s}"
                ratio_s = f"{'n/a':>6s} "
            else:
                cpu_s = f"{tc:8.2f}"
                ratio = (tc * 100.0 / tw) if tw > 0.001 else 100.0
                ratio_s = f"{ratio:5.0f}%" + ("*" if ratio < 70.0 and tw >= 2.0 else " ")
            thr_tag = ""
            if z["threads"] and z["threads"] != ["Main"]:
                thr_tag = " [" + ",".join(z["threads"][:2]) + "]"
            full_nm = z["name"] + thr_tag
            nm = full_nm if len(full_nm) <= 34 else full_nm[:31] + "..."
            lines.append(
                f"  {nm:<34s} {z['cat']:<7s} {z['calls']:7d} {sw:8.2f} {spct:5.1f}% "
                f"{tw:8.2f} {cpu_s} {ratio_s} {mx:7.2f}"
            )
        if prof.coarse_cpu:
            lines.append("  (Per-zone CPU omitted: coarse 10ms OS thread CPU clock under Wine/Proton; see Session CPU & Async Active Zones)")
        else:
            lines.append("  (* CPU/W < 70% indicates wall-clock wait/sleep/lock/GPU stall inside zone)")

    # 4. Sampled Lua Functions, Mod/Subsystem Attribution & Call Stacks
    sa = analyze_samples(prof)
    if sa["total_weight"] > 0:
        lines.append("")
        lines.append(f"-- 4. Hot Lua / C / JIT Functions (Sampled, total weight={sa['total_weight']:,}) " + "-" * 18)
        lines.append(f"  {'Self%':>6s} {'Tot%':>6s} {'Self':>6s}  {'VM':<11s} {'Function / Trace'}")
        for hf in sa["hot_funcs"][:top_n]:
            vm_str = " ".join(f"{k}:{v}" for k, v in sorted(hf["vm"].items(), key=lambda kv: -kv[1])[:2])
            lines.append(
                f"  {hf['self_pct']:5.1f}% {hf['total_pct']:5.1f}% {hf['self_w']:6d}  {vm_str:<11s} {hf['name']}"
            )
        if sa.get("by_module"):
            lines.append("")
            lines.append("-- 4b. Per-Mod / Per-Subsystem Lua Attribution " + "-" * 41)
            lines.append(f"  {'Self%':>6s} {'Incl%':>6s} {'Self':>6s} {'Incl':>6s}  {'Type':<10s} {'Mod / Subsystem':<28s} {'Top Function'}")
            for bm in sa["by_module"][:min(top_n, 25)]:
                bname = bm["bucket"] if len(bm["bucket"]) <= 28 else bm["bucket"][:25] + "..."
                tfn = bm["top_func"] if len(bm["top_func"]) <= 44 else bm["top_func"][:41] + "..."
                lines.append(
                    f"  {bm['self_pct']:5.1f}% {bm['total_pct']:5.1f}% {bm['self_w']:6d} {bm['total_w']:6d}  "
                    f"{bm['type']:<10s} {bname:<28s} {tfn}"
                )
        if sa["hot_stacks"]:
            lines.append("  Top Call Paths (leaf <- caller):")
            for hs in sa["hot_stacks"][:8]:
                path_s = " <- ".join(reversed(hs["stack"][-4:]))
                lines.append(f"    {hs['pct']:5.1f}% ({hs['weight']:5d})  {path_s}")

    # 5. JIT Diagnostics
    lines.append("")
    lines.append("-- 5. StarveJIT Compiler Diagnostics " + "-" * 51)
    lines.append(
        f"  Compiles: {sm['jit_compiles']} (side={sm['jit_side_traces']}) | "
        f"Compile time: {sm['jit_compile_wall_ns']/1e6:.2f}ms (max={sm['jit_compile_max_ns']/1e6:.2f}ms) | "
        f"Active traces: {sm['jit_active_traces']}"
    )
    lines.append(
        f"  Aborts: {sm['jit_aborts']} | Flushes: {sm['jit_flushes']} | "
        f"Evictions: {sm['jit_evicts']} (traces={sm['jit_evicted_traces']}, "
        f"mcode={sm['jit_evicted_mcode_bytes']/1024.0:.1f}KB) | Total Exits: {sm['jit_total_exits']:,}"
    )
    if prof.version >= 2:
        rec_ok = sm.get("jit_rec_ok_count", 0)
        rec_ab = sm.get("jit_rec_abort_count", 0)
        if rec_ok > 0 or rec_ab > 0:
            lines.append(
                f"  Recording: OK {rec_ok}x (span={sm.get('jit_rec_ok_wall_ns',0)/1e6:.2f}ms, "
                f"work={sm.get('jit_rec_ok_work_ns',0)/1e6:.2f}ms, IR={sm.get('jit_rec_ok_ir',0):,}, "
                f"snap={sm.get('jit_rec_ok_snap',0):,}) | "
                f"Wasted/Aborted {rec_ab}x (span={sm.get('jit_rec_abort_wall_ns',0)/1e6:.2f}ms, "
                f"work={sm.get('jit_rec_abort_work_ns',0)/1e6:.2f}ms, max={sm.get('jit_rec_max_abort_ns',0)/1e6:.2f}ms, "
                f"IR={sm.get('jit_rec_abort_ir',0):,}, snap={sm.get('jit_rec_abort_snap',0):,}, "
                f"retries={sm.get('jit_rec_retries',0)})"
            )
        pic_tot = (
            sm.get("jit_pic_armed", 0) + sm.get("jit_pic_promoted", 0) + sm.get("jit_pic_inserts", 0)
            + sm.get("jit_pic_full_exits", 0) + sm.get("jit_pic_miss_exits", 0)
            + sm.get("jit_pic_closed_exits", 0) + sm.get("jit_pic_disqual_exits", 0)
        )
        if pic_tot > 0:
            lines.append(
                f"  SJPIC Health: armed={sm.get('jit_pic_armed',0)} promoted={sm.get('jit_pic_promoted',0)} "
                f"inserts={sm.get('jit_pic_inserts',0)} | exits: miss={sm.get('jit_pic_miss_exits',0):,} "
                f"full={sm.get('jit_pic_full_exits',0):,} closed={sm.get('jit_pic_closed_exits',0):,} "
                f"disqualified={sm.get('jit_pic_disqual_exits',0):,}"
            )
        ev_att = sm.get("jit_evict_attempts", 0)
        fl_reasons = sm.get("jit_flush_reasons") or []
        if ev_att > 0 or any(fl_reasons):
            rparts = [
                f"{FLUSH_REASON_NAMES[i]}={c}"
                for i, c in enumerate(fl_reasons)
                if c > 0 and i < len(FLUSH_REASON_NAMES)
            ]
            rstr = ", ".join(rparts) if rparts else "none"
            lines.append(
                f"  MCode & Eviction: attempts={ev_att} (fail={sm.get('jit_evict_failures',0)}, "
                f"reclaim_only={sm.get('jit_evict_reclaim_only',0)}, "
                f"mcode_att={sm.get('jit_evict_mcode_attempts',0)}, mcode_fail={sm.get('jit_evict_mcode_failures',0)}) | "
                f"slabs reclaimed={sm.get('jit_evict_slabs_reclaimed',0)}/{sm.get('jit_evict_slabs_picked',0)} | "
                f"Flush reasons: {rstr}"
            )
            lines.append(
                f"    Slab Blockers (cumulative): exitstub={sm.get('jit_evict_blk_exitstub',0)} "
                f"pinned={sm.get('jit_evict_blk_pinned',0)} "
                f"pic_stub={sm.get('jit_evict_blk_pic_stub',0)} "
                f"cross_link={sm.get('jit_evict_blk_cross_link',0)}"
            )
            if prof.evict_diags:
                bad_ev = [e for e in prof.evict_diags if not e.succeeded] or prof.evict_diags
                lines.append(f"    Eviction Events ({len(prof.evict_diags)} recorded, showing up to 5):")
                for er in bad_ev[:5]:
                    stg = EVICT_STAGE_NAMES[er.fail_stage] if 0 <= er.fail_stage < len(EVICT_STAGE_NAMES) else str(er.fail_stage)
                    lines.append(
                        f"      t={er.ts_ns/1e6:7.1f}ms {'mcode' if er.need_mcode else 'slots':<5s} "
                        f"{'OK' if er.succeeded else 'FAIL':<4s}({stg}) "
                        f"evict={er.evicted_traces}/{er.live_traces} "
                        f"slabs={er.total_slabs}(recl={er.reclaimable_slabs},pick={er.picked_slabs},freed={er.reclaimed_slabs}) "
                        f"blk[estub={er.blk_exitstub} pin={er.blk_pinned} pic={er.blk_pic_stub} xl={er.blk_cross_link}] "
                        f"mc={er.mcode_before>>10}->{er.mcode_after>>10}KB"
                    )
            if prof.flush_diags:
                lines.append(f"    Flush Events ({len(prof.flush_diags)} recorded, showing up to 5):")
                for fl in prof.flush_diags[:5]:
                    rn = FLUSH_REASON_NAMES[fl.reason] if 0 <= fl.reason < len(FLUSH_REASON_NAMES) else str(fl.reason)
                    lines.append(
                        f"      t={fl.ts_ns/1e6:7.1f}ms reason={rn:<11s} prev_traces={fl.prev_traces:<5d} "
                        f"mcode={fl.mcode_bytes/1024.0:,.0f}KB slabs={fl.total_slabs} "
                        f"(exitstub={fl.slabs_exitstub}, pic_stub={fl.slabs_pic_stub})"
                    )

    hot_traces = sorted(
        (t for t in prof.traces.values() if t.timer_hits > 0 or t.total_exits > 0),
        key=lambda t: (-t.timer_hits, -t.total_exits),
    )[:10]
    if hot_traces:
        lines.append("  Top Hot JIT Traces:")
        for t in hot_traces:
            lt = TRLINK_NAMES.get(t.linktype, str(t.linktype))
            pic_s = " [PIC]" if t.pic_hub else ""
            lines.append(
                f"    Trace #{t.traceno:<4d} hits={t.timer_hits:<5d} exits={t.total_exits:<7d} "
                f"ir={t.nins:<4d} mc={t.szmcode:<5d}B ({lt}){pic_s}  {prof.s(t.loc_str_id)}"
            )

    if prof.aborts:
        top_ab = sorted(prof.aborts, key=lambda a: (-a.count, -a.wasted_work_ns))[:10]
        lines.append("  Top JIT Trace Aborts:")
        for a in top_ab:
            if prof.version >= 2 and (a.wasted_wall_ns > 0 or a.wasted_ir > 0 or a.retries > 0):
                extra = (
                    f" [work={a.wasted_work_ns/1e6:.2f}ms span={a.wasted_wall_ns/1e6:.2f}ms "
                    f"ir={a.wasted_ir} snap={a.wasted_snap}"
                    + (f" retry={a.retries}" if a.retries else "")
                    + "]"
                )
            else:
                extra = ""
            lines.append(f"    {a.count:6d}x  {prof.s(a.reason_str_id):<34s} @ {prof.s(a.loc_str_id)}{extra}")

    if prof.texits:
        top_te = sorted(prof.texits, key=lambda e: (-e.count, -e.abort_count))[:10]
        lines.append("  Top Trace Exit Hotspots:")
        for te in top_te:
            tmeta = prof.traces.get(te.traceno)
            tloc = prof.s(te.snap_loc_str_id) or (prof.s(tmeta.loc_str_id) if tmeta else "")
            if prof.version >= 2:
                st_nm = EXIT_STATE_NAMES[te.exit_state] if 0 <= te.exit_state < len(EXIT_STATE_NAMES) else str(te.exit_state)
                diag_bits = [st_nm]
                if te.pic_has_stub or te.pic_count > 0:
                    diag_bits.append(f"pic={te.pic_count}")
                if te.distinct_keys > 0:
                    diag_bits.append(f"keys={te.distinct_keys}{'+' if te.key_overflow else ''}")
                if te.last_abort_reason_id:
                    diag_bits.append(f"abort={prof.s(te.last_abort_reason_id)}({te.abort_count}x)")
                diag_s = " [" + ", ".join(diag_bits) + "]"
            else:
                diag_s = ""
            lines.append(f"    {te.count:8,d}x  Trace #{te.traceno:<4d} exit #{te.exitno:<3d}  {tloc}{diag_s}")

    # 6. GC Diagnostics
    lines.append("")
    lines.append("-- 6. Generational & Incremental GC Diagnostics " + "-" * 40)
    gc_pct = (sm["gc_total_wall_ns"] * 100.0 / prof.duration_wall_ns) if prof.duration_wall_ns else 0.0
    lines.append(
        f"  Total GC: {sm['gc_total_wall_ns']/1e6:.2f}ms ({gc_pct:.2f}% of wall) | "
        f"Heap: {sm['gc_start_bytes']/1024.0:,.0f}KB -> {sm['gc_end_bytes']/1024.0:,.0f}KB "
        f"(peak {sm['gc_peak_bytes']/1024.0:,.0f}KB)"
    )
    lines.append(
        f"  Minor GC: {sm['gc_minor_count']}x ({sm['gc_minor_wall_ns']/1e6:.2f}ms, "
        f"max={sm['gc_minor_max_ns']/1e6:.2f}ms, freed={sm['gc_minor_freed']/1024.0:,.0f}KB)"
    )
    if prof.version >= 2 and sm["gc_minor_count"] > 0:
        lines.append(
            f"    Minor Internals: nursery_scanned={sm.get('gc_minor_nursery_scanned',0):,} | "
            f"remset_scanned={sm.get('gc_minor_remset_scanned',0):,} ({sm.get('gc_minor_remset_bytes',0)/1024.0:,.1f}KB) | "
            f"promoted={sm.get('gc_minor_promoted_bytes',0)/1024.0:,.1f}KB ({sm.get('gc_minor_promoted_objs',0):,} objs) | "
            f"freed={sm.get('gc_minor_freed_bytes',0)/1024.0:,.1f}KB ({sm.get('gc_minor_freed_objs',0):,} objs)"
        )
        lines.append(
            f"    Minor Roots/Str: oldweak={sm.get('gc_minor_oldweak_scanned',0):,} | "
            f"oldthreads={sm.get('gc_minor_oldthreads_scanned',0):,} | "
            f"str_dirty_buckets={sm.get('gc_minor_str_dirty_buckets',0):,}"
        )
    lines.append(
        f"  Major Steps: {sm['gc_major_step_count']}x ({sm['gc_major_step_wall_ns']/1e6:.2f}ms, "
        f"max={sm['gc_major_step_max_ns']/1e6:.2f}ms) | "
        f"Atomic: {sm['gc_atomic_count']}x ({sm['gc_atomic_wall_ns']/1e6:.2f}ms, "
        f"max={sm['gc_atomic_max_ns']/1e6:.2f}ms) | "
        f"Full: {sm['gc_full_count']}x ({sm['gc_full_wall_ns']/1e6:.2f}ms, "
        f"max={sm['gc_full_max_ns']/1e6:.2f}ms)"
    )

    # 7. Sampled Lua Allocation Profiler (v2)
    aa = analyze_allocs(prof)
    if aa["total_bytes"] > 0:
        lines.append("")
        lines.append(
            f"-- 7. Sampled Lua Allocation Profiler (total={aa['total_bytes']/1024.0:,.1f}KB, "
            f"interval={aa['interval_bytes']:,}B) " + "-" * 14
        )
        lines.append(
            f"  Samples: {aa['total_samples']:,} (stored={aa['stored_samples']:,}, dropped={aa['dropped_samples']:,})"
        )
        if aa["by_type"]:
            tparts = [f"{t['type']}={t['kb']:,.1f}KB({t['pct']:.1f}%)" for t in aa["by_type"][:8]]
            lines.append("  By Object Type: " + " | ".join(tparts))
        if aa["hot_sites"]:
            lines.append(f"  Top Allocation Sites (top {min(top_n, len(aa['hot_sites']))}):")
            lines.append(f"    {'Share':>6s} {'Alloc KB':>10s} {'Samples':>7s}  {'Type':<10s} {'Site'}")
            for hs in aa["hot_sites"][:min(top_n, 15)]:
                lines.append(
                    f"    {hs['pct']:5.1f}% {hs['kb']:10,.1f} {hs['samples']:7d}  {hs['dom_type']:<10s} {hs['name']}"
                )
        if aa["by_module"]:
            lines.append("  Top Allocating Mods / Subsystems:")
            for bm in aa["by_module"][:10]:
                lines.append(
                    f"    {bm['pct']:5.1f}% {bm['kb']:10,.1f}KB  {bm['bucket']:<28s}  {bm['top_site']}"
                )
        if aa["hot_stacks"]:
            lines.append("  Top Allocation Call Paths (leaf <- caller):")
            for st in aa["hot_stacks"][:6]:
                path_s = " <- ".join(reversed(st["stack"][-4:]))
                lines.append(f"    {st['pct']:5.1f}% ({st['kb']:8,.1f}KB)  {path_s}")

    lines.append("=" * 88)
    return "\n".join(lines)

__all__ = ["format_report"]
