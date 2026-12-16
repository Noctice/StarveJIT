"""Network phase changes, RM3 dispatches and rendered cadence are distinct clocks."""

import csv
import json
import math
import statistics
import sys
from collections import Counter
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "tools"))
import sjprof


def distribution(xs):
    xs = sorted(xs)
    if not xs:
        return dict(n=0)
    return dict(
        n=len(xs),
        mean=round(statistics.mean(xs), 3),
        median=round(statistics.median(xs), 3),
        p95=round(xs[math.ceil(0.95 * len(xs)) - 1], 3),
        p99=round(xs[math.ceil(0.99 * len(xs)) - 1], 3),
        maximum=round(xs[-1], 3),
    )


def gaps(times):
    return distribution([b - a for a, b in zip(times, times[1:])])


def report(path):
    with (path / "frames.csv").open() as f:
        frames = [list(map(float, r)) for r in csv.reader(f)]
    with (path / "entities.csv").open() as f:
        entities = [(r[0], *map(float, r[1:])) for r in csv.reader(f)]
    meta = json.loads((path / "network.json").read_text())
    session = json.loads((path / "c-profile.json").read_text())
    if session["errors"] or meta["unpaired"] or not frames:
        raise ValueError("Incomplete network observation")
    if len(frames) != meta["frames"] or len(entities) != meta["entities"]:
        raise ValueError("Truncated observation")
    if sum(r[2] for r in frames) != sum(e[1] for e in entities):
        raise ValueError("Mismatched totals")
    prof = sjprof.parse_sjprof(path / "c.sjprof")
    packets = sorted(
        e.ts_ns / 1e6
        for th in prof.threads
        if th.is_main
        for e in th.events
        if e.kind == 1 and prof.s(e.name_id) == "RM3::FramePacket"
    )
    seconds = prof.duration_wall_ns / 1e9
    changed = [r for r in frames if r[2]]
    moving = [e for e in entities if e[1]]
    repeated = [e for e in moving if e[1] > 1]
    return dict(
        duration_s=round(seconds, 3),
        dropped_events=sum(t.dropped_events for t in prof.threads),
        rm3_dispatches=len(packets),
        rm3_per_second=round(len(packets) / seconds, 3) if packets else None,
        rm3_interval_ms=gaps(packets),
        network_phases=len(frames),
        network_phases_with_changes=len(changed),
        phases_with_changes_per_second=round(len(changed) / seconds, 3),
        change_interval_ms=gaps([r[0] for r in changed]),
        transforms_checked=distribution([r[1] for r in frames]),
        changed_per_nonempty_phase=distribution([r[2] for r in changed]),
        transforms_seen=len(entities),
        changed_at_least_once=len(moving),
        changed_more_than_once=len(repeated),
        longest_gap_per_entity_ms=distribution([e[4] for e in repeated]),
        mean_gap_per_entity_ms=distribution(
            [(e[3] - e[2]) / (e[1] - 1) for e in repeated]
        ),
        changed_by_prefab=dict(Counter(e[0] for e in moving).most_common()),
        observer_ms=distribution([r[5] for r in frames]),
    )


if __name__ == "__main__":
    path = Path(sys.argv[1])
    summary = report(path)
    (path / "network-summary.json").write_text(json.dumps(summary, indent=2))
    print(json.dumps(summary, indent=2))
