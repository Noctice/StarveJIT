"""Describe per-entity changes, including how concentrated the distance travelled is."""

import csv
import json
import sys
from collections import defaultdict
from pathlib import Path

_DIR = str(Path(__file__).resolve().parent)
if _DIR not in sys.path:
    sys.path.insert(0, _DIR)
from analyze_network import distribution


def summarize(rows):
    changing = [r for r in rows if r[3]]
    return dict(
        tracked=len(rows),
        observed_in_adjacent_frames=sum(r[1] > 0 for r in rows),
        moving=len(changing),
        changes_per_visible_second=distribution([1000 * r[3] / r[2] for r in changing]),
        pixel_changes_per_visible_second=distribution(
            [1000 * r[4] / r[2] for r in changing]
        ),
        effective_steps_per_visible_second=distribution(
            [1000 * r[5] ** 2 / (r[6] * r[2]) for r in changing]
        ),
        largest_step_fraction=distribution([r[8] / r[5] for r in changing]),
        longest_gap_ms=distribution([r[7] for r in changing if r[7]]),
    )


def report(path):
    meta = json.loads((path / "visible.json").read_text())
    with (path / "visible-frames.csv").open() as f:
        frames = [list(map(float, r)) for r in csv.reader(f)]
    with (path / "visible-entities.csv").open() as f:
        entities = [(r[0], *map(float, r[1:])) for r in csv.reader(f)]
    if len(frames) != meta["frames"] or len(entities) != meta["entities"]:
        raise ValueError("Incomplete visible motion data")
    for i in (3, 4):
        if sum(r[i] for r in frames) != sum(e[i] for e in entities):
            raise ValueError("Mismatched totals")
    groups = defaultdict(list)
    for row in entities:
        groups[row[0]].append(row)
    return dict(
        frames=len(frames),
        visible_per_frame=distribution([r[2] for r in frames]),
        world_changes_per_frame=distribution([r[3] for r in frames[1:]]),
        pixel_changes_per_frame=distribution([r[4] for r in frames[1:]]),
        observer_ms=distribution([r[5] for r in frames]),
        scene=summarize(entities),
        prefabs={k: summarize(v) for k, v in groups.items()},
    )


if __name__ == "__main__":
    path = Path(sys.argv[1])
    summary = report(path)
    (path / "visible-summary.json").write_text(json.dumps(summary, indent=2))
    print(json.dumps(summary["scene"], indent=2))
