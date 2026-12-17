"""Compare time to the same observed simulation tick offset without interpolation."""

import argparse
import csv
import json
from pathlib import Path


def elapsed_at_ticks(rows):
    first = last = None
    elapsed = 0.0
    result = {}
    for row in rows:
        tick = int(float(row["tick"]))
        if first is None:
            first = tick
        else:
            if tick < last:
                raise ValueError("Server tick counter moved backwards")
            elapsed += float(row["dt_ms"])
        result.setdefault(tick - first, elapsed)
        last = tick
    return result


def compare(paths):
    times = {}
    for path in paths:
        with (path / "s.csv").open() as stream:
            times[str(path)] = elapsed_at_ticks(csv.DictReader(stream))
    shared = set.intersection(*(set(t) for t in times.values()))
    if not shared or max(shared) == 0:
        raise ValueError("No shared positive tick offset")
    offset = max(shared)
    return dict(ticks=offset, elapsed_ms={p: t[offset] for p, t in times.items()})


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("runs", type=Path, nargs="+")
    print(json.dumps(compare(parser.parse_args().runs), indent=2))
