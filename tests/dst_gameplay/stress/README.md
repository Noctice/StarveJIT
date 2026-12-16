# Visible-client stress runs

Run in a disposable, already joined dst-debugger arena with a visible, uncovered Win64 client and a dedicated server. The scripts clear the arena and set daytime, season and player state. Shut the rig down without saving when finished. Use a separate output directory for every run.

```sh
python3 run.py 1504 /tmp/sustained-1
python3 run.py 1060 /tmp/burst-1
python3 run.py 1504 /tmp/sustained-profile --profile
python3 run.py 1060 /tmp/burst-profile --profile
python3 processing.py /tmp/sustained-profile /tmp/burst-profile
python3 run.py 1504 /tmp/motion --visible
python3 analyze_visible.py /tmp/motion
python3 run.py 1504 /tmp/network --network
python3 analyze_network.py /tmp/network
```

The runner uses the sibling dst-debugger checkout or the directory specified by DSTD_DIR. It records the number of native log errors between setup and cleanup without copying private log messages. Use the same mods, machine, network, world and build in both arms. Check both runtime JSON records, the screenshot referenced by shot.txt, errors on both sides, and activity and missing entities in initial, start and end. Exclude a changed workload and retain the failed run. Keep the client window still and uncovered. A transient X11 capture error triggers up to two fresh attempts to capture the same game window. A recovered image is useful for diagnosis. The runner records the number of attempts in shot-attempts.json and the audit excludes the timing. If other interference occurred, save its description in interference.json in the run directory. For 1,504 use three valid profiler-off runs and take the median. The script waits ten seconds before recording twenty seconds. For 1,060 the window starts before synchronous spawn and includes the first five seconds. Measure both fresh and warm processes. The clock for spawn starts just before seeding, after arena setup.

The runner writes `capture.json` before setup and records completion only after cleanup and the log check. A failed or interrupted capture stays excluded even if a native log is silent. For 1,504, version 2 records powered and active catapults separately, checks live targets, and verifies that each tower group's latest combat cooldown advances between checks. These are activity indicators. They cannot count projectile launches. Older `*_firing` fields measured valid targets only, and older captures lack the independent power and cooldown checks.

Add `--profile --sample-us 200` to collect server Lua stacks at a requested period of 200 µs. The minimum positive period is 100 µs. Sampling is disabled in ordinary profiled runs. A sample can arrive late, especially in native code. Keep these diagnostics separate from the timing comparison.

## Reading the clocks

- Each CSV row in s.csv or c.csv corresponds to a Lua WallUpdate interval. The game supplies dt. The separate clock is monotonic with StarveJIT, millisecond resolution on the vanilla Windows client and process CPU time on vanilla Linux. Linux vanilla clock deltas are unsuitable for wall-time claims. Several simulation ticks can run in one server update. Estimate throughput from tick progress over summed wall intervals, taking both endpoints from the same sample series.
- ticks.csv records the periodic simulation callback. Deliberate pacing can put consecutive ticks about 33.3 ms apart even when processing is cheap. In a separate profiled run, processing.py reads complete outer Update records. Server Update can contain multiple ticks or none. Client Update excludes some work between updates. Neither duration establishes time between physical display presentations.
- Snowball tracking samples world positions while the entity is visible and its projected origin is on screen. A new visible interval begins after any off-screen frame. Only adjacent visible samples contribute to changes and elapsed time. The longest gap includes a stationary tail through the last visible sample, even if there is no subsequent change. Removal is a proxy for the end of flight. Inspect flight coverage before drawing conclusions.

## Motion diagnostics

Use separate runs because observing thousands of transforms consumes client time. Both observers track the replicated entities with transforms present at startup and add new ones from entity_spawned. The visible observer checks projected screen bounds and the engine visibility flag. It cannot determine occlusion. It counts exact world-coordinate changes and changes of the integer screen pixel containing the entity origin. The latter includes camera movement. Both include interpolation. All rates use the time each entity was observed in adjacent visible frames, including stationary and frozen periods.

For positive per-frame travel distances d, the effective step count is (sum d)² / sum(d²). Equal distances give one step per change. If most distance is covered in one jump, the count approaches one. Divide by observed seconds for the reported rate. This describes how evenly movement is spread across frames. It cannot identify server messages.

The optional network observer snapshots transforms at entry and exit of cNetworkManager::Update. The RM3 zone counts dispatches of frame packets. A dispatch can carry many entities and movement can be applied later. Neither dispatches nor immediate transform writes measure fresh position samples per entity. No distance cutoff is used.

Use `python3 run.py 1060 /tmp/impacts --profile --events` for a separate diagnostic capture and analyze it with `analysis/processing.py`. Server markers identify the synchronous spawn, creation of splash_snow_fx in the snowball hit callback, and freeze and unfreeze events after listener registration. The analysis counts each affected Update once per category and includes all other work in that Update. These durations can overlap. Check the impact count against the server snowball count.

Run `python3 analysis/audit.py /tmp/sustained-1 /tmp/burst-1` to check endpoints and count observed misses. Review every exclusion before aggregating results. Keep diagnostics separate and inspect the game and server logs as well as images. For a smaller matched cohort use `--pigs` with 1504, then run `analysis/motion.py` on the folder. This samples server tick callbacks and client WallUpdate independently. No timestamp alignment is assumed.

With `STARVEJIT_JIT_FRAME_BUDGET_US` enabled, the profiler stop result includes `compile_budget` when at least one complete interval between host resets was measured. The runner saves this as `budget` in the side's profile JSON. It contains `intervals`, `limit_ns`, `total_ns`, `max_ns` and `overruns` for method and trace work together. Reaching the limit stops admission. A charge strictly above the limit counts as a budget overrun. The independent 30 ms test still counts equality as a miss. The binary SJProf trace time remains separate.

For an additional comparison run `python3 analysis/progress.py /tmp/vanilla-1 /tmp/sustained-1` with all retained directories. It reports summed server dt through the largest tick offset that appears in every capture. Repeated ticks count at their first observation, and a catch-up update can skip offsets. This compares elapsed time for equal tick progress. Checking identical work inside those ticks still requires matched callbacks and game state.

Run `python3 test_analysis.py` and `lua scripts/test_probe.lua` from this directory for offline checks. The Lua fixture covers a stationary tail and an interval out of view.

### Diagnose entity loss

Run `python3 run.py 1060 /tmp/loss-burst --diagnose-loss` or `python3 run.py 1504 /tmp/loss-sustained --diagnose-loss` in the joined arena. The observer follows the original butterflies from spawn through the end check. It records their GUIDs, sleep and removal ticks relative to spawn, and distance from the player's starting position in `loss.json`. For catapults, `expirations` records the last target drop and the `active_time` expiration, while `inactive` lists GUIDs outside active mode at the end. Power and active mode are separate. The observer removes its listeners before clearing the arena.

On build 765779, the observer identifies `AutoRemoveTarget` only when the same butterfly went to sleep, stayed asleep and had `components/butterflyspawner.lua:103` on the removal stack. An absent or different stack leaves the cause unknown. Invincibility prevents health damage but permits the spawner to remove sleeping butterflies. Every diagnostic run and every run with a missing entity remains excluded. Never replace the missing entity during a capture.

### Check native entity publication

From this directory, run the following in a disposable joined server between captures. This temporarily rebinds `Ents` within each protected call, restores it before cleanup and removes each test entity. Run again after warming up the scene. The command exits with an error unless all 64 transforms reach the current script objects and no stale copy appears in the old table.

```sh
python3 -c 'from run import SCRIPTS, call
result = call("s", (SCRIPTS / "check_bindings.lua").read_text())
print(result)
raise SystemExit(0 if result["passed"] else 1)'
```

### Interpreting server peaks

Profiled runs mark each scheduled simulation callback as `stress.tick`. In processing.json, `s.updates_with_events["stress.tick"]` describes whole Updates containing those callbacks. Compare the event count against `stops.s.ticks`. Check `max_in_update` before assuming one callback per Update. The enclosing Update includes wall work and engine overhead. The full processing distribution still includes Updates without a callback, which can contain synchronous spawn. Never drop a slow Update because it lacks a marker.

With `--events`, rings.json records elapsed time for each prefab group. It covers synchronous creation, placement and setup, including any first-use compilation. All groups still run in the same call. The spawn marker and the sum of the group timers have different scopes.

If the window is moved, covered or otherwise disturbed during a capture, keep the original files and record the reason in an `interference.json` file in that run directory. The audit excludes the entire run if that file exists. Repeat in a new directory. When a run is terminated, the runner attempts to stop its profilers and close probes on both sides even if one endpoint is disconnected.

## Comparing StarveJIT revisions

After inspecting screenshots and checking hardware, network and launch settings, compare three distinct valid profiler-off trials on each revision.

```sh
python3 analysis/compare_sustained.py --before old1 old2 old3 --after new1 new2 new3
```

This checks workload audits, native log checks, mod lists and execution modes. It reports the median change relative to the starting revision, including time to the largest tick offset observed in every run. A negative elapsed-time change is faster. This check cannot establish equal work or identical outcomes. The tool expects captures from the current runner, including its native log checks.

For an untimed Linux dense search check, evaluate `scripts/dense.lua` on the server with the 1,504 scene active in a separate trial. It compares two consecutive searches in one callback and counts the original entities in the results. Check that both counts exceed 1,024, all 1,504 spawned entities are present, and there are no duplicates or mismatches. This is a repeatability test. Comparing against an independent reference still requires a separate run or a native fixture.

Use `python3 analysis/breakdown.py /tmp/sustained-profile /tmp/impacts` to write breakdown.json in each run directory. This analysis assumes the runner’s 500 µs zone cutoff. It accounts for the complete main-thread Update once, sums repeated direct children and separates the scheduler, components, state graphs and brains inside Lua simulation. Filtered and uninstrumented time stays in the appropriate remainder. A marker selects the entire containing Update, so marker groups can overlap. The peak index is zero-based in the corresponding frame export.
