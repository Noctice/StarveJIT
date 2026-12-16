#!/usr/bin/env python3
"""Inspect Linux x86-64 methods, stubs and traces from a diagnostic StarveJIT build.

Build with -DSTARVEJIT_MCODE_DIAGNOSTICS=1 in VM_XCFLAGS. Give the host
STARVEJIT_MCODE_LOG pointing to a new private file. The log contains runtime
addresses and code, so keep it local. Use the source tree of the same build.
"""

import argparse
from collections import Counter, defaultdict
from dataclasses import dataclass
from functools import lru_cache
from pathlib import Path
import re
import struct
import subprocess
import tempfile

HEADER = struct.Struct("<QQ6I")
ROW = struct.Struct("<iII")
ROOT = Path(__file__).resolve().parents[1] / "vm" / "src"
KINDS = {1: "method", 2: "trace", 3: "stub"}


@lru_cache(maxsize=1)
def opcode_modes():
    defs = (ROOT / "lj_bc.h").read_text().split("#define BCDEF(_)")[1].split("/* Bytecode opcode numbers")[0]
    return re.findall(r"_\(([A-Z0-9_]+),\s*(\w+),\s*(\w+),\s*(\w+),", defs)


def opcode_names():
    return [name for name, *_ in opcode_modes()]


def bytecode(pc, ins):
    """Decode the little-endian VM instruction using this build's BCDEF."""
    op, a, b, c = ins & 255, (ins >> 8) & 255, ins >> 24, (ins >> 16) & 255
    modes = opcode_modes()
    if op >= len(modes):
        return f"op{op} 0x{ins:08x}"
    name, ma, mb, mc = modes[op]
    fields = [name]
    if ma != "___":
        fields.append(f"A={a}")
    if mb != "___":
        fields.append(f"B={b}")
        if mc != "___":
            fields.append(f"C={c}")
    elif mc != "___":
        d = ins >> 16
        if mc == "jump":
            fields.append(f"->pc{pc+1+d-32768}")
        else:
            if mc == "lits" and d >= 32768:
                d -= 65536
            fields.append(f"D={d}")
    return " ".join(fields)


def stub_names():
    for rel in ("mjit/01_arena_unwind.inc", "lj_mjit.c"):
        p = ROOT / rel
        if p.is_file():
            text = p.read_text()
            if "STUB_TGETS = 0" in text:
                defs = text.split("STUB_TGETS = 0", 1)[1].split("STUB__MAX", 1)[0]
                return ["TGETS"] + re.findall(r"\bSTUB_([A-Z0-9_]+)", defs)
    raise RuntimeError("Could not locate STUB_TGETS enum in vm/src/mjit/ or vm/src/lj_mjit.c")


@dataclass
class Block:
    timestamp: int
    address: int
    kind: str
    number: int
    name: str
    line: int
    rows: list
    code: bytes

    @property
    def location(self):
        if self.kind == "stub":
            return self.name
        return f"{self.name}:{self.line}"

    def spans(self):
        """Several bytecodes can share a machine offset after fusion."""
        labels = defaultdict(list)
        for pc, (offset, ins, line) in enumerate(self.rows):
            if offset >= 0:
                labels[offset].append((pc, ins, line))
        offsets = sorted(labels)
        for start, end in zip(offsets, offsets[1:] + [len(self.code)]):
            yield start, end, labels[start]


def read(path, *, live=False):
    def get(n):
        data = stream.read(n)
        if len(data) != n:
            raise EOFError("Incomplete SJCODE record")
        return data

    stubs = stub_names()
    with Path(path).open("rb") as stream:
        if get(8) != b"SJCODE\x01\0":
            raise ValueError("Bad SJCODE header")
        while head := stream.read(HEADER.size):
            try:
                if len(head) != HEADER.size:
                    raise EOFError("Incomplete SJCODE header")
                ts, address, kind, num, size, nbc, nname, line = HEADER.unpack(head)
                if (kind not in KINDS or size == 0 or size > (128 << 20)
                        or nbc > (1 << 23) or nname > 512 or bool(nbc) != (kind == 1)):
                    raise ValueError("Malformed SJCODE record")
                name = get(nname).decode("utf8", "replace")
                if kind == 3:
                    name = stubs[num] if num < len(stubs) else f"stub_{num}"
                rows = list(ROW.iter_unpack(get(nbc * ROW.size)))
                if any(not -1 <= off <= size for off, _, _ in rows):
                    raise ValueError("Bad SJCODE bytecode offset")
                yield Block(ts, address, KINDS[kind], num, name, line, rows, get(size))
            except EOFError:
                if live:
                    return
                raise


def disassemble(block):
    """Return instruction offsets and Intel syntax. No captured code is executed."""
    with tempfile.NamedTemporaryFile() as f:
        f.write(block.code)
        f.flush()
        result = subprocess.run(
            ["objdump", "-D", "-b", "binary", "-m", "i386:x86-64", "-Mintel",
             "--no-show-raw-insn", f"--adjust-vma={block.address}", f.name],
            capture_output=True, check=True, text=True,
        )
    for line in result.stdout.splitlines():
        match = re.match(r"\s*([0-9a-f]+):\s*(.*)", line)
        if match:
            yield int(match[1], 16) - block.address, match[2]


def describe(block, assembly=False, source=None):
    def show_source(line):
        if source and 0 < line <= len(source):
            print(f"         {line:5} | {source[line-1]}")

    if block.kind == "trace":
        show_source(block.line)
    native = list(disassemble(block))
    spans = list(block.spans()) or [(0, len(block.code), [])]
    j = 0
    for start, end, labels in spans:
        code = []
        while j < len(native) and native[j][0] < end:
            code.append(native[j])
            j += 1
        counts = Counter(row.split()[0] for _, row in code if row)
        jumps = sum(n for op, n in counts.items() if op.startswith("j"))
        tags = []
        for pc, ins, line in labels:
            label = "entry" if not pc else bytecode(pc, ins)
            tags.append(f"L{line} pc{pc} {label}")
        print(f"+{start:04x}  {end-start:4} bytes {len(code):4} ins "
              f"{jumps:3} jumps {counts['call']:3} calls   " + ", ".join(tags))
        for line in dict.fromkeys(row[2] for row in labels):
            show_source(line)
        if assembly:
            for offset, body in code:
                print(f"  +{offset:04x}  {body}")


    for pc, (offset, ins, line) in enumerate(block.rows):
        if offset < 0:
            print(f"         no code   L{line} pc{pc} {bytecode(pc, ins)}")


def main():
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("log", type=Path)
    cli.add_argument("match", nargs="?", default="", help="substring of file:line or stub name")
    cli.add_argument("--kind", choices=KINDS.values())
    cli.add_argument("--limit", type=int)
    cli.add_argument("--live", action="store_true", help="allow a partial last record")
    cli.add_argument("--summary", action="store_true", help="count instructions per bytecode")
    cli.add_argument("--asm", action="store_true", help="disassemble with GNU objdump")
    cli.add_argument("--source", type=Path, help="show matching lines of the specified local Lua source")
    opts = cli.parse_args()
    if opts.source and not opts.match:
        cli.error("--source requires a location filter")
    if opts.limit is not None and opts.limit <= 0:
        cli.error("--limit must be positive")
    source = opts.source.read_text(errors="replace").splitlines() if opts.source else None
    seen = 0
    for b in read(opts.log, live=opts.live):
        if opts.match not in b.location or opts.kind and opts.kind != b.kind:
            continue
        print(f"{b.kind} {b.number:4d} {len(b.code):7d} bytes {b.location}")
        if opts.summary or opts.asm or opts.source:
            describe(b, opts.asm, source)
        seen += 1
        if opts.limit and seen >= opts.limit:
            break


if __name__ == "__main__":
    main()
