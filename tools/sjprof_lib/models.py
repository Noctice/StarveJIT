"""Data structures, constants, and enum tables for StarveJIT SJProf."""
from __future__ import annotations

from dataclasses import dataclass, field
from pathlib import Path
from typing import Any

SJ_PROF_FLAG_COARSE_CPU = 1 << 0

CAT_NAMES = {
    0: "dst_cpp",
    1: "dst_lua",
    2: "vm_gc",
    3: "vm_jit",
    4: "user",
    5: "frame",
}

VM_BUCKETS = [
    "JIT Native",
    "Interpreter",
    "C (from Lua)",
    "GC",
    "JIT Compile",
    "C++ Engine (outside Lua)",
]

TRLINK_NAMES = {
    0: "none",
    1: "root",
    2: "loop",
    3: "tail-rec",
    4: "up-rec",
    5: "down-rec",
    6: "interp",
    7: "return",
    8: "stitch",
}

ALLOC_TYPE_NAMES = [
    "other",
    "table",
    "table_data",
    "string",
    "closure",
    "upval",
    "udata",
    "thread",
    "proto",
    "buffer",
    "trace",
    "cdata",
]

EXIT_STATE_NAMES = [
    "warming",
    "compiling",
    "snap-done-aborted",
    "snap-done-tail",
    "stitch",
    "pic-warming",
    "pic-miss",
    "pic-full",
    "pic-closed",
    "pic-disqualified",
    "gc",
    "ccall-poly",
    "profile",
    "error",
    "maxside",
]

FLUSH_REASON_NAMES = [
    "unknown",
    "maxtrace",
    "mcode_full",
    "mcode_os",
    "user",
    "hook",
    "profile",
    "basemt",
    "setupval",
    "ccall_defer",
]

EVICT_STAGE_NAMES = [
    "ok",
    "hook_gc_or_small",
    "ccall_depth",
    "live_lt_2",
    "all_pinned",
    "no_reclaimable_slabs",
    "keep_closure_all",
    "reclaim_failed",
    "reclaim_only",
]

REC_OUTCOME_NAMES = [
    "JIT:record_ok",
    "JIT:record_side",
    "JIT:record_stitch",
    "JIT:record_abort",
    "JIT:record_abort_side",
    "JIT:record_abort_stitch",
]

VIRTUAL_TID_LUA_SAMPLER = 0x70000001
VIRTUAL_TID_JIT_RECORD  = 0x70000002
VIRTUAL_TID_ALLOC_SAMP  = 0x70000003

ROOT_DIR = Path(__file__).resolve().parent.parent.parent


@dataclass
class ZoneStat:
    name_id: int
    cat: int
    count: int
    total_wall_ns: int
    self_wall_ns: int
    total_cpu_ns: int
    self_cpu_ns: int
    max_wall_ns: int
    min_wall_ns: int


@dataclass
class Event:
    ts_ns: int
    dur_ns: int
    cpu_ns: int
    name_id: int
    arg_id: int
    aux: int
    depth: int
    kind: int
    cat: int


@dataclass
class ThreadData:
    tid: int
    name: str
    is_main: bool
    dropped_events: int
    zstats: list[ZoneStat]
    events: list[Event]


@dataclass
class FrameRecord:
    ts_ns: int
    wall_ns: int
    cpu_ns: int
    lua_wall_ns: int
    gc_wall_ns: int
    jit_wall_ns: int
    heap_bytes: int
    old_bytes: int
    mcode_bytes: int
    active_traces: int
    compiles: int
    aborts: int
    flushes: int
    evictions: int
    texits: int
    alloc_bytes: int = 0
    rec_abort_ns: int = 0
    rec_work_ns: int = 0


@dataclass
class TraceMeta:
    traceno: int
    parent: int
    exitno: int
    linktype: int
    pic_hub: bool
    nins: int
    szmcode: int
    loc_str_id: int
    timer_hits: int
    total_exits: int


@dataclass
class AbortEntry:
    loc_str_id: int
    reason_str_id: int
    err_code: int
    count: int
    wasted_wall_ns: int = 0
    wasted_work_ns: int = 0
    wasted_ir: int = 0
    wasted_snap: int = 0
    retries: int = 0


@dataclass
class TExitEntry:
    traceno: int
    exitno: int
    snap_loc_str_id: int
    count: int
    exit_state: int = 0
    pic_kind: int = 0
    pic_has_stub: bool = False
    key_overflow: bool = False
    pic_count: int = 0
    distinct_keys: int = 0
    last_abort_err: int = 0
    abort_count: int = 0
    last_abort_reason_id: int = 0


@dataclass
class JitRecSpan:
    ts_ns: int
    dur_ns: int
    work_ns: int
    traceno: int
    parent: int
    exitno: int
    loc_str_id: int
    reason_str_id: int
    nins: int
    nsnap: int
    bc_count: int
    retries: int
    outcome: int


@dataclass
class AllocSample:
    ts_ns: int
    bytes: int
    obj_bytes: int
    traceno: int
    cpp_zone_id: int
    obj_type: int
    frames: list[int]


@dataclass
class EvictRecord:
    ts_ns: int
    dur_ns: int
    mcode_before: int
    mcode_after: int
    live_traces: int
    evicted_traces: int
    total_slabs: int
    reclaimable_slabs: int
    picked_slabs: int
    reclaimed_slabs: int
    blk_exitstub: int
    blk_pinned: int
    blk_pic_stub: int
    blk_cross_link: int
    need_mcode: bool
    succeeded: bool
    fail_stage: int


@dataclass
class FlushRecord:
    ts_ns: int
    mcode_bytes: int
    prev_traces: int
    total_slabs: int
    slabs_exitstub: int
    slabs_pic_stub: int
    reason: int


@dataclass
class Sample:
    ts_ns: int
    weight: int
    traceno: int
    cpp_zone_id: int
    vmstate: str
    frames: list[int]


@dataclass
class AsyncZone:
    zone_str_id: int
    vm_bucket: int
    ticks: int


@dataclass
class ProfileData:
    path: str
    version: int
    flags: int
    start_realtime_ns: int
    duration_wall_ns: int
    duration_cpu_ns: int
    exe_base: int
    pid: int
    sample_interval_us: int
    sample_mode: str
    is_windows: bool
    jit_enabled: bool
    proc_name: str
    label: str
    summary: dict[str, Any]
    strings: list[str]
    threads: list[ThreadData]
    frames: list[FrameRecord]
    traces: dict[int, TraceMeta]
    aborts: list[AbortEntry]
    texits: list[TExitEntry]
    samples: list[Sample]
    async_zones: list[AsyncZone]
    rec_spans: list[JitRecSpan] = field(default_factory=list)
    alloc_samples: list[AllocSample] = field(default_factory=list)
    evict_diags: list[EvictRecord] = field(default_factory=list)
    flush_diags: list[FlushRecord] = field(default_factory=list)
    alloc_interval_bytes: int = 0

    def s(self, sid: int) -> str:
        if 0 < sid < len(self.strings):
            return self.strings[sid]
        return ""

    @property
    def coarse_cpu(self) -> bool:
        return bool(self.flags & SJ_PROF_FLAG_COARSE_CPU)

    @property
    def display_name(self) -> str:
        if self.label and self.proc_name and self.label.lower() not in self.proc_name.lower():
            return f"{self.proc_name} ({self.label})"
        return self.label or self.proc_name or Path(self.path).stem

__all__ = [
    "SJ_PROF_FLAG_COARSE_CPU",
    "CAT_NAMES",
    "VM_BUCKETS",
    "TRLINK_NAMES",
    "ALLOC_TYPE_NAMES",
    "EXIT_STATE_NAMES",
    "FLUSH_REASON_NAMES",
    "EVICT_STAGE_NAMES",
    "REC_OUTCOME_NAMES",
    "VIRTUAL_TID_LUA_SAMPLER",
    "VIRTUAL_TID_JIT_RECORD",
    "VIRTUAL_TID_ALLOC_SAMP",
    "ROOT_DIR",
    "ZoneStat",
    "Event",
    "ThreadData",
    "FrameRecord",
    "TraceMeta",
    "AbortEntry",
    "TExitEntry",
    "JitRecSpan",
    "AllocSample",
    "EvictRecord",
    "FlushRecord",
    "Sample",
    "AsyncZone",
    "ProfileData",
]
