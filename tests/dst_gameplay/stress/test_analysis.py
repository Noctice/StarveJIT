"""Offline checks for the acceptance metrics. Run with python3 test_analysis.py."""
import json
import sys
import tempfile
import unittest
from pathlib import Path
from types import SimpleNamespace
from unittest.mock import Mock, patch

_STRESS_DIR = Path(__file__).resolve().parent
for _p in (str(_STRESS_DIR), str(_STRESS_DIR / "analysis")):
    if _p not in sys.path:
        sys.path.insert(0, _p)

from analyze_visible import summarize
import compare_sustained
from breakdown import split_zones
from processing import check_tick_markers, event_updates
from audit import audit
from run import capture_game_window, capture_status, cleanup, stats, terminate
from progress import elapsed_at_ticks


class AnalysisTest(unittest.TestCase):
    def test_parent_replication_error(self):
        from run_gameplay_suite import native_log_errors
        with tempfile.TemporaryDirectory() as tmp:
            log = Path(tmp) / "client.log"
            log.write_text("Deserialized invalid parent for entity flies[1]\n")
            offsets = {"client": (log, log.stat().st_size)}
            with log.open("a") as stream:
                stream.write("normal message\nDeserialized invalid parent for entity player_classified[42]\n")
            self.assertEqual(native_log_errors(offsets), [
                "[client] Deserialized invalid parent for entity player_classified[42]"
            ])


    def test_transient_colormap_failure(self):
        with tempfile.TemporaryDirectory() as tmp, patch("run_gameplay_suite.time.sleep"):
            rig = Mock()
            shot = Path(tmp) / "game.jpg"
            shot.write_bytes(b"\xff\xd8data\xff\xd9")
            rig.screenshot.side_effect = [SystemExit("BadColor (invalid Colormap parameter)"), shot]
            self.assertEqual(capture_game_window(rig, 850), (shot, 2))
            self.assertEqual(rig.screenshot.call_count, 2)
            rig.screenshot.reset_mock()
            rig.screenshot.side_effect = SystemExit("BadDrawable")
            with self.assertRaises(SystemExit):
                capture_game_window(rig, 850)
            self.assertEqual(rig.screenshot.call_count, 3)
            rig.screenshot.reset_mock()
            rig.screenshot.side_effect = SystemExit("no game window")
            with self.assertRaises(SystemExit):
                capture_game_window(rig, 850)
            self.assertEqual(rig.screenshot.call_count, 1)
            rig.screenshot.side_effect = [shot]
            shot.write_bytes(b"\xff\xd8data")
            with self.assertRaises(ValueError):
                capture_game_window(rig, 850)

    def test_capture_failure(self):
        def disconnected():
            raise ConnectionError("private details")

        with tempfile.TemporaryDirectory() as d:
            path = Path(d)
            with self.assertRaisesRegex(RuntimeError, "primary"):
                with capture_status(path, 1060, disconnected):
                    self.assertIn("capture did not complete", audit(path)["exclusions"])
                    raise RuntimeError("primary")
            self.assertEqual(json.loads((path / "capture.json").read_text()), {
                "workload": 1060, "state": "failed", "version": 2, "error": "RuntimeError",
                "cleanup_error": "ConnectionError",
            })
            self.assertEqual(audit(path)["exclusions"], ["capture did not complete"])
            with self.assertRaises(ConnectionError):
                with capture_status(path, 1060, disconnected):
                    pass
            self.assertEqual(audit(path)["exclusions"], ["capture did not complete"])
            with capture_status(path, 1060, lambda: None):
                pass
            self.assertEqual(json.loads((path / "capture.json").read_text())["state"], "complete")

    def test_power_and_activity(self):
        with tempfile.TemporaryDirectory() as d:
            path = Path(d)
            def save(name, value):
                (path / (name + ".json")).write_text(json.dumps(value))

            save("capture", dict(version=2, workload=1504, state="complete"))
            save("spawn", dict(spawned=1504, catapults=38, turrets=50))
            save("stops", {side: {"frames": 2} for side in "sc"})
            for side in "sc":
                save(side + "-dt", {"n": 2})
            save("c-clock", {"overruns": 0})
            state = dict(alive=1504, catapults_powered=38, catapults_active_mode=38,
                         eyeturrets_with_target=50, catapults_with_target=37,
                         fighting=800)
            for time, stage in enumerate(("initial", "start", "end")):
                state.update(eyeturrets_latest_cooldown=time, catapults_latest_cooldown=time)
                save(stage, state)
            self.assertEqual(audit(path)["exclusions"], [])
            save("loss", dict(watched=150, removals=[]))
            self.assertEqual(audit(path)["exclusions"], ["diagnostic instrumentation enabled"])
            save("end", dict(state, alive=1503, missing=["butterfly"]))
            self.assertEqual(audit(path)["exclusions"], [
                "end: 1503/1504 alive", "diagnostic instrumentation enabled",
            ])
            save("end", state)
            (path / "loss.json").unlink()
            save("shot-attempts", 2)
            self.assertEqual(audit(path)["exclusions"], ["screenshot retried during capture"])
            (path / "shot-attempts.json").unlink()
            save("end", dict(state, catapults_powered=37, eyeturrets_latest_cooldown=1))
            self.assertEqual(audit(path)["exclusions"], [
                "end: incomplete catapult power", "end: no eyeturrets cooldown progression",
            ])

    def test_interrupted_capture(self):
        with self.assertRaises(SystemExit) as raised:
            terminate(15, None)
        self.assertEqual(raised.exception.code, 143)
        calls = []

        def disconnected(side, code):
            calls.append((side, code))
            if side == "c":
                raise ConnectionError("disconnected")

        with patch("run.call", side_effect=disconnected), self.assertRaises(ConnectionError):
            cleanup("sc", "sc", "clear")
        self.assertEqual([side for side, _ in calls], list("cscss"))
        self.assertEqual(calls[-1], ("s", "clear"))

    def test_tick_marker_coverage(self):
        stop = {"ticks": 3, "tick_markers": True}
        check_tick_markers({"stress.tick": {"events": 3}}, stop)
        for data in ({}, {"stress.tick": {"events": 2}}, {"stress.tick": {"events": 4}}):
            with self.assertRaises(ValueError):
                check_tick_markers(data, stop)
        check_tick_markers({}, {"ticks": 3})  # Capture from an older probe.

    def test_equal_tick_progress(self):
        rows = [dict(tick=t, dt_ms=dt) for t, dt in
                [(30, 80), (30, 10), (31, 20), (31, 5), (35, 90)]]
        self.assertEqual(elapsed_at_ticks(rows), {0: 0, 1: 30, 5: 125})
        with self.assertRaises(ValueError):
            elapsed_at_ticks(rows[::-1])

    def test_sustained_cohorts(self):
        paths = [Path(str(i)) for i in range(6)]
        with self.assertRaisesRegex(ValueError, "distinct"):
            compare_sustained.summarize(paths[:3], paths[:3])
        progress = {"ticks": 100, "elapsed_ms": {str(p): 4000 - i * 100
                                                for i, p in enumerate(paths)}}
        with patch.object(compare_sustained, "validate"), \
                patch.object(compare_sustained, "compare", return_value=progress), \
                patch.object(compare_sustained, "read", side_effect=lambda p, k: 9 + int(str(p))):
            data = compare_sustained.summarize(paths[:3], paths[3:])
        self.assertEqual(data["shared_ticks"], 100)
        self.assertEqual(data["shared-tick-ms"]["after_median"], 3600)
        self.assertAlmostEqual(data["server-tps"]["change_percent"], 30)

    def test_exclusive_zone_accounting(self):
        zones = [
            (0, 100, 0, "Update"),
            (5, 25, 1, "Physics"),
            (25, 75, 1, "Simulation::luaUpdate"),
            (30, 50, 2, "LuaBrain"),
            (35, 43, 3, "scheduler"),
            (75, 85, 1, "Physics"),
        ]
        costs = split_zones(zones, 100)
        self.assertEqual(costs, {"Physics": 30, "LuaBrain": 20,
                                 "Other simulation": 30, "Other Update": 20})
        self.assertEqual(split_zones([], 100), {"Other Update": 100})
        with self.assertRaises(ValueError):
            split_zones([], 500000)
        with self.assertRaises(ValueError):
            split_zones(zones + [(40, 60, 2, "scheduler")], 100)
        with self.assertRaises(ValueError):
            split_zones(zones + [(20, 30, 1, "Physics")], 100)

    def test_exact_boundary(self):
        data = stats([29.999999, 30.0, 30.000001])
        self.assertEqual(data["overruns"], 2)

    def test_travel_concentration(self):
        # Four changes covering equal distances, then one large step.
        data = summarize([("a", 4, 1000, 4, 2, 4, 4, 20, 1)])
        self.assertEqual(data["effective_steps_per_visible_second"]["median"], 4)
        self.assertEqual(data["pixel_changes_per_visible_second"]["median"], 2)
        data = summarize([("b", 4, 1000, 1, 1, 4, 16, 0, 4)])
        self.assertEqual(data["effective_steps_per_visible_second"]["median"], 1)
        self.assertEqual(summarize([])["moving"], 0)

    def test_server_markers(self):
        frames = [SimpleNamespace(ts_ns=40_000_000, wall_ns=30_000_000)]
        events = [SimpleNamespace(ts_ns=t, name_id=1) for t in (12_000_000, 22_000_000)]
        prof = SimpleNamespace(
            threads=[SimpleNamespace(is_main=True, events=events)],
            frames=frames,
            s=lambda _: "stress.impact",
        )
        data = event_updates(prof)["stress.impact"]
        self.assertEqual(data["events"], 2)
        self.assertEqual(data["wall_ms"]["n"], 1)
        self.assertEqual(data["wall_ms"]["overruns"], 1)
        events[0].ts_ns = 1
        with self.assertRaises(ValueError):
            event_updates(prof)


if __name__ == "__main__":
    unittest.main()
