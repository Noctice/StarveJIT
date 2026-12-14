#!/usr/bin/env python3
"""StarveJIT Verifier #4: Structured Grammar-Based Differential Lua 5.1 Fuzzer.

Generates diverse, adversarial Lua 5.1 programs across 22 grammar families:
  1. Polymorphic SJPIC dispatch (warmed monomorphic -> multi-way hub -> closures,
     C funcs, __call tables, non-callables inside pcall, GC anchor churn)
  2. Polymorphic OOP method dispatch (obj:act() across SJShape classes, __index
     chains, __call fields, nil/primitive method fields inside pcall)
  3. Deep tail calls & recursion (BC_CALLT, BC_CALLMT, varargs, mutual tail,
     pcall recursion near LUAI_MAXCALLS)
  4. Coroutines (yield in hot loops, polymorphic resume, erroring coroutines,
     nested coroutine.wrap)
  5. debug.* & GC mid-trace (debug.setupvalue, debug.setmetatable, debug.sethook,
     debug.getlocal/setlocal, collectgarbage('collect'/'step'))
  6. SJShape & table mutation storms (shaped constructors, key deletion/re-add,
     metatable swaps, pairs/next iteration, table.sort)
  7. table.remove & high-FPR k64 / IR_RETF cold-stub workloads
  8. xpcall + metamethod error storms (__index/__newindex/__call/__add/__eq/__lt)
  9. Random expression/control-flow ASTs (multi-return, varargs, table ctors,
     string/math/table stdlib, closure upvalue capture in loops)
 10. string.dump / loadstring / setfenv / getfenv round-trips inside hot loops
 11. Polymorphic multi-exit trace trees (side traces + SJPIC hubs + trace eviction)
 12. Mixed non-function / callable / metamethod calls across hot loops & side exits
 13. Deep recursion (near LUAI_MAXCALLS) + polymorphic dispatch
 14. Trace stitch / IR_RETF + MJIT (PROTO_NOJIT) & C-function side traces
 15. Polymorphic C-closures (coroutine.wrap / stdlib) + Lua + aborting PIC child
 16. Weak tables (__mode k/v/kv) + __gc finalizers (newproxy) mid-trace
 17. Multi-return / vararg / BC_CALLM / BC_CALLMT / BC_TSETM / unpack stress
 18. Nested IR_RETF side-traces-of-side-traces
 19. Shared hot functions called both on main thread & coroutines
 20. Store-separated SJPIC hubs (kind=1 & kind=2) + closure factories
 21. Wide-frame polymorphic callees (55..110 locals) + fresh coroutines
 22. Nested-arg calls f(obj, stdlib()) + BC_FNEW closure callees + coroutines

Differential oracle compares PUC-Rio Lua 5.1 (`lua5.1`) against StarveJIT:
  - MJIT1   (default Tier-1 + Tier-2 + Verifier #1/#2 if compiled with SJ_VERIFIER)
  - MJIT0   (Tier-2 only, Win64-equivalent)
  - JOFF    (-joff ASM interpreter)
  - TIGHT   (-Omaxmcode=48 -Osizemcode=16 -Omaxtrace=64 -Ohotloop=6 -Ohotexit=2, MJIT=0)
  - HOTMJIT (-Ohotloop=4 -Ohotexit=2 -Omaxmcode=64 -Osizemcode=16, MJIT=1)
  - HOTPIC  (-Ohotloop=4 -Ohotexit=2 -Omaxmcode=64 -Osizemcode=16, MJIT=0)

Deduplicates by failure signature, delta-minimizes every finding into `--out-dir`,
and exits non-zero if any failure or reference-oracle error occurs.
"""
from __future__ import annotations

import argparse
from concurrent.futures import ProcessPoolExecutor, as_completed
import json
import os
from pathlib import Path
import random
import re
import shutil
import subprocess
import sys
import tempfile
import time


ROOT = Path(__file__).resolve().parents[2]
LUA51 = shutil.which("lua5.1") or "/usr/bin/lua5.1"
DEFAULT_SJ = str(ROOT / "build" / "verifier" / "starvejit")
REPRO_DIR = ROOT / "build" / "verifier" / "fuzz_repros"

PRELUDE = r"""
local _out = {}
local function emit(tag, ...)
  local n = select('#', ...)
  local parts = { tostring(tag) }
  for i = 1, n do
    local v = select(i, ...)
    local tv = type(v)
    if tv == "number" then
      if v ~= v then parts[#parts+1] = "nan"
      elseif v == math.huge then parts[#parts+1] = "inf"
      elseif v == -math.huge then parts[#parts+1] = "-inf"
      elseif v == 0 then parts[#parts+1] = "0"
      elseif math.floor(v) == v and math.abs(v) < 1e14 then
        parts[#parts+1] = string.format("%.0f", v)
      else
        parts[#parts+1] = string.format("%.9g", v)
      end
    elseif tv == "table" or tv == "function" or tv == "thread" or tv == "userdata" then
      parts[#parts+1] = "<" .. tv .. ">"
    else
      parts[#parts+1] = tostring(v)
    end
  end
  _out[#_out+1] = table.concat(parts, "|")
end
"""

EPILOGUE = r"""
print(table.concat(_out, "\n"))
"""


# ---------------------------------------------------------------------------
# Generator 1: Direct polymorphic SJPIC hub promotion + non-callable / __call / GC churn
# ---------------------------------------------------------------------------
def gen_sjpic_hub_storm(rng: random.Random, idx: int) -> str:
    n_distinct_protos = rng.randint(2, 5)
    n_same_proto_cls = rng.randint(2, 7)
    warm_reps = rng.randint(15, 70)
    poly_reps = rng.randint(8, 30)
    bad_reps = rng.randint(8, 25)
    gc_mid = rng.random() < 0.70
    use_tail = rng.random() < 0.45
    use_vararg = rng.random() < 0.45

    lines = [f"do -- pic_hub_{idx}"]
    lines.append("  local fns = {}")
    # Distinct Lua prototypes (so SJPIC promotes past 1-entry to real hash hub!)
    for p in range(n_distinct_protos):
        lines.append(f"  local function fp{p}(x) return (x or 0) * {p+2} + {p*7+1} end")
        lines.append(f"  fns[#fns+1] = fp{p}")
    # Multiple closures sharing same proto with upvalues (triggers SJPIC_SAME_CLOSURE_MAX!)
    lines.append("  local function mk(k)")
    lines.append("    local u = k * 5 + 1")
    if use_tail:
        lines.append("    local function leaf(x) return (x or 0) + u end")
        lines.append("    return function(x) u = (u + 1) % 89; return leaf(x) end")
    else:
        lines.append("    return function(x) u = (u + k) % 97; return (x or 0) + u end")
    lines.append("  end")
    lines.append(f"  for k = 1, {n_same_proto_cls} do fns[#fns+1] = mk(k) end")
    # C functions
    lines.append("  fns[#fns+1] = math.abs")
    lines.append("  fns[#fns+1] = function(x) return tonumber(x) or 0 end")
    # Callable tables (__call)
    lines.append("  local call_mt = { __call = function(self, x) return (x or 0) + self.v end }")
    lines.append("  local call_t1 = setmetatable({ v = 13 }, call_mt)")
    lines.append("  local call_t2 = setmetatable({ v = 29 }, call_mt)")
    # Non-callable values (numbers, bools, nil, strings, plain table)
    bad_vals = rng.sample(["nil", "false", "true", "42", "'str'", "{}"], k=rng.randint(2, 4))

    # Direct hot caller WITHOUT pcall inside the call expression, wrapped in pcall around the batch!
    if use_vararg:
        lines.append("  local function run_batch(arr, n)")
        lines.append("    local s = 0")
        lines.append("    for i = 1, n do")
        lines.append("      local f = arr[i]")
        lines.append("      local r = f(i % 17, 1, 2)")
        lines.append("      s = (s + (r or 0)) % 1000003")
        lines.append("    end")
        lines.append("    return s")
        lines.append("  end")
    else:
        lines.append("  local function run_batch(arr, n)")
        lines.append("    local s = 0")
        lines.append("    for i = 1, n do")
        lines.append("      local f = arr[i]")
        lines.append("      local r = f(i % 19)")
        lines.append("      s = (s + (r or 0)) % 1000003")
        lines.append("    end")
        lines.append("    return s")
        lines.append("  end")

    # Stage 1: Warm root trace on fns[1], then promote SJPIC hub on fns[2..#fns]
    lines.append("  local total, errs = 0, 0")
    lines.append(f"  local w1 = {{}}; for i = 1, {warm_reps} do w1[i] = fns[1] end")
    lines.append(f"  total = (total + run_batch(w1, {warm_reps})) % 1000003")
    lines.append("  for fi = 2, #fns do")
    lines.append(f"    local wb = {{}}; for i = 1, {poly_reps} do wb[i] = fns[fi] end")
    lines.append(f"    total = (total + run_batch(wb, {poly_reps})) % 1000003")
    lines.append("  end")
    if gc_mid:
        # Drop half the closures and GC to exercise SJPIC dead-anchor compaction!
        lines.append("  fns[3] = mk(99); collectgarbage('collect')")
    # Stage 2: Feed __call tables through the SAME warmed SJPIC guard!
    lines.append(f"  local wc = {{}}; for i = 1, {poly_reps} do wc[i] = (i % 2 == 0) and call_t1 or call_t2 end")
    lines.append(f"  total = (total + run_batch(wc, {poly_reps})) % 1000003")
    # Stage 3: Feed non-callable values repeatedly through the SAME warmed SJPIC guard inside pcall!
    lines.append("  local bads = { " + ", ".join(bad_vals) + " }")
    lines.append(f"  for bi = 1, #bads do")
    lines.append(f"    local bad_arr = {{ fns[1], fns[1], bads[bi] }}")
    lines.append(f"    for rep = 1, {bad_reps} do")
    lines.append("      local ok, v = pcall(run_batch, bad_arr, 3)")
    lines.append("      if ok then total = (total + v) % 1000003 else errs = errs + 1 end")
    lines.append("    end")
    lines.append("  end")
    # Stage 4: One more valid sweep after errors
    lines.append("  local mix = {}")
    lines.append(f"  for i = 1, {warm_reps} do mix[i] = fns[((i - 1) % #fns) + 1] end")
    lines.append(f"  total = (total + run_batch(mix, {warm_reps})) % 1000003")
    lines.append(f"  emit('ph{idx}', total, errs)")
    lines.append("end")
    return "\n".join(lines)


# ---------------------------------------------------------------------------
# Generator 2: Polymorphic OOP method dispatch (obj:act() across SJShape classes)
# ---------------------------------------------------------------------------
def gen_oop_method_dispatch(rng: random.Random, idx: int) -> str:
    n_classes = rng.randint(4, 9)
    n_inst = rng.randint(30, 80)
    bad_method = rng.random() < 0.70
    call_tbl_method = rng.random() < 0.70

    lines = [f"do -- oop_{idx}"]
    lines.append("  local classes = {}")
    for c in range(n_classes):
        lines.append(f"  local C{c} = {{}}")
        lines.append(f"  C{c}.__index = C{c}")
        lines.append(f"  function C{c}:act(x) self.acc = (self.acc + x + {c*3+1}) % 99991; return self.acc end")
        lines.append(f"  classes[#classes+1] = C{c}")
    if call_tbl_method:
        lines.append("  local Ccall = {}; Ccall.__index = Ccall")
        lines.append("  Ccall.act = setmetatable({ bonus = 41 }, { __call = function(m, self, x) self.acc = (self.acc + x + m.bonus) % 99991; return self.acc end })")
        lines.append("  classes[#classes+1] = Ccall")
    lines.append("  local objs = {}")
    lines.append(f"  for i = 1, {n_inst} do")
    lines.append("    local cls = classes[((i - 1) % #classes) + 1]")
    lines.append("    objs[i] = setmetatable({ acc = i, tag = 'o'..(i%5) }, cls)")
    lines.append("  end")
    lines.append("  local function tick(list, n)")
    lines.append("    local s = 0")
    lines.append("    for i = 1, n do")
    lines.append("      s = (s + list[i]:act(i)) % 1000003")
    lines.append("    end")
    lines.append("    return s")
    lines.append("  end")
    lines.append("  local sum, errs = 0, 0")
    # Warm monomorphic first, then full polymorphic list
    lines.append("  local mono = {}; for i = 1, 60 do mono[i] = objs[1] end")
    lines.append("  sum = (sum + tick(mono, 60)) % 1000003")
    lines.append("  for r = 1, 8 do sum = (sum + tick(objs, #objs)) % 1000003 end")
    if bad_method:
        bad_v = rng.choice(["nil", "123", "true", "{}"])
        lines.append(f"  local bad_obj = setmetatable({{ acc = 0, act = {bad_v} }}, classes[1])")
        lines.append("  local bad_list = { objs[1], objs[2], bad_obj }")
        lines.append("  for r = 1, 20 do")
        lines.append("    local ok, v = pcall(tick, bad_list, 3)")
        lines.append("    if ok then sum = (sum + v) % 1000003 else errs = errs + 1 end")
        lines.append("  end")
    lines.append(f"  emit('oop{idx}', sum, errs)")
    lines.append("end")
    return "\n".join(lines)


# ---------------------------------------------------------------------------
# Generator 3: Tail calls & recursion (BC_CALLT / BC_CALLMT / vararg / pcall)
# ---------------------------------------------------------------------------
def gen_tailcall_and_recursion(rng: random.Random, idx: int) -> str:
    depth_tail = rng.randint(400, 1400)
    depth_rec = rng.randint(30, 80)
    use_vararg = rng.random() < 0.65
    lines = [f"do -- tailrec_{idx}"]
    lines.append("  local a, b")
    if use_vararg:
        lines.append("  local function id(...) return ... end")
        lines.append("  function a(n, acc, ...)")
        lines.append("    if n <= 0 then return acc, select('#', ...) end")
        lines.append("    if n % 2 == 0 then return b(n - 1, (acc + n) % 99991, id(...)) end")
        lines.append("    return a(n - 1, (acc + 3) % 99991, ...)")
        lines.append("  end")
        lines.append("  function b(n, acc, ...)")
        lines.append("    if n <= 0 then return acc + 1, select('#', ...) end")
        lines.append("    return a(n - 1, (acc + n * 2) % 99991, ...)")
        lines.append("  end")
        lines.append(f"  local r1, c1 = a({depth_tail}, 0, 10, 20, 30)")
    else:
        lines.append("  function a(n, acc)")
        lines.append("    if n <= 0 then return acc end")
        lines.append("    return b(n - 1, (acc + n) % 99991)")
        lines.append("  end")
        lines.append("  function b(n, acc)")
        lines.append("    if n <= 0 then return acc + 7 end")
        lines.append("    return a(n - 1, (acc + 5) % 99991)")
        lines.append("  end")
        lines.append(f"  local r1, c1 = a({depth_tail}, 0), 0")
    lines.append("  local function non_tail(n)")
    lines.append("    if n <= 0 then return 1 end")
    lines.append("    return (non_tail(n - 1) + n) % 65521")
    lines.append("  end")
    lines.append(f"  local r2 = non_tail({depth_rec})")
    lines.append("  local function pc_rec(n)")
    lines.append("    if n <= 0 then return 7 end")
    lines.append("    local ok, v = pcall(pc_rec, n - 1)")
    lines.append("    return ok and (v + 1) or -1")
    lines.append("  end")
    lines.append("  local r3 = pc_rec(25)")
    lines.append(f"  emit('tc{idx}', r1, c1, r2, r3)")
    lines.append("end")
    return "\n".join(lines)


# ---------------------------------------------------------------------------
# Generator 4: Coroutines yielding inside hot traced loops & polymorphic resume
# ---------------------------------------------------------------------------
def gen_coroutines(rng: random.Random, idx: int) -> str:
    n_steps = rng.randint(80, 180)
    throw_at_end = rng.random() < 0.55
    lines = [f"do -- coro_{idx}"]
    lines.append("  local fns = {")
    lines.append("    function(x) return x + 1 end,")
    lines.append("    function(x) return x * 2 end,")
    lines.append("    setmetatable({}, { __call = function(_, x) return x + 5 end }),")
    lines.append("  }")
    lines.append("  local co = coroutine.create(function(lim)")
    lines.append("    local acc = 0")
    lines.append("    for i = 1, lim do")
    lines.append("      local f = fns[(i % #fns) + 1]")
    lines.append("      acc = (acc + f(i)) % 100003")
    lines.append("      if i % 7 == 0 then")
    lines.append("        local inc = coroutine.yield(acc)")
    lines.append("        acc = (acc + (inc or 0)) % 100003")
    lines.append("      end")
    lines.append("    end")
    if throw_at_end:
        lines.append("    error('coro_done_' .. acc)")
    else:
        lines.append("    return acc")
    lines.append("  end)")
    lines.append(f"  local ok, v = coroutine.resume(co, {n_steps})")
    lines.append("  local yields, last = 0, 0")
    lines.append("  while ok and coroutine.status(co) ~= 'dead' do")
    lines.append("    yields = yields + 1; last = v or 0")
    lines.append("    ok, v = coroutine.resume(co, yields % 11)")
    lines.append("  end")
    lines.append("  local dead_ok = coroutine.resume(co)")
    lines.append(f"  emit('co{idx}', ok, type(v) == 'string' and (v:find('coro_done_', 1, true) ~= nil) or v, yields, last, dead_ok)")
    lines.append("end")
    return "\n".join(lines)


# ---------------------------------------------------------------------------
# Generator 5: debug.setupvalue / debug.sethook / debug.setlocal + GC mid-loop
# ---------------------------------------------------------------------------
def gen_debug_and_gc(rng: random.Random, idx: int) -> str:
    do_setupval = rng.random() < 0.85
    do_sethook = rng.random() < 0.50
    do_setlocal = rng.random() < 0.55
    iters = rng.randint(120, 260)

    lines = [f"do -- dbggc_{idx}"]
    lines.append("  local base_u = 10")
    lines.append("  local function reader(x) return x + base_u end")
    lines.append("  local sum, hook_hits = 0, 0")
    if do_sethook:
        lines.append("  local function hk() hook_hits = hook_hits + 1 end")
    if do_setlocal:
        lines.append("  local function mut_loc(a)")
        lines.append("    local b = a * 2")
        lines.append("    if a % 31 == 0 then debug.setlocal(1, 2, b + 5) end")
        lines.append("    return b")
        lines.append("  end")
    lines.append(f"  for i = 1, {iters} do")
    lines.append("    sum = (sum + reader(i)) % 999983")
    if do_setlocal:
        lines.append("    sum = (sum + mut_loc(i)) % 999983")
    if do_setupval:
        lines.append("    if i == 70 or i == 110 then debug.setupvalue(reader, 1, i) end")
    lines.append("    if i == 85 then")
    lines.append("      local tmp = {}; for j = 1, 80 do tmp[j] = { a = j, b = 's' .. j } end")
    lines.append("      tmp = nil; collectgarbage('collect')")
    lines.append("    end")
    if do_sethook:
        lines.append("    if i == 95 then debug.sethook(hk, '', 40) end")
        lines.append("    if i == 108 then debug.sethook() end")
    lines.append("  end")
    if do_sethook:
        lines.append("  debug.sethook()")
    lines.append(f"  emit('dbg{idx}', sum, base_u, hook_hits > 0)")
    lines.append("end")
    return "\n".join(lines)


# ---------------------------------------------------------------------------
# Generator 6: SJShape table transitions, deletions, mt swaps, pairs/next, sort
# ---------------------------------------------------------------------------
def gen_sjshape_and_mt(rng: random.Random, idx: int) -> str:
    n_objs = rng.randint(40, 130)
    do_sort = rng.random() < 0.60
    lines = [f"do -- shape_{idx}"]
    lines.append("  local mt_a = { __index = { extra = 19, flag = true } }")
    lines.append("  local mt_b = { __index = function(t, k) if k == 'extra' then return 31 end end }")
    lines.append("  local objs = {}")
    lines.append(f"  for i = 1, {n_objs} do")
    lines.append("    local o = { x = i, y = i * 2, z = i * 3, name = 'e' .. (i % 9) }")
    lines.append("    if i % 3 == 0 then o.tag = 'm' end")
    lines.append("    if i % 5 == 0 then setmetatable(o, mt_a) end")
    lines.append("    objs[i] = o")
    lines.append("  end")
    lines.append("  local s = 0")
    lines.append("  for round = 1, 3 do")
    lines.append("    for i = 1, #objs do")
    lines.append("      local o = objs[i]")
    lines.append("      s = (s + (o.x or 0) + (o.y or 0) + (o.extra or 0)) % 1000003")
    lines.append("      if round == 2 and i % 4 == 0 then o.y = nil; o.w = i end")
    lines.append("      if round == 2 and i % 5 == 0 then setmetatable(o, mt_b) end")
    lines.append("      if i % 13 == 0 then")
    lines.append("        local kcnt = 0; for k, v in pairs(o) do kcnt = kcnt + 1 end")
    lines.append("        s = (s + kcnt) % 1000003")
    lines.append("      end")
    lines.append("    end")
    lines.append("  end")
    if do_sort:
        lines.append("  table.sort(objs, function(a, b) return (a.x % 17) < (b.x % 17) or ((a.x % 17) == (b.x % 17) and a.x < b.x) end)")
        lines.append("  s = (s + objs[1].x + objs[#objs].x) % 1000003")
    lines.append(f"  emit('sh{idx}', s)")
    lines.append("end")
    return "\n".join(lines)


# ---------------------------------------------------------------------------
# Generator 7: table.remove + high-FPR FP constants + inlined calls (k64 + cold stubs)
# ---------------------------------------------------------------------------
def gen_table_remove_and_k64(rng: random.Random, idx: int) -> str:
    arr_sz = rng.randint(80, 170)
    c1 = rng.choice([0.125, 0.375, 1.25, 2.5, 3.125, 0.0625])
    c2 = rng.choice([0.25, 0.75, 1.5, 4.25, 0.5, 1.75])
    pos_expr = rng.choice(["1", "math.floor(#t / 2)", "(step % 3 == 0) and 1 or #t"])
    lines = [f"do -- tremk64_{idx}"]
    lines.append("  local t = {}")
    lines.append(f"  for i = 1, {arr_sz} do t[i] = i * 3 + 1 end")
    lines.append("  local rsum = 0")
    lines.append("  local g1, g2, g3, g4, g5, g6 = 1, 2, 3, 4, 5, 6")
    lines.append(f"  for step = 1, {arr_sz - 20} do")
    lines.append(f"    local v = table.remove(t, {pos_expr})")
    lines.append("    rsum = (rsum + v * step) % 1000003")
    lines.append("    g1 = g1 + 1; g2 = g2 + 2; g3 = g3 + 3; g4 = g4 + 4; g5 = g5 + 5; g6 = g6 + 6")
    lines.append("  end")
    lines.append(f"  local function helper(x) return x * {c1} + {c2} end")
    lines.append("  local a1,a2,a3,a4,a5,a6,a7,a8 = 1.5,2.5,3.5,4.5,5.5,6.5,7.5,8.5")
    lines.append("  local b1,b2,b3,b4,b5,b6,b7,b8 = 0.5,1.25,2.25,3.25,4.25,5.25,6.25,7.25")
    lines.append("  local fsum = 0")
    lines.append("  for i = 1, 140 do")
    lines.append("    local u = helper(i)")
    lines.append(f"    a1 = a1 + u * {c1} - {c2}; a2 = a2 + a1 * 0.25 + {c1}")
    lines.append(f"    a3 = a3 + u - {c1}; a4 = a4 + a2 * 0.125 + {c2}")
    lines.append(f"    a5 = a5 + a3 * 0.25 - {c2}; a6 = a6 + a4 * 0.5 + {c1}")
    lines.append(f"    a7 = a7 + a5 * 0.25 - {c1}; a8 = a8 + a6 * 0.125 + {c2}")
    lines.append(f"    b1 = b1 + a7 * 0.0625 + {c1}; b2 = b2 + b1 * 0.25 - {c2}")
    lines.append(f"    b3 = b3 + a8 * 0.0625 + {c2}; b4 = b4 + b2 * 0.25 - {c1}")
    lines.append(f"    b5 = b5 + b3 * 0.5 + {c1}; b6 = b6 + b4 * 0.25 - {c2}")
    lines.append(f"    b7 = b7 + b5 * 0.25 + {c2}; b8 = b8 + b6 * 0.125 - {c1}")
    lines.append("    if i % 17 == 0 then fsum = fsum + (b7 + b8) * 0.0625 end")
    lines.append("  end")
    lines.append(f"  emit('tk{idx}', #t, t[1], t[#t], rsum, g1+g2+g3+g4+g5+g6, math.floor(fsum))")
    lines.append("end")
    return "\n".join(lines)


# ---------------------------------------------------------------------------
# Generator 8: xpcall + metamethod error storms
# ---------------------------------------------------------------------------
def gen_xpcall_metamethod_storm(rng: random.Random, idx: int) -> str:
    iters = rng.randint(100, 220)
    lines = [f"do -- xpmm_{idx}"]
    lines.append("  local mm_tbl = setmetatable({}, {")
    lines.append("    __index = function(t, k) if k == 'boom' then error('idx_boom') end; return 7 end,")
    lines.append("    __call = function(t, x) if x % 19 == 0 then error('call_boom') end; return x * 3 end,")
    lines.append("    __add = function(a, b) if b == 13 then error('add_boom') end; return b + 100 end,")
    lines.append("  })")
    lines.append("  local function errh(e) return 'E:' .. (tostring(e):match('[a-z_]+_boom') or 'other') end")
    lines.append("  local okc, errc, acc = 0, 0, 0")
    lines.append(f"  for i = 1, {iters} do")
    lines.append("    local mode = i % 4")
    lines.append("    local ok, res = xpcall(function()")
    lines.append("      if mode == 0 then return mm_tbl(i)")
    lines.append("      elseif mode == 1 then return mm_tbl[i % 11 == 0 and 'boom' or 'ok']")
    lines.append("      elseif mode == 2 then return mm_tbl + (i % 20)")
    lines.append("      else local x = (i % 9 == 0) and 123 or mm_tbl; return x(i) end")
    lines.append("    end, errh)")
    lines.append("    if ok then okc = okc + 1; acc = (acc + (res or 0)) % 999983")
    lines.append("    else errc = errc + 1; acc = (acc + #res) % 999983 end")
    lines.append("  end")
    lines.append(f"  emit('xp{idx}', okc, errc, acc)")
    lines.append("end")
    return "\n".join(lines)


# ---------------------------------------------------------------------------
# Generator 9: Random expression / control-flow / stdlib / multi-return AST
# ---------------------------------------------------------------------------
def gen_random_ast(rng: random.Random, idx: int) -> str:
    n_stmts = rng.randint(5, 11)
    iters = rng.randint(90, 200)
    vars_list = ["v1", "v2", "v3", "v4"]

    def rand_num_expr(depth: int) -> str:
        if depth <= 0 or rng.random() < 0.45:
            return rng.choice(vars_list + ["i", "1", "2", "3", "7", "0.5", "-2"])
        op = rng.choice(["+", "-", "*", "%"])
        a = rand_num_expr(depth - 1)
        b = rand_num_expr(depth - 1)
        if op == "%":
            return f"(({a}) % (math.abs(math.floor({b})) + 1))"
        return f"(({a}) {op} ({b}))"

    lines = [f"do -- ast_{idx}"]
    lines.append("  local v1, v2, v3, v4 = 1, 2, 3, 4")
    lines.append("  local sbuf = 'abcdef0123456789'")
    lines.append("  local bag = {}")
    lines.append("  local function multi(a, b) return a + 1, b * 2, (a + b) % 13 end")
    lines.append(f"  for i = 1, {iters} do")
    for _ in range(n_stmts):
        kind = rng.choice(["assign", "branch", "multi", "str", "tbl_ctor", "closure_cap"])
        dst = rng.choice(vars_list)
        if kind == "assign":
            lines.append(f"    {dst} = ({rand_num_expr(2)}) % 65521")
        elif kind == "branch":
            cmp_op = rng.choice(["<", "<=", "==", "~="])
            v_a, v_b = rng.sample(vars_list, 2)
            lines.append(f"    if {v_a} {cmp_op} {v_b} then {dst} = ({dst} + i) % 65521 else {dst} = ({dst} + 3) % 65521 end")
        elif kind == "multi":
            lines.append("    local m1, m2, m3 = multi(v1, v2)")
            lines.append(f"    {dst} = ({dst} + m1 + m2 + m3) % 65521")
        elif kind == "str":
            lines.append("    local sub = string.sub(sbuf, (i % 8) + 1, (i % 8) + 5)")
            lines.append(f"    {dst} = ({dst} + (string.byte(sub, 1) or 0) + #sub) % 65521")
        elif kind == "tbl_ctor":
            lines.append("    local tmp = { i, multi(v3, v4) }")
            lines.append(f"    {dst} = ({dst} + #tmp + (tmp[2] or 0) + (tmp[4] or 0)) % 65521")
        elif kind == "closure_cap":
            lines.append("    local cap = i % 11")
            lines.append("    bag[(i % 12) + 1] = function(z) return z + cap end")
            lines.append(f"    {dst} = ({dst} + bag[(i % 12) + 1](v1 % 19)) % 65521")
    lines.append("  end")
    lines.append(f"  emit('ast{idx}', math.floor(v1), math.floor(v2), math.floor(v3), math.floor(v4))")
    lines.append("end")
    return "\n".join(lines)


# ---------------------------------------------------------------------------
# Generator 10: string.dump / loadstring / setfenv / getfenv inside hot loops
# ---------------------------------------------------------------------------
def gen_dump_and_env(rng: random.Random, idx: int) -> str:
    strip = rng.choice([False, True])
    lines = [f"do -- dumpenv_{idx}"]
    lines.append("  local function template(x)")
    lines.append("    local s = 0")
    lines.append("    for i = 1, 20 do s = s + i * K + x end")
    lines.append("    return s")
    lines.append("  end")
    lines.append(f"  local bc = string.dump(template, {str(strip).lower()})")
    lines.append("  local sum = 0")
    lines.append("  for i = 1, 60 do")
    lines.append("    local f = assert(loadstring(bc))")
    lines.append("    setfenv(f, { K = (i % 7) + 1 })")
    lines.append("    sum = (sum + f(i)) % 1000003")
    lines.append("    assert(getfenv(f).K == (i % 7) + 1)")
    lines.append("  end")
    lines.append(f"  emit('de{idx}', sum)")
    lines.append("end")
    return "\n".join(lines)


# ---------------------------------------------------------------------------
# Generator 11: Multi-exit trace tree + SJPIC + tight MCode eviction pressure
# ---------------------------------------------------------------------------
def gen_trace_tree_eviction(rng: random.Random, idx: int) -> str:
    n_branches = rng.randint(6, 12)
    lines = [f"do -- tree_{idx}"]
    lines.append("  local handlers = {}")
    for b in range(n_branches):
        lines.append(f"  handlers[{b+1}] = function(x, y) local t = {{ a = x + {b}, b = y * {(b%3)+1} }}; return t.a + t.b end")
    lines.append("  local function dispatch(k, x, y)")
    lines.append("    local h = handlers[k]")
    lines.append("    if h then return h(x, y) end")
    lines.append("    return -1")
    lines.append("  end")
    lines.append("  local acc = 0")
    lines.append("  for phase = 1, 4 do")
    lines.append(f"    for k = 1, {n_branches} do")
    lines.append("      for i = 1, 35 do")
    lines.append("        acc = (acc + dispatch(k, i, phase)) % 1000003")
    lines.append("      end")
    lines.append("    end")
    lines.append("    if phase == 2 then")
    lines.append("      handlers[2] = function(x, y) return x * 3 - y end")
    lines.append("      collectgarbage('collect')")
    lines.append("    end")
    lines.append("  end")
    lines.append(f"  emit('tr{idx}', acc)")
    lines.append("end")
    return "\n".join(lines)


# ---------------------------------------------------------------------------
# Generator 12: Mixed SJPIC + same-proto closure cap + non-func at cap exit!
# ---------------------------------------------------------------------------
def gen_pic_mixed_types_at_exit(rng: random.Random, idx: int) -> str:
    """Tests polymorphic call site with 1) closures exceeding SJPIC_SAME_CLOSURE_MAX,
    2) distinct functions, 3) __call userdata/tables, 4) non-callables, interleaved
    in the SAME hot trace so side-exit guards see arbitrary TValue tags."""
    n_same = rng.randint(5, 10)
    n_dist = rng.randint(2, 4)
    reps_each = rng.randint(15, 40)
    lines = [f"do -- picmix_{idx}"]
    lines.append("  local function make_c(k) local c = k; return function(x) return x + c end end")
    lines.append("  local items = {}")
    for d in range(n_dist):
        lines.append(f"  items[#items+1] = function(x) return x * {d+2} + {d} end")
    lines.append(f"  for k = 1, {n_same} do items[#items+1] = make_c(k) end")
    # Also add a newproxy userdata with __call, table with __call, and non-callables!
    lines.append("  local u = newproxy(true); getmetatable(u).__call = function(_, x) return x + 77 end")
    lines.append("  local t_call = setmetatable({}, { __call = function(_, x) return x + 55 end })")
    lines.append("  local t_nocall = {}")
    lines.append("  local nonfuncs = { u, t_call, t_nocall, 0, false, true, nil, 'abc' }")
    lines.append("  local function loop_call(fn, n)")
    lines.append("    local s = 0")
    lines.append("    for i = 1, n do s = (s + fn(i)) % 1000003 end")
    lines.append("    return s")
    lines.append("  end")
    lines.append("  local tot, ec = 0, 0")
    lines.append("  for _, fn in ipairs(items) do")
    lines.append(f"    tot = (tot + loop_call(fn, {reps_each})) % 1000003")
    lines.append("  end")
    lines.append("  for k = 1, 8 do")
    lines.append("    local x = nonfuncs[k]")
    lines.append(f"    for r = 1, {reps_each} do")
    lines.append("      local ok, v = pcall(loop_call, x, 3)")
    lines.append("      if ok then tot = (tot + v) % 1000003 else ec = ec + 1 end")
    lines.append("    end")
    lines.append("  end")
    lines.append(f"  emit('pm{idx}', tot, ec)")
    lines.append("end")
    return "\n".join(lines)


# ---------------------------------------------------------------------------
# Generator 13: Deep recursion (near LUAI_MAXCALLS) + polymorphic dispatch
# ---------------------------------------------------------------------------
def gen_deep_recursion_poly(rng: random.Random, idx: int) -> str:
    """Combines deep non-tail recursion (activating G->sj_deep_active /
    asm_calldepth_check) with hot polymorphic loops & SJPIC call sites."""
    target_depth = rng.randint(140, 188)
    warm_n = rng.randint(30, 80)
    lines = [f"do -- deeppoly_{idx}"]
    lines.append("  local ops = {")
    lines.append("    function(x) local function g(y) return y + 1 end; return g(x) end,")
    lines.append("    function(x) local function g(y) return y * 2 end; return g(x) end,")
    lines.append("    function(x) local function g(y) return y + 7 end; return g(x) end,")
    lines.append("    function(x) return x + 11 end,")
    lines.append("  }")
    # Root trace whose snap[0] is a polymorphic call + calls inner Lua frame (sj_max_fdepth > 0)
    lines.append("  local function hot_poly(fn, n)")
    lines.append("    local s = 0")
    lines.append("    for i = 1, n do")
    lines.append("      s = (s + fn(i % 13)) % 1000003")
    lines.append("    end")
    lines.append("    return s")
    lines.append("  end")
    # Warm at shallow depth to compile root trace + SJPIC hub
    lines.append("  local tot = 0")
    lines.append(f"  tot = (tot + hot_poly(ops[1], {warm_n})) % 1000003")
    lines.append(f"  tot = (tot + hot_poly(ops[2], {warm_n})) % 1000003")
    lines.append(f"  tot = (tot + hot_poly(ops[3], {warm_n})) % 1000003")
    # Now recurse deeply and invoke hot_poly across ops at low call budget!
    lines.append("  local function dive(d)")
    lines.append("    if d <= 0 then")
    lines.append("      local s = 0")
    lines.append("      for k = 1, #ops do s = (s + hot_poly(ops[k], 12)) % 1000003 end")
    lines.append("      return s")
    lines.append("    end")
    lines.append("    local r = dive(d - 1)")
    lines.append("    if d % 25 == 0 then r = (r + hot_poly(ops[(d % #ops) + 1], 10)) % 1000003 end")
    lines.append("    return r")
    lines.append("  end")
    lines.append(f"  local ok, dr = pcall(dive, {target_depth})")
    lines.append("  if ok then tot = (tot + dr) % 1000003 end")
    # Also test hitting exact stack overflow cleanly inside pcall while calling hot_poly
    lines.append("  local function dive_ov(d)")
    lines.append("    if d == 195 then return hot_poly(ops[4], 5) end")
    lines.append("    return dive_ov(d + 1) + 1")
    lines.append("  end")
    lines.append("  local ok2, _ = pcall(dive_ov, 1)")
    lines.append(f"  emit('dp{idx}', tot, ok, ok2)")
    lines.append("end")
    return "\n".join(lines)


# ---------------------------------------------------------------------------
# Generator 14: Stitch / IR_RETF + MJIT (PROTO_NOJIT) & BC_FUNCC side traces
# ---------------------------------------------------------------------------
def gen_stitch_mjit_ccall_side(rng: random.Random, idx: int) -> str:
    """Exercises trace stitch (pairs) and IR_RETF returns followed by calls
    (both BC_CALL and BC_CALLM) to PROTO_NOJIT Lua functions (MJIT bridge) and
    non-FFH C functions, with unmodified locals across the stitch/return and
    periodic deopts forcing side traces starting at BC_FUNCF / BC_FUNCC."""
    use_callm = rng.random() < 0.65
    use_retf = rng.random() < 0.55
    n_iters = rng.randint(140, 260)
    deopt_mod = rng.choice([3, 4, 5, 7])
    lines = [f"do -- stmj_{idx}"]
    lines.append("  local dummy_t = { a = 1, b = 2 }")
    lines.append("  local function stitch_helper(t)")
    lines.append("    local c = 0")
    lines.append("    for k, v in pairs(t) do c = c + v end")
    lines.append("    return c")
    lines.append("  end")
    lines.append("  local function ret_pair(x) return x + 1, x + 2 end")
    # PROTO_NOJIT Lua callee (pairs() disables trace JIT -> triggers Tier-2 -> Tier-1 MJIT bridge!)
    lines.append("  local function mjit_callee(obj, a, b)")
    lines.append("    local s = 0")
    lines.append("    for k, v in pairs(obj) do s = s + v end")
    # Trigger occasional stack growth / type polymorphism / deeper call -> MJIT bridge exit!
    lines.append(f"    if (a or 0) % {deopt_mod} == 0 then")
    lines.append("      local function grow(n) if n <= 0 then return 1 else return grow(n-1) + 1 end end")
    lines.append("      return tostring(s + grow(45) + (b or 0))")
    lines.append("    end")
    lines.append("    return s + (a or 0) + (b or 0)")
    lines.append("  end")
    # Non-FFH C function target (table.concat / string.format)
    lines.append("  local function caller(obj, n)")
    lines.append("    local acc = 0")
    lines.append("    for i = 1, n do")
    lines.append("      local keep = obj")
    lines.append("      local keep_arr = obj.arr")
    if use_retf:
        lines.append("      local h = stitch_helper(dummy_t)")
    else:
        lines.append("      local h = 0; for k, v in pairs(dummy_t) do h = h + v end")
    if use_callm:
        lines.append("      local r = mjit_callee(keep, ret_pair(i + h))")
    else:
        lines.append("      local r = mjit_callee(keep, i + h, i * 2)")
    lines.append("      acc = (acc + (tonumber(r) or 0)) % 1000003")
    # Also call non-FFH C function (string.format / table.concat) with unmodified local after stitch
    lines.append("      local s2 = table.concat(keep_arr, (i % 5 == 0) and '-' or ',')")
    lines.append("      local s3 = string.format('%d:%s', i % 11, s2)")
    lines.append("      acc = (acc + #s3) % 1000003")
    lines.append("    end")
    lines.append("    return acc")
    lines.append("  end")
    lines.append("  local obj = { x = 10, y = 20, arr = { 'a', 'bb', 'ccc' } }")
    lines.append("  obj.arr = nil; local obj2 = { x = 10, y = 20 }")
    lines.append("  local obj3 = { arr = { 'p', 'qq', 'rrr' } }")
    lines.append("  local function caller2(o, arr, n)")
    lines.append("    local acc = 0")
    lines.append("    for i = 1, n do")
    lines.append("      local h = stitch_helper(dummy_t)")
    if use_callm:
        lines.append("      local r = mjit_callee(o, ret_pair(i + h))")
    else:
        lines.append("      local r = mjit_callee(o, i + h, i)")
    lines.append("      acc = (acc + (tonumber(r) or 0)) % 1000003")
    lines.append("      local s2 = table.concat(arr, (i % 4 == 0) and ':' or ',')")
    lines.append("      acc = (acc + #s2) % 1000003")
    lines.append("    end")
    lines.append("    return acc")
    lines.append("  end")
    lines.append(f"  local ans = caller2(obj2, obj3.arr, {n_iters})")
    lines.append(f"  emit('sm{idx}', ans)")
    lines.append("end")
    return "\n".join(lines)


# ---------------------------------------------------------------------------
# Generator 15: Polymorphic C-closures (coroutine.wrap / gmatch / stdlib) + Lua + aborting PIC child
# ---------------------------------------------------------------------------
def gen_pic_cclosure_and_abort(rng: random.Random, idx: int) -> str:
    """Mixes C builtins, C closures with upvalues (coroutine.wrap / string.gmatch),
    Lua functions, dynamic closures, and aborting NYI callees at the same SJPIC hub."""
    n_wraps = rng.randint(5, 9)
    n_reps = rng.randint(15, 35)
    lines = [f"do -- picc_{idx}"]
    lines.append("  local fns = {}")
    # Distinct C functions (no upvalues)
    lines.append("  fns[#fns+1] = math.abs")
    lines.append("  fns[#fns+1] = math.floor")
    lines.append("  fns[#fns+1] = math.ceil")
    # Distinct Lua protos
    lines.append("  fns[#fns+1] = function(x) return x + 3 end")
    lines.append("  fns[#fns+1] = function(x) return x * 2 + 1 end")
    # Aborting (NYI) Lua callee to trigger LJ_TRLINK_INTERP behind PIC stub (lj_trace.c:2180)
    lines.append("  local nyi_t = { a = 1, b = 2 }")
    lines.append("  fns[#fns+1] = function(x) local c = 0; for k,v in pairs(nyi_t) do c = c + v end; return x + c end")
    # Many coroutine.wrap C-closures (C closures WITH upvalues sharing ffid!)
    lines.append(f"  for k = 1, {n_wraps} do")
    lines.append("    fns[#fns+1] = coroutine.wrap(function(x)")
    lines.append("      while true do x = coroutine.yield((x or 0) + k) end")
    lines.append("    end)")
    lines.append("  end")
    # Dynamic Lua closures with upvalues exceeding SJPIC_SAME_CLOSURE_MAX
    lines.append("  local function mk_cl(k) local u = k * 7; return function(x) u = (u + 1) % 53; return x + u end end")
    lines.append("  for k = 1, 7 do fns[#fns+1] = mk_cl(k) end")
    lines.append("  local function dispatch_loop(arr, n)")
    lines.append("    local s = 0")
    lines.append("    for i = 1, n do")
    lines.append("      local f = arr[i]")
    lines.append("      s = (s + (f(i % 17) or 0)) % 1000003")
    lines.append("    end")
    lines.append("    return s")
    lines.append("  end")
    # Warm on fns[1], then feed every class in turn, then interleaved
    lines.append("  local tot = 0")
    lines.append("  for fi = 1, #fns do")
    lines.append(f"    local b = {{}}; for i = 1, {n_reps} do b[i] = fns[fi] end")
    lines.append(f"    tot = (tot + dispatch_loop(b, {n_reps})) % 1000003")
    lines.append("  end")
    lines.append("  local mix = {}")
    lines.append("  for i = 1, 120 do mix[i] = fns[((i - 1) % #fns) + 1] end")
    lines.append("  tot = (tot + dispatch_loop(mix, 120)) % 1000003")
    lines.append(f"  emit('pc{idx}', tot)")
    lines.append("end")
    return "\n".join(lines)


# ---------------------------------------------------------------------------
# Generator 16: Weak tables (__mode k/v/kv) + __gc finalizers (newproxy) mid-trace
# ---------------------------------------------------------------------------
def gen_weak_and_finalizers(rng: random.Random, idx: int) -> str:
    mode = rng.choice(["k", "v", "kv"])
    iters = rng.randint(90, 180)
    lines = [f"do -- weakgc_{idx}"]
    lines.append(f"  local wt = setmetatable({{}}, {{ __mode = '{mode}' }})")
    lines.append("  local alive = {}")
    lines.append("  local fin_count = 0")
    lines.append("  local proto_u = newproxy(true)")
    lines.append("  getmetatable(proto_u).__gc = function() fin_count = fin_count + 1 end")
    lines.append("  local sum = 0")
    lines.append(f"  for i = 1, {iters} do")
    lines.append("    local k = { id = i }")
    lines.append("    local v = { val = i * 3 }")
    lines.append("    wt[k] = v")
    lines.append("    if i % 4 == 0 then alive[#alive+1] = k; alive[#alive+1] = v end")
    lines.append("    local u = newproxy(proto_u)")
    lines.append("    sum = (sum + (wt[k] and wt[k].val or 0)) % 1000003")
    lines.append("    if i % 37 == 0 then collectgarbage('collect') end")
    lines.append("  end")
    lines.append("  collectgarbage('collect'); collectgarbage('collect')")
    lines.append("  local kept = 0")
    lines.append("  for k, v in pairs(wt) do kept = kept + 1 end")
    lines.append(f"  emit('wg{idx}', sum, kept >= 1, fin_count > 0)")
    lines.append("end")
    return "\n".join(lines)


# ---------------------------------------------------------------------------
# Generator 17: Multi-return / vararg / BC_CALLM / BC_CALLMT / BC_TSETM / unpack
# ---------------------------------------------------------------------------
def gen_multiret_vararg_storm(rng: random.Random, idx: int) -> str:
    iters = rng.randint(80, 180)
    lines = [f"do -- mret_{idx}"]
    lines.append("  local function ret_n(k)")
    lines.append("    local m = k % 5")
    lines.append("    if m == 0 then return")
    lines.append("    elseif m == 1 then return k")
    lines.append("    elseif m == 2 then return k, k + 1")
    lines.append("    elseif m == 3 then return k, k + 1, k + 2, k + 3")
    lines.append("    else return k, k + 1, k + 2, k + 3, k + 4, k + 5 end")
    lines.append("  end")
    lines.append("  local function sum_v(...)")
    lines.append("    local n = select('#', ...)")
    lines.append("    local s = n * 17")
    lines.append("    for j = 1, n do s = s + (select(j, ...) or 0) end")
    lines.append("    return s")
    lines.append("  end")
    lines.append("  local function tail_m(k) return sum_v(ret_n(k)) end")
    lines.append("  local acc = 0")
    lines.append(f"  for i = 1, {iters} do")
    lines.append("    local t = { 10, ret_n(i) }")
    lines.append("    local a = sum_v(unpack(t))")
    lines.append("    local b = tail_m(i)")
    lines.append("    acc = (acc + a + b + #t) % 1000003")
    lines.append("  end")
    lines.append(f"  emit('mr{idx}', acc)")
    lines.append("end")
    return "\n".join(lines)


# ---------------------------------------------------------------------------
# Generator 18: Side-trace-of-side-trace with IR_RETF & polymorphic upvalue swap
# ---------------------------------------------------------------------------
def gen_nested_retf_side_traces(rng: random.Random, idx: int) -> str:
    iters = rng.randint(120, 240)
    lines = [f"do -- retfs_{idx}"]
    lines.append("  local function leaf_a(x, y) return x * 3 + y end")
    lines.append("  local function leaf_b(x, y) return x + y * 5 end")
    lines.append("  local function leaf_c(x, y) return (x - y) * 2 + 11 end")
    lines.append("  local leaves = { leaf_a, leaf_b, leaf_c }")
    lines.append("  local function mid(k, x, y)")
    lines.append("    local acc = 0")
    lines.append("    for j = 1, 6 do acc = acc + j end")
    lines.append("    return leaves[(k % 3) + 1](x + acc, y)")
    lines.append("  end")
    lines.append("  local function outer(x, y, mode)")
    lines.append("    local keep1, keep2 = x + 1, y + 2")
    lines.append("    local m = mid(mode, keep1, keep2)")
    lines.append("    if mode % 4 == 0 then return m + keep1 * 2")
    lines.append("    elseif mode % 4 == 1 then return m + keep2 * 3")
    lines.append("    else return m + keep1 + keep2 end")
    lines.append("  end")
    lines.append("  local tot = 0")
    lines.append(f"  for i = 1, {iters} do")
    lines.append("    tot = (tot + outer(i % 29, (i * 7) % 31, i)) % 1000003")
    lines.append("  end")
    lines.append(f"  emit('rf{idx}', tot)")
    lines.append("end")
    return "\n".join(lines)


# ---------------------------------------------------------------------------
# Generator 19: Shared hot functions called both on main thread & coroutines
# ---------------------------------------------------------------------------
def gen_coroutine_shared_hot_bridge(rng: random.Random, idx: int) -> str:
    """Warms functions containing stitches (pairs) or IR_RETF returns followed
    by PROTO_NOJIT Lua calls (MJIT bridge) and C-stdlib calls on the main
    thread, then runs the SAME functions inside coroutines (where cframe_canyield
    and small coroutine stacks force bridge side-exits at BC_FUNCF / BC_FUNCC)."""
    use_callm = rng.random() < 0.65
    use_cfunc = rng.random() < 0.65
    warm_n = rng.randint(60, 140)
    coro_n = rng.randint(40, 100)
    lines = [f"do -- cosh_{idx}"]
    lines.append("  local meta_t = { a = 3, b = 5 }")
    lines.append("  local function scan_pairs(t)")
    lines.append("    local s = 0")
    lines.append("    for k, v in pairs(t) do s = s + v end")
    lines.append("    return s")
    lines.append("  end")
    lines.append("  local function two_vals(x) return x + 1, x + 2 end")
    # PROTO_NOJIT Lua callee (uses pairs)
    lines.append("  local function work_mjit(tbl, a, b)")
    lines.append("    if type(tbl) ~= 'table' then return -9999 end")
    lines.append("    local s = 0")
    lines.append("    for k, v in pairs(tbl) do s = s + v end")
    lines.append("    return s + (a or 0) + (b or 0)")
    lines.append("  end")
    lines.append("  local function step_fn(tbl, arr, i)")
    lines.append("    local h = scan_pairs(meta_t)")
    if use_callm:
        lines.append("    local r = work_mjit(tbl, two_vals(i + h))")
    else:
        lines.append("    local r = work_mjit(tbl, i + h, i * 3)")
    if use_cfunc:
        lines.append("    local sep = (i % 2 == 0) and ',' or ':'")
        lines.append("    local s = table.concat(arr, sep)")
        lines.append("    r = r + #s")
    lines.append("    return r")
    lines.append("  end")
    lines.append("  local payload = { x = 11, y = 17, z = 23 }")
    lines.append("  local parts = { 'aa', 'bbb', 'cccc' }")
    lines.append("  local main_sum = 0")
    lines.append(f"  for i = 1, {warm_n} do")
    lines.append("    main_sum = (main_sum + step_fn(payload, parts, i)) % 1000003")
    lines.append("  end")
    # Now run the EXACT same warmed function inside a coroutine!
    lines.append("  local co = coroutine.create(function()")
    lines.append("    local cs = 0")
    lines.append(f"    for i = 1, {coro_n} do")
    lines.append("      cs = (cs + step_fn(payload, parts, i)) % 1000003")
    lines.append("      if i % 15 == 0 then coroutine.yield(cs) end")
    lines.append("    end")
    lines.append("    return cs")
    lines.append("  end)")
    lines.append("  local ok, v = coroutine.resume(co)")
    lines.append("  while ok and coroutine.status(co) ~= 'dead' do")
    lines.append("    ok, v = coroutine.resume(co)")
    lines.append("  end")
    lines.append(f"  emit('cs{idx}', main_sum, ok, v)")
    lines.append("end")
    return "\n".join(lines)


# ---------------------------------------------------------------------------
# Generator 20: Store-separated SJPIC hubs (kind=1 & kind=2) + closure factories
# ---------------------------------------------------------------------------
def gen_store_sep_pic_poly(rng: random.Random, idx: int) -> str:
    """Separates function load from call via table mutation so the call guard
    is exclusive in its snapshot (guaranteed SJPIC hub activation), then mixes
    loadstring-diverse protos, PROTO_CLC_POLY factories, C funcs, and GC."""
    n_protos = rng.randint(5, 14)
    n_cl_per = rng.randint(4, 9)
    iters = rng.randint(50, 100)
    use_nonfunc_pcall = rng.random() < 0.70
    lines = [f"do -- sppic_{idx}"]
    lines.append("  local fns = {}")
    lines.append(f"  for p = 1, {n_protos} do")
    lines.append("    local fac = assert(loadstring(string.format([[")
    lines.append("      return function(bias)")
    lines.append("        return function(self, x)")
    lines.append("          self.v = (self.v + x * %d + bias) %% 99991")
    lines.append("          return self.v")
    lines.append("        end")
    lines.append("      end")
    lines.append("    ]], p)))()")
    lines.append(f"    for c = 1, {n_cl_per} do fns[#fns+1] = fac(c) end")
    lines.append("  end")
    # Also add C functions & single-proto closures
    lines.append("  fns[#fns+1] = function(self, x) self.v = (self.v + math.abs(x)) % 99991; return self.v end")
    lines.append("  local st = { v = 0, last = 0 }")
    lines.append("  local function run_pic(list, n)")
    lines.append("    local acc = 0")
    lines.append("    for i = 1, n do")
    lines.append("      local f = list[i]")
    lines.append("      st.last = i")
    lines.append("      acc = (acc + f(st, i % 13)) % 1000003")
    lines.append("    end")
    lines.append("    return acc")
    lines.append("  end")
    lines.append("  local tot, errs = 0, 0")
    lines.append("  local mono = {}; for i = 1, 60 do mono[i] = fns[1] end")
    lines.append("  tot = (tot + run_pic(mono, 60)) % 1000003")
    lines.append("  for rep = 1, 5 do")
    lines.append("    tot = (tot + run_pic(fns, #fns)) % 1000003")
    lines.append("    if rep == 3 then")
    lines.append("      for k = 2, #fns, 3 do fns[k] = fns[1] end")
    lines.append("      collectgarbage('collect')")
    lines.append("    end")
    lines.append("  end")
    if use_nonfunc_pcall:
        lines.append("  local bads = { nil, false, true, 7, 'bad', {} }")
        lines.append("  for bi = 1, #bads do")
        lines.append("    local bl = { fns[1], bads[bi] }")
        lines.append("    for r = 1, 20 do")
        lines.append("      local ok, v = pcall(run_pic, bl, 2)")
        lines.append("      if ok then tot = (tot + v) % 1000003 else errs = errs + 1 end")
        lines.append("    end")
        lines.append("  end")
    lines.append(f"  emit('sp{idx}', tot, errs, st.v)")
    lines.append("end")
    return "\n".join(lines)


# ---------------------------------------------------------------------------
# Generator 21: Wide-frame polymorphic callees (60..110 locals) + fresh coroutines
# ---------------------------------------------------------------------------
def gen_wide_frame_poly_coro(rng: random.Random, idx: int) -> str:
    """Mixes narrow helpers and wide-frame functions (large framesize) behind
    polymorphic call sites (kind=1 and kind=2 PROTO_CLC_POLY), executing both
    on the main thread and inside fresh coroutines (small initial Lua stack)."""
    n_locals = rng.randint(55, 110)
    n_classes = rng.randint(4, 7)
    n_coros = rng.randint(20, 40)
    n_live_tbls = rng.randint(1, 6)
    lines = [f"do -- widepoly_{idx}"]
    lines.append("  local fns = {}")
    # Build several polymorphic closure factories; one or two have wide local frames
    wide_idx = rng.randint(2, n_classes)
    for c in range(1, n_classes + 1):
        if c == wide_idx:
            # Wide-frame closure factory (many live locals -> large topslot)
            decls = []
            sums = []
            for k in range(1, n_locals + 1, 10):
                end = min(k + 9, n_locals)
                names = [f"w{j}" for j in range(k, end + 1)]
                vals = [f"(x + {j})" for j in range(k, end + 1)]
                decls.append(f"local {','.join(names)} = {','.join(vals)}")
                sums.append("+".join(names))
            body = "\n        ".join(decls)
            ret_expr = f"(({' + '.join(sums)}) + bias + (_t >= 0 and 1 or 0)) % 99991"
            lines.append("  do")
            lines.append("    local fac = assert(loadstring([[")
            lines.append("      return function(bias)")
            lines.append("        return function(x)")
            lines.append(f"          {body}")
            lines.append("          local _t = os.clock()")
            lines.append(f"          return {ret_expr}")
            lines.append("        end")
            lines.append("      end")
            lines.append("    ]]))()")
            lines.append("    for k = 1, 5 do fns[#fns+1] = fac(k) end")
            lines.append("  end")
        else:
            lines.append(f"  do local fac = assert(loadstring('return function(b) return function(x) return (x * {c+1} + b) % 99991 end end'))()")
            lines.append("    for k = 1, 4 do fns[#fns+1] = fac(k) end end")
    lines.append("  local box = { last = 0 }")
    tbl_inits = [f"local tb{j} = {{ v = {j} }}" for j in range(1, n_live_tbls + 1)]
    tbl_reads = " + ".join(f"tb{j}.v" for j in range(1, n_live_tbls + 1))
    tbl_writes = "; ".join(f"tb{j}.v = (tb{j}.v + i) % 997" for j in range(1, n_live_tbls + 1))
    lines.extend("  " + s for s in tbl_inits)
    lines.append("  local function run_poly(list, n)")
    lines.append("    local acc = 0")
    lines.append("    for i = 1, n do")
    lines.append("      local f = list[i]")
    lines.append("      box.last = i")
    lines.append("      acc = (acc + f(i % 17) + " + tbl_reads + ") % 1000003")
    lines.append(f"      {tbl_writes}")
    lines.append("    end")
    lines.append("    return acc")
    lines.append("  end")
    lines.append("  local tot = 0")
    # Warm mono -> promote SJPIC hub -> warm wide child trace on main thread
    warm_mono = rng.randint(45, 75)
    lines.append(f"  local mono = {{}}; for i = 1, {warm_mono} do mono[i] = fns[1] end")
    lines.append(f"  tot = (tot + run_poly(mono, {warm_mono})) % 1000003")
    lines.append("  for r = 1, 20 do tot = (tot + run_poly(fns, #fns)) % 1000003 end")
    # Run inside fresh coroutines (small initial Lua stack triggers child head stack check!)
    lines.append(f"  for ci = 1, {max(n_coros, 35)} do")
    lines.append("    local co = coroutine.create(function() return run_poly(fns, #fns) end)")
    lines.append("    local ok, v = coroutine.resume(co)")
    lines.append("    assert(ok, tostring(v))")
    lines.append("    tot = (tot + v) % 1000003")
    lines.append("  end")
    lines.append(f"  emit('wp{idx}', tot, box.last)")
    lines.append("end")
    return "\n".join(lines)


# ---------------------------------------------------------------------------
# Generator 22: Nested-arg calls f(obj, stdlib()) + closure-creating callees + coroutines
# ---------------------------------------------------------------------------
def gen_nested_arg_stitch_bridge(rng: random.Random, idx: int) -> str:
    """Exercises nested call-in-argument expressions `callee(obj, stdlib_call())`
    where `callee` creates closures with mutable upvalues (MJIT-bridged) and
    the hot loop runs on both the main thread and inside coroutines."""
    warm_n = rng.randint(80, 200)
    coro_n = rng.randint(40, 100)
    stitch_expr = rng.choice([
        "(os.clock() >= 0 and 4 or 0)",
        "(collectgarbage('count') >= 0 and 5 or 0)",
        "(table.maxn(aux_t) + 1)",
    ])
    lines = [f"do -- nast_{idx}"]
    lines.append("  local aux_t = { 10, 20, 30 }")
    lines.append("  local function ctor_callee(obj, a)")
    lines.append("    local acc = (a or 0) + (obj.base or 0)")
    lines.append("    obj.bump = function(d) acc = acc + d; return acc end")
    lines.append("    return acc + 7")
    lines.append("  end")
    lines.append("  local box = { p = { base = 11 } }")
    lines.append("  for i = 1, 40 do ctor_callee(box.p, 3) end")
    lines.append("  local function run_nested(b, n)")
    lines.append("    local s = 0")
    lines.append("    for i = 1, n do")
    lines.append(f"      local r = ctor_callee(b.p, {stitch_expr})")
    lines.append("      s = (s + r + b.p.bump(1)) % 1000003")
    lines.append("    end")
    lines.append("    return s")
    lines.append("  end")
    lines.append(f"  local s1 = run_nested(box, {warm_n})")
    lines.append(f"  local co = coroutine.create(function() return run_nested(box, {coro_n}) end)")
    lines.append("  local ok, s2 = coroutine.resume(co)")
    lines.append("  assert(ok, tostring(s2))")
    lines.append(f"  emit('na{idx}', s1, s2)")
    lines.append("end")
    return "\n".join(lines)


GENERATORS = [
    gen_sjpic_hub_storm,
    gen_oop_method_dispatch,
    gen_tailcall_and_recursion,
    gen_coroutines,
    gen_debug_and_gc,
    gen_sjshape_and_mt,
    gen_table_remove_and_k64,
    gen_xpcall_metamethod_storm,
    gen_random_ast,
    gen_dump_and_env,
    gen_trace_tree_eviction,
    gen_pic_mixed_types_at_exit,
    gen_deep_recursion_poly,
    gen_stitch_mjit_ccall_side,
    gen_pic_cclosure_and_abort,
    gen_weak_and_finalizers,
    gen_multiret_vararg_storm,
    gen_nested_retf_side_traces,
    gen_coroutine_shared_hot_bridge,
    gen_store_sep_pic_poly,
    gen_wide_frame_poly_coro,
    gen_nested_arg_stitch_bridge,
]


def generate_program(seed: int) -> str:
    rng = random.Random(seed)
    k = rng.randint(2, 4)
    chosen = rng.choices(GENERATORS, k=k)
    blocks = [PRELUDE]
    for idx, gen in enumerate(chosen):
        blocks.append(gen(rng, idx))
    blocks.append(EPILOGUE)
    return "\n".join(blocks)


def classify_failure(mode: str, rc: int, stdout: str, stderr: str, ref_out: str) -> str:
    if "[SJ-MCODE-VERIFY FAIL]" in stderr:
        m = re.search(r"\[SJ-MCODE-VERIFY FAIL\]\s+(\S+)", stderr)
        return f"MCODE_VERIFY:{m.group(1) if m else 'UNKNOWN'}"
    if "LuaJIT ASSERT" in stderr:
        m = re.search(r"LuaJIT ASSERT\s+([^\n]+)", stderr)
        return f"ASSERT:{m.group(1).strip() if m else 'UNKNOWN'}"
    if rc < 0:
        return f"SIGNAL:{-rc}:{mode}"
    if rc >= 128:
        return f"SIGNAL:{rc - 128}:{mode}"
    if rc != 0:
        return f"EXIT_{rc}:{mode}"
    if stdout != ref_out:
        return f"DIFF_STDOUT:{mode}"
    return "OK"


def run_one(args_tuple):
    seed, sj_bin, lua51_bin, timeout_s = args_tuple
    code = generate_program(seed)
    with tempfile.NamedTemporaryFile("w", suffix=".lua", delete=False, encoding="utf-8") as tf:
        tf.write(code)
        path = tf.name
    try:
        ref = subprocess.run([lua51_bin, path], capture_output=True, text=True, timeout=timeout_s)
        if ref.returncode != 0:
            return (seed, "REF_ERR", ref.returncode, ref.stderr[:200], 0, None)
        ref_out = ref.stdout

        configs = [
            ("MJIT1", [], {"STARVEJIT_MJIT": "1"}),
            ("MJIT0", [], {"STARVEJIT_MJIT": "0"}),
            ("JOFF", ["-joff"], {}),
            ("TIGHT", ["-Omaxmcode=48", "-Osizemcode=16", "-Omaxtrace=64", "-Ohotloop=6", "-Ohotexit=2"],
             {"STARVEJIT_MJIT": "0"}),
            ("HOTMJIT", ["-Ohotloop=4", "-Ohotexit=2", "-Omaxmcode=64", "-Osizemcode=16"],
             {"STARVEJIT_MJIT": "1"}),
            ("HOTPIC", ["-Ohotloop=4", "-Ohotexit=2", "-Omaxmcode=64", "-Osizemcode=16"],
             {"STARVEJIT_MJIT": "0"}),
        ]
        traces_total = 0
        for mode, flags, extra_env in configs:
            env = dict(os.environ, STARVEJIT_REPORTS="0", SJ_MCODE_VERIFY="1",
                       SJ_MCODE_VERIFY_LOG="1", SJ_FORCE_HIGH_VA="1", **extra_env)
            try:
                r = subprocess.run([sj_bin] + flags + [path], capture_output=True, text=True,
                                   timeout=timeout_s, env=env)
            except subprocess.TimeoutExpired:
                return (seed, f"TIMEOUT:{mode}", -1, "timeout", traces_total, (mode, flags, extra_env, code))
            m = re.search(r"traces=(\d+)", r.stderr)
            if m:
                traces_total += int(m.group(1))
            sig = classify_failure(mode, r.returncode, r.stdout, r.stderr, ref_out)
            if sig != "OK":
                detail = f"rc={r.returncode}\nSTDERR:\n{r.stderr[-600:]}\nREF_OUT_HEAD:{ref_out[:200]!r}\nGOT_OUT_HEAD:{r.stdout[:200]!r}"
                return (seed, sig, r.returncode, detail, traces_total, (mode, flags, extra_env, code))
        return (seed, "OK", 0, "", traces_total, None)
    finally:
        try:
            os.unlink(path)
        except OSError:
            pass


def minimize_repro(sj_bin: str, lua51_bin: str, mode: str, flags: list[str], extra_env: dict[str, str],
                   code: str, target_sig: str, timeout_s: float) -> str:
    """Line-level delta debugging preserving the exact failure signature."""
    lines = code.splitlines()

    def reproduces(cand_lines: list[str]) -> bool:
        txt = "\n".join(cand_lines) + "\n"
        with tempfile.NamedTemporaryFile("w", suffix=".lua", delete=False, encoding="utf-8") as tf:
            tf.write(txt)
            p = tf.name
        try:
            ref = subprocess.run([lua51_bin, p], capture_output=True, text=True, timeout=timeout_s)
            if ref.returncode != 0:
                return False
            env = dict(os.environ, STARVEJIT_REPORTS="0", SJ_MCODE_VERIFY="1",
                       SJ_FORCE_HIGH_VA="1", **extra_env)
            r = subprocess.run([sj_bin] + flags + [p], capture_output=True, text=True,
                               timeout=timeout_s, env=env)
            sig = classify_failure(mode, r.returncode, r.stdout, r.stderr, ref.stdout)
            return sig == target_sig
        except Exception:
            return False
        finally:
            try:
                os.unlink(p)
            except OSError:
                pass

    # Phase 1: Drop whole `do -- ... end` blocks
    blocks = []
    cur = []
    in_blk = False
    head, tail = [], []
    for ln in lines:
        if ln.startswith("do -- "):
            in_blk = True
            cur = [ln]
        elif in_blk:
            cur.append(ln)
            if ln == "end":
                blocks.append(cur)
                cur = []
                in_blk = False
        else:
            if not blocks:
                head.append(ln)
            else:
                tail.append(ln)
    if len(blocks) > 1:
        for i in range(len(blocks)):
            cand = head + blocks[i] + tail
            if reproduces(cand):
                lines = cand
                break

    # Phase 2: ddmin chunks over lines
    n = 2
    while len(lines) >= 2 and n <= len(lines):
        step = max(1, len(lines) // n)
        reduced = False
        for start in range(0, len(lines), step):
            cand = lines[:start] + lines[start + step:]
            if cand and reproduces(cand):
                lines = cand
                n = max(2, n - 1)
                reduced = True
                break
        if not reduced:
            if n >= len(lines):
                break
            n = min(len(lines), n * 2)
    return "\n".join(lines) + "\n"


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--sj", default=DEFAULT_SJ, help="Path to StarveJIT binary to test")
    ap.add_argument("--lua51", default=LUA51, help="Path to reference PUC-Rio lua5.1 binary")
    ap.add_argument("--count", type=int, default=500, help="Number of generated programs to run")
    ap.add_argument("--seed-start", type=int, default=1, help="First PRNG seed")
    ap.add_argument("--workers", type=int, default=min(16, os.cpu_count() or 4))
    ap.add_argument("--timeout", type=float, default=15.0)
    ap.add_argument("--out-dir", default=str(REPRO_DIR), help="Directory for minimized failure repros")
    ap.add_argument("--summary-json", default="", help="Optional path to write JSON summary")
    args = ap.parse_args()

    if not Path(args.lua51).is_file():
        print(f"[FAIL] Reference lua5.1 binary not found: {args.lua51} (install lua5.1 or pass --lua51)", file=sys.stderr)
        sys.exit(2)
    if not Path(args.sj).is_file():
        print(f"[FAIL] StarveJIT binary not found: {args.sj} (run `make verify-vm-build` or pass --sj)", file=sys.stderr)
        sys.exit(2)

    out_dir = Path(args.out_dir)

    t0 = time.monotonic()
    seeds = list(range(args.seed_start, args.seed_start + args.count))
    total_ok = 0
    total_ref_err = 0
    total_traces = 0
    failures_by_sig: dict[str, dict] = {}

    with ProcessPoolExecutor(max_workers=args.workers) as pool:
        futs = [pool.submit(run_one, (s, args.sj, args.lua51, args.timeout)) for s in seeds]
        for done_i, fut in enumerate(as_completed(futs), 1):
            seed, sig, rc, detail, tr_cnt, payload = fut.result()
            total_traces += tr_cnt
            if sig == "OK":
                total_ok += 1
            elif sig == "REF_ERR":
                total_ref_err += 1
            else:
                if sig not in failures_by_sig:
                    failures_by_sig[sig] = {
                        "count": 0,
                        "first_seed": seed,
                        "rc": rc,
                        "detail": detail,
                        "payload": payload,
                    }
                    print(f"  [NEW FAILURE] seed={seed} sig={sig} rc={rc}", flush=True)
                failures_by_sig[sig]["count"] += 1
            if done_i % 100 == 0 or done_i == len(seeds):
                dt = time.monotonic() - t0
                print(
                    f"  [PROGRESS] {done_i}/{len(seeds)} ({done_i/dt:.1f} prog/s, "
                    f"{total_traces/dt:.0f} traces/s) ok={total_ok} ref_err={total_ref_err} "
                    f"unique_failures={len(failures_by_sig)}",
                    flush=True,
                )

    dt = time.monotonic() - t0
    summary = {
        "programs": len(seeds),
        "elapsed_s": round(dt, 2),
        "programs_per_sec": round(len(seeds) / max(dt, 1e-6), 2),
        "traces_verified": total_traces,
        "traces_per_sec": round(total_traces / max(dt, 1e-6), 1),
        "ok": total_ok,
        "ref_err": total_ref_err,
        "unique_failures": {},
    }

    if failures_by_sig:
        out_dir.mkdir(parents=True, exist_ok=True)
    for sig, info in sorted(failures_by_sig.items()):
        mode, flags, extra_env, code = info["payload"]
        safe_sig = re.sub(r"[^A-Za-z0-9_.-]+", "_", sig)[:60]
        raw_path = out_dir / f"raw_{safe_sig}_seed{info['first_seed']}.lua"
        min_path = out_dir / f"min_{safe_sig}_seed{info['first_seed']}.lua"
        raw_path.write_text(code, encoding="utf-8")
        print(f"  [MINIMIZING] {sig} (count={info['count']}, seed={info['first_seed']}, mode={mode})...", flush=True)
        minimized = minimize_repro(args.sj, args.lua51, mode, flags, extra_env, code, sig, args.timeout)
        min_path.write_text(minimized, encoding="utf-8")
        summary["unique_failures"][sig] = {
            "count": info["count"],
            "first_seed": info["first_seed"],
            "mode": mode,
            "flags": flags,
            "extra_env": extra_env,
            "rc": info["rc"],
            "detail": info["detail"],
            "raw_repro": str(raw_path),
            "min_repro": str(min_path),
            "min_lines": len(minimized.splitlines()),
        }

    if args.summary_json:
        sp = Path(args.summary_json)
        sp.parent.mkdir(parents=True, exist_ok=True)
        sp.write_text(json.dumps(summary, indent=2), encoding="utf-8")
    print("\n=== DIFF FUZZ SUMMARY ===")
    print(json.dumps({k: v for k, v in summary.items() if k != "unique_failures"}, indent=2))
    for sig, u in summary["unique_failures"].items():
        print(f"  SIG={sig} count={u['count']} first_seed={u['first_seed']} mode={u['mode']} min_lines={u['min_lines']} file={u['min_repro']}")
        for ln in u["detail"].splitlines()[:4]:
            print(f"    {ln}")

    if failures_by_sig or total_ref_err > 0:
        sys.exit(1)


if __name__ == "__main__":
    main()
