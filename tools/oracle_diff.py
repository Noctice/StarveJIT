#!/usr/bin/env python3
"""StarveJIT Real-DST Differential Oracle Trace & Lua 5.1 Bytecode Differ.

Compares a Vanilla PUC-Rio Lua 5.1.4 oracle trace against a StarveJIT trace
(JSONL produced by libdst_oracle.so / dbghelp_oracle.dll vs
libstarvejit_dst_trace.so / dbghelp_trace.dll):

  - Separates StarveJIT-side diagnostic overlay events ("overlay": true, e.g.
    SJ_REENTRY, SJ_JIT_TRACE, SJ_JIT_EXIT, RING_FLUSH) so they NEVER break
    alignment with Vanilla, and annotates them inline right next to any
    divergence!
  - Pinpoints the exact first diverging event with field-by-field diffs,
    lookahead insertion/deletion resync hints, Lua callstack forensics ("bt"),
    and optional error-time locals/upvalues snapshots.
  - Parses and structurally diffs Lua 5.1.4 .luac binary chunks (header,
    constant pools, proto metadata, decoded Lua 5.1 instructions, debug info)
    and text .lua chunks when --chunks-a / --chunks-b (or --diff-luac) are
    provided.
"""
from __future__ import annotations

import argparse
import difflib
import json
import struct
import sys
from pathlib import Path
from typing import Any


# ---------------------------------------------------------------------------
# Lua 5.1.4 Binary Chunk (.luac) Structural Parser & Differ
# ---------------------------------------------------------------------------

LUA51_OPNAMES = (
    "MOVE", "LOADK", "LOADBOOL", "LOADNIL", "GETUPVAL",
    "GETGLOBAL", "GETTABLE", "SETGLOBAL", "SETUPVAL", "SETTABLE",
    "NEWTABLE", "SELF", "ADD", "SUB", "MUL",
    "DIV", "MOD", "POW", "UNM", "NOT",
    "LEN", "CONCAT", "JMP", "EQ", "LT",
    "LE", "TEST", "TESTSET", "CALL", "TAILCALL",
    "RETURN", "FORLOOP", "FORPREP", "TFORLOOP", "SETLIST",
    "CLOSE", "CLOSURE", "VARARG",
)

# Instruction mode: 'ABC', 'ABx', 'AsBx'
LUA51_OPMODES = (
    "ABC", "ABx", "ABC", "ABC", "ABC",
    "ABx", "ABC", "ABx", "ABC", "ABC",
    "ABC", "ABC", "ABC", "ABC", "ABC",
    "ABC", "ABC", "ABC", "ABC", "ABC",
    "ABC", "ABC", "AsBx", "ABC", "ABC",
    "ABC", "ABC", "ABC", "ABC", "ABC",
    "ABC", "AsBx", "AsBx", "ABC", "ABC",
    "ABC", "ABx", "ABC",
)


def decode_lua51_ins(ins: int, constants: list[tuple[str, Any]]) -> str:
    op = ins & 0x3F
    a = (ins >> 6) & 0xFF
    c = (ins >> 14) & 0x1FF
    b = (ins >> 23) & 0x1FF
    bx = (ins >> 14) & 0x3FFFF
    sbx = bx - 131071
    name = LUA51_OPNAMES[op] if op < len(LUA51_OPNAMES) else f"OP_{op}"
    mode = LUA51_OPMODES[op] if op < len(LUA51_OPMODES) else "ABC"

    def k_hint(idx: int) -> str:
        if 0 <= idx < len(constants):
            kt, kv = constants[idx]
            return f"K[{idx}]={kt}:{kv!r}"
        return f"K[{idx}]"

    if mode == "ABx":
        extra = f"  ; {k_hint(bx)}" if name in ("LOADK", "GETGLOBAL", "SETGLOBAL") else ""
        return f"{name:<10} A={a:<3} Bx={bx}{extra}"
    if mode == "AsBx":
        return f"{name:<10} A={a:<3} sBx={sbx}"
    hints = []
    if b & 0x100:
        hints.append(f"B={k_hint(b & 0xFF)}")
    if c & 0x100:
        hints.append(f"C={k_hint(c & 0xFF)}")
    extra = ("  ; " + ", ".join(hints)) if hints else ""
    return f"{name:<10} A={a:<3} B={b:<3} C={c:<3}{extra}"


class LuacReader:
    def __init__(self, data: bytes) -> None:
        self.data = data
        self.pos = 0
        self.endian = "<"
        self.int_sz = 4
        self.size_t_sz = 8
        self.ins_sz = 4
        self.num_sz = 8
        self.integral = 0

    def read_bytes(self, n: int) -> bytes:
        if self.pos + n > len(self.data):
            raise ValueError(f"truncated .luac at offset {self.pos} (need {n} bytes)")
        out = self.data[self.pos : self.pos + n]
        self.pos += n
        return out

    def read_u8(self) -> int:
        return self.read_bytes(1)[0]

    def read_int(self) -> int:
        fmt = {4: "i", 8: "q"}.get(self.int_sz)
        if not fmt:
            raise ValueError(f"unsupported int size {self.int_sz}")
        return struct.unpack(self.endian + fmt, self.read_bytes(self.int_sz))[0]

    def read_size_t(self) -> int:
        fmt = {4: "I", 8: "Q"}.get(self.size_t_sz)
        if not fmt:
            raise ValueError(f"unsupported size_t size {self.size_t_sz}")
        return struct.unpack(self.endian + fmt, self.read_bytes(self.size_t_sz))[0]

    def read_ins(self) -> int:
        fmt = {4: "I", 8: "Q"}.get(self.ins_sz)
        if not fmt:
            raise ValueError(f"unsupported instruction size {self.ins_sz}")
        return struct.unpack(self.endian + fmt, self.read_bytes(self.ins_sz))[0]

    def read_number(self) -> Any:
        raw = self.read_bytes(self.num_sz)
        if self.integral:
            fmt = {4: "i", 8: "q"}.get(self.num_sz, "q")
            return struct.unpack(self.endian + fmt, raw)[0]
        fmt = {4: "f", 8: "d"}.get(self.num_sz)
        if not fmt:
            return raw.hex()
        return struct.unpack(self.endian + fmt, raw)[0]

    def read_string(self) -> str | None:
        n = self.read_size_t()
        if n == 0:
            return None
        raw = self.read_bytes(n)
        if raw.endswith(b"\x00"):
            raw = raw[:-1]
        try:
            return raw.decode("utf-8")
        except UnicodeDecodeError:
            return raw.decode("latin-1")

    def parse_function(self) -> dict[str, Any]:
        source = self.read_string()
        linedefined = self.read_int()
        lastlinedefined = self.read_int()
        nups = self.read_u8()
        numparams = self.read_u8()
        is_vararg = self.read_u8()
        maxstacksize = self.read_u8()

        sizecode = self.read_int()
        code = [self.read_ins() for _ in range(sizecode)]

        sizek = self.read_int()
        constants: list[tuple[str, Any]] = []
        for _ in range(sizek):
            t = self.read_u8()
            if t == 0:
                constants.append(("nil", None))
            elif t == 1:
                constants.append(("bool", bool(self.read_u8())))
            elif t == 3:
                constants.append(("number", self.read_number()))
            elif t == 4:
                constants.append(("string", self.read_string()))
            else:
                raise ValueError(f"unknown Lua 5.1 constant tag {t} at offset {self.pos}")

        sizep = self.read_int()
        protos = [self.parse_function() for _ in range(sizep)]

        sizelineinfo = self.read_int()
        lineinfo = [self.read_int() for _ in range(sizelineinfo)]

        sizelocvars = self.read_int()
        locvars = [(self.read_string(), self.read_int(), self.read_int()) for _ in range(sizelocvars)]

        sizeupvalues = self.read_int()
        upvalues = [self.read_string() for _ in range(sizeupvalues)]

        return {
            "source": source,
            "linedefined": linedefined,
            "lastlinedefined": lastlinedefined,
            "nups": nups,
            "numparams": numparams,
            "is_vararg": is_vararg,
            "maxstacksize": maxstacksize,
            "code": code,
            "constants": constants,
            "protos": protos,
            "lineinfo": lineinfo,
            "locvars": locvars,
            "upvalues": upvalues,
        }


def parse_luac51(data: bytes) -> dict[str, Any]:
    if len(data) < 12 or data[:4] != b"\x1bLua":
        raise ValueError("not a Lua binary chunk (missing \\x1bLua magic)")
    r = LuacReader(data)
    magic = r.read_bytes(4)
    version = r.read_u8()
    fmt = r.read_u8()
    endian_flag = r.read_u8()
    r.endian = "<" if endian_flag == 1 else ">"
    r.int_sz = r.read_u8()
    r.size_t_sz = r.read_u8()
    r.ins_sz = r.read_u8()
    r.num_sz = r.read_u8()
    r.integral = r.read_u8()
    header = {
        "magic": magic.decode("latin-1"),
        "version": f"0x{version:02x}",
        "format": fmt,
        "endian": "little" if endian_flag == 1 else "big",
        "int_size": r.int_sz,
        "size_t_size": r.size_t_sz,
        "ins_size": r.ins_sz,
        "number_size": r.num_sz,
        "integral": r.integral,
    }
    if version != 0x51:
        raise ValueError(f"unsupported Lua bytecode version 0x{version:02x} (expected 0x51)")
    proto = r.parse_function()
    return {"header": header, "proto": proto, "trailing_bytes": len(data) - r.pos}


def _diff_proto(pa: dict[str, Any], pb: dict[str, Any], path: str, out: list[str],
                label_a: str, label_b: str) -> None:
    meta_keys = ("source", "linedefined", "lastlinedefined", "nups", "numparams", "is_vararg", "maxstacksize")
    for k in meta_keys:
        if pa[k] != pb[k]:
            out.append(f"  [{path}] meta.{k}: {label_a}={pa[k]!r} vs {label_b}={pb[k]!r}")

    ka, kb = pa["constants"], pb["constants"]
    if ka != kb:
        out.append(f"  [{path}] constant pool differs ({label_a}={len(ka)} vs {label_b}={len(kb)}):")
        for idx in range(max(len(ka), len(kb))):
            va = ka[idx] if idx < len(ka) else ("<MISSING>", None)
            vb = kb[idx] if idx < len(kb) else ("<MISSING>", None)
            if va != vb:
                out.append(f"    K[{idx}]: {label_a}={va[0]}:{va[1]!r}  !=  {label_b}={vb[0]}:{vb[1]!r}")

    ca = [f"[{i:04d}] {decode_lua51_ins(ins, ka)}" for i, ins in enumerate(pa["code"])]
    cb = [f"[{i:04d}] {decode_lua51_ins(ins, kb)}" for i, ins in enumerate(pb["code"])]
    if ca != cb:
        out.append(f"  [{path}] instructions differ ({label_a}={len(ca)} vs {label_b}={len(cb)}):")
        diff_lines = list(difflib.unified_diff(ca, cb, fromfile=f"{label_a}:{path}",
                                               tofile=f"{label_b}:{path}", lineterm="", n=2))
        for dl in diff_lines[:60]:
            out.append("    " + dl)
        if len(diff_lines) > 60:
            out.append(f"    ... (+{len(diff_lines) - 60} more instruction diff lines)")

    if pa["lineinfo"] != pb["lineinfo"]:
        out.append(f"  [{path}] lineinfo differs ({label_a}={len(pa['lineinfo'])} vs {label_b}={len(pb['lineinfo'])})")
    if pa["locvars"] != pb["locvars"]:
        out.append(f"  [{path}] locvars differs: {label_a}={pa['locvars']!r} vs {label_b}={pb['locvars']!r}")
    if pa["upvalues"] != pb["upvalues"]:
        out.append(f"  [{path}] upvalues differs: {label_a}={pa['upvalues']!r} vs {label_b}={pb['upvalues']!r}")

    na, nb = len(pa["protos"]), len(pb["protos"])
    if na != nb:
        out.append(f"  [{path}] nested proto count differs: {label_a}={na} vs {label_b}={nb}")
    for i in range(min(na, nb)):
        _diff_proto(pa["protos"][i], pb["protos"][i], f"{path}.proto[{i}]", out, label_a, label_b)


def diff_luac51(data_a: bytes, data_b: bytes, label_a: str = "A", label_b: str = "B") -> list[str]:
    if data_a == data_b:
        return []
    out: list[str] = []
    try:
        pa = parse_luac51(data_a)
    except Exception as exc:
        return [f"  Failed to parse {label_a} as Lua 5.1 .luac: {exc}"]
    try:
        pb = parse_luac51(data_b)
    except Exception as exc:
        return [f"  Failed to parse {label_b} as Lua 5.1 .luac: {exc}"]

    if pa["header"] != pb["header"]:
        out.append(f"  [header] {label_a}={pa['header']} vs {label_b}={pb['header']}")
    _diff_proto(pa["proto"], pb["proto"], "root", out, label_a, label_b)
    if pa["trailing_bytes"] != pb["trailing_bytes"]:
        out.append(f"  [trailing_bytes] {label_a}={pa['trailing_bytes']} vs {label_b}={pb['trailing_bytes']}")
    if not out:
        out.append("  (raw bytes differ despite identical parsed Lua 5.1 proto structure)")
    return out


def diff_chunk_payloads(path_a: Path | None, path_b: Path | None,
                        label_a: str, label_b: str) -> list[str]:
    if not path_a or not path_b:
        return [f"  Chunk file missing: {label_a}={path_a}, {label_b}={path_b}"]
    da = path_a.read_bytes()
    db = path_b.read_bytes()
    if da == db:
        return [f"  Chunk bytes identical ({len(da)} bytes): {path_a.name} == {path_b.name}"]
    if da.startswith(b"\x1bLua") or db.startswith(b"\x1bLua"):
        lines = [f"  Lua 5.1 .luac structural diff ({path_a.name} [{len(da)}B] vs {path_b.name} [{len(db)}B]):"]
        lines.extend(diff_luac51(da, db, label_a, label_b))
        return lines
    ta = da.decode("utf-8", errors="replace").splitlines()
    tb = db.decode("utf-8", errors="replace").splitlines()
    ud = list(difflib.unified_diff(ta, tb, fromfile=f"{label_a}:{path_a.name}",
                                   tofile=f"{label_b}:{path_b.name}", lineterm="", n=3))
    lines = [f"  Lua source diff ({path_a.name} [{len(da)}B] vs {path_b.name} [{len(db)}B]):"]
    for dl in ud[:80]:
        lines.append("  " + dl)
    if len(ud) > 80:
        lines.append(f"  ... (+{len(ud) - 80} more diff lines)")
    return lines


def index_chunk_dir(d: Path | None) -> tuple[dict[int, Path], dict[str, list[Path]]]:
    by_seq: dict[int, Path] = {}
    by_hash: dict[str, list[Path]] = {}
    if not d or not d.is_dir():
        return by_seq, by_hash
    for p in sorted(d.iterdir()):
        if not p.is_file():
            continue
        stem = p.stem  # e.g. 000012_0123456789abcdef or 000012_0123456789abcdef_dump
        parts = stem.split("_")
        if len(parts) >= 2 and parts[0].isdigit():
            by_seq[int(parts[0])] = p
            by_hash.setdefault(parts[1], []).append(p)
    return by_seq, by_hash


def find_chunk_for_event(ev: dict[str, Any], by_seq: dict[int, Path],
                         by_hash: dict[str, list[Path]]) -> Path | None:
    seq = ev.get("seq")
    if isinstance(seq, int) and seq in by_seq:
        return by_seq[seq]
    h = ev.get("hash")
    if isinstance(h, str) and h in by_hash and by_hash[h]:
        return by_hash[h][0]
    return None


# ---------------------------------------------------------------------------
# Trace Loading, Overlay Separation & Alignment Comparison
# ---------------------------------------------------------------------------

FORENSICS_ONLY_KEYS = {"seq", "bt", "locals", "upvals"}


def load_trace(path: Path, ignore_events: set[str],
               filter_substr: str | None) -> tuple[list[dict[str, Any]], list[dict[str, Any]]]:
    events: list[dict[str, Any]] = []
    overlays: list[dict[str, Any]] = []
    pending_overlays: list[dict[str, Any]] = []

    with path.open("r", encoding="utf-8", errors="replace") as fp:
        for lineno, raw in enumerate(fp, 1):
            raw = raw.strip()
            if not raw:
                continue
            try:
                rec = json.loads(raw)
            except json.JSONDecodeError as exc:
                raise ValueError(f"{path}:{lineno}: invalid JSONL: {exc}") from exc
            if rec.get("overlay"):
                overlays.append(rec)
                pending_overlays.append(rec)
                continue
            ev_name = rec.get("ev", "")
            if ev_name in ignore_events:
                continue
            if filter_substr:
                hay = " ".join(
                    str(rec.get(k, "")) for k in ("name", "filename", "err", "msg", "key", "src")
                )
                if filter_substr not in hay:
                    continue
            rec["_overlays_before"] = pending_overlays
            pending_overlays = []
            events.append(rec)

    return events, overlays


def normalize_event(rec: dict[str, Any], strict_bt: bool = False) -> dict[str, Any]:
    skip = {"seq", "locals", "upvals", "_overlays_before"} if strict_bt else (FORENSICS_ONLY_KEYS | {"_overlays_before"})
    return {k: v for k, v in rec.items() if k not in skip}


def fmt_event_short(rec: dict[str, Any]) -> str:
    ev = rec.get("ev", "?")
    seq = rec.get("seq", "?")
    if ev == "LOADBUF":
        bc = " [BC]" if rec.get("is_bytecode") else ""
        err = f" err={rec['err']!r}" if rec.get("rc", 0) != 0 else ""
        return f"#{seq} LOADBUF name={rec.get('name')!r} len={rec.get('len')} hash={rec.get('hash')}{bc} rc={rec.get('rc')}{err}"
    if ev == "LOADFILE":
        err = f" err={rec['err']!r}" if rec.get("rc", 0) != 0 else ""
        return f"#{seq} LOADFILE file={rec.get('filename')!r} rc={rec.get('rc')}{err}"
    if ev in ("PCALL_IN", "PCALL_OUT"):
        rc = f" rc={rec.get('rc')}" if ev == "PCALL_OUT" else ""
        err = f" err={rec['err']!r}" if rec.get("rc", 0) != 0 else ""
        return (f"#{seq} {ev} depth={rec.get('depth')} nargs={rec.get('nargs')} "
                f"nres={rec.get('nresults')} errf={rec.get('errfunc')}{rc}{err}")
    if ev == "ERROR":
        return f"#{seq} ERROR depth={rec.get('depth')} msg={rec.get('msg')!r}"
    if ev in ("GETFIELD", "SETFIELD"):
        return f"#{seq} {ev} key={rec.get('key')!r} val_type={rec.get('val_type')}"
    if ev == "DUMP":
        return f"#{seq} DUMP len={rec.get('len')} hash={rec.get('hash')} rc={rec.get('rc')}"
    if ev == "REQUIRE":
        return f"#{seq} REQUIRE name={rec.get('name')!r} ret_type={rec.get('ret_type')}"
    if ev == "TICK":
        return (f"#{seq} TICK #{rec.get('tick')} ({rec.get('reason')}) "
                f"pcalls={rec.get('pcalls')} loads={rec.get('loads')} errs={rec.get('errs')} "
                f"checksum={rec.get('checksum')}")
    if ev == "HOOK":
        return f"#{seq} HOOK {rec.get('what')} {rec.get('src')}:{rec.get('line')} {rec.get('name', '')}"
    clean = {k: v for k, v in rec.items() if k not in ("_overlays_before", "bt", "locals", "upvals")}
    return f"#{seq} {ev} {json.dumps(clean, ensure_ascii=False)}"


def fmt_overlay(rec: dict[str, Any]) -> str:
    ev = rec.get("ev", "?")
    seq = rec.get("seq", "?")
    if ev == "SJ_REENTRY":
        return (f"!! #{seq} SJ_REENTRY api={rec.get('api')} "
                f"last_trace=#{rec.get('last_trace')} loc={rec.get('last_loc')!r}")
    if ev == "SJ_JIT_TRACE":
        loc = f" {rec.get('src')}:{rec.get('line')}" if rec.get("src") else ""
        det = f" ({rec.get('detail')})" if rec.get("detail") else ""
        return f"~ #{seq} SJ_JIT_TRACE {rec.get('kind')} #{rec.get('trace')}{loc}{det}"
    if ev == "SJ_JIT_EXIT":
        return f"~ #{seq} SJ_JIT_EXIT trace=#{rec.get('trace')} exit={rec.get('exit')}"
    if ev == "RING_FLUSH":
        return f"~ #{seq} RING_FLUSH trigger={rec.get('trigger')} events={rec.get('events')} dropped={rec.get('dropped')}"
    return f"~ #{seq} {ev} {json.dumps(rec, ensure_ascii=False)}"


def fmt_forensics(rec: dict[str, Any], indent: str = "    ") -> list[str]:
    lines: list[str] = []
    bt = rec.get("bt")
    if bt:
        lines.append(f"{indent}Callstack ({len(bt)} frames):")
        for fi, fr in enumerate(bt):
            fn = fr.get("name") or "?"
            lines.append(f"{indent}  [{fi}] {fr.get('src')}:{fr.get('line')} in {fn} ({fr.get('what')})")
    if rec.get("locals"):
        lines.append(f"{indent}Locals: {json.dumps(rec['locals'], ensure_ascii=False)}")
    if rec.get("upvals"):
        lines.append(f"{indent}Upvals: {json.dumps(rec['upvals'], ensure_ascii=False)}")
    return lines


def alignment_hint(ev_a: list[dict[str, Any]], ev_b: list[dict[str, Any]],
                   idx: int, strict_bt: bool, lookahead: int = 8) -> str | None:
    if idx >= len(ev_a) or idx >= len(ev_b):
        return None
    na = normalize_event(ev_a[idx], strict_bt)
    nb = normalize_event(ev_b[idx], strict_bt)
    for k in range(1, lookahead + 1):
        if idx + k < len(ev_b) and normalize_event(ev_b[idx + k], strict_bt) == na:
            return f"extra {k} event(s) inserted in B; traces resync at A[{idx}] == B[{idx + k}]"
        if idx + k < len(ev_a) and normalize_event(ev_a[idx + k], strict_bt) == nb:
            return f"missing {k} event(s) in B; traces resync at A[{idx + k}] == B[{idx}]"
    if idx + 1 < len(ev_a) and idx + 1 < len(ev_b):
        if normalize_event(ev_a[idx + 1], strict_bt) == normalize_event(ev_b[idx + 1], strict_bt):
            return f"in-place value/type divergence at index {idx}; traces resync at index {idx + 1}"
    return None


def compare_traces(
    path_a: Path,
    path_b: Path,
    *,
    label_a: str = "Vanilla",
    label_b: str = "StarveJIT",
    chunks_a: Path | None = None,
    chunks_b: Path | None = None,
    context: int = 5,
    overlay_context: int = 8,
    strict_bt: bool = False,
    ignore_events: set[str] | None = None,
    filter_substr: str | None = None,
    max_diffs: int = 1,
) -> dict[str, Any]:
    ign = ignore_events or set()
    ev_a, ov_a = load_trace(path_a, ign, filter_substr)
    ev_b, ov_b = load_trace(path_b, ign, filter_substr)

    reentries_b = [o for o in ov_b if o.get("ev") == "SJ_REENTRY"]
    cseq_a, chash_a = index_chunk_dir(chunks_a)
    cseq_b, chash_b = index_chunk_dir(chunks_b)

    diffs: list[dict[str, Any]] = []
    n_min = min(len(ev_a), len(ev_b))

    for i in range(n_min):
        na = normalize_event(ev_a[i], strict_bt)
        nb = normalize_event(ev_b[i], strict_bt)
        if na != nb:
            field_diffs: dict[str, dict[str, Any]] = {}
            for k in sorted(set(na.keys()) | set(nb.keys())):
                va, vb = na.get(k, "<MISSING>"), nb.get(k, "<MISSING>")
                if va != vb:
                    field_diffs[k] = {label_a: va, label_b: vb}

            chunk_diff_lines: list[str] = []
            if (chunks_a or chunks_b) and (
                ev_a[i].get("ev") in ("LOADBUF", "DUMP") or ev_b[i].get("ev") in ("LOADBUF", "DUMP")
            ):
                pa = find_chunk_for_event(ev_a[i], cseq_a, chash_a)
                pb = find_chunk_for_event(ev_b[i], cseq_b, chash_b)
                if pa or pb:
                    chunk_diff_lines = diff_chunk_payloads(pa, pb, label_a, label_b)

            # Collect recent overlay events from B right up to index i
            recent_ov: list[dict[str, Any]] = []
            for j in range(max(0, i - context), i + 1):
                recent_ov.extend(ev_b[j].get("_overlays_before", []))
            recent_ov = recent_ov[-overlay_context:]

            diffs.append({
                "index": i,
                "kind": "event_mismatch",
                "a": {k: v for k, v in ev_a[i].items() if k != "_overlays_before"},
                "b": {k: v for k, v in ev_b[i].items() if k != "_overlays_before"},
                "field_diffs": field_diffs,
                "hint": alignment_hint(ev_a, ev_b, i, strict_bt),
                "context_before": [
                    fmt_event_short(ev_a[j]) for j in range(max(0, i - context), i)
                ],
                "overlays_near": recent_ov,
                "chunk_diff": chunk_diff_lines,
            })
            if len(diffs) >= max_diffs:
                break

    if not diffs and len(ev_a) != len(ev_b):
        extra_side = label_a if len(ev_a) > len(ev_b) else label_b
        extra_ev = ev_a[n_min] if len(ev_a) > len(ev_b) else ev_b[n_min]
        recent_ov = []
        for j in range(max(0, n_min - context), min(len(ev_b), n_min + 1)):
            recent_ov.extend(ev_b[j].get("_overlays_before", []))
        diffs.append({
            "index": n_min,
            "kind": "length_mismatch",
            "len_a": len(ev_a),
            "len_b": len(ev_b),
            "extra_side": extra_side,
            "extra_event": {k: v for k, v in extra_ev.items() if k != "_overlays_before"},
            "context_before": [
                fmt_event_short(ev_a[j]) for j in range(max(0, n_min - context), n_min)
            ],
            "overlays_near": recent_ov[-overlay_context:],
            "chunk_diff": [],
        })

    return {
        "match": len(diffs) == 0,
        "label_a": label_a,
        "label_b": label_b,
        "events_a": len(ev_a),
        "events_b": len(ev_b),
        "overlays_a": len(ov_a),
        "overlays_b": len(ov_b),
        "reentries_b": reentries_b,
        "diffs": diffs,
    }


def render_report(res: dict[str, Any]) -> str:
    lines: list[str] = []
    la, lb = res["label_a"], res["label_b"]
    if res["match"]:
        lines.append(
            f"[MATCH] {la} ({res['events_a']} events) == {lb} ({res['events_b']} events, "
            f"{res['overlays_b']} overlay events)"
        )
    else:
        lines.append(
            f"[DIVERGENCE] {la} ({res['events_a']} events) != {lb} ({res['events_b']} events, "
            f"{res['overlays_b']} overlay events)"
        )

    if res["reentries_b"]:
        lines.append(f"  [ALERT] {len(res['reentries_b'])} Direct-Bridge / JIT re-entrancy event(s) in {lb}:")
        for r in res["reentries_b"][:5]:
            lines.append("    " + fmt_overlay(r))
            lines.extend(fmt_forensics(r, indent="      "))

    for d in res["diffs"]:
        lines.append("")
        if d["kind"] == "length_mismatch":
            lines.append(
                f"=== Divergence at event index {d['index']} (length mismatch: "
                f"{la}={d['len_a']} vs {lb}={d['len_b']}) ==="
            )
            if d["context_before"]:
                lines.append("  Preceding matching events:")
                for c in d["context_before"]:
                    lines.append("    " + c)
            lines.append(f"  First extra event in {d['extra_side']}:")
            lines.append("    " + fmt_event_short(d["extra_event"]))
            lines.extend(fmt_forensics(d["extra_event"], indent="      "))
        else:
            lines.append(f"=== First divergence at aligned event index {d['index']} ===")
            if d["hint"]:
                lines.append(f"  Alignment hint: {d['hint']}")
            if d["context_before"]:
                lines.append("  Preceding matching events:")
                for c in d["context_before"]:
                    lines.append("    " + c)
            lines.append(f"  {la:<10}: {fmt_event_short(d['a'])}")
            lines.extend(fmt_forensics(d["a"], indent="      "))
            lines.append(f"  {lb:<10}: {fmt_event_short(d['b'])}")
            lines.extend(fmt_forensics(d["b"], indent="      "))
            lines.append("  Field differences:")
            for k, pair in d["field_diffs"].items():
                lines.append(f"    {k}: {la}={pair[la]!r}  !=  {lb}={pair[lb]!r}")

        if d["overlays_near"]:
            lines.append(f"  StarveJIT diagnostic overlay preceding index {d['index']}:")
            for ov in d["overlays_near"]:
                lines.append("    " + fmt_overlay(ov))

        if d["chunk_diff"]:
            lines.append("  Dumped chunk / bytecode diff:")
            lines.extend(d["chunk_diff"])

    return "\n".join(lines)


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description="Diff Vanilla DST Oracle vs StarveJIT JSONL traces & .luac chunks")
    ap.add_argument("trace_a", nargs="?", type=Path, help="First trace JSONL (e.g. vanilla.jsonl)")
    ap.add_argument("trace_b", nargs="?", type=Path, help="Second trace JSONL (e.g. starvejit.jsonl)")
    ap.add_argument("--diff-luac", nargs=2, metavar=("A_LUAC", "B_LUAC"), type=Path,
                    help="Directly parse and structurally diff two Lua 5.1 .luac files")
    ap.add_argument("--label-a", default="Vanilla")
    ap.add_argument("--label-b", default="StarveJIT")
    ap.add_argument("--chunks-a", type=Path, default=None, help="Chunk dump dir for trace A")
    ap.add_argument("--chunks-b", type=Path, default=None, help="Chunk dump dir for trace B")
    ap.add_argument("--context", type=int, default=5, help="Preceding matching events to show")
    ap.add_argument("--overlay-context", type=int, default=8, help="Preceding overlay events to show")
    ap.add_argument("--strict-bt", action="store_true", help="Also diff Lua callstack frames strictly")
    ap.add_argument("--ignore-events", default="", help="Comma-separated event types to ignore")
    ap.add_argument("--filter", default=None, help="Substring filter over event names/errors/keys")
    ap.add_argument("--max-diffs", type=int, default=1, help="Max diverging events to report")
    ap.add_argument("--json", action="store_true", dest="as_json", help="Emit JSON summary")
    args = ap.parse_args(argv)

    if args.diff_luac:
        pa, pb = args.diff_luac
        if not pa.is_file() or not pb.is_file():
            print(f"[ERROR] Missing .luac file(s): {pa}, {pb}", file=sys.stderr)
            return 2
        lines = diff_luac51(pa.read_bytes(), pb.read_bytes(), args.label_a, args.label_b)
        if not lines:
            print(f"[MATCH] {pa} == {pb} (identical Lua 5.1 bytecode)")
            return 0
        print(f"[DIVERGENCE] {pa} != {pb}:")
        print("\n".join(lines))
        return 1

    if not args.trace_a or not args.trace_b:
        ap.error("Provide trace_a and trace_b, or --diff-luac A B")
    if not args.trace_a.is_file() or not args.trace_b.is_file():
        print(f"[ERROR] Missing trace file(s): {args.trace_a}, {args.trace_b}", file=sys.stderr)
        return 2

    ign = {x.strip().upper() for x in args.ignore_events.split(",") if x.strip()}
    try:
        res = compare_traces(
            args.trace_a,
            args.trace_b,
            label_a=args.label_a,
            label_b=args.label_b,
            chunks_a=args.chunks_a,
            chunks_b=args.chunks_b,
            context=args.context,
            overlay_context=args.overlay_context,
            strict_bt=args.strict_bt,
            ignore_events=ign,
            filter_substr=args.filter,
            max_diffs=args.max_diffs,
        )
    except Exception as exc:
        print(f"[ERROR] {exc}", file=sys.stderr)
        return 2

    if args.as_json:
        print(json.dumps(res, indent=2, ensure_ascii=False))
    else:
        print(render_report(res))
    return 0 if res["match"] else 1


if __name__ == "__main__":
    sys.exit(main())
