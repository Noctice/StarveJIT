"""Summarize complete engine Update records separately from intervals and tick counts."""

from bisect import bisect_left
import json
import sys
from pathlib import Path

_HERE = Path(__file__).resolve().parent
for _p in (str(_HERE), str(_HERE.parent)):
    if _p not in sys.path:
        sys.path.insert(0, _p)
from analyze_network import sjprof
from run import stats


def event_updates(prof):
    """Group instant markers by the complete Update containing each marker."""
    ends = [f.ts_ns for f in prof.frames]
    groups = {}
    for thread in prof.threads:
        if not thread.is_main:
            continue
        for event in thread.events:
            name = prof.s(event.name_id)
            if not name.startswith("stress."):
                continue
            i = bisect_left(ends, event.ts_ns)
            if i == len(ends) or event.ts_ns < ends[i] - prof.frames[i].wall_ns:
                raise ValueError(f"{name} outside a recorded Update")
            hits = groups.setdefault(name, {})
            hits[i] = hits.get(i, 0) + 1
    return {
        name: {
            "events": sum(hits.values()),
            "max_in_update": max(hits.values()),
            "wall_ms": stats([prof.frames[i].wall_ns / 1e6 for i in hits]),
        }
        for name, hits in groups.items()
    }


def check_tick_markers(marked, stop):
    tick = marked.get("stress.tick")
    if tick or stop.get("tick_markers"):
        if not tick or tick["events"] != stop["ticks"]:
            raise ValueError("Missing or duplicated server tick markers")


def analyze(path):
    result = {}
    for side in "sc":
        prof = sjprof.parse_sjprof(path / f"{side}.sjprof")
        frames = prof.frames
        if not frames or not prof.jit_enabled:
            raise ValueError(f"{side}: no automatic frames or JIT disabled")
        record = json.loads((path / f"{side}-profile.json").read_text())
        if isinstance(record, dict):
            if record.get("errors", 0):  # Before observer support the field was absent.
                raise ValueError("Observer failed")
            record = record["frames"]
        if len(frames) != record:
            raise ValueError("Incomplete frame export")
        result[side] = {
            "wall_ms": stats([round(f.wall_ns / 1e6, 6) for f in frames]),
            "first_5s_ms": stats(
                [f.wall_ns / 1e6 for f in frames if (f.ts_ns - f.wall_ns) < 5e9]
            ),
            "after_5s_ms": stats(
                [f.wall_ns / 1e6 for f in frames if (f.ts_ns - f.wall_ns) >= 5e9]
            ),
            "cpu_ms": stats([f.cpu_ns / 1e6 for f in frames]),
            "lua_ms": stats([f.lua_wall_ns / 1e6 for f in frames]),
            "gc_ms": stats([f.gc_wall_ns / 1e6 for f in frames]),
            "jit_ms": stats([f.jit_wall_ns / 1e6 for f in frames]),
            "dropped_events": sum(t.dropped_events for t in prof.threads),
            "peak_heap_mib": max(f.heap_bytes for f in frames) / 2**20,
            "peak_code_mib": max(f.mcode_bytes for f in frames) / 2**20,
            "trace_compiles": sum(f.compiles for f in frames),
            "trace_evictions": sum(f.evictions for f in frames),
            "trace_aborts": sum(f.aborts for f in frames),
        }
        if side == "s":
            marked = event_updates(prof)
            if (path / "watch.json").exists() and not {"stress.impact", "stress.spawn"} <= marked.keys():
                raise ValueError("Missing spawn or impact markers")
            stop = json.loads((path / "stops.json").read_text())["s"]
            check_tick_markers(marked, stop)
            if marked:
                result[side]["updates_with_events"] = marked
    return result


if __name__ == "__main__":
    for folder in sys.argv[1:]:
        path = Path(folder)
        result = analyze(path)
        (path / "processing.json").write_text(json.dumps(result, indent=2))
        for side, data in result.items():
            print(
                path.name,
                side,
                data["wall_ms"],
                "dropped events",
                data["dropped_events"],
            )
