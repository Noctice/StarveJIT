"""Screen recorded runs for invalid workloads and 30 ms misses.

A clean screen still requires manual inspection and an equivalence comparison.
"""
import argparse
import json
from pathlib import Path


def audit(path):
    def read(key):
        return json.loads((path / (key + ".json")).read_text())

    reasons = []
    misses = {}
    if (path / "shot-attempts.json").exists() and read("shot-attempts") > 1:
        reasons.append("screenshot retried during capture")
    if (path / "interference.json").exists():
        reasons.append("external interference during capture")
    if (path / "native-log-errors.json").exists() and read("native-log-errors"):
        reasons.append("native logs contain errors or could not be checked")
    capture = read("capture") if (path / "capture.json").exists() else {}
    if capture and capture.get("state") != "complete":
        reasons.append("capture did not complete")
        return dict(run=path.name, workload=capture.get("workload"),
                    exclusions=reasons, observed_misses=misses)
    spawn = read("spawn")
    size = spawn if isinstance(spawn, int) else spawn["spawned"]
    if size not in (1060, 1504):
        raise ValueError(f"Unexpected entity count at spawn: {size}")
    if capture and capture["workload"] != size:
        reasons.append("spawn count differs from requested workload")
    if not all((path / (k + ".json")).is_file()
               for k in ("initial", "end", "stops", "s-dt", "c-dt", "c-clock")):
        reasons.append("missing capture data")
        return dict(run=path.name, workload=size, exclusions=reasons, observed_misses=misses)
    if size == 1504 and (spawn["catapults"] != 38 or spawn["turrets"] != 50):
        reasons.append("wrong tower counts at spawn")
    previous = {}
    for stage in (["initial", "start", "end"] if size == 1504 else ["initial", "end"]):
        state = read(stage)
        if state["alive"] != size or state.get("missing"):
            reasons.append(f"{stage}: {state['alive']}/{size} alive")
        if size == 1504:
            if state["catapults_active_mode"] != 38:
                reasons.append(f"{stage}: {state['catapults_active_mode']}/38 active catapults")
            if capture.get("version", 1) >= 2:
                if state.get("catapults_powered") != 38:
                    reasons.append(f"{stage}: incomplete catapult power")
                for group in ("eyeturrets", "catapults"):
                    if not state.get(group + "_with_target"):
                        reasons.append(f"{stage}: no {group} targets")
                    latest = state.get(group + "_latest_cooldown", 0)
                    if stage != "initial" and latest <= previous[group]:
                        reasons.append(f"{stage}: no {group} cooldown progression")
                    previous[group] = latest
                if not state["fighting"]:
                    reasons.append(f"{stage}: missing combat activity")
            elif not all(state[k] for k in ("fighting", "eyeturrets_firing", "catapults_firing")):
                reasons.append(f"{stage}: missing combat activity")
        elif state["on"] != 40 or (stage == "initial" and state["lit"] != 60):
            reasons.append(f"{stage}: incomplete fire or Flingomatic activity")
    stops = read("stops")
    if size == 1060:
        if not stops["s"]["balls"] or stops["s"]["balls"] != stops["c"]["balls"]:
            reasons.append("snowball counts absent or mismatched")
        if (path / "motion.json").exists():
            motion = read("motion")
            if motion.get("below_ten"):
                misses["slow_projectiles"] = motion["below_ten"]
        if read("s-runtime")["clock"] == "monotonic" and read("spawn-ms") >= 30:
            misses["synchronous_spawn_ms"] = read("spawn-ms")
    if any((path / f).exists() for f in ("visible.json", "network.json", "ids.json", "watch.json", "loss.json", "server-sampling-us.json")):
        reasons.append("diagnostic instrumentation enabled")
    for side in "sc":
        series = read(side + "-dt")
        if series["n"] != stops[side]["frames"] or not series["n"]:
            reasons.append(f"{side}: inconsistent frame count")
    client = read("c-clock")
    if client["overruns"]:
        misses["client_intervals"] = client["overruns"]
    if (path / "processing.json").exists():
        data = read("processing")
        for side in "sc":
            if data[side]["dropped_events"]:
                reasons.append(f"{side}: dropped profile events")
            if data[side]["wall_ms"]["overruns"]:
                misses[side + "_updates"] = data[side]["wall_ms"]["overruns"]
    elif any(path.glob("*.sjprof")):
        reasons.append("profile needs processing.py")
    return dict(
        run=path.name, workload=size, exclusions=reasons, observed_misses=misses
    )


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("runs", nargs="+", type=Path)
    for folder in parser.parse_args().runs:
        print(json.dumps(audit(folder)))
