"""Run from a joined dst-debugger arena. Preserve raw sample and activity data."""

import argparse
from contextlib import ExitStack, contextmanager
import json
import math
import signal
import statistics
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parent
SCRIPTS = ROOT / "scripts"
sys.path.insert(0, str(ROOT.parent))
from run_gameplay_suite import (
    DEFAULT_DSTD_DIR, capture_game_window, load_dstd_modules, native_log_errors, native_log_offsets
)

DSTD = DEFAULT_DSTD_DIR / "dstd"


def call(side, code):
    result = subprocess.check_output([DSTD, side, code], text=True, timeout=120).strip()
    try:
        return json.loads(result)
    except ValueError:
        if result.startswith("ERROR") or "stack traceback" in result:
            raise RuntimeError(result[:400])
        return result


def stats(ms):
    ms = sorted(ms)
    return dict(
        n=len(ms),
        mean=round(statistics.mean(ms), 3),
        p95=ms[math.ceil(0.95 * len(ms)) - 1],
        p99=ms[math.ceil(0.99 * len(ms)) - 1],
        maximum=max(ms),
        overruns=sum(x >= 30 for x in ms),
    )


def cleanup(recording, sides, clear):
    # Attempt both endpoints and the arena even if one process disconnected.
    with ExitStack() as actions:
        actions.callback(call, "s", clear)
        for side in sides:
            actions.callback(call, side, 'if rawget(_G,"_sj_measure") then _sj_measure.close() end')
        for side in recording:
            actions.callback(call, side, "starvejit.profiler.stop()")


@contextmanager
def capture_status(out, size, finish):
    """Incomplete evidence stays excluded, even for SIGKILL or an engine crash."""
    status = {"workload": size, "state": "running", "version": 2}
    path = out / "capture.json"

    def save():
        tmp = path.with_suffix(".tmp")
        tmp.write_text(json.dumps(status, indent=2))
        tmp.replace(path)

    save()
    try:
        yield
    except BaseException as error:
        # The exception may contain the entire Lua request or local file paths.
        status.update(state="failed", error=type(error).__name__)
        save()
        try:
            finish()
        except BaseException as secondary:
            status["cleanup_error"] = type(secondary).__name__
            save()
            error.add_note("Cleanup also failed with " + status["cleanup_error"])
        raise
    else:
        try:
            finish()
        except BaseException as error:
            status.update(state="failed", cleanup_error=type(error).__name__)
            save()
            raise
        status["state"] = "complete"
        save()


def terminate(signum, frame):
    # The default SIGTERM action bypasses Python finally blocks.
    raise SystemExit(128 + signum)


def watch_loss(spawn):
    setup, marker, result = spawn.rpartition("\nreturn ")
    if not marker:
        raise ValueError("Missing final spawn result")
    observer = (SCRIPTS / "watch_loss.lua").read_text()
    return setup + "\nlocal function observe(...)\n" + observer + "\nend\nobserve(spawned)" + marker + result


def run(size, out, pigs=False, profile=False, network=False, visible=False, events=False,
        sample_us=0, diagnose_loss=False):
    if sample_us and (not profile or sample_us < 100):
        raise ValueError("--sample-us requires --profile and at least 100 microseconds")
    if pigs and size != 1504:
        raise ValueError("--pigs requires 1504")
    if events and (not profile or size != 1060):
        raise ValueError("--events requires 1060 and --profile")
    ids = {}
    recording = set()

    def script(name):
        return (SCRIPTS / f"{name}{size}.lua").read_text()

    _, rig = load_dstd_modules(DEFAULT_DSTD_DIR)
    offsets = native_log_offsets(rig.config, False)
    out.mkdir(parents=True, exist_ok=False)

    def record(name, data):
        (out / f"{name}.json").write_text(json.dumps(data, indent=2))
        print(name, data, flush=True)

    def start():
        if visible:
            if call("c", (SCRIPTS / "visible.lua").read_text()) is not True:
                raise RuntimeError("Cannot start visibility probe")
        if network:
            if call("c", (SCRIPTS / "network.lua").read_text()) is not True:
                raise RuntimeError("Cannot start network observer")
            recording.add("c")
        if profile:
            for side in sides:
                if side in recording:
                    continue
                started = call(
                    side,
                    "return starvejit.profiler.start({sample_us=%d,zones=true,vm=true,frames=true,alloc_bytes=0,min_zone_ns=500000,max_events=200000})"
                    % (sample_us if side == "s" else 0),
                )
                if started is not True:
                    raise RuntimeError(f"{side}: profiler start failed: {started!r}")
                recording.add(side)
                print("profile", side, started)
        for side in "cs":
            print(
                side,
                call(
                    side,
                    "return _sj_measure.start("
                    + ("true" if size == 1060 else "false")
                    + (",true" if profile else "")
                    + ")",
                ),
                flush=True,
            )

    sides = "sc"
    if sample_us:
        record("server-sampling-us", sample_us)

    def finish():
        try:
            cleanup(recording, sides, script("clear"))
        finally:
            # Keep potentially identifying log text in the original game logs.
            record("native-log-errors", len(native_log_errors(offsets)))

    with capture_status(out, size, finish):
        for side in sides:
            record(side + "-runtime", call(side, (SCRIPTS / "probe.lua").read_text()))
        call("c", "TheCamera:SetDistance(38) return TheCamera:GetDistance()")
        call("s", script("clear"))
        time.sleep(2)
        if size == 1060:
            start()
            time.sleep(0.35)
        spawn = script("spawn")
        spawn = spawn.replace(
            "math.randomseed", "local before=_sj_measure.clock()\nmath.randomseed", 1
        )
        spawn = spawn.replace(
            'rawset(_G, "_sj_s',
            '_sj_measure.spawn=_sj_measure.clock()-before\nrawset(_G, "_sj_s',
            1,
        )
        if events:
            if call("s", (SCRIPTS / "events.lua").read_text()) is not True:
                raise RuntimeError("Cannot start impact observer")
            spawn = 'starvejit.profiler.mark("stress.spawn")\n' + spawn
        if diagnose_loss:
            spawn = watch_loss(spawn)
        record("spawn", call("s", spawn))
        if events:
            record("watch", call("s", "return _sj_measure.watch_freeze()"))
            record("rings", call("s", "return _sj_measure.rings"))
        record("spawn-ms", call("s", "return _sj_measure.spawn"))
        record("initial", call("s", script("check")))
        if size == 1504:
            time.sleep(10)
            record("start", call("s", script("check")))
            if pigs:
                code = (SCRIPTS / "pig.lua").read_text()
                ids["c"] = call("c", code.replace("__MATCH__", "{}"))
                match = (
                    "{" + ",".join('["' + str(i) + '"]=true' for i in ids["c"]) + "}"
                )
                ids["s"] = call("s", code.replace("__MATCH__", match))
                record("ids", ids)
                assert ids["s"] and sorted(ids["c"]) == sorted(ids["s"])
            start()
        until = time.monotonic() + (20 if size == 1504 else 30)
        time.sleep(4)
        shot, attempts = capture_game_window(rig, width=850)
        (out / "shot.txt").write_text(str(shot) + "\n")
        if attempts > 1:
            record("shot-attempts", attempts)
        time.sleep(max(0, until - time.monotonic()))
        stops = {side: call(side, "return _sj_measure.stop()") for side in sides}
        record("stops", stops)
        if recording:
            for side in list(recording):
                path = ("Z:" if side == "c" else "") + str(
                    (out / f"{side}.sjprof").resolve()
                )
                record(
                    side + "-profile",
                    call(
                        side,
                        f'local res,err=starvejit.profiler.stop("{path}") return err or {{frames=res.frame_count,errors=res.observer_errors,budget=res.compile_budget}}',
                    ),
                )
                recording.remove(side)

        record("end", call("s", script("check")))
        if diagnose_loss:
            losses = call("s", "return _sj_measure.stop_loss()")
            if not isinstance(losses, dict) or not losses.get("watched"):
                raise RuntimeError("Butterfly observer did not attach")
            record("loss", losses)
        if visible:
            counts = call("c", "return _sj_measure.visible_size()")
            record("visible", counts)
            assert counts["frames"] == stops["c"]["frames"]
            for key in ["frames", "entities"]:
                with (out / f"visible-{key}.csv").open("w") as f:
                    for i in range(1, counts[key] + 1, 100):
                        raw = call("c", f'return _sj_measure.visible_rows("{key}",{i})')
                        f.write(raw.replace(";", "\n") + "\n")
        if network:
            counts = call("c", "return _sj_measure.network_size()")
            record("network", counts)
            assert counts["frames"] and not counts["unpaired"]
            for key in ["frames", "entities"]:
                with (out / f"{key}.csv").open("w") as f:
                    for i in range(1, counts[key] + 1, 160):
                        raw = call("c", f'return _sj_measure.network_rows("{key}",{i})')
                        f.write(raw.replace(";", "\n") + "\n")
        for side in sides:
            rows = []
            for i in range(1, stops[side]["frames"] + 1, 250):
                raw = call(side, f"return _sj_measure.rows({i},{i+249})")
                rows.extend([list(map(float, r.split(","))) for r in raw.split(";")])
            assert len(rows) == stops[side]["frames"]
            (out / f"{side}.csv").write_text(
                "elapsed_ms,dt_ms,clock_delta_ms,tick,removals\n"
                + "".join(",".join(map(str, r)) + "\n" for r in rows)
            )
            record(side + "-dt", stats([r[1] for r in rows]))
            record(side + "-clock", stats([r[2] for r in rows]))
            if side == "s" and len(rows) > 1:
                seconds = sum(r[1] for r in rows[1:]) / 1000
                record("server-tps", (rows[-1][3] - rows[0][3]) / seconds)
            if side == "c":
                record("client-fps", 1000 / statistics.mean(r[2] for r in rows))
            if stops[side]["ticks"]:
                ticks = []
                for i in range(1, stops[side]["ticks"] + 1, 250):
                    raw = call(side, f"return _sj_measure.ticks({i},{i+249})")
                    ticks.extend(
                        [list(map(float, r.split(","))) for r in raw.split(";")]
                    )
                assert len(ticks) == stops[side]["ticks"]
                (out / "ticks.csv").write_text(
                    "tick,clock_ms\n"
                    + "".join(",".join(map(str, r)) + "\n" for r in ticks)
                )
                record(
                    "tick-interval",
                    stats([round(b[1] - a[1], 6) for a, b in zip(ticks, ticks[1:])]),
                )
            if side in ids:
                n = stops[side]["ticks" if side == "s" else "frames"]
                with (out / f"{side}-pig.csv").open("w") as f:
                    for i in range(1, n + 1, 80):
                        raw = call(side, f"return _sj_measure.pigs({i})")
                        f.write(raw.replace(";", "\n") + "\n")
            if stops[side]["balls"]:
                balls = []
                for i in range(1, stops[side]["balls"] + 1, 64):
                    balls.extend(call(side, f"return _sj_measure.balls({i},{i+63})"))
                assert len(balls) == stops[side]["balls"]
                (out / f"{side}-snow.json").write_text(json.dumps(balls))
                if side == "c":
                    moving = [b for b in balls if b["changes"]]
                    record(
                        "motion",
                        dict(
                            moving=len(moving),
                            adjacent_visible=sum(b["visible_ms"] > 0 for b in balls),
                            below_ten=sum(
                                1000 * b["changes"] < 10 * b["visible_ms"]
                                for b in balls
                            ),
                            slowest=min(
                                (
                                    1000 * b["changes"] / b["visible_ms"]
                                    for b in balls
                                    if b["visible_ms"]
                                ),
                                default=None,
                            ),
                            longest=max((b["gap"] for b in balls if b["visible_ms"]), default=None),
                        ),
                    )


if __name__ == "__main__":
    ap = argparse.ArgumentParser()
    ap.add_argument("size", type=int, choices=(1060, 1504))
    ap.add_argument("out", type=Path)
    motion = ap.add_mutually_exclusive_group()
    motion.add_argument("--pigs", action="store_true")
    motion.add_argument("--visible", action="store_true")
    ap.add_argument("--profile", action="store_true")
    ap.add_argument("--network", action="store_true")
    ap.add_argument("--events", action="store_true")
    ap.add_argument("--diagnose-loss", action="store_true",
                    help="observe butterfly sleep and removal, excluding performance comparisons")
    ap.add_argument("--sample-us", type=int, default=0, help="server diagnostic sampling period")
    args = ap.parse_args()
    signal.signal(signal.SIGTERM, terminate)
    run(args.size, args.out, args.pigs, args.profile, args.network, args.visible, args.events,
        args.sample_us, args.diagnose_loss)
