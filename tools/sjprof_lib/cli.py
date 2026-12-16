"""CLI argument parsing, standalone script runner, and live DST capture driver."""
from __future__ import annotations

import argparse
from concurrent.futures import ThreadPoolExecutor
import math
import shutil
import subprocess
import sys
import tempfile
import time
from pathlib import Path

from .exporters import (
    export_flamegraph,
    export_html,
    export_perfetto,
    export_speedscope,
    export_tracy,
)
from .models import ALLOC_TYPE_NAMES, ProfileData, ROOT_DIR
from .parser import parse_sjprof
from .report import format_report

# ---- Standalone Script Profiler (`run`) -----------------------------------

def _lua_quote(s: str) -> str:
    """Return a Lua 5.1-safe double-quoted string literal."""
    out = ['"']
    for ch in s:
        o = ord(ch)
        if ch == "\\":
            out.append("\\\\")
        elif ch == '"':
            out.append('\\"')
        elif ch == "\n":
            out.append("\\n")
        elif ch == "\r":
            out.append("\\r")
        elif ch == "\t":
            out.append("\\t")
        elif o < 32 or o == 127:
            out.append(f"\\{o:03d}")
        else:
            out.append(ch)
    out.append('"')
    return "".join(out)


def cmd_run(args: argparse.Namespace) -> int:
    sj_bin = Path(args.starvejit) if args.starvejit else (ROOT_DIR / "bin" / "starvejit")
    if not sj_bin.is_file():
        print(f"error: StarveJIT binary not found at {sj_bin}", file=sys.stderr)
        return 1
    out_dir = Path(args.out) if args.out else Path(tempfile.gettempdir()) / f"sjprof_run_{int(time.time())}"
    out_dir.mkdir(parents=True, exist_ok=True)
    sjprof_path = out_dir / "capture.sjprof"

    script = Path(args.script).resolve()
    if not script.is_file():
        print(f"error: script not found: {script}", file=sys.stderr)
        return 1

    wrapper = out_dir / "_sjprof_wrap.lua"
    alloc_opt = f", alloc_bytes = {args.alloc_bytes}" if args.alloc_bytes is not None else ""
    wrapper.write_text(
        f"local p = starvejit.profiler\n"
        f"if type(arg) == 'table' then arg[0] = {_lua_quote(str(script))} end\n"
        f"p.start({{ sample_us = {args.sample_us}, mode = {_lua_quote(args.mode)}, label = {_lua_quote(script.name)}{alloc_opt} }})\n"
        f"local fn, err = loadfile({_lua_quote(str(script))})\n"
        f"if not fn then p.stop(); error(err, 0) end\n"
        f"local ok, rerr = xpcall(function() return fn(unpack(arg)) end, debug.traceback)\n"
        f"local _, derr = p.stop({_lua_quote(str(sjprof_path))})\n"
        f"if derr then io.stderr:write('profiler dump error: ' .. tostring(derr) .. '\\n') end\n"
        f"if not ok then error(rerr, 0) end\n",
        encoding="utf-8",
    )

    cmd = [str(sj_bin)]
    if args.joff:
        cmd.append("-joff")
    cmd.append(str(wrapper))
    cmd.extend(args.script_args)
    rc = subprocess.run(cmd).returncode
    try:
        wrapper.unlink()
    except OSError:
        pass
    if not sjprof_path.is_file():
        print(f"error: capture file not written: {sjprof_path}", file=sys.stderr)
        return rc or 1

    prof = parse_sjprof(sjprof_path)
    print(format_report(prof, top_n=args.top, sort_by=args.sort))
    if args.perfetto:
        pf = (out_dir / "trace.json") if args.perfetto == "__DEFAULT__" else Path(args.perfetto)
        export_perfetto([prof], pf)
        print(f"Perfetto trace: {pf}")
    if args.speedscope:
        sf = (out_dir / "flame.speedscope.json") if args.speedscope == "__DEFAULT__" else Path(args.speedscope)
        export_speedscope(prof, sf)
        print(f"Speedscope:     {sf}")
    if args.flamegraph:
        fgf = (out_dir / f"flamegraph_{args.flamegraph_kind}.svg") if args.flamegraph == "__DEFAULT__" else Path(args.flamegraph)
        export_flamegraph([prof], fgf, kind=args.flamegraph_kind)
        print(f"SVG Flamegraph: {fgf}")
    if args.tracy:
        tf = (out_dir / "trace.tracy") if args.tracy == "__DEFAULT__" else Path(args.tracy)
        export_tracy([prof], tf, tracy_import=args.tracy_import)
        print(f"Tracy capture:  {tf}")
    if args.html:
        hf = (out_dir / "report.html") if args.html == "__DEFAULT__" else Path(args.html)
        export_html([prof], hf)
        print(f"HTML report:    {hf}")
    return rc


# ---- Live DST Dual-Side Capture (`capture`) -------------------------------

def _find_dstd(explicit: str | None) -> Path:
    if explicit:
        p = Path(explicit)
        if p.is_file():
            return p
        raise FileNotFoundError(f"dstd not found at {explicit}")
    for cand in [
        ROOT_DIR.parent / "dst-debugger" / "dstd",
        Path.cwd() / "dstd",
        Path.cwd() / "dst-debugger" / "dstd",
    ]:
        if cand.is_file():
            return cand
    found = shutil.which("dstd")
    if found:
        return Path(found)
    raise FileNotFoundError("cannot locate dst-debugger/dstd (pass --dstd /path/to/dstd)")


def _to_win_path(linux_path: Path) -> str:
    return "Z:" + str(linux_path.resolve()).replace("/", "\\")


def _dstd_eval(dstd: Path, role: str, lua_code: str, timeout: float = 30.0) -> str:
    res = subprocess.run(
        [str(dstd), "eval", role, "-t", str(max(1, int(math.ceil(timeout)))), "--", lua_code],
        cwd=str(dstd.parent),
        capture_output=True,
        text=True,
        timeout=timeout + 5.0,
    )
    if res.returncode != 0:
        raise RuntimeError(f"dstd eval {role} failed (rc={res.returncode}): {res.stderr.strip()} {res.stdout.strip()}")
    return res.stdout.strip()


def cmd_capture(args: argparse.Namespace) -> int:
    dstd = _find_dstd(args.dstd)
    target = args.target or args.side or "both"
    sides = ["server", "client"] if target == "both" else [target]
    out_dir = Path(args.out) if args.out else Path(tempfile.gettempdir()) / f"sjprof_dst_{int(time.time())}"
    out_dir.mkdir(parents=True, exist_ok=True)

    # Verify starvejit.profiler exists and pre-detect OS on requested side(s)
    side_os: dict[str, str] = {}
    for role in sides:
        chk = _dstd_eval(
            dstd, role,
            "return starvejit ~= nil and starvejit.profiler ~= nil and starvejit.os or 'MISSING'",
        )
        os_val = chk.strip().strip('"')
        if os_val in ("", "MISSING", "false", "nil"):
            print(
                f"error: starvejit.profiler is not available on live {role} (got {chk!r}). "
                f"Rebuild & restart {role} with the updated StarveJIT binary.",
                file=sys.stderr,
            )
            return 1
        side_os[role] = os_val

    def make_start_lua(role: str) -> str:
        fz_part = f", frame_zone = {_lua_quote(args.frame_zone)}" if args.frame_zone else ""
        ab_part = f", alloc_bytes = {args.alloc_bytes}" if args.alloc_bytes is not None else ""
        return (
            f"return starvejit.profiler.start({{ "
            f"sample_us = {args.sample_us}, mode = {_lua_quote(args.mode)}, "
            f"max_events = {args.max_events}, min_zone_ns = {args.min_zone_ns}, "
            f"ring = {'true' if args.ring else 'false'}, label = {_lua_quote(role)}{fz_part}{ab_part} }})"
        )

    started: list[str] = []
    profs: list[ProfileData] = []
    try:
        print(
            f"[sjprof] Starting capture on {', '.join(sides)} "
            f"(duration={args.duration}s, sample={args.sample_us}us, mode={args.mode})...",
            flush=True,
        )
        if len(sides) > 1:
            with ThreadPoolExecutor(max_workers=len(sides)) as ex:
                futs = {role: ex.submit(_dstd_eval, dstd, role, make_start_lua(role)) for role in sides}
                for role, fut in futs.items():
                    fut.result()
                    started.append(role)
        else:
            _dstd_eval(dstd, sides[0], make_start_lua(sides[0]))
            started.append(sides[0])

        if args.duration > 0:
            time.sleep(args.duration)
        else:
            input("[sjprof] Press Enter to stop capture... ")

        def stop_side(role: str) -> Path:
            out_file = out_dir / f"{role}.sjprof"
            dump_path = _to_win_path(out_file) if side_os[role] == "Windows" else str(out_file.resolve())
            lua_stop = (
                f"local res, err = starvejit.profiler.stop({_lua_quote(dump_path)})\n"
                f"if not res then error(tostring(err), 0) end\n"
                f"return {{ dur_ms = res.duration_ms, events = res.events, samples = res.samples, frames = res.frame_count }}"
            )
            print(f"[sjprof] Stopping & dumping {role} -> {out_file} ...", flush=True)
            _dstd_eval(dstd, role, lua_stop, timeout=60.0)
            return out_file

        stopped_files: dict[str, Path] = {}
        if len(sides) > 1:
            with ThreadPoolExecutor(max_workers=len(sides)) as ex:
                futs = {role: ex.submit(stop_side, role) for role in sides}
                for role, fut in futs.items():
                    stopped_files[role] = fut.result()
                    if role in started:
                        started.remove(role)
        else:
            stopped_files[sides[0]] = stop_side(sides[0])
            started.clear()

        for role in sides:
            out_file = stopped_files[role]
            if not out_file.is_file():
                print(f"error: expected capture file missing: {out_file}", file=sys.stderr)
                return 1
            profs.append(parse_sjprof(out_file))
    finally:
        # Ensure no side is left profiling if interrupted or an error occurred
        for role in list(started):
            try:
                _dstd_eval(dstd, role, "if starvejit and starvejit.profiler then starvejit.profiler.stop() end", timeout=10.0)
            except Exception:
                pass

    for p in profs:
        print(format_report(p, top_n=args.top, sort_by=args.sort, top_spikes=args.spikes))

    if not args.no_perfetto:
        pf = out_dir / ("merged.trace.json" if len(profs) > 1 else f"{profs[0].label or 'capture'}.trace.json")
        info = export_perfetto(profs, pf)
        print(f"[sjprof] Perfetto trace ({info['total_events']:,} events): {pf}")
    if not args.no_speedscope:
        for p in profs:
            sf = out_dir / f"{p.label or 'capture'}.speedscope.json"
            export_speedscope(p, sf)
            print(f"[sjprof] Speedscope flamegraph: {sf}")
    if not args.no_html:
        hf = out_dir / "report.html"
        export_html(profs, hf)
        print(f"[sjprof] Interactive HTML report: {hf}")
    if args.flamegraph:
        for p in profs:
            fgf = out_dir / f"{p.label or 'capture'}_{args.flamegraph_kind}_flamegraph.svg"
            export_flamegraph([p], fgf, kind=args.flamegraph_kind)
            print(f"[sjprof] Interactive SVG flamegraph: {fgf}")
    if args.tracy:
        tf = out_dir / ("merged.tracy" if len(profs) > 1 else f"{profs[0].label or 'capture'}.tracy")
        tinfo = export_tracy(profs, tf, tracy_import=args.tracy_import)
        print(f"[sjprof] Native Tracy capture ({tinfo['tracy_bytes']:,} bytes): {tf}")
    return 0


# ---- CLI Entry Point ------------------------------------------------------

def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(prog="starvejit-prof", description="StarveJIT Advanced Profiler CLI")
    sub = ap.add_subparsers(dest="cmd", required=True)

    p_rep = sub.add_parser("report", help="Print detailed CLI diagnostic report from .sjprof file(s)")
    p_rep.add_argument("files", nargs="+", help=".sjprof file(s)")
    p_rep.add_argument("--top", type=int, default=20, help="Top N rows per section")
    p_rep.add_argument("--sort", choices=["self", "total", "cpu", "max", "calls"], default="self")
    p_rep.add_argument("--spikes", type=int, default=8, help="Top N spike frames")

    p_pf = sub.add_parser("perfetto", help="Export Perfetto / Chrome Trace JSON (merges multiple captures!)")
    p_pf.add_argument("files", nargs="+", help=".sjprof file(s) (e.g. server.sjprof client.sjprof)")
    p_pf.add_argument("-o", "--out", required=True, help="Output .json path")
    p_pf.add_argument("--max-events", type=int, default=500000)

    p_tr = sub.add_parser("tracy", help="Export native Tracy v0.15.0 (.tracy) capture via tracy-import-chrome")
    p_tr.add_argument("files", nargs="+", help=".sjprof file(s) (e.g. server.sjprof client.sjprof)")
    p_tr.add_argument("-o", "--out", required=True, help="Output .tracy path")
    p_tr.add_argument("--tracy-import", help="Explicit path to tracy-import-chrome binary")
    p_tr.add_argument("--max-events", type=int, default=500000)

    p_fg = sub.add_parser("flamegraph", help="Export offline interactive SVG flamegraph (lua, zones, or alloc)")
    p_fg.add_argument("files", nargs="+", help=".sjprof file(s) (multiple files are merged)")
    p_fg.add_argument("-o", "--out", required=True, help="Output .svg path")
    p_fg.add_argument("--kind", choices=["lua", "zones", "alloc"], default="lua", help="Flamegraph source (default: lua)")
    p_fg.add_argument("--title", help="Custom SVG title")
    p_fg.add_argument("--width", type=int, default=1400, help="SVG width in pixels (default: 1400)")
    p_fg.add_argument("--min-pct", type=float, default=0.1, help="Minimum frame width percent (default: 0.1)")
    p_fg.add_argument("--start-ms", type=float, default=None, help="Include only events/samples >= start_ms")
    p_fg.add_argument("--end-ms", type=float, default=None, help="Include only events/samples <= end_ms")
    p_fg.add_argument("--vm-states", help="Comma-separated VM state filter for lua (e.g. N,I,C)")
    p_fg.add_argument("--exclude-vm", help="Comma-separated VM states to exclude for lua (e.g. G,J)")
    p_fg.add_argument("--alloc-type", choices=ALLOC_TYPE_NAMES, help="Filter alloc flamegraph by object type")
    p_fg.add_argument("--icicle", action="store_true", help="Top-down icicle layout instead of bottom-up flamegraph")

    p_ss = sub.add_parser("speedscope", help="Export Speedscope flamegraph JSON")
    p_ss.add_argument("file", help=".sjprof file")
    p_ss.add_argument("-o", "--out", required=True, help="Output .speedscope.json path")
    p_ss.add_argument("--alloc", action="store_true", help="Include sampled Lua allocation profile")

    p_html = sub.add_parser("html", help="Generate self-contained interactive HTML5 profiler UI")
    p_html.add_argument("files", nargs="+", help=".sjprof file(s)")
    p_html.add_argument("-o", "--out", required=True, help="Output .html path")
    p_html.add_argument("--max-events", type=int, default=45000)

    p_run = sub.add_parser("run", help="Profile a standalone Lua script with StarveJIT")
    p_run.add_argument("script", help="Lua script path")
    p_run.add_argument("--starvejit", help="Path to starvejit binary")
    p_run.add_argument("--out", "--out-dir", dest="out", help="Output directory")
    p_run.add_argument("--sample-us", type=int, default=1000)
    p_run.add_argument("--alloc-bytes", type=int, default=None, help="Lua allocation sampling interval in bytes (default: 65536, 0=off)")
    p_run.add_argument("--mode", choices=["z", "f", "l"], default="z")
    p_run.add_argument("--joff", action="store_true", help="Run with JIT disabled")
    p_run.add_argument("--top", type=int, default=20)
    p_run.add_argument("--sort", choices=["self", "total", "cpu", "max", "calls"], default="self")
    p_run.add_argument("--perfetto", nargs="?", const="__DEFAULT__", metavar="PATH", help="Export Perfetto JSON (optional output path)")
    p_run.add_argument("--tracy", nargs="?", const="__DEFAULT__", metavar="PATH", help="Export native Tracy capture (optional output path)")
    p_run.add_argument("--tracy-import", help="Explicit path to tracy-import-chrome binary")
    p_run.add_argument("--flamegraph", nargs="?", const="__DEFAULT__", metavar="PATH", help="Export interactive SVG flamegraph (optional output path)")
    p_run.add_argument("--flamegraph-kind", choices=["lua", "zones", "alloc"], default="lua")
    p_run.add_argument("--speedscope", nargs="?", const="__DEFAULT__", metavar="PATH", help="Export Speedscope JSON (optional output path)")
    p_run.add_argument("--html", nargs="?", const="__DEFAULT__", metavar="PATH", help="Export interactive HTML5 report (optional output path)")
    p_run.add_argument("script_args", nargs="*", help="Arguments passed to script (put after --)")

    p_cap = sub.add_parser("capture", help="Live timed capture from running DST server/client via dstd")
    p_cap.add_argument("side", nargs="?", choices=["server", "client", "both"], default=None)
    p_cap.add_argument("--target", choices=["server", "client", "both"], default=None, help="Target side(s) (alias for positional side)")
    p_cap.add_argument("--duration", type=float, default=5.0, help="Capture duration in seconds (0 = wait for Enter)")
    p_cap.add_argument("--sample-us", type=int, default=1000)
    p_cap.add_argument("--alloc-bytes", type=int, default=None, help="Lua allocation sampling interval in bytes (default: 65536, 0=off)")
    p_cap.add_argument("--mode", choices=["z", "f", "l"], default="z")
    p_cap.add_argument("--max-events", type=int, default=1000000)
    p_cap.add_argument("--min-zone-ns", type=int, default=0)
    p_cap.add_argument("--frame-zone", help="Override depth-0 frame boundary zone name (default: Update)")
    p_cap.add_argument("--ring", action="store_true", help="Ring buffer mode (keep most recent events)")
    p_cap.add_argument("--out", "--out-dir", dest="out", help="Output directory (default: $TMPDIR/sjprof_dst_<ts>)")
    p_cap.add_argument("--dstd", help="Path to dst-debugger/dstd")
    p_cap.add_argument("--top", type=int, default=20)
    p_cap.add_argument("--sort", choices=["self", "total", "cpu", "max", "calls"], default="self")
    p_cap.add_argument("--spikes", type=int, default=8)
    p_cap.add_argument("--no-perfetto", action="store_true")
    p_cap.add_argument("--no-speedscope", action="store_true")
    p_cap.add_argument("--no-html", action="store_true")
    p_cap.add_argument("--flamegraph", action="store_true", help="Also export interactive SVG flamegraphs")
    p_cap.add_argument("--flamegraph-kind", choices=["lua", "zones", "alloc"], default="lua")
    p_cap.add_argument("--tracy", action="store_true", help="Also export native Tracy .tracy file")
    p_cap.add_argument("--tracy-import", help="Explicit path to tracy-import-chrome binary")

    args = ap.parse_args(argv)

    if args.cmd == "report":
        for f in args.files:
            prof = parse_sjprof(f)
            print(format_report(prof, top_n=args.top, sort_by=args.sort, top_spikes=args.spikes))
        return 0
    if args.cmd == "perfetto":
        profs = [parse_sjprof(f) for f in args.files]
        info = export_perfetto(profs, args.out, max_events=args.max_events)
        print(f"Wrote Perfetto trace ({info['total_events']:,} events, {info['zone_events']:,} zones) -> {args.out}")
        return 0
    if args.cmd == "tracy":
        profs = [parse_sjprof(f) for f in args.files]
        info = export_tracy(profs, args.out, tracy_import=args.tracy_import, max_events=args.max_events)
        print(
            f"Wrote native Tracy capture ({info['tracy_bytes']:,} bytes, "
            f"{info['total_events']:,} events via {Path(info['importer']).name}) -> {args.out}"
        )
        return 0
    if args.cmd == "flamegraph":
        profs = [parse_sjprof(f) for f in args.files]
        vm_set = {s.strip() for s in args.vm_states.split(",") if s.strip()} if args.vm_states else None
        ex_set = {s.strip() for s in args.exclude_vm.split(",") if s.strip()} if args.exclude_vm else None
        info = export_flamegraph(
            profs,
            args.out,
            kind=args.kind,
            title=args.title,
            width=args.width,
            min_pct=args.min_pct,
            start_ms=args.start_ms,
            end_ms=args.end_ms,
            vm_states=vm_set,
            exclude_vm=ex_set,
            alloc_type=args.alloc_type,
            icicle=args.icicle,
        )
        print(f"Wrote interactive SVG flamegraph (kind={info['kind']}, {info['frames']:,} frames) -> {args.out}")
        return 0
    if args.cmd == "speedscope":
        prof = parse_sjprof(args.file)
        info = export_speedscope(prof, args.out, include_alloc=args.alloc)
        print(f"Wrote Speedscope JSON ({info['profiles']} profiles, {info['frames']} frames) -> {args.out}")
        return 0
    if args.cmd == "html":
        profs = [parse_sjprof(f) for f in args.files]
        export_html(profs, args.out, max_timeline_events=args.max_events)
        print(f"Wrote interactive HTML5 report -> {args.out}")
        return 0
    if args.cmd == "run":
        if args.script_args and args.script_args[0] == "--":
            args.script_args = args.script_args[1:]
        return cmd_run(args)
    if args.cmd == "capture":
        return cmd_capture(args)
    return 1

__all__ = [
    "_lua_quote",
    "cmd_run",
    "cmd_capture",
    "main",
]
