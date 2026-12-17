"""Compare world X/Z samples matched by DST network ID. Ignore off-screen transitions."""

import csv
import json
import math
import sys
from pathlib import Path
from statistics import median


def analyze(path):
    ids = json.loads((path / "ids.json").read_text())
    for side in "sc":
        with (path / f"{side}-pig.csv").open() as stream:
            rows = [
                [float(x) if x else None for x in row] for row in csv.reader(stream)
            ]
        duration = (rows[-1][0] - rows[0][0]) / 1000
        counts = []
        print(side, "seconds", round(duration, 2))
        for i, netid in enumerate(ids[side]):
            offsets = 1 + i * 2
            samples = [(r[0], r[offsets : offsets + 2]) for r in rows]
            last_change = None
            covered = gap = travel = changes = 0
            for (t0, a), (t1, b) in zip(samples, samples[1:]):
                if a[0] is None or b[0] is None:
                    last_change = None
                    continue
                covered += t1 - t0
                if a != b:
                    changes += 1
                    travel += math.dist(a, b)
                    if last_change is not None:
                        gap = max(gap, t1 - last_change)
                    last_change = t1
            if not covered:
                print(netid, "no consecutive observations")
                continue
            counts.append(1000 * changes / covered)
            print(netid, round(counts[-1], 2), "changes/s", round(travel, 2),
                  "travel", round(gap), "ms gap")
        print("median changes/s", round(median(counts), 2) if counts else None)


if __name__ == "__main__":
    analyze(Path(sys.argv[1]))
