"""Binary .sjprof v1/v2 capture parser."""
from __future__ import annotations

import struct
from pathlib import Path

from .models import (
    AbortEntry,
    AllocSample,
    AsyncZone,
    Event,
    EvictRecord,
    FlushRecord,
    FrameRecord,
    JitRecSpan,
    ProfileData,
    Sample,
    TExitEntry,
    ThreadData,
    TraceMeta,
    ZoneStat,
)

# ---- Binary .sjprof v1/v2 Parser ------------------------------------------

def parse_sjprof(path: str | Path) -> ProfileData:
    raw = Path(path).read_bytes()
    off = 0
    if len(raw) < 16 or raw[:8] != b"SJPROF01":
        raise ValueError(f"{path}: invalid SJPROF magic (got {raw[:8]!r})")
    off = 8

    version, flags = struct.unpack_from("<II", raw, off); off += 8
    if version not in (1, 2):
        raise ValueError(f"{path}: unsupported SJPROF version {version}")

    hdr_fmt = "<QQQQIIBBBB"
    (start_realtime_ns, duration_wall_ns, duration_cpu_ns, exe_base,
     pid, sample_interval_us, sample_mode_b, is_win_b, jit_on_b, _res) = struct.unpack_from(
        hdr_fmt, raw, off
    )
    off += struct.calcsize(hdr_fmt)
    proc_name = raw[off:off + 64].split(b"\x00", 1)[0].decode("utf-8", "replace"); off += 64
    label = raw[off:off + 64].split(b"\x00", 1)[0].decode("utf-8", "replace"); off += 64

    cnt_fmt = "<8I"
    (num_strings, num_threads, num_frames, num_samples,
     num_traces, num_aborts, num_texits, num_azones) = struct.unpack_from(cnt_fmt, raw, off)
    off += struct.calcsize(cnt_fmt)

    gc_fmt = "<17Q"
    gc_fields = struct.unpack_from(gc_fmt, raw, off); off += struct.calcsize(gc_fmt)
    jit_fmt = "<IIQQIIIIQQQQII"
    (jit_compiles, jit_side_traces, jit_compile_wall_ns, jit_compile_max_ns,
     jit_aborts, jit_flushes, jit_evicts, jit_active_traces,
     jit_evicted_traces, jit_evicted_mcode_bytes, jit_total_exits,
     total_sample_weight, dropped_samples, _pad) = struct.unpack_from(jit_fmt, raw, off)
    off += struct.calcsize(jit_fmt)
    vm_fmt = "<6Q"
    async_vm_ticks = list(struct.unpack_from(vm_fmt, raw, off)); off += struct.calcsize(vm_fmt)

    summary = {
        "gc_total_wall_ns": gc_fields[0],
        "gc_minor_count": gc_fields[1],
        "gc_minor_wall_ns": gc_fields[2],
        "gc_minor_max_ns": gc_fields[3],
        "gc_minor_freed": gc_fields[4],
        "gc_major_step_count": gc_fields[5],
        "gc_major_step_wall_ns": gc_fields[6],
        "gc_major_step_max_ns": gc_fields[7],
        "gc_atomic_count": gc_fields[8],
        "gc_atomic_wall_ns": gc_fields[9],
        "gc_atomic_max_ns": gc_fields[10],
        "gc_full_count": gc_fields[11],
        "gc_full_wall_ns": gc_fields[12],
        "gc_full_max_ns": gc_fields[13],
        "gc_start_bytes": gc_fields[14],
        "gc_peak_bytes": gc_fields[15],
        "gc_end_bytes": gc_fields[16],
        "jit_compiles": jit_compiles,
        "jit_side_traces": jit_side_traces,
        "jit_compile_wall_ns": jit_compile_wall_ns,
        "jit_compile_max_ns": jit_compile_max_ns,
        "jit_aborts": jit_aborts,
        "jit_flushes": jit_flushes,
        "jit_evicts": jit_evicts,
        "jit_active_traces": jit_active_traces,
        "jit_evicted_traces": jit_evicted_traces,
        "jit_evicted_mcode_bytes": jit_evicted_mcode_bytes,
        "jit_total_exits": jit_total_exits,
        "total_sample_weight": total_sample_weight,
        "dropped_samples": dropped_samples,
        "async_vm_ticks": async_vm_ticks,
    }

    # 2. String Table
    strings = [""]
    for _ in range(num_strings):
        (slen,) = struct.unpack_from("<H", raw, off); off += 2
        strings.append(raw[off:off + slen].decode("utf-8", "replace"))
        off += slen

    # 3. Threads
    threads: list[ThreadData] = []
    ev_struct = struct.Struct("<QQQIIIHBB")
    zs_struct = struct.Struct("<IBBH7Q")
    for _ in range(num_threads):
        (tid,) = struct.unpack_from("<Q", raw, off); off += 8
        tname = raw[off:off + 32].split(b"\x00", 1)[0].decode("utf-8", "replace"); off += 32
        is_main, nz, nev, dropped = struct.unpack_from("<4I", raw, off); off += 16

        zstats: list[ZoneStat] = []
        for _ in range(nz):
            nid, cat, _p1, _p2, cnt, tw, sw, tc, sc, mx, mn = zs_struct.unpack_from(raw, off)
            off += zs_struct.size
            zstats.append(ZoneStat(nid, cat, cnt, tw, sw, tc, sc, mx, mn))

        events: list[Event] = []
        for _ in range(nev):
            ts, dur, cpu, nid, aid, aux, dep, knd, cat = ev_struct.unpack_from(raw, off)
            off += ev_struct.size
            events.append(Event(ts, dur, cpu, nid, aid, aux, dep, knd, cat))

        threads.append(ThreadData(tid, tname, bool(is_main), dropped, zstats, events))

    # 4. Frames
    frames: list[FrameRecord] = []
    fr_struct = struct.Struct("<9Q6I")
    for _ in range(num_frames):
        vals = fr_struct.unpack_from(raw, off); off += fr_struct.size
        frames.append(FrameRecord(*vals))

    # 5. Traces
    traces: dict[int, TraceMeta] = {}
    tr_struct = struct.Struct("<IIHBBIIIQQ")
    for _ in range(num_traces):
        trno, par, ex, lt, pic, nins, szmc, loc_id, thits, tex = tr_struct.unpack_from(raw, off)
        off += tr_struct.size
        traces[trno] = TraceMeta(trno, par, ex, lt, bool(pic), nins, szmc, loc_id, thits, tex)

    # 6. Aborts
    aborts: list[AbortEntry] = []
    ab_struct = struct.Struct("<4I")
    for _ in range(num_aborts):
        loc_id, rsn_id, ec, cnt = ab_struct.unpack_from(raw, off); off += ab_struct.size
        aborts.append(AbortEntry(loc_id, rsn_id, ec, cnt))

    # 7. Trace Exits
    texits: list[TExitEntry] = []
    te_struct = struct.Struct("<IIIQ")
    for _ in range(num_texits):
        trno, ex, loc_id, cnt = te_struct.unpack_from(raw, off); off += te_struct.size
        texits.append(TExitEntry(trno, ex, loc_id, cnt))

    # 8. Lua Stack Samples
    samples: list[Sample] = []
    sp_struct = struct.Struct("<QIIIBB")
    for _ in range(num_samples):
        ts, w, trno, cz, vm_b, dep = sp_struct.unpack_from(raw, off); off += sp_struct.size
        fids = list(struct.unpack_from(f"<{dep}I", raw, off)) if dep > 0 else []
        off += dep * 4
        samples.append(Sample(ts, w, trno, cz, chr(vm_b) if 32 <= vm_b < 127 else "?", fids))

    # 9. Async Zones
    async_zones: list[AsyncZone] = []
    az_struct = struct.Struct("<IBBHQ")
    for _ in range(num_azones):
        zid, vmb, _p1, _p2, ticks = az_struct.unpack_from(raw, off); off += az_struct.size
        async_zones.append(AsyncZone(zid, vmb, ticks))

    # 10. v2 Extended Diagnostics
    rec_spans: list[JitRecSpan] = []
    alloc_samples: list[AllocSample] = []
    evict_diags: list[EvictRecord] = []
    flush_diags: list[FlushRecord] = []
    alloc_interval_bytes = 0

    if version >= 2:
        if raw[off:off + 4] != b"SJV2":
            raise ValueError(f"{path}: missing SJV2 section marker at offset {off}")
        off += 4
        (num_rec_spans, num_alloc_samples, num_evict_diags, num_flush_diags,
         num_abort_ext, num_texit_ext, num_frame_ext, alloc_interval_bytes) = struct.unpack_from("<8I", raw, off)
        off += 32

        mgc = struct.unpack_from("<10Q", raw, off); off += 80
        summary.update({
            "gc_minor_nursery_scanned": mgc[0],
            "gc_minor_remset_scanned": mgc[1],
            "gc_minor_remset_bytes": mgc[2],
            "gc_minor_oldweak_scanned": mgc[3],
            "gc_minor_oldthreads_scanned": mgc[4],
            "gc_minor_str_dirty_buckets": mgc[5],
            "gc_minor_promoted_bytes": mgc[6],
            "gc_minor_promoted_objs": mgc[7],
            "gc_minor_freed_bytes": mgc[8],
            "gc_minor_freed_objs": mgc[9],
        })

        jrec = struct.unpack_from("<12Q", raw, off); off += 96
        summary.update({
            "jit_rec_ok_count": jrec[0],
            "jit_rec_ok_wall_ns": jrec[1],
            "jit_rec_ok_work_ns": jrec[2],
            "jit_rec_ok_ir": jrec[3],
            "jit_rec_ok_snap": jrec[4],
            "jit_rec_abort_count": jrec[5],
            "jit_rec_abort_wall_ns": jrec[6],
            "jit_rec_abort_work_ns": jrec[7],
            "jit_rec_abort_ir": jrec[8],
            "jit_rec_abort_snap": jrec[9],
            "jit_rec_retries": jrec[10],
            "jit_rec_max_abort_ns": jrec[11],
        })

        jpic = struct.unpack_from("<7Q", raw, off); off += 56
        summary.update({
            "jit_pic_armed": jpic[0],
            "jit_pic_promoted": jpic[1],
            "jit_pic_inserts": jpic[2],
            "jit_pic_full_exits": jpic[3],
            "jit_pic_miss_exits": jpic[4],
            "jit_pic_closed_exits": jpic[5],
            "jit_pic_disqual_exits": jpic[6],
        })

        jev = struct.unpack_from("<11Q", raw, off); off += 88
        jfl_reasons = list(struct.unpack_from("<10I", raw, off)); off += 40
        summary.update({
            "jit_evict_attempts": jev[0],
            "jit_evict_failures": jev[1],
            "jit_evict_reclaim_only": jev[2],
            "jit_evict_mcode_attempts": jev[3],
            "jit_evict_mcode_failures": jev[4],
            "jit_evict_slabs_picked": jev[5],
            "jit_evict_slabs_reclaimed": jev[6],
            "jit_evict_blk_exitstub": jev[7],
            "jit_evict_blk_pinned": jev[8],
            "jit_evict_blk_pic_stub": jev[9],
            "jit_evict_blk_cross_link": jev[10],
            "jit_flush_reasons": jfl_reasons,
        })

        alloc_tot_b, alloc_tot_s, alloc_drop_s, n_atypes = struct.unpack_from("<QQII", raw, off); off += 24
        alloc_b_by_t: list[int] = []
        alloc_c_by_t: list[int] = []
        for _ in range(n_atypes):
            ab, ac = struct.unpack_from("<QQ", raw, off); off += 16
            alloc_b_by_t.append(ab)
            alloc_c_by_t.append(ac)
        summary.update({
            "alloc_interval_bytes": alloc_interval_bytes,
            "alloc_total_bytes": alloc_tot_b,
            "alloc_total_samples": alloc_tot_s,
            "alloc_dropped_samples": alloc_drop_s,
            "alloc_bytes_by_type": alloc_b_by_t,
            "alloc_count_by_type": alloc_c_by_t,
        })

        # 10b. JIT Recording Spans
        rs_struct = struct.Struct("<QQQIIIIIHHHBB")
        for _ in range(num_rec_spans):
            vals = rs_struct.unpack_from(raw, off); off += rs_struct.size
            rec_spans.append(JitRecSpan(*vals))

        # 10c. Sampled Lua Allocations
        as_struct = struct.Struct("<QQIIIBB")
        for _ in range(num_alloc_samples):
            ts, by, oby, trno, cz, otype, dep = as_struct.unpack_from(raw, off); off += as_struct.size
            fids = list(struct.unpack_from(f"<{dep}I", raw, off)) if dep > 0 else []
            off += dep * 4
            alloc_samples.append(AllocSample(ts, by, oby, trno, cz, otype, fids))

        # 10d. Abort Extended Info
        abx_struct = struct.Struct("<QQQQI")
        for i in range(num_abort_ext):
            ww, wwk, wir, wsn, ret = abx_struct.unpack_from(raw, off); off += abx_struct.size
            if i < len(aborts):
                aborts[i].wasted_wall_ns = ww
                aborts[i].wasted_work_ns = wwk
                aborts[i].wasted_ir = wir
                aborts[i].wasted_snap = wsn
                aborts[i].retries = ret

        # 10e. Trace Exit Extended Info
        tex_struct = struct.Struct("<BBBBHHHII")
        for i in range(num_texit_ext):
            es, pk, phs, ko, pc, dk, lae, ac, lar = tex_struct.unpack_from(raw, off); off += tex_struct.size
            if i < len(texits):
                texits[i].exit_state = es
                texits[i].pic_kind = pk
                texits[i].pic_has_stub = bool(phs)
                texits[i].key_overflow = bool(ko)
                texits[i].pic_count = pc
                texits[i].distinct_keys = dk
                texits[i].last_abort_err = lae
                texits[i].abort_count = ac
                texits[i].last_abort_reason_id = lar

        # 10f. Eviction Diagnostic Records
        evr_struct = struct.Struct("<QQQQIIIIIIIIIIBBBB")
        for _ in range(num_evict_diags):
            vals = evr_struct.unpack_from(raw, off); off += evr_struct.size
            evict_diags.append(EvictRecord(
                ts_ns=vals[0], dur_ns=vals[1], mcode_before=vals[2], mcode_after=vals[3],
                live_traces=vals[4], evicted_traces=vals[5], total_slabs=vals[6],
                reclaimable_slabs=vals[7], picked_slabs=vals[8], reclaimed_slabs=vals[9],
                blk_exitstub=vals[10], blk_pinned=vals[11], blk_pic_stub=vals[12],
                blk_cross_link=vals[13], need_mcode=bool(vals[14]), succeeded=bool(vals[15]),
                fail_stage=vals[16],
            ))

        # 10g. Flush Diagnostic Records
        flr_struct = struct.Struct("<QQIIIIBBBB")
        for _ in range(num_flush_diags):
            vals = flr_struct.unpack_from(raw, off); off += flr_struct.size
            flush_diags.append(FlushRecord(
                ts_ns=vals[0], mcode_bytes=vals[1], prev_traces=vals[2],
                total_slabs=vals[3], slabs_exitstub=vals[4], slabs_pic_stub=vals[5],
                reason=vals[6],
            ))

        # 10h. Frame Extended Info
        frx_struct = struct.Struct("<QQQ")
        for i in range(num_frame_ext):
            ab, ra, rw = frx_struct.unpack_from(raw, off); off += frx_struct.size
            if i < len(frames):
                frames[i].alloc_bytes = ab
                frames[i].rec_abort_ns = ra
                frames[i].rec_work_ns = rw

    if off != len(raw):
        raise ValueError(f"{path}: trailing bytes after parse (read {off}, total {len(raw)})")

    return ProfileData(
        path=str(path),
        version=version,
        flags=flags,
        start_realtime_ns=start_realtime_ns,
        duration_wall_ns=duration_wall_ns,
        duration_cpu_ns=duration_cpu_ns,
        exe_base=exe_base,
        pid=pid,
        sample_interval_us=sample_interval_us,
        sample_mode=chr(sample_mode_b) if 32 <= sample_mode_b < 127 else "z",
        is_windows=bool(is_win_b),
        jit_enabled=bool(jit_on_b),
        proc_name=proc_name,
        label=label,
        summary=summary,
        strings=strings,
        threads=threads,
        frames=frames,
        traces=traces,
        aborts=aborts,
        texits=texits,
        samples=samples,
        async_zones=async_zones,
        rec_spans=rec_spans,
        alloc_samples=alloc_samples,
        evict_diags=evict_diags,
        flush_diags=flush_diags,
        alloc_interval_bytes=alloc_interval_bytes,
    )

__all__ = ["parse_sjprof"]
