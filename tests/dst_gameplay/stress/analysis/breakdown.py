"""Account for wall time once per engine Update, including unlabelled time."""

import argparse
from bisect import bisect_left
from collections import Counter, defaultdict
import json
import sys
from pathlib import Path

_DIR = str(Path(__file__).resolve().parent)
if _DIR not in sys.path:
    sys.path.insert(0, _DIR)
from analyze_network import sjprof

SIM = "Simulation::luaUpdate"
CHILDREN = {"LuaBrain", "LuaSG", "scheduler", "updating components"}


def split_zones(zones, duration):
    """Partition one Update into direct children, expanding Lua simulation."""
    root_depth = [depth for start, end, depth, name in zones
                  if name == "Update" and start == 0 and end == duration]
    # The stress runner filters zones shorter than 500 microseconds.
    if not zones and duration < 500_000:
        return Counter({"Other Update": duration})
    if len(root_depth) != 1:
        raise ValueError("Expected one complete outer Update")
    direct = [z for z in zones if z[2] == root_depth[0] + 1]
    costs = Counter()
    cursor = 0
    for start, end, depth, name in sorted(direct):
        if start < cursor or end < start or end > duration:
            raise ValueError("Overlapping or invalid main-thread zones")
        cursor = end
        if name != SIM:
            costs[name] += end - start
            continue
        child_end = start
        for a, b, level, label in sorted(zones):
            if level == depth + 1 and start <= a < end and label in CHILDREN:
                if a < child_end or b < a or b > end:
                    raise ValueError("Overlapping or invalid simulation zones")
                costs[label] += b - a
                costs["Other simulation"] += a - child_end
                child_end = b
        costs["Other simulation"] += end - child_end
    costs["Other Update"] += duration - sum(costs.values())
    return costs


def breakdown(prof):
    main, = (t for t in prof.threads if t.is_main)
    if main.dropped_events:
        raise ValueError("Incomplete main thread events")
    frames = prof.frames
    ends = [f.ts_ns for f in frames]
    grouped = defaultdict(list)
    markers = defaultdict(set)
    for event in main.events:
        i = bisect_left(ends, event.ts_ns)
        if event.dur_ns and i < len(ends) and event.ts_ns == ends[i]:
            i += 1
        if i == len(ends):
            continue
        start = event.ts_ns - (ends[i] - frames[i].wall_ns)
        if start < 0:
            continue
        name = prof.s(event.name_id)
        if event.kind == 1:
            grouped[i].append((start, start + event.dur_ns, event.depth, name))
        elif name.startswith("stress."):
            markers[name].add(i)

    parts = [split_zones(grouped[i], f.wall_ns) for i, f in enumerate(frames)]

    def report(ids):
        i = max(ids, key=lambda k: frames[k].wall_ns)
        totals = Counter()
        for k in ids:
            totals.update(parts[k])
        return dict(n=len(ids), peak_index=i, peak_ms=frames[i].wall_ns / 1e6,
                    peak_parts_ms={k: v / 1e6 for k, v in parts[i].items()},
                    mean_ms=sum(totals.values()) / 1e6 / len(ids),
                    mean_parts_ms={k: v / 1e6 / len(ids) for k, v in totals.items()})

    return {"all": report(range(len(frames))), **{k: report(v) for k, v in markers.items()}}


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("runs", type=Path, nargs="+")
    for directory in parser.parse_args().runs:
        data = {side: breakdown(sjprof.parse_sjprof(directory / (side + ".sjprof")))
                for side in "sc"}
        (directory / "breakdown.json").write_text(json.dumps(data, indent=2))
