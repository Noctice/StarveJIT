#!/usr/bin/env python3
"""StarveJIT Real-DST One-Command 2-Way / 3-Way Differential Bisect Runner.

Runs a Lua script/snippet (--lua) or DST mod (--mod) across:
  - Vanilla DST (untouched Klei PUC-Rio Lua 5.1.4 via libdst_oracle.so / dbghelp_oracle.dll)
  - StarveJIT JIT=OFF (interpreter parity via libstarvejit_dst_trace.so / dbghelp_trace.dll)
  - StarveJIT JIT=ON  (full Trace+Method JIT + Direct-Bridge)

Automatically aligns and diffs all traces (using tools/oracle_diff.py) and
classifies any divergence into:
  - MATCH                       (100% parity across all runs)
  - VANILLA_OR_MOD_ERROR        (Vanilla errored and StarveJIT matched it exactly)
  - JIT_OR_DIRECT_BRIDGE_BUG    (Vanilla == JIT=OFF, only JIT=ON diverges)
  - VM_LUA51_SEMANTIC_BUG       (JIT=OFF and JIT=ON diverge from Vanilla identically)
  - BOTH_VM_AND_JIT_DIVERGENCE  (JIT=OFF and JIT=ON diverge at different points)
  - MATCH_WITH_REENTRY_ALERT    (Matched, but Direct-Bridge/JIT re-entrancy flagged)
"""
from __future__ import annotations

import argparse
import json
import os
import select
import shlex
import shutil
import socket
import subprocess
import sys
import tempfile
import time
from pathlib import Path
from typing import Any

TOOLS_DIR = Path(__file__).resolve().parent
REPO_ROOT = TOOLS_DIR.parent
if str(TOOLS_DIR) not in sys.path:
    sys.path.insert(0, str(TOOLS_DIR))

import oracle_diff  # noqa: E402


DEFAULT_LINUX_DST_CANDIDATES = (
    Path("/mnt/data/SteamLibrary/steamapps/common/Don't Starve Together Dedicated Server/bin64"),
    Path.home() / ".local/share/Steam/steamapps/common/Don't Starve Together Dedicated Server/bin64",
    Path.home() / ".steam/steam/steamapps/common/Don't Starve Together Dedicated Server/bin64",
)


def find_linux_dst_dir(explicit: Path | None) -> Path:
    if explicit:
        p = explicit / "bin64" if (explicit / "bin64/dontstarve_dedicated_server_nullrenderer_x64").is_file() else explicit
        if (p / "dontstarve_dedicated_server_nullrenderer_x64").is_file():
            return p
        raise SystemExit(f"ERROR: DST Linux dedicated server binary not found under {explicit}")
    for cand in DEFAULT_LINUX_DST_CANDIDATES:
        if (cand / "dontstarve_dedicated_server_nullrenderer_x64").is_file():
            return cand
    raise SystemExit("ERROR: Could not locate Linux DST Dedicated Server; pass --dst-dir <bin64_dir>")


def free_udp_port() -> int:
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.bind(("127.0.0.1", 0))
    port = s.getsockname()[1]
    s.close()
    return port


def lua_quote(s: str) -> str:
    return '"' + s.replace("\\", "\\\\").replace('"', '\\"').replace("\n", "\\n") + '"'


def prepare_isolated_cluster(storage_root: Path, mod_spec: str | None) -> Path:
    cl = storage_root / "DoNotStarveTogether" / "OracleCluster"
    master = cl / "Master"
    master.mkdir(parents=True, exist_ok=True)

    # Reuse existing DSTDebugger save when available to cut boot time from ~8s to ~2s
    src_save = Path.home() / ".klei/DoNotStarveTogether/DSTDebugger/Master/save"
    if src_save.is_dir():
        shutil.copytree(src_save, master / "save")

    (cl / "cluster.ini").write_text(
        "[GAMEPLAY]\n"
        "game_mode = survival\n"
        "max_players = 4\n"
        "pause_when_empty = true\n"
        "[NETWORK]\n"
        "cluster_name = StarveJITOracle\n"
        "cluster_intention = cooperative\n"
        "[SHARD]\n"
        "shard_enabled = false\n"
        f"master_port = {free_udp_port()}\n",
        encoding="utf-8",
    )
    (master / "server.ini").write_text(
        "[NETWORK]\n"
        f"server_port = {free_udp_port()}\n"
        "[SHARD]\n"
        "is_master = true\n"
        "name = Master\n"
        "id = 1\n"
        "[STEAM]\n"
        f"master_server_port = {free_udp_port()}\n"
        f"authentication_port = {free_udp_port()}\n"
        "[ACCOUNT]\n"
        "encode_user_path = true\n",
        encoding="utf-8",
    )

    if mod_spec:
        mod_id = mod_spec
        if mod_id.isdigit():
            mod_id = f"workshop-{mod_id}"
        (master / "modoverrides.lua").write_text(
            f"return {{\n  [{lua_quote(mod_id)}] = {{ enabled = true }},\n}}\n",
            encoding="utf-8",
        )

    return cl


def build_oracle_env(
    args: argparse.Namespace,
    log_path: Path,
    chunks_dir: Path | None,
) -> dict[str, str]:
    env: dict[str, str] = {
        "STARVEJIT_REPORTS": "0",
        "STARVEJIT_ORACLE_LOG": str(log_path),
        "STARVEJIT_ORACLE_EVENTS": args.events,
    }
    if chunks_dir is not None:
        env["STARVEJIT_ORACLE_DUMP_CHUNKS"] = str(chunks_dir)
    if args.filter:
        env["STARVEJIT_ORACLE_FILTER"] = args.filter
    if args.snap_on_err:
        env["STARVEJIT_ORACLE_SNAP_ON_ERR"] = "1"
    if args.no_bt:
        env["STARVEJIT_ORACLE_NO_BT"] = "1"
    if args.ring:
        env["STARVEJIT_ORACLE_RING"] = str(args.ring)
    if args.tick_every:
        env["STARVEJIT_ORACLE_TICK_EVERY"] = str(args.tick_every)
    if args.hook:
        env["STARVEJIT_ORACLE_HOOK"] = "1"
        if args.hook_mask:
            env["STARVEJIT_ORACLE_HOOK_MASK"] = args.hook_mask
        if args.hook_filter:
            env["STARVEJIT_ORACLE_HOOK_FILTER"] = args.hook_filter
    if args.overlay_exits:
        env["STARVEJIT_ORACLE_OVERLAY_EXITS"] = "1"
    return env


def run_linux_case(
    label: str,
    preload_so: Path,
    jit_mode: str | None,
    dst_bin_dir: Path,
    out_dir: Path,
    probe_lua: Path,
    args: argparse.Namespace,
) -> dict[str, Any]:
    storage = out_dir / f"storage_{label}"
    if storage.exists():
        shutil.rmtree(storage)
    prepare_isolated_cluster(storage, args.mod)

    log_path = out_dir / f"{label}.jsonl"
    chunks_dir = (out_dir / f"chunks_{label}") if args.dump_chunks else None
    stdout_log = out_dir / f"{label}.stdout.log"

    env = os.environ.copy()
    env["LD_PRELOAD"] = str(preload_so)
    env.update(build_oracle_env(args, log_path, chunks_dir))
    if jit_mode is not None:
        env["STARVEJIT_DST_JIT"] = jit_mode
        if jit_mode == "0":
            env["STARVEJIT_MJIT"] = "0"

    cmd = [
        str(dst_bin_dir / "dontstarve_dedicated_server_nullrenderer_x64"),
        "-persistent_storage_root", str(storage),
        "-conf_dir", "DoNotStarveTogether",
        "-cluster", "OracleCluster",
        "-shard", "Master",
        "-offline",
        "-skip_update_server_mods",
        "-console",
    ]

    t0 = time.time()
    p = subprocess.Popen(
        cmd,
        cwd=dst_bin_dir,
        env=env,
        stdin=subprocess.PIPE,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
    )
    booted = False
    done_marker = False
    timed_out = False
    captured_chunks: list[bytes] = []
    pending = b""

    assert p.stdout is not None and p.stdin is not None
    fd = p.stdout.fileno()
    try:
        while True:
            rem = args.timeout - (time.time() - t0)
            if rem <= 0:
                timed_out = True
                p.terminate()
                break
            rlist, _, _ = select.select([fd], [], [], min(0.5, rem))
            if rlist:
                chunk = os.read(fd, 4096)
                if not chunk:
                    break
                captured_chunks.append(chunk)
                pending += chunk
                while b"\n" in pending:
                    raw, pending = pending.split(b"\n", 1)
                    s = raw.decode("utf-8", errors="replace").rstrip()
                    if args.verbose and (
                        "[StarveJIT" in s or "ORACLE_RUN_" in s or "LUA ERROR" in s
                    ):
                        print(f"  [{label}] {s}", flush=True)
                    if not booted and ("Sim paused" in s or "[Shard] Shard server started" in s):
                        booted = True
                        time.sleep(0.2)
                        try:
                            p.stdin.write(f"dofile({lua_quote(str(probe_lua))})\n".encode("utf-8"))
                            p.stdin.flush()
                        except BrokenPipeError:
                            break
                    if "ORACLE_RUN_COMPLETE" in s:
                        done_marker = True
            elif p.poll() is not None:
                break
        rc = p.wait(timeout=15)
    except subprocess.TimeoutExpired:
        p.kill()
        rc = p.wait()
        timed_out = True

    stdout_log.write_bytes(b"".join(captured_chunks))
    elapsed = time.time() - t0
    return {
        "label": label,
        "rc": rc,
        "booted": booted,
        "done": done_marker,
        "timed_out": timed_out,
        "elapsed_sec": round(elapsed, 2),
        "trace": log_path,
        "chunks": chunks_dir,
        "stdout_log": stdout_log,
    }


def classify_results(
    vanilla_path: Path,
    d_v_joff: dict[str, Any] | None,
    d_v_jon: dict[str, Any],
    d_joff_jon: dict[str, Any] | None,
) -> tuple[str, str]:
    reentries = list(d_v_jon.get("reentries_b", []))
    if d_v_joff:
        reentries.extend(d_v_joff.get("reentries_b", []))

    vanilla_has_err = False
    with vanilla_path.open("r", encoding="utf-8", errors="replace") as fp:
        for line in fp:
            if '"ev":"ERROR"' in line or ('"ev":"PCALL_OUT"' in line and '"rc":0' not in line):
                vanilla_has_err = True
                break

    if d_v_joff is None:
        # 2-way mode (Vanilla vs StarveJIT JIT=ON)
        if d_v_jon["match"]:
            note = f" ({len(reentries)} JIT re-entry overlay event(s) logged)" if reentries else ""
            if vanilla_has_err:
                return ("VANILLA_OR_MOD_ERROR",
                        "Vanilla DST raised a Lua error and StarveJIT matched Vanilla identically" + note)
            return ("MATCH", "Vanilla DST and StarveJIT (JIT=ON) matched identically" + note)
        return ("DIVERGENCE_2WAY",
                "Vanilla DST != StarveJIT (JIT=ON); re-run with --mode 3way to bisect JIT vs VM")

    # 3-way mode (Vanilla vs JIT=OFF vs JIT=ON)
    if d_v_joff["match"] and d_v_jon["match"]:
        note = f" ({len(reentries)} JIT re-entry overlay event(s) logged)" if reentries else ""
        if vanilla_has_err:
            return ("VANILLA_OR_MOD_ERROR",
                    "Vanilla DST raised a Lua error and both StarveJIT JIT=OFF & JIT=ON matched Vanilla identically" + note)
        return ("MATCH", "Vanilla DST == StarveJIT (JIT=OFF) == StarveJIT (JIT=ON)" + note)

    if d_v_joff["match"] and not d_v_jon["match"]:
        reason = "Vanilla == StarveJIT (JIT=OFF), ONLY StarveJIT (JIT=ON) diverges -> JIT / Direct-Bridge bug!"
        if reentries:
            reason += f" ({len(reentries)} SJ_REENTRY alert(s) detected)"
        return ("JIT_OR_DIRECT_BRIDGE_BUG", reason)

    if not d_v_joff["match"] and not d_v_jon["match"]:
        if d_joff_jon and d_joff_jon["match"]:
            return ("VM_LUA51_SEMANTIC_BUG",
                    "StarveJIT (JIT=OFF) == StarveJIT (JIT=ON) != Vanilla -> Lua 5.1 VM / parser / C-API semantic bug!")
        return ("BOTH_VM_AND_JIT_DIVERGENCE",
                "StarveJIT (JIT=OFF) diverges from Vanilla AND JIT=ON diverges further from JIT=OFF!")

    # Rare: JIT=OFF diverged while JIT=ON matched Vanilla
    return ("INTERPRETER_ONLY_DIVERGENCE",
            "StarveJIT (JIT=OFF) diverged from Vanilla while JIT=ON matched Vanilla")


def generate_win64_plan(args: argparse.Namespace, out_dir: Path) -> dict[str, Any]:
    """Generate (or execute via --winvm-exec) the Win64 2-way/3-way differential plan."""
    oracle_dll = REPO_ROOT / "build/win64/dbghelp_oracle.dll"
    trace_dll = REPO_ROOT / "build/win64/dbghelp_trace.dll"
    exe_name = (
        "dontstarve_steam_x64.exe"
        if args.win64_target == "client"
        else "dontstarve_dedicated_server_nullrenderer_x64.exe"
    )
    runs = [("vanilla", oracle_dll, None)]
    if args.mode == "3way":
        runs.append(("sj_joff", trace_dll, "0"))
    runs.append(("sj_jon", trace_dll, "1"))

    steps = []
    for label, dll, jit in runs:
        env_map = build_oracle_env(
            args,
            Path(f"{args.win64_out_dir}\\{label}.jsonl"),
            Path(f"{args.win64_out_dir}\\chunks_{label}") if args.dump_chunks else None,
        )
        if jit is not None:
            env_map["STARVEJIT_DST_JIT"] = jit
        steps.append({
            "label": label,
            "dll_source": str(dll),
            "dll_dest": f"{args.win64_dst_dir}\\bin64\\dbghelp.dll",
            "exe": f"{args.win64_dst_dir}\\bin64\\{exe_name}",
            "env": env_map,
        })

    plan = {
        "platform": "win64",
        "target": args.win64_target,
        "mode": args.mode,
        "dlls_built": {
            "oracle": oracle_dll.is_file(),
            "trace": trace_dll.is_file(),
        },
        "steps": steps,
        "post_diff_cmd": [
            "python3", "tools/oracle_diff.py",
            str(out_dir / "vanilla.jsonl"),
            str(out_dir / "sj_jon.jsonl"),
        ],
    }
    plan_path = out_dir / "win64_plan.json"
    plan_path.write_text(json.dumps(plan, indent=2), encoding="utf-8")
    return plan


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(
        description="One-command 2-way / 3-way real-DST differential oracle runner & bisector"
    )
    ap.add_argument("--mode", choices=("3way", "2way"), default="3way",
                    help="3way = Vanilla vs JIT=OFF vs JIT=ON (default); 2way = Vanilla vs JIT=ON")
    ap.add_argument("--platform", choices=("linux", "win64"), default="linux")
    ap.add_argument("--lua", default=None, help="Lua file path or inline Lua snippet to execute after boot")
    ap.add_argument("--mod", default=None, help="DST mod ID (e.g. workshop-123456 or numeric ID) to enable")
    ap.add_argument("--post-lua", default="", help="Extra Lua snippet run after --lua / mod boot before shutdown")
    ap.add_argument("--events", default="load,pcall,err", help="STARVEJIT_ORACLE_EVENTS CSV")
    ap.add_argument("--filter", default=None, help="STARVEJIT_ORACLE_FILTER substring")
    ap.add_argument("--dump-chunks", action="store_true", help="Enable STARVEJIT_ORACLE_DUMP_CHUNKS")
    ap.add_argument("--snap-on-err", action="store_true", help="Enable STARVEJIT_ORACLE_SNAP_ON_ERR=1")
    ap.add_argument("--no-bt", action="store_true", help="Disable automatic Lua callstack capture on error")
    ap.add_argument("--ring", type=int, default=0, help="Enable flight-recorder ring buffer (last N events)")
    ap.add_argument("--tick-every", type=int, default=0, help="TICK checkpoint interval (top-level pcalls)")
    ap.add_argument("--hook", action="store_true", help="Opt-in STARVEJIT_ORACLE_HOOK=1 (detectable by debug.gethook)")
    ap.add_argument("--hook-mask", default="cr", help="STARVEJIT_ORACLE_HOOK_MASK (c/r/l)")
    ap.add_argument("--hook-filter", default=None, help="STARVEJIT_ORACLE_HOOK_FILTER source substring")
    ap.add_argument("--overlay-exits", action="store_true", help="Record JIT TEXIT events in StarveJIT overlay")
    ap.add_argument("--ignore-events", default="", help="Comma-separated event types ignored by oracle_diff")
    ap.add_argument("--strict-bt", action="store_true", help="Require callstack frame equality in oracle_diff")
    ap.add_argument("--dst-dir", type=Path, default=None, help="Linux DST Dedicated Server bin64 directory")
    ap.add_argument("--out-dir", type=Path, default=None, help="Output directory for traces/chunks/summary")
    ap.add_argument("--timeout", type=int, default=90, help="Per-run server timeout in seconds")
    ap.add_argument("--verbose", action="store_true", help="Echo DST/StarveJIT status lines")
    ap.add_argument("--json", action="store_true", dest="as_json", help="Print JSON summary to stdout")
    # Win64 orchestration options (used with --platform win64)
    ap.add_argument("--win64-target", choices=("server", "client"), default="server")
    ap.add_argument("--win64-dst-dir", default=r"C:\DST", help="DST directory inside Windows host / winvm")
    ap.add_argument("--win64-out-dir", default=r"C:\Temp\sj_oracle", help="Trace output dir inside Windows host")
    args = ap.parse_args(argv)

    tmp_ctx = None
    if args.out_dir:
        out_dir = args.out_dir.resolve()
        out_dir.mkdir(parents=True, exist_ok=True)
    else:
        tmp_ctx = tempfile.TemporaryDirectory(prefix="sj_oracle_run_")
        out_dir = Path(tmp_ctx.name)

    try:
        if args.platform == "win64":
            plan = generate_win64_plan(args, out_dir)
            if args.as_json:
                print(json.dumps(plan, indent=2))
            else:
                print(f"[WIN64 PLAN] Wrote {out_dir / 'win64_plan.json'}")
                print(f"  Oracle DLL built: {plan['dlls_built']['oracle']} (build/win64/dbghelp_oracle.dll)")
                print(f"  Trace  DLL built: {plan['dlls_built']['trace']} (build/win64/dbghelp_trace.dll)")
                for st in plan["steps"]:
                    env_str = " ".join(f"{k}={shlex.quote(v)}" for k, v in st["env"].items())
                    print(f"  [{st['label']}] copy {st['dll_source']} -> {st['dll_dest']}; {env_str} {st['exe']}")
            return 0 if all(plan["dlls_built"].values()) else 2

        oracle_so = REPO_ROOT / "build/libdst_oracle.so"
        trace_so = REPO_ROOT / "build/libstarvejit_dst_trace.so"
        if not oracle_so.is_file() or not trace_so.is_file():
            raise SystemExit(
                f"ERROR: Missing build artifacts ({oracle_so}, {trace_so}). "
                "Run `make dst-oracle && make dst-trace` first."
            )

        dst_bin_dir = find_linux_dst_dir(args.dst_dir)

        # Build the probe Lua file executed cleanly once server reaches Sim paused
        # Wrap user payload in pcall so an error still flushes and shuts down cleanly.
        probe_body: list[str] = []
        if args.lua:
            cand = Path(args.lua)
            if cand.is_file():
                probe_body.append(f"dofile({lua_quote(str(cand.resolve()))})")
            else:
                probe_body.append(args.lua)
        if args.post_lua:
            probe_body.append(args.post_lua)
        wrapped = (
            "local _sj_ok, _sj_err = pcall(function()\n"
            + "\n".join(probe_body)
            + "\nend)\n"
            'if not _sj_ok then print("ORACLE_RUN_LUA_ERR: " .. tostring(_sj_err)) end\n'
            'print("ORACLE_RUN_COMPLETE")\n'
            "c_shutdown(false)\n"
        )
        probe_lua = out_dir / "oracle_probe.lua"
        probe_lua.write_text(wrapped, encoding="utf-8")

        runs_spec: list[tuple[str, Path, str | None]] = [("vanilla", oracle_so, None)]
        if args.mode == "3way":
            runs_spec.append(("sj_joff", trace_so, "0"))
        runs_spec.append(("sj_jon", trace_so, "1"))

        run_results: dict[str, dict[str, Any]] = {}
        for label, so_path, jit_mode in runs_spec:
            run_results[label] = run_linux_case(
                label, so_path, jit_mode, dst_bin_dir, out_dir, probe_lua, args
            )
            rr = run_results[label]
            if not rr["booted"] or not rr["trace"].is_file():
                raise SystemExit(
                    f"ERROR: Run {label!r} failed to boot or emit trace "
                    f"(rc={rr['rc']}, booted={rr['booted']}, timed_out={rr['timed_out']}). "
                    f"See {rr['stdout_log']}"
                )

        ign = {x.strip().upper() for x in args.ignore_events.split(",") if x.strip()}
        d_v_jon = oracle_diff.compare_traces(
            run_results["vanilla"]["trace"],
            run_results["sj_jon"]["trace"],
            label_a="Vanilla",
            label_b="StarveJIT(JIT=ON)",
            chunks_a=run_results["vanilla"]["chunks"],
            chunks_b=run_results["sj_jon"]["chunks"],
            strict_bt=args.strict_bt,
            ignore_events=ign,
        )
        d_v_joff = None
        d_joff_jon = None
        if args.mode == "3way":
            d_v_joff = oracle_diff.compare_traces(
                run_results["vanilla"]["trace"],
                run_results["sj_joff"]["trace"],
                label_a="Vanilla",
                label_b="StarveJIT(JIT=OFF)",
                chunks_a=run_results["vanilla"]["chunks"],
                chunks_b=run_results["sj_joff"]["chunks"],
                strict_bt=args.strict_bt,
                ignore_events=ign,
            )
            d_joff_jon = oracle_diff.compare_traces(
                run_results["sj_joff"]["trace"],
                run_results["sj_jon"]["trace"],
                label_a="StarveJIT(JIT=OFF)",
                label_b="StarveJIT(JIT=ON)",
                chunks_a=run_results["sj_joff"]["chunks"],
                chunks_b=run_results["sj_jon"]["chunks"],
                strict_bt=args.strict_bt,
                ignore_events=ign,
            )

        verdict, explanation = classify_results(
            run_results["vanilla"]["trace"], d_v_joff, d_v_jon, d_joff_jon
        )

        summary = {
            "mode": args.mode,
            "platform": args.platform,
            "verdict": verdict,
            "explanation": explanation,
            "out_dir": str(out_dir),
            "runs": {
                k: {
                    "rc": v["rc"],
                    "booted": v["booted"],
                    "done": v["done"],
                    "elapsed_sec": v["elapsed_sec"],
                    "trace": str(v["trace"]),
                    "chunks": str(v["chunks"]) if v["chunks"] else None,
                }
                for k, v in run_results.items()
            },
            "diff_vanilla_vs_joff": d_v_joff,
            "diff_vanilla_vs_jon": d_v_jon,
            "diff_joff_vs_jon": d_joff_jon,
        }
        (out_dir / "summary.json").write_text(
            json.dumps(summary, indent=2, ensure_ascii=False), encoding="utf-8"
        )

        if args.as_json:
            print(json.dumps(summary, indent=2, ensure_ascii=False))
        else:
            print(f"=== StarveJIT Differential Oracle Verdict: {verdict} ===")
            print(f"  {explanation}")
            for k, v in run_results.items():
                print(f"  [{k:<7}] rc={v['rc']} elapsed={v['elapsed_sec']}s trace={v['trace']}")
            if d_v_joff is not None and not d_v_joff["match"]:
                print("\n--- Vanilla vs StarveJIT (JIT=OFF) ---")
                print(oracle_diff.render_report(d_v_joff))
            if not d_v_jon["match"]:
                print("\n--- Vanilla vs StarveJIT (JIT=ON) ---")
                print(oracle_diff.render_report(d_v_jon))
            elif d_v_jon["match"] and (d_v_joff is None or d_v_joff["match"]):
                print("\n" + oracle_diff.render_report(d_v_jon))

        return 0 if verdict in ("MATCH", "VANILLA_OR_MOD_ERROR") else 1
    finally:
        if tmp_ctx is not None:
            tmp_ctx.cleanup()


if __name__ == "__main__":
    sys.exit(main())
