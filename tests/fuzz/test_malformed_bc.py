#!/usr/bin/env python3
"""Hostile / malformed Lua 5.1 (.luac) and LuaJIT (.ljbc) loader negative suite.

Used by `make verify-san` (ASan+UBSan+LSan) and `make verify-vm` to confirm that
corrupted, truncated, and adversarial bytecode blobs are rejected cleanly with a
Lua error string and zero memory-safety errors or verifier assertions.
"""

import argparse
import os
import struct
import subprocess
import sys
import tempfile


def make_luac(insns, consts=None, nups=0, numparams=0, is_vararg=0, maxstack=2, sizep=0,
              code_count_override=None, const_count_override=None):
    consts = consts or []
    hdr = b"\x1bLua\x51\x00\x01\x04\x08\x04\x08\x00"
    body = bytearray()
    body += struct.pack("<Q", 0)
    body += struct.pack("<iiBBBB", 0, 0, nups, numparams, is_vararg, maxstack)
    body += struct.pack("<i", len(insns) if code_count_override is None else code_count_override)
    for ins in insns:
        body += struct.pack("<I", ins)
    body += struct.pack("<i", len(consts) if const_count_override is None else const_count_override)
    for c in consts:
        if c is None:
            body += b"\x00"
        elif isinstance(c, bool):
            body += struct.pack("<BB", 1, 1 if c else 0)
        elif isinstance(c, (int, float)):
            body += struct.pack("<Bd", 3, float(c))
        elif isinstance(c, bytes):
            body += struct.pack("<BQ", 4, len(c) + 1) + c + b"\x00"
        elif isinstance(c, tuple) and c[0] == "raw":
            body += c[1]
    body += struct.pack("<i", sizep)
    body += struct.pack("<iii", 0, 0, 0)
    return hdr + bytes(body)


def pack_abc(op, a, b, c):
    return (op & 0x3F) | ((a & 0xFF) << 6) | ((c & 0x1FF) << 14) | ((b & 0x1FF) << 23)


def pack_abx(op, a, bx):
    return (op & 0x3F) | ((a & 0xFF) << 6) | ((bx & 0x3FFFF) << 14)


def build_cases():
    return [
        ("oob_reg_move", make_luac([pack_abc(0, 250, 251, 0), pack_abc(30, 0, 1, 0)], maxstack=2)),
        ("oob_upval", make_luac([pack_abc(4, 0, 200, 0), pack_abc(30, 0, 1, 0)], maxstack=2, nups=0)),
        ("huge_nups_200", make_luac([pack_abc(30, 0, 1, 0)], maxstack=2, nups=200)),
        ("oob_jump_neg", make_luac([pack_abx(22, 0, 0), pack_abc(30, 0, 1, 0)], maxstack=2)),
        ("oob_jump_pos", make_luac([pack_abx(22, 0, 262143), pack_abc(30, 0, 1, 0)], maxstack=2)),
        ("setlist_c0_trunc", make_luac([pack_abc(34, 0, 1, 0)], maxstack=2)),
        ("bad_gettable_k", make_luac([pack_abc(6, 0, 0, 256 + 99), pack_abc(30, 0, 1, 0)], maxstack=2)),
        ("maxstack_255", make_luac([pack_abc(0, 240, 241, 0), pack_abc(30, 0, 1, 0)], maxstack=255)),
        ("tforloop_a250", make_luac([pack_abc(33, 250, 0, 2), pack_abc(30, 0, 1, 0)], maxstack=255)),
        ("bad_string_sz", b"\x1bLua\x51\x00\x01\x04\x08\x04\x08\x00" + struct.pack("<Q", 0xFFFFFFFFFFFFFFFF)),
        ("trunc_luac_hdr", b"\x1bLua\x51\x00\x01"),
        ("neg_code_cnt", make_luac([], code_count_override=-5)),
        ("huge_code_cnt", make_luac([pack_abc(30, 0, 1, 0)], code_count_override=0x7FFFFFFF)),
        ("huge_const_cnt", make_luac([pack_abc(30, 0, 1, 0)], const_count_override=0x7FFFFFFF)),
        ("bad_const_tag", make_luac([pack_abc(30, 0, 1, 0)], consts=[("raw", b"\xfe\x00\x00")])),
        ("huge_sizep", make_luac([pack_abc(30, 0, 1, 0)], sizep=0x7FFFFFFF)),
        ("trunc_ljbc_hdr", b"\x1bLJ\x02\x08\x05\x01\x02"),
        ("corrupt_ljbc_uleb", b"\x1bLJ\x02\x00\xff\xff\xff\xff\xff\xff\x01\x00"),
    ]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--sj", required=True, help="Path to StarveJIT binary")
    ap.add_argument("--joff", action="store_true", help="Pass -joff to StarveJIT")
    args = ap.parse_args()

    cases = build_cases()
    cmd_base = [args.sj] + (["-joff"] if args.joff else [])
    env = dict(os.environ)
    env.setdefault("STARVEJIT_REPORTS", "0")

    with tempfile.TemporaryDirectory() as td:
        for name, blob in cases:
            p = os.path.join(td, name + ".luac")
            with open(p, "wb") as fp:
                fp.write(blob)
            code = f"local f, e = loadfile({p!r}); assert(f == nil and type(e) == 'string', {name!r})"
            r = subprocess.run(cmd_base + ["-e", code], capture_output=True, text=True,
                               timeout=15, env=env)
            if r.returncode != 0 or r.stdout != "":
                print(
                    f"[FAIL] malformed bytecode case {name!r}: rc={r.returncode}\n"
                    f"STDOUT:\n{r.stdout}\nSTDERR:\n{r.stderr}",
                    file=sys.stderr,
                )
                sys.exit(1)
    print(f"[OK] malformed bytecode negative suite ({len(cases)}/{len(cases)} rejected cleanly)")


if __name__ == "__main__":
    main()
