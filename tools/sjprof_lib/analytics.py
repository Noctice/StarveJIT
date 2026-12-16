"""Analytics engine: zone aggregation, Lua sampling, allocation & frame diagnostics."""
from __future__ import annotations

import bisect
import collections
import re
from typing import Any

from .models import ALLOC_TYPE_NAMES, CAT_NAMES, ProfileData

# ---- Analytics Engine -----------------------------------------------------

def merge_zone_stats(prof: ProfileData) -> list[dict[str, Any]]:
    merged: dict[tuple[str, int], dict[str, Any]] = {}
    for th in prof.threads:
        for zs in th.zstats:
            name = prof.s(zs.name_id)
            if not name:
                continue
            key = (name, zs.cat)
            m = merged.get(key)
            if m is None:
                m = {
                    "name": name,
                    "cat": CAT_NAMES.get(zs.cat, "other"),
                    "calls": 0,
                    "total_wall_ns": 0,
                    "self_wall_ns": 0,
                    "total_cpu_ns": 0,
                    "self_cpu_ns": 0,
                    "max_wall_ns": 0,
                    "min_wall_ns": zs.min_wall_ns,
                    "threads": set(),
                }
                merged[key] = m
            m["calls"] += zs.count
            m["total_wall_ns"] += zs.total_wall_ns
            m["self_wall_ns"] += zs.self_wall_ns
            m["total_cpu_ns"] += zs.total_cpu_ns
            m["self_cpu_ns"] += zs.self_cpu_ns
            if zs.max_wall_ns > m["max_wall_ns"]:
                m["max_wall_ns"] = zs.max_wall_ns
            if zs.min_wall_ns < m["min_wall_ns"]:
                m["min_wall_ns"] = zs.min_wall_ns
            m["threads"].add("Main" if th.is_main else th.name)
    out = []
    for m in merged.values():
        m["threads"] = sorted(m["threads"])
        out.append(m)
    return out


_RE_JIT_PREFIX = re.compile(r"^\[JIT #\d+\]\s*")
_RE_FUNC_SUFFIX = re.compile(r"\s+\([^)]*\)$")
_RE_LINE_SUFFIX = re.compile(r":\d+$")
_RE_MOD_WORKSHOP = re.compile(r"(?:^|/)mods/(workshop-[^/]+)(?:/|$)")
_RE_MOD_LOCAL = re.compile(r"(?:^|/)mods/([^/]+)(?:/|$)")
_RE_SCRIPTS_COMP = re.compile(r"(?:^|/)scripts/components/(.+?)(?:\.lua)?$")
_RE_SCRIPTS_PREFAB = re.compile(r"(?:^|/)scripts/prefabs/(.+?)(?:\.lua)?$")
_RE_SCRIPTS_WIDGET = re.compile(r"(?:^|/)scripts/widgets/(.+?)(?:\.lua)?$")
_RE_SCRIPTS_SCREEN = re.compile(r"(?:^|/)scripts/screens/(.+?)(?:\.lua)?$")
_RE_SCRIPTS_SG = re.compile(r"(?:^|/)scripts/stategraphs/(.+?)(?:\.lua)?$")
_RE_SCRIPTS_BRAIN = re.compile(r"(?:^|/)scripts/brains/(.+?)(?:\.lua)?$")
_RE_SCRIPTS_BEHAV = re.compile(r"(?:^|/)scripts/behaviours/(.+?)(?:\.lua)?$")
_RE_SCRIPTS_SUBDIR = re.compile(r"(?:^|/)scripts/([^/]+)/")
_RE_SCRIPTS_CORE = re.compile(r"(?:^|/)scripts/([^/]+)$")


def classify_lua_bucket(frame_name: str) -> tuple[str, str]:
    """Classify a sampled Lua/C/JIT frame into a DST (bucket, type) pair."""
    s = frame_name.replace("\\", "/").strip()
    if s.startswith("[JIT #"):
        s = _RE_JIT_PREFIX.sub("", s, count=1).strip()
        if not s:
            return ("[JIT (unknown)]", "jit")
    if s.startswith("[C]"):
        return ("[C / Engine]", "c")
    if s.startswith("[builtin"):
        return ("[Lua Builtin]", "builtin")
    if s.startswith("[str "):
        return ("[Dynamic Chunk]", "dynamic")
    if not s or s == "<unknown>":
        return ("<unknown>", "other")

    src = _RE_FUNC_SUFFIX.sub("", s)
    src = _RE_LINE_SUFFIX.sub("", src)
    m = _RE_MOD_WORKSHOP.search(src)
    if m:
        return (f"mod:{m.group(1)}", "mod")
    m = _RE_MOD_LOCAL.search(src)
    if m:
        return (f"mod:{m.group(1)}", "mod")
    m = _RE_SCRIPTS_COMP.search(src)
    if m:
        return (f"component:{m.group(1)}", "component")
    m = _RE_SCRIPTS_PREFAB.search(src)
    if m:
        return (f"prefab:{m.group(1)}", "prefab")
    m = _RE_SCRIPTS_WIDGET.search(src)
    if m:
        return (f"widget:{m.group(1)}", "widget")
    m = _RE_SCRIPTS_SCREEN.search(src)
    if m:
        return (f"screen:{m.group(1)}", "screen")
    m = _RE_SCRIPTS_SG.search(src)
    if m:
        return (f"stategraph:{m.group(1)}", "stategraph")
    m = _RE_SCRIPTS_BRAIN.search(src)
    if m:
        return (f"brain:{m.group(1)}", "brain")
    m = _RE_SCRIPTS_BEHAV.search(src)
    if m:
        return (f"behaviour:{m.group(1)}", "behaviour")
    m = _RE_SCRIPTS_SUBDIR.search(src)
    if m:
        return (f"scripts/{m.group(1)}", "core")
    m = _RE_SCRIPTS_CORE.search(src)
    if m:
        return (f"core:{m.group(1)}", "core")
    base = src.rsplit("/", 1)[-1] or src
    return (f"script:{base}", "script")


def analyze_samples(prof: ProfileData) -> dict[str, Any]:
    self_w: dict[str, int] = collections.Counter()
    tot_w: dict[str, int] = collections.Counter()
    vm_by_func: dict[str, dict[str, int]] = collections.defaultdict(lambda: collections.Counter())
    stacks: dict[tuple[str, ...], int] = collections.Counter()
    by_phase: dict[str, dict[str, int]] = collections.defaultdict(lambda: collections.Counter())
    mod_self_w: dict[str, int] = collections.Counter()
    mod_tot_w: dict[str, int] = collections.Counter()
    mod_type: dict[str, str] = {}
    mod_self_fn: dict[str, dict[str, int]] = collections.defaultdict(lambda: collections.Counter())
    mod_incl_fn: dict[str, dict[str, int]] = collections.defaultdict(lambda: collections.Counter())
    bucket_cache: dict[str, tuple[str, str]] = {}
    total_w = 0

    def get_bucket(nm: str) -> tuple[str, str]:
        res = bucket_cache.get(nm)
        if res is None:
            res = classify_lua_bucket(nm)
            bucket_cache[nm] = res
        return res

    for sp in prof.samples:
        w = sp.weight
        total_w += w
        if not sp.frames:
            continue
        names = [prof.s(fid) or "<unknown>" for fid in sp.frames]
        leaf = names[-1]
        self_w[leaf] += w
        vm_by_func[leaf][sp.vmstate] += w
        leaf_b, leaf_t = get_bucket(leaf)
        mod_self_w[leaf_b] += w
        mod_type[leaf_b] = leaf_t
        mod_self_fn[leaf_b][leaf] += w

        seen_fn = set()
        for nm in names:
            if nm not in seen_fn:
                seen_fn.add(nm)
                tot_w[nm] += w
        # Iterate leaf -> root so mod_incl_fn attributes each bucket to its innermost (hottest) frame
        seen_mod = set()
        for nm in reversed(names):
            b, bt = get_bucket(nm)
            mod_type[b] = bt
            if b not in seen_mod:
                seen_mod.add(b)
                mod_tot_w[b] += w
                mod_incl_fn[b][nm] += w
        stacks[tuple(names)] += w
        phase = prof.s(sp.cpp_zone_id) if sp.cpp_zone_id else "(top)"
        by_phase[phase][leaf] += w

    hot_funcs = []
    for nm, sw in self_w.items():
        hot_funcs.append({
            "name": nm,
            "self_w": sw,
            "total_w": tot_w[nm],
            "self_pct": (sw * 100.0 / total_w) if total_w else 0.0,
            "total_pct": (tot_w[nm] * 100.0 / total_w) if total_w else 0.0,
            "vm": dict(vm_by_func[nm]),
        })
    hot_funcs.sort(key=lambda x: (-x["self_w"], -x["total_w"]))

    hot_stacks = [
        {"stack": list(st), "weight": w, "pct": (w * 100.0 / total_w) if total_w else 0.0}
        for st, w in stacks.most_common(25)
    ]

    phase_summary = {}
    for phase, ctr in by_phase.items():
        ptot = sum(ctr.values())
        phase_summary[phase] = {
            "total_w": ptot,
            "pct_of_samples": (ptot * 100.0 / total_w) if total_w else 0.0,
            "top": [{"name": k, "w": v, "pct": v * 100.0 / ptot} for k, v in ctr.most_common(5)],
        }

    by_module = []
    for b, tw in mod_tot_w.items():
        sw = mod_self_w.get(b, 0)
        fn_ctr = mod_self_fn[b] if mod_self_fn[b] else mod_incl_fn[b]
        top_fn = fn_ctr.most_common(1)[0][0] if fn_ctr else ""
        by_module.append({
            "bucket": b,
            "type": mod_type.get(b, "other"),
            "self_w": sw,
            "total_w": tw,
            "self_pct": (sw * 100.0 / total_w) if total_w else 0.0,
            "total_pct": (tw * 100.0 / total_w) if total_w else 0.0,
            "top_func": top_fn,
        })
    by_module.sort(key=lambda x: (-x["self_w"], -x["total_w"], x["bucket"]))

    return {
        "total_weight": total_w,
        "hot_funcs": hot_funcs,
        "hot_stacks": hot_stacks,
        "by_phase": phase_summary,
        "by_module": by_module,
        "collapsed_stacks": stacks,
    }


def analyze_allocs(prof: ProfileData) -> dict[str, Any]:
    sm = prof.summary
    total_b = sm.get("alloc_total_bytes", 0)
    total_s = sm.get("alloc_total_samples", 0)
    by_type_b = sm.get("alloc_bytes_by_type") or []
    by_type_c = sm.get("alloc_count_by_type") or []

    site_b: dict[str, int] = collections.Counter()
    site_c: dict[str, int] = collections.Counter()
    site_type: dict[str, dict[int, int]] = collections.defaultdict(lambda: collections.Counter())
    mod_b: dict[str, int] = collections.Counter()
    mod_type: dict[str, str] = {}
    mod_top_site: dict[str, dict[str, int]] = collections.defaultdict(lambda: collections.Counter())
    stacks: dict[tuple[str, ...], int] = collections.Counter()
    bucket_cache: dict[str, tuple[str, str]] = {}

    def get_bucket(nm: str) -> tuple[str, str]:
        res = bucket_cache.get(nm)
        if res is None:
            res = classify_lua_bucket(nm)
            bucket_cache[nm] = res
        return res

    sample_bytes_sum = 0
    for asmp in prof.alloc_samples:
        b = asmp.bytes
        sample_bytes_sum += b
        if not asmp.frames:
            continue
        names = [prof.s(fid) or "<unknown>" for fid in asmp.frames]
        leaf = names[-1]
        site_b[leaf] += b
        site_c[leaf] += 1
        site_type[leaf][asmp.obj_type] += b
        lb, lt = get_bucket(leaf)
        mod_b[lb] += b
        mod_type[lb] = lt
        mod_top_site[lb][leaf] += b
        stacks[tuple(names)] += b

    denom = total_b if total_b > 0 else (sample_bytes_sum if sample_bytes_sum > 0 else 1)

    types = []
    for idx, tname in enumerate(ALLOC_TYPE_NAMES):
        tb = by_type_b[idx] if idx < len(by_type_b) else 0
        tc = by_type_c[idx] if idx < len(by_type_c) else 0
        if tb > 0 or tc > 0:
            types.append({
                "type": tname,
                "bytes": tb,
                "kb": tb / 1024.0,
                "pct": (tb * 100.0 / denom) if denom else 0.0,
                "samples": tc,
            })
    types.sort(key=lambda x: -x["bytes"])

    hot_sites = []
    for nm, b in site_b.most_common():
        dom_t = site_type[nm].most_common(1)[0][0] if site_type[nm] else 0
        tname = ALLOC_TYPE_NAMES[dom_t] if 0 <= dom_t < len(ALLOC_TYPE_NAMES) else "other"
        hot_sites.append({
            "name": nm,
            "bytes": b,
            "kb": b / 1024.0,
            "pct": (b * 100.0 / denom) if denom else 0.0,
            "samples": site_c[nm],
            "dom_type": tname,
        })

    by_module = []
    for bk, b in mod_b.most_common():
        tsite = mod_top_site[bk].most_common(1)[0][0] if mod_top_site[bk] else ""
        by_module.append({
            "bucket": bk,
            "type": mod_type.get(bk, "other"),
            "bytes": b,
            "kb": b / 1024.0,
            "pct": (b * 100.0 / denom) if denom else 0.0,
            "top_site": tsite,
        })

    hot_stacks = [
        {"stack": list(st), "bytes": b, "kb": b / 1024.0, "pct": (b * 100.0 / denom) if denom else 0.0}
        for st, b in stacks.most_common(20)
    ]

    return {
        "interval_bytes": prof.alloc_interval_bytes,
        "total_bytes": total_b or sample_bytes_sum,
        "total_samples": total_s or len(prof.alloc_samples),
        "stored_samples": len(prof.alloc_samples),
        "dropped_samples": sm.get("alloc_dropped_samples", 0),
        "by_type": types,
        "hot_sites": hot_sites,
        "by_module": by_module,
        "hot_stacks": hot_stacks,
        "collapsed_stacks": stacks,
    }


def _correlate_samples_window(
    prof: ProfileData,
    sample_ts: list[int],
    t_start: int,
    t_end: int,
    limit: int = 5,
) -> dict[str, Any]:
    if not sample_ts or t_end < t_start:
        return {"weight": 0, "count": 0, "top_lua": [], "top_paths": []}
    lo = bisect.bisect_left(sample_ts, t_start)
    hi = bisect.bisect_right(sample_ts, t_end)
    if lo >= hi:
        return {"weight": 0, "count": 0, "top_lua": [], "top_paths": []}

    leaf_w: dict[str, int] = collections.Counter()
    leaf_vm: dict[str, dict[str, int]] = collections.defaultdict(lambda: collections.Counter())
    path_w: dict[str, int] = collections.Counter()
    tot_w = 0
    for sp in prof.samples[lo:hi]:
        w = sp.weight
        tot_w += w
        if not sp.frames:
            continue
        names = [prof.s(fid) or "<unknown>" for fid in sp.frames]
        leaf = names[-1]
        leaf_w[leaf] += w
        leaf_vm[leaf][sp.vmstate] += w
        path_w[" <- ".join(reversed(names[-3:]))] += w

    top_lua = []
    for nm, w in leaf_w.most_common(limit):
        dom_vm = leaf_vm[nm].most_common(1)[0][0] if leaf_vm[nm] else "?"
        top_lua.append({
            "name": nm,
            "w": w,
            "pct": (w * 100.0 / tot_w) if tot_w else 0.0,
            "vm": dom_vm,
        })
    top_paths = [
        {"path": p, "w": w, "pct": (w * 100.0 / tot_w) if tot_w else 0.0}
        for p, w in path_w.most_common(3)
    ]
    return {"weight": tot_w, "count": hi - lo, "top_lua": top_lua, "top_paths": top_paths}


def _correlate_events_into_windows(
    prof: ProfileData,
    windows: list[tuple[int, int, int]],
    all_threads: bool = False,
    skip_exact_container: bool = False,
) -> dict[int, dict[Any, list[int]]]:
    """Correlate zone events across disjoint time windows in O(E log K)."""
    results: dict[int, dict[Any, list[int]]] = {wid: {} for wid, _, _ in windows}
    if not windows:
        return results
    sorted_wins = sorted(windows, key=lambda x: x[1])
    win_starts = [w[1] for w in sorted_wins]

    target_threads = prof.threads if all_threads else [th for th in prof.threads if th.is_main]
    for th in target_threads:
        tlabel = "Main" if th.is_main else th.name
        for ev in th.events:
            if ev.kind != 1 or ev.dur_ns <= 0:
                continue
            ev_s = ev.ts_ns
            ev_e = ev_s + ev.dur_ns
            idx = bisect.bisect_right(win_starts, ev_e) - 1
            while idx >= 0:
                wid, ws, we = sorted_wins[idx]
                if we < ev_s:
                    break
                if not (skip_exact_container and ev.depth == 0 and ev_s == ws and ev.dur_ns == (we - ws)):
                    ov_s = ev_s if ev_s > ws else ws
                    ov_e = ev_e if ev_e < we else we
                    if ov_e > ov_s:
                        nm = prof.s(ev.name_id)
                        if nm:
                            ov_w = ov_e - ov_s
                            ov_c = int(ev.cpu_ns * ov_w / ev.dur_ns) if ev.dur_ns > 0 else ev.cpu_ns
                            key = (tlabel, nm) if all_threads else nm
                            bucket = results[wid]
                            rec = bucket.get(key)
                            if rec is None:
                                bucket[key] = [ov_w, ov_c, 1]
                            else:
                                rec[0] += ov_w
                                rec[1] += ov_c
                                rec[2] += 1
                idx -= 1
    return results


def analyze_frames(prof: ProfileData, top_spikes: int = 8) -> dict[str, Any]:
    if not prof.frames:
        return {"count": 0, "spikes": [], "cadence": {}, "gap_stalls": [], "frame_dts_ms": [], "frame_gaps_ms": []}

    walls = sorted(f.wall_ns for f in prof.frames)
    n = len(walls)
    avg_w = sum(walls) / n
    avg_c = sum(f.cpu_ns for f in prof.frames) / n
    avg_l = sum(f.lua_wall_ns for f in prof.frames) / n
    avg_g = sum(f.gc_wall_ns for f in prof.frames) / n
    avg_j = sum(f.jit_wall_ns for f in prof.frames) / n
    over33 = sum(1 for w in walls if w >= 33_333_333)
    over50 = sum(1 for w in walls if w >= 50_000_000)
    over100 = sum(1 for w in walls if w >= 100_000_000)

    # Frame-to-frame cadence (dt) and inter-frame gaps (gap = dt - next_wall)
    frame_dts_ns: list[int] = [prof.frames[0].wall_ns]
    frame_gaps_ns: list[int] = [0]
    gap_records: list[tuple[int, int, int, int, int]] = []  # (idx, gap_start, gap_end, dt_ns, gap_ns)
    for i in range(1, n):
        prev_end = prof.frames[i - 1].ts_ns
        cur_end = prof.frames[i].ts_ns
        cur_wall = prof.frames[i].wall_ns
        dt_ns = (cur_end - prev_end) if cur_end >= prev_end else cur_wall
        cur_start = max(0, cur_end - cur_wall)
        gap_end = cur_start if cur_start >= prev_end else prev_end
        gap_ns = gap_end - prev_end
        frame_dts_ns.append(dt_ns)
        frame_gaps_ns.append(gap_ns)
        gap_records.append((i, prev_end, gap_end, dt_ns, gap_ns))

    cadence: dict[str, Any] = {}
    if gap_records:
        dts_sorted = sorted(r[3] for r in gap_records)
        gaps_sorted = sorted(r[4] for r in gap_records)
        m = len(dts_sorted)
        dt_avg = sum(dts_sorted) / m
        gap_avg = sum(gaps_sorted) / m
        cadence = {
            "intervals": m,
            "fps_avg": (1e9 / dt_avg) if dt_avg > 0 else 0.0,
            "dt_avg_ms": dt_avg / 1e6,
            "dt_p50_ms": dts_sorted[m // 2] / 1e6,
            "dt_p90_ms": dts_sorted[(m * 90) // 100] / 1e6,
            "dt_p95_ms": dts_sorted[(m * 95) // 100] / 1e6,
            "dt_p99_ms": dts_sorted[(m * 99) // 100] / 1e6,
            "dt_max_ms": dts_sorted[-1] / 1e6,
            "dt_over_30ms": sum(1 for d in dts_sorted if d >= 30_000_000),
            "dt_over_33ms": sum(1 for d in dts_sorted if d >= 33_333_333),
            "dt_over_50ms": sum(1 for d in dts_sorted if d >= 50_000_000),
            "dt_over_100ms": sum(1 for d in dts_sorted if d >= 100_000_000),
            "gap_avg_ms": gap_avg / 1e6,
            "gap_p95_ms": gaps_sorted[(m * 95) // 100] / 1e6,
            "gap_max_ms": gaps_sorted[-1] / 1e6,
            "gap_over_30ms": sum(1 for g in gaps_sorted if g >= 30_000_000),
            "gap_over_33ms": sum(1 for g in gaps_sorted if g >= 33_333_333),
            "gap_over_50ms": sum(1 for g in gaps_sorted if g >= 50_000_000),
            "gap_over_100ms": sum(1 for g in gaps_sorted if g >= 100_000_000),
        }

    sample_ts = [sp.ts_ns for sp in prof.samples]

    # Correlate top spike frames with main-thread nested zones AND Lua samples
    ranked = sorted(enumerate(prof.frames), key=lambda kv: -kv[1].wall_ns)[:top_spikes]
    spike_windows = []
    for idx, fr in ranked:
        t_end = fr.ts_ns
        t_start = max(0, t_end - fr.wall_ns)
        spike_windows.append((idx, t_start, t_end))
    spike_zone_map = _correlate_events_into_windows(
        prof, spike_windows, all_threads=False, skip_exact_container=True
    )

    spikes = []
    for idx, fr in ranked:
        t_end = fr.ts_ns
        t_start = max(0, t_end - fr.wall_ns)
        zone_totals = spike_zone_map.get(idx, {})
        top_inside = sorted(
            ({"name": k, "wall_ms": v[0] / 1e6, "cpu_ms": v[1] / 1e6, "calls": v[2]}
             for k, v in zone_totals.items()),
            key=lambda x: -x["wall_ms"],
        )[:6]
        samp_corr = _correlate_samples_window(prof, sample_ts, t_start, t_end, limit=5)
        wall_ms = fr.wall_ns / 1e6
        if prof.coarse_cpu:
            if wall_ms >= 50.0:
                sp_cpu_ms: float | None = min(fr.cpu_ns / 1e6, wall_ms)
                sp_wait_ms: float | None = max(0.0, wall_ms - sp_cpu_ms)
            else:
                sp_cpu_ms = None
                sp_wait_ms = None
        else:
            sp_cpu_ms = fr.cpu_ns / 1e6
            sp_wait_ms = max(0.0, (fr.wall_ns - fr.cpu_ns) / 1e6)
        spikes.append({
            "frame_idx": idx + 1,
            "t_ms": fr.ts_ns / 1e6,
            "wall_ms": wall_ms,
            "dt_ms": frame_dts_ns[idx] / 1e6,
            "gap_ms": frame_gaps_ns[idx] / 1e6,
            "cpu_ms": sp_cpu_ms,
            "wait_ms": sp_wait_ms,
            "lua_ms": fr.lua_wall_ns / 1e6,
            "gc_ms": fr.gc_wall_ns / 1e6,
            "jit_ms": fr.jit_wall_ns / 1e6,
            "heap_kb": fr.heap_bytes / 1024.0,
            "compiles": fr.compiles,
            "aborts": fr.aborts,
            "flushes": fr.flushes,
            "evictions": fr.evictions,
            "texits": fr.texits,
            "inside_zones": top_inside,
            "top_lua": samp_corr["top_lua"],
            "top_paths": samp_corr["top_paths"],
            "sample_weight": samp_corr["weight"],
        })

    # Correlate worst inter-frame gap stalls (>33.3ms) across ALL threads & Lua samples
    big_gaps = sorted(
        (r for r in gap_records if r[4] >= 33_333_333),
        key=lambda r: -r[4],
    )[:top_spikes]
    gap_windows = [(r[0], r[1], r[2]) for r in big_gaps]
    gap_zone_map = _correlate_events_into_windows(
        prof, gap_windows, all_threads=True, skip_exact_container=False
    )
    gap_stalls = []
    for idx, g_start, g_end, dt_ns, gap_ns in big_gaps:
        zmap = gap_zone_map.get(idx, {})
        top_gz = sorted(
            ({"thread": k[0], "name": k[1], "wall_ms": v[0] / 1e6, "calls": v[2]}
             for k, v in zmap.items()),
            key=lambda x: -x["wall_ms"],
        )[:6]
        samp_corr = _correlate_samples_window(prof, sample_ts, g_start, g_end, limit=4)
        gap_stalls.append({
            "after_frame": idx,
            "before_frame": idx + 1,
            "t_start_ms": g_start / 1e6,
            "t_end_ms": g_end / 1e6,
            "dt_ms": dt_ns / 1e6,
            "gap_ms": gap_ns / 1e6,
            "next_wall_ms": prof.frames[idx].wall_ns / 1e6,
            "zones": top_gz,
            "top_lua": samp_corr["top_lua"],
            "sample_weight": samp_corr["weight"],
        })

    return {
        "count": n,
        "avg_ms": avg_w / 1e6,
        "avg_cpu_ms": avg_c / 1e6,
        "avg_lua_ms": avg_l / 1e6,
        "avg_gc_ms": avg_g / 1e6,
        "avg_jit_ms": avg_j / 1e6,
        "p50_ms": walls[n // 2] / 1e6,
        "p90_ms": walls[(n * 90) // 100] / 1e6,
        "p95_ms": walls[(n * 95) // 100] / 1e6,
        "p99_ms": walls[(n * 99) // 100] / 1e6,
        "max_ms": walls[-1] / 1e6,
        "over_30ms": sum(1 for w in walls if w >= 30_000_000),
        "over_33ms": over33,
        "over_50ms": over50,
        "over_100ms": over100,
        "cadence": cadence,
        "spikes": spikes,
        "gap_stalls": gap_stalls,
        "frame_dts_ms": [round(d / 1e6, 3) for d in frame_dts_ns],
        "frame_gaps_ms": [round(g / 1e6, 3) for g in frame_gaps_ns],
    }

__all__ = [
    "merge_zone_stats",
    "classify_lua_bucket",
    "analyze_samples",
    "analyze_allocs",
    "analyze_frames",
]
