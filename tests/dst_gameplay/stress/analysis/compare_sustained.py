"""Compare two three-run, profiler-off 1,504 cohorts after manual scene checks."""

import argparse
import json
import sys
from pathlib import Path
from statistics import median

_DIR = str(Path(__file__).resolve().parent)
if _DIR not in sys.path:
    sys.path.insert(0, _DIR)
from audit import audit
from progress import compare


def read(folder, metric):
    return json.loads((folder / (metric + ".json")).read_text())


def validate(paths):
    if len(paths) != 6 or len({path.resolve() for path in paths}) != 6:
        raise ValueError("Supply six distinct run directories")
    settings = {}
    for path in paths:
        result = audit(path)
        if result["workload"] != 1504 or result["exclusions"]:
            raise ValueError(f"{path}: expected a valid sustained run, got {result}")
        if (path / "processing.json").exists():
            raise ValueError(f"{path}: profiler active")
        if not (path / "native-log-errors.json").is_file():
            raise ValueError(f"{path}: native log check missing")
        for side in "sc":
            if any((path / (side + suffix)).exists() for suffix in (".sjprof", "-profile.json")):
                raise ValueError(f"{path}: profiler active")
            runtime = read(path, side + "-runtime")
            signature = (runtime["mods"], runtime["jit"], runtime.get("method", {}).get("enabled"))
            if signature != settings.setdefault(side, signature):
                raise ValueError(f"{path}: {side} mods or JIT settings differ")


def summarize(before, after):
    if len(before) != 3 or len(after) != 3:
        raise ValueError("Each cohort needs three runs")
    paths = before + after
    validate(paths)
    timing = compare(paths)
    result = {"shared_ticks": timing["ticks"]}
    for metric in ("server-tps", "client-fps", "shared-tick-ms"):
        def values(group):
            if metric == "shared-tick-ms":
                return [timing["elapsed_ms"][str(path)] for path in group]
            return [read(path, metric) for path in group]

        a, b = values(before), values(after)
        result[metric] = {
            "before": a, "after": b,
            "before_median": median(a), "after_median": median(b),
            "change_percent": 100 * (median(b) / median(a) - 1),
        }
    return result


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--before", type=Path, nargs=3, required=True)
    parser.add_argument("--after", type=Path, nargs=3, required=True)
    args = parser.parse_args()
    print(json.dumps(summarize(args.before, args.after), indent=2))
