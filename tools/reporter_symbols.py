"""Export just Win64 function addresses and names for Sentry, without source or binaries."""
from __future__ import annotations

import argparse
import json
import re
import subprocess
from pathlib import Path


def generate(dll: Path, dest: Path) -> None:
    def run(*args: str) -> str:
        return subprocess.check_output([*args, str(dll)], text=True, encoding="utf-8")

    info = json.loads(run("sentry", "debug-files", "check", "--json"))["objects"][0]
    debug_id = info["debugId"].replace("-", "").upper()
    if info["arch"] != "x86_64" or not debug_id.strip("0") or not info["codeId"]:
        raise ValueError("Expected Win64 DLL linked with --build-id")
    headers = run("llvm-readobj", "--file-headers")
    base = int(re.search(r"ImageBase:\s*(0x[\da-fA-F]+)", headers)[1], 16)
    symbols = {}
    for match in re.finditer(r"^([a-fA-F0-9]+) [tT] ([A-Za-z_][A-Za-z0-9_.$]*)$",
                             run("llvm-nm", "-n"), re.M):
        symbols[int(match[1], 16) - base] = match[2]
    if "lua_newstate" not in symbols.values() or min(symbols) < 0:
        raise ValueError("Expected an unstripped StarveJIT DLL")
    lines = [f"MODULE windows x86_64 {debug_id} dbghelp.pdb",
             f"INFO CODE_ID {info['codeId'].upper()} dbghelp.dll"]
    lines.extend(f"PUBLIC {offset:x} 0 {name}" for offset, name in sorted(symbols.items()))
    dest.write_text("\n".join(lines) + "\n", encoding="ascii", newline="\n")
    print(f"{len(symbols)} functions, debug ID {info['debugId']}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("dll", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    generate(args.dll, args.output)
