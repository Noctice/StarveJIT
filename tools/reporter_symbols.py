"""Export Breakpad public symbols from an x86-64 StarveJIT PE or ELF image."""
from __future__ import annotations

import argparse
import re
import subprocess
import uuid
from pathlib import Path


def generate(binary: Path, dest: Path) -> None:
    def run(command: str, *args: str) -> str:
        return subprocess.check_output([command, *args, str(binary)], text=True, encoding="utf-8")

    with binary.open("rb") as f:
        elf = f.read(4) == b"\x7fELF"
    if elf:
        headers = run("llvm-readelf", "-h", "-n", "-l", "-W")
        if not re.search(r"Machine:.*(?:X86-64|x86-64)", headers, re.I):
            raise ValueError("Expected x86-64 ELF")
        note = re.search(r"Build ID:\s*([a-fA-F0-9]+)", headers)
        if not note:
            raise ValueError("Expected ELF linked with --build-id")
        code_id = note[1].lower()
        build = bytes.fromhex(code_id)[:16].ljust(16, b"\0")
        debug_id = uuid.UUID(bytes_le=build).hex.upper() + "0"
        base = min(int(addr,16) for addr in re.findall(r"^\s*LOAD\s+0x\w+\s+(0x\w+)", headers, re.M))
        system, debug_file = "Linux", binary.name
    else:
        headers = run("llvm-readobj", "--file-headers", "--coff-debug-directory")
        guid = re.search(r"PDBGUID: \{([a-fA-F0-9-]+)\}", headers)
        if "IMAGE_FILE_MACHINE_AMD64" not in headers or not guid:
            raise ValueError("Expected Win64 DLL linked with --build-id")
        debug_id = uuid.UUID(guid[1]).hex.upper() + format(int(re.search(r"PDBAge: (\d+)",headers)[1]),"x")
        stamp = int(re.search(r"TimeDateStamp: .*?\((0x\w+)\)",headers)[1],16)
        size = int(re.search(r"SizeOfImage: (\d+)",headers)[1])
        code_id = f"{stamp:08X}{size:x}"
        base = int(re.search(r"ImageBase:\s*(0x[\da-fA-F]+)", headers)[1],16)
        system, debug_file = "windows", binary.stem + ".pdb"
    symbols = {}
    for opts in (["-n"], ["-D","-n"] if elf else []):
        if not opts:
            break
        for match in re.finditer(r"^([a-fA-F0-9]+) [tT] ([A-Za-z_][A-Za-z0-9_.$]*)$",
                                 run("llvm-nm", *opts), re.M):
            symbols[int(match[1],16)-base] = match[2]
        if symbols:
            break
    if not symbols or min(symbols)<0 or (not elf and "lua_newstate" not in symbols.values()):
        raise ValueError("Expected StarveJIT binary with symbols")
    lines = [f"MODULE {system} x86_64 {debug_id} {debug_file}", f"INFO CODE_ID {code_id} {binary.name}"]
    lines.extend(f"PUBLIC {offset:x} 0 {name}" for offset, name in sorted(symbols.items()))
    dest.write_text("\n".join(lines) + "\n", encoding="ascii", newline="\n")
    print(f"{binary.name}: {len(symbols)} functions, debug ID {debug_id}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("binary", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    generate(args.binary, args.output)
