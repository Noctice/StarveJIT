"""StarveJIT RVA table, Direct-Bridge spec, guard helper, and Lua C-API sink parsers."""

from __future__ import annotations

import collections
import dataclasses
import re
from typing import Dict, List, Optional, Set, Tuple

from .c_parser import (
    CFuncDef,
    c_sig_to_abi_slots,
    extract_struct_offsets_from_c,
    extract_typedefs_in_text,
    strip_c_comments_and_strings,
    strip_c_comments_keep_strings,
)


# ---------------------------------------------------------------------------
# Parse StarveJIT RVA Tables, Direct-Bridge Specs & Engine Function Calls
# ---------------------------------------------------------------------------
def parse_win64_rvas(rvas_h: str) -> Dict[str, Tuple[int, int]]:
    """
    Parse dst/sj_dst_win64_rvas.h -> dict mapping "section.field" -> (srv_rva, cli_rva)
    plus top-level fields like "g_netmgr" -> (srv_rva, cli_rva).
    """
    clean = strip_c_comments_keep_strings(rvas_h)
    # 1. Parse sub-struct field lists
    sub_structs: Dict[str, List[str]] = {}
    for m in re.finditer(r"typedef struct (SjWin64Rvas_\w+)\s*\{(.*?)\}\s*\1\s*;", clean, re.S):
        sname, body = m.group(1), m.group(2)
        fields = re.findall(r"uintptr_t\s+(\w+)\s*;", body)
        sub_structs[sname] = fields

    # 2. Parse SjWin64EngineRvas top-level field order
    m_eng = re.search(r"typedef struct SjWin64EngineRvas\s*\{(.*?)\}\s*SjWin64EngineRvas\s*;", clean, re.S)
    assert m_eng, "Could not find SjWin64EngineRvas"
    eng_fields: List[Tuple[str, str]] = []
    for line in m_eng.group(1).splitlines():
        line = line.strip()
        if not line or "luna[" in line:
            continue
        mf = re.match(r"(\w+)\s+(\w+)\s*;", line)
        if mf:
            eng_fields.append((mf.group(1), mf.group(2)))

    def parse_init_table(var_name: str) -> Dict[str, int]:
        m_var = re.search(rf"static const SjWin64EngineRvas\s+{var_name}\s*=\s*\{{", clean)
        assert m_var, f"Could not find {var_name}"
        idx = m_var.end()
        # Extract top-level elements (either scalar or { ... })
        elems: List[str] = []
        cur: List[str] = []
        depth = 0
        while idx < len(clean):
            ch = clean[idx]
            if ch == "{":
                depth += 1
                cur.append(ch)
            elif ch == "}":
                if depth == 0:
                    if "".join(cur).strip():
                        elems.append("".join(cur).strip())
                    break
                depth -= 1
                cur.append(ch)
            elif ch == "," and depth == 0:
                elems.append("".join(cur).strip())
                cur = []
            else:
                cur.append(ch)
            idx += 1

        out: Dict[str, int] = {}
        for (ftype, fname), raw_val in zip(eng_fields, elems):
            if ftype in sub_structs:
                nums = re.findall(r"0x[0-9a-fA-F]+|\b\d+\b", raw_val)
                fnames = sub_structs[ftype]
                assert len(nums) == len(fnames), (
                    f"{var_name}.{fname}: expected {len(fnames)} fields, got {len(nums)}"
                )
                for fn, nv in zip(fnames, nums):
                    out[f"{fname}.{fn}"] = int(nv, 0)
            else:
                m_num = re.search(r"0x[0-9a-fA-F]+|\b\d+\b", raw_val)
                if m_num:
                    out[fname] = int(m_num.group(0), 0)
        return out

    srv_map = parse_init_table("g_sj_win64_rvas_srv_765779")
    cli_map = parse_init_table("g_sj_win64_rvas_cli_765779")
    combined: Dict[str, Tuple[int, int]] = {}
    for k in srv_map:
        combined[k] = (srv_map[k], cli_map[k])
    return combined


def parse_linux_defines(lin_c: str) -> Dict[str, int]:
    """Parse all #define DST_OFF_* constants from dst/sj_dst_opt_linux.c."""
    clean = strip_c_comments_keep_strings(lin_c)
    raw_defs: Dict[str, str] = {}
    for m in re.finditer(r"^\s*#define\s+(DST_OFF_\w+)\s+([^\n\\]+)", clean, re.M):
        raw_defs[m.group(1)] = m.group(2).strip()

    resolved: Dict[str, int] = {}

    def eval_expr(expr: str, seen: Set[str]) -> Optional[int]:
        # Strip U/UL/ULL suffixes on hex/decimal numbers
        e = re.sub(r"\b(0x[0-9a-fA-F]+|\d+)[uUlL]+\b", r"\1", expr)
        # Replace known identifiers
        def repl(m: re.Match) -> str:
            tok = m.group(0)
            if tok in resolved:
                return str(resolved[tok])
            if tok in raw_defs and tok not in seen:
                v = eval_expr(raw_defs[tok], seen | {tok})
                if v is not None:
                    resolved[tok] = v
                    return str(v)
            return tok

        e2 = re.sub(r"\bDST_OFF_\w+\b", repl, e)
        if re.fullmatch(r"[0-9a-fA-FxX\s+\-()/*|&<>]+", e2):
            try:
                return int(eval(e2, {"__builtins__": {}}, {}))
            except Exception:
                return None
        return None

    for k, expr in raw_defs.items():
        if k not in resolved:
            v = eval_expr(expr, {k})
            if v is not None:
                resolved[k] = v
    return resolved


@dataclasses.dataclass
class DirectBridgeSpec:
    platform: str  # 'win64' or 'linux'
    class_name: str
    method_name: str
    wrapper_fn: str
    flags_str: str
    nofpr: bool
    disabled: bool = False


@dataclasses.dataclass
class EngineCallSite:
    platform: str
    wrapper_fn: str       # Top-level Direct-Bridge wrapper (or caller function)
    caller_fn: str        # Immediate C function making the call
    spec_methods: List[str]  # e.g. ["Follower:StopFollowing"]
    rva_name: str         # e.g. "direct.fn_fol_stop" or "DST_OFF_DB_ENTITY_RETIRE_FN"
    rva_srv: int
    rva_cli: Optional[int]  # Win64 client RVA (None on Linux)
    c_typedef_name: str
    c_ret_type: str
    c_params_str: str
    c_provided_slots: Set[str]
    c_param_count: int
    c_is_varargs: bool
    source_line: int
    is_direct_bridge: bool
    is_disabled: bool
    has_reentry_guard: bool
    guard_offsets: Set[int]
    guard_helpers: List[str]
    has_float_dist_guard: bool = False


def analyze_c_guard_for_wrapper(
    wrapper_name: str,
    target_rva_token: str,
    all_funcs: Dict[str, CFuncDef],
) -> Tuple[bool, Set[int], List[str], bool]:
    """
    Determine whether `wrapper_name` has a non-trivial pre-call Lua-reentry bailout
    guard before invoking `target_rva_token`, collect all struct field offsets
    inspected by the wrapper and its transitive C guard helpers, and detect whether
    the guard uses a float squared-distance bypass (e.g. `dx*dx + dy*dy + dz*dz`).

    A trivial null-proxy/null-comp/NaN check (`if (!comp) return -1;`,
    `if (!ent) return 0;`, `if (!(fabsf(fx) <= FLT_MAX)) return -1;`) is NOT
    counted as a Lua re-entry guard.
    """
    fdef = all_funcs.get(wrapper_name)
    if not fdef:
        return False, set(), [], False

    body = fdef.body
    # Locate the part of the wrapper BEFORE the LAST occurrence of target_rva_token
    # (wrappers like Physics:SetActive / SetDontRemoveOnSleep have an early `!has_body`
    # fast-path callsite where UpdateActiveState is a no-op, followed by the full guard
    # before the main callsite!)
    pos = body.rfind(target_rva_token)
    pre_body = body[:pos] if pos != -1 else body

    # Collect transitive C helper functions called in pre_body (or whole wrapper)
    helpers: List[str] = []
    visited: Set[str] = {wrapper_name}
    queue = collections.deque([wrapper_name])
    all_guard_offsets: Set[int] = set()

    # Track whether a genuine re-entry guard exists
    has_guard = False
    has_float_dist = False
    dist_guard_pat = re.compile(r"\bdx\s*\*\s*dx\b|\bdist_?sq\b")

    # Collect offsets from wrapper's pre_body first
    all_guard_offsets |= extract_struct_offsets_from_c(pre_body)

    # Check direct statements in pre_body for non-trivial `return -1` or `return 0`
    # Look for guard helper calls OR direct field checks gating return -1 / return dec
    guard_name_pat = re.compile(
        r"(?:^|_)(safe|nonreentrant|decide|leaf|waker|guard|check|should_be_active|plat_children)(?:_|$)",
        re.I,
    )

    while queue:
        cur = queue.popleft()
        cf = all_funcs.get(cur)
        if not cf:
            continue
        scan_txt = pre_body if cur == wrapper_name else cf.body
        all_guard_offsets |= extract_struct_offsets_from_c(scan_txt)
        if dist_guard_pat.search(scan_txt):
            has_float_dist = True

        # Find called static/internal C functions
        for m in re.finditer(r"\b([a-zA-Z_]\w*)\s*\(", scan_txt):
            callee = m.group(1)
            if callee in visited or callee not in all_funcs:
                continue
            # Skip proxy resolver helpers (just resolving proxy->comp/ent)
            if re.search(r"resolve|comp_resolve|ent_resolve|proxy", callee):
                continue
            visited.add(callee)
            helpers.append(callee)
            queue.append(callee)
            if guard_name_pat.search(callee):
                has_guard = True

    # Also detect inline re-entry guards (e.g., reading a field >= 0x18 on comp/ent/body/em
    # and returning -1 before calling the engine function!)
    if not has_guard:
        # Remove trivial `if (!comp) return -1;`, `if (!ent) return -1;`, `if (!phys) return -1;`,
        # `if (!s) return -1;`, `fabsf` NaN guards, and `vfn != ...` vtable checks.
        for m in re.finditer(r"if\s*\(([^;{}]{1,220})\)\s*\{?\s*return\s+(-1|dec)\s*;", pre_body):
            cond = m.group(1)
            if re.fullmatch(r"\s*!\s*\w+\s*", cond):
                continue  # trivial null check
            if "fabsf" in cond or "FLT_MAX" in cond or "isnan" in cond or "isfinite" in cond:
                continue  # NaN check
            if "vfn" in cond or "VTBL" in cond or "vtbl" in cond:
                continue  # vtable identity check
            if "strlen" in cond or "len" in cond:
                continue  # string length check
            # Anything else checking struct fields or calling a predicate before return -1 is a real guard
            if ("+" in cond and "0x" in cond) or "[" in cond or "(" in cond:
                has_guard = True
                break
        # Also detect `if (!sj_...) return -1;` or `if (dec <= 0) return dec;`
        if re.search(r"if\s*\(\s*dec\s*<=\s*0\s*\)\s*return\s+dec\s*;", pre_body):
            has_guard = True
        # Also detect `sj_srv_phys_vel_safe` / `sj_phys_vel_is_leaf_safe` / `sj_srv_setpos_safe` /
        # `sj_srv_setrot_safe` / `sj_dir_setpos_check_leaf_safe` / `sj_dir_setrot_check_leaf_safe` /
        # `sj_dir_ent_retire_check_linux` / `sj_srv_ent_has_phys_waker`
        if re.search(r"luaSJ_in_jit|phys_direct_action_decide|phys_vel_.*safe|setpos_.*safe|setrot_.*safe|setfaced_decide|retire_.*nonreentrant|retire_check|setparent_.*decide|setparent_check", pre_body):
            has_guard = True

    return has_guard, all_guard_offsets, helpers, has_float_dist


def parse_win64_specs_and_calls(
    win_c: str,
    rvas_map: Dict[str, Tuple[int, int]],
    all_funcs: Dict[str, CFuncDef],
) -> Tuple[List[DirectBridgeSpec], List[EngineCallSite], Dict[str, List[str]]]:
    """
    Parse Win64 specs[] table and ALL Direct-Bridge + direct.fn_* engine calls.
    Returns (specs, engine_calls, nofpr_wrapper_to_methods).
    """
    clean_keep = strip_c_comments_keep_strings(win_c)
    specs: List[DirectBridgeSpec] = []
    wrapper_to_methods: Dict[str, List[str]] = collections.defaultdict(list)
    nofpr_wrappers: Dict[str, List[str]] = collections.defaultdict(list)

    # Check if SetParent is skipped in registration loop
    setparent_disabled = bool(
        re.search(
            r'SJ_WIN64_LUNA_ENTITY\s*&&\s*strcmp\s*\(\s*sp->method_name\s*,\s*"SetParent"\s*\)\s*==\s*0\s*\)\s*continue\s*;',
            clean_keep,
        )
    )

    m_arr = re.search(r"static const SjSrvDbSpec\s+specs\[\]\s*=\s*\{(.*?)\n  \};", clean_keep, re.S)
    assert m_arr, "Could not find Win64 specs[]"
    arr_body = m_arr.group(1)

    # Match each { ... } spec entry (no nested braces inside SjSrvDbSpec)
    for m in re.finditer(r"\{([^{}]+)\}", arr_body):
        entry = m.group(1)
        # Format: SJ_WIN64_LUNA_X, "Method", (void *)fn, nlua, nnat, a0, a1, a2, a3, ret, flags, use_strhash
        me = re.match(
            r'\s*(SJ_WIN64_LUNA_\w+)\s*,\s*"([^"]+)"\s*,\s*\(void\s*\*\)\s*(\w+)\s*,(.+)',
            entry,
            re.S,
        )
        if not me:
            continue
        cls = me.group(1).replace("SJ_WIN64_LUNA_", "")
        meth = me.group(2)
        fn = me.group(3)
        rest = me.group(4)
        # Extract flags field (second-to-last comma-separated item)
        rest_parts = [p.strip() for p in rest.split(",")]
        flags_str = rest_parts[-2] if len(rest_parts) >= 2 else "0"
        nofpr = "SJ_DCALL_NOFPRCLOBBER" in flags_str
        disabled = setparent_disabled and cls == "ENTITY" and meth == "SetParent"
        spec = DirectBridgeSpec("win64", cls, meth, fn, flags_str, nofpr, disabled)
        specs.append(spec)
        label = f"{cls}:{meth}"
        wrapper_to_methods[fn].append(label)
        if nofpr:
            nofpr_wrappers[fn].append(label)

    # Client-specific overrides in registration loop inherit NOFPRCLOBBER from IsDedicated/GetIsHosting
    if "sj_srv_dir_np_const_false" in all_funcs:
        wrapper_to_methods["sj_srv_dir_np_const_false"].append("NETPROXY:IsDedicated(client)")
        nofpr_wrappers["sj_srv_dir_np_const_false"].append("NETPROXY:IsDedicated(client)")
    if "sj_srv_dir_np_client_is_hosting" in all_funcs:
        wrapper_to_methods["sj_srv_dir_np_client_is_hosting"].append("NETPROXY:GetIsHosting(client)")
        nofpr_wrappers["sj_srv_dir_np_client_is_hosting"].append("NETPROXY:GetIsHosting(client)")

    # Build map of helper functions reachable from Direct-Bridge wrappers
    db_wrappers = set(wrapper_to_methods.keys())
    # Also include any sj_srv_dir_* functions defined in file
    for fn in all_funcs:
        if fn.startswith("sj_srv_dir_"):
            db_wrappers.add(fn)

    # Find file-scope typedefs
    file_typedefs = extract_typedefs_in_text(strip_c_comments_and_strings(win_c))

    # Map every wrapper -> its transitive helper functions (so if wrapper calls a helper that invokes engine RVA, we catch it!)
    wrapper_closure: Dict[str, Set[str]] = {}
    for w in db_wrappers:
        seen = {w}
        q = collections.deque([w])
        while q:
            cur = q.popleft()
            cf = all_funcs.get(cur)
            if not cf:
                continue
            for mc in re.finditer(r"\b([a-zA-Z_]\w*)\s*\(", cf.body):
                cal = mc.group(1)
                if cal in all_funcs and cal not in seen and not cal.startswith("sj_srv_dir_"):
                    seen.add(cal)
                    q.append(cal)
        wrapper_closure[w] = seen

    # Invert helper -> wrappers
    helper_to_wrappers: Dict[str, List[str]] = collections.defaultdict(list)
    for w, members in wrapper_closure.items():
        for mem in members:
            helper_to_wrappers[mem].append(w)

    # Scan ALL functions in win_c for calls to (g_srv_base + g_srv_rvas->...)
    # We include: (a) ALL calls inside Direct-Bridge wrappers & their helpers, AND
    # (b) ALL calls to `direct.fn_*` anywhere in the file (to guarantee 100% direct.fn_* coverage!)
    engine_calls: List[EngineCallSite] = []
    seen_sites: Set[Tuple[str, str, str, int]] = set()

    call_re = re.compile(
        r"\(\(\s*(\w+)\s*\)\s*\(\s*g_srv_base\s*\+\s*g_srv_rvas->(\w+\.\w+)\s*\)\)\s*\("
    )
    inline_call_re = re.compile(
        r"\(\(\s*([^()]+?\(\s*\*\s*\)\s*\([^()]*\))\s*\)\s*\(\s*g_srv_base\s*\+\s*g_srv_rvas->(\w+\.\w+)\s*\)\)\s*\("
    )

    for fname, fdef in all_funcs.items():
        is_db_caller = fname in helper_to_wrappers
        local_typedefs = dict(file_typedefs)
        local_typedefs.update(extract_typedefs_in_text(fdef.body))

        matches = []
        for m in call_re.finditer(fdef.body):
            matches.append((m.start(), m.group(1), m.group(2), None))
        for m in inline_call_re.finditer(fdef.body):
            matches.append((m.start(), "<inline>", m.group(2), m.group(1)))

        for offset_in_body, td_name, rva_field, inline_sig in matches:
            if not is_db_caller and not rva_field.startswith("direct.fn_"):
                continue
            if rva_field not in rvas_map:
                continue
            rva_srv, rva_cli = rvas_map[rva_field]
            if inline_sig:
                mi = re.match(r"(.+?)\(\s*\*\s*\)\s*\((.*)\)", inline_sig, re.S)
                ret_t, params_s = (mi.group(1).strip(), mi.group(2).strip()) if mi else ("void", "")
            elif td_name in local_typedefs:
                ret_t, params_s = local_typedefs[td_name]
            else:
                continue

            line_no = fdef.start_line + fdef.body[:offset_in_body].count("\n")
            slots, nparams, is_va = c_sig_to_abi_slots(params_s, "win64")

            owners = helper_to_wrappers[fname] if is_db_caller else [fname]
            for owner in owners:
                key = (owner, fname, rva_field, line_no)
                if key in seen_sites:
                    continue
                seen_sites.add(key)
                meths = wrapper_to_methods.get(owner, [])
                is_dis = bool(meths) and all(
                    s.disabled for s in specs if f"{s.class_name}:{s.method_name}" in meths
                )
                has_g, g_offs, g_hlp, has_fdist = analyze_c_guard_for_wrapper(owner, rva_field, all_funcs)
                engine_calls.append(
                    EngineCallSite(
                        platform="win64",
                        wrapper_fn=owner,
                        caller_fn=fname,
                        spec_methods=meths if meths else [owner],
                        rva_name=rva_field,
                        rva_srv=rva_srv,
                        rva_cli=rva_cli,
                        c_typedef_name=td_name,
                        c_ret_type=ret_t,
                        c_params_str=params_s,
                        c_provided_slots=slots,
                        c_param_count=nparams,
                        c_is_varargs=is_va,
                        source_line=line_no,
                        is_direct_bridge=is_db_caller,
                        is_disabled=is_dis,
                        has_reentry_guard=has_g,
                        guard_offsets=g_offs,
                        guard_helpers=g_hlp,
                        has_float_dist_guard=has_fdist,
                    )
                )

    return specs, engine_calls, dict(nofpr_wrappers)


def parse_linux_specs_and_calls(
    lin_c: str,
    defines: Dict[str, int],
    all_funcs: Dict[str, CFuncDef],
) -> Tuple[List[DirectBridgeSpec], List[EngineCallSite], Dict[str, List[str]]]:
    """
    Parse ALL Linux SjDirectSpec arrays + manual registrations + engine calls in Direct-Bridge wrappers.
    """
    clean_keep = strip_c_comments_keep_strings(lin_c)
    specs: List[DirectBridgeSpec] = []
    wrapper_to_methods: Dict[str, List[str]] = collections.defaultdict(list)
    nofpr_wrappers: Dict[str, List[str]] = collections.defaultdict(list)

    # 1. Parse all SjDirectSpec arrays (handle nested { arg_kinds } braces!)
    for m_arr in re.finditer(
        r"static const SjDirectSpec\s+(g_dst_direct_specs\w*)\[\]\s*=\s*\{(.*?)\n\};",
        clean_keep,
        re.S,
    ):
        arr_body = m_arr.group(2)
        # Split top-level { ... } entries
        i = 0
        n = len(arr_body)
        while i < n:
            if arr_body[i] == "{":
                start = i
                depth = 0
                while i < n:
                    if arr_body[i] == "{":
                        depth += 1
                    elif arr_body[i] == "}":
                        depth -= 1
                        if depth == 0:
                            break
                    i += 1
                entry = arr_body[start + 1 : i]
                # Extract class_name, method_name, (void *)native_fn, flags
                m_cm = re.match(r'\s*"([^"]+)"\s*,\s*"([^"]+)"', entry)
                m_fn = re.search(r"\(void\s*\*\)\s*(\w+)", entry)
                if m_cm and m_fn:
                    cls, meth, fn = m_cm.group(1), m_cm.group(2), m_fn.group(1)
                    nofpr = "SJ_DCALL_NOFPRCLOBBER" in entry
                    flags_m = re.search(r"(SJ_DCALL_[^,]+)", entry)
                    flags_str = flags_m.group(1).strip() if flags_m else "0"
                    specs.append(DirectBridgeSpec("linux", cls, meth, fn, flags_str, nofpr))
                    label = f"{cls}:{meth}"
                    wrapper_to_methods[fn].append(label)
                    if nofpr:
                        nofpr_wrappers[fn].append(label)
            i += 1

    # 2. Manual registrations in sj_dst_opt_linux_register_direct / r12 / r28
    manual_extras = [
        ("AnimState", "Show", "sj_dir_anim_show_fast", True),
        ("AnimState", "PlayAnimation", "sj_dir_anim_play_anim_r26", False),
        ("SoundEmitter", "PlaySound", "sj_dir_sound_play_r27", False),
        ("AnimState", "SetRayTestOnBB", "sj_dir_anim_set_ray_test_on_bb", True),
        ("AnimState", "SetAddColour", "sj_dir_anim_set_add_colour5", False),
        ("AnimState", "SetMultColour", "sj_dir_anim_set_mult_colour5", False),
        ("net_ushortarray", "set", "sj_dir_nv_ushortarray_set", False),
        ("net_ushortarray", "set_local", "sj_dir_nv_ushortarray_set_local", False),
        ("Sim", "CreateEntity", "sj_dir_sim_create_entity_r28", False),
    ]
    for cls, meth, fn, nofpr in manual_extras:
        if fn in all_funcs:
            label = f"{cls}:{meth}"
            specs.append(
                DirectBridgeSpec(
                    "linux", cls, meth, fn, "SJ_DCALL_NOFPRCLOBBER" if nofpr else "0", nofpr
                )
            )
            wrapper_to_methods[fn].append(label)
            if nofpr:
                nofpr_wrappers[fn].append(label)

    # Also catch any sj_dir_* wrappers (including k_nv_dir_ctors / k_dir_addcomp_r28_fns)
    for m_arr in re.finditer(r"(k_nv_dir_ctors|k_dir_addcomp_r28_fns)\[[^\]]*\]\s*=\s*\{(.*?)\};", clean_keep, re.S):
        for fn in re.findall(r"\b(sj_\w+)\b", m_arr.group(2)):
            if fn in all_funcs:
                wrapper_to_methods[fn].append(f"Manual:{fn}")

    db_wrappers = set(wrapper_to_methods.keys())
    for fn in all_funcs:
        if fn.startswith("sj_dir_"):
            db_wrappers.add(fn)

    file_typedefs = extract_typedefs_in_text(strip_c_comments_and_strings(lin_c))

    # Build transitive helper map for Direct-Bridge wrappers
    wrapper_closure: Dict[str, Set[str]] = {}
    for w in db_wrappers:
        seen = {w}
        q = collections.deque([w])
        while q:
            cur = q.popleft()
            cf = all_funcs.get(cur)
            if not cf:
                continue
            for mc in re.finditer(r"\b([a-zA-Z_]\w*)\s*\(", cf.body):
                cal = mc.group(1)
                if cal in all_funcs and cal not in seen and not cal.startswith("sj_dir_"):
                    seen.add(cal)
                    q.append(cal)
        wrapper_closure[w] = seen

    helper_to_wrappers: Dict[str, List[str]] = collections.defaultdict(list)
    for w, members in wrapper_closure.items():
        for mem in members:
            helper_to_wrappers[mem].append(w)

    engine_calls: List[EngineCallSite] = []
    seen_sites: Set[Tuple[str, str, str, int]] = set()

    call_re = re.compile(
        r"\(\(\s*(\w+)\s*\)\s*\(\s*g_opt_pie\s*\+\s*(DST_OFF_\w+)\s*\)\)\s*\("
    )
    inline_call_re = re.compile(
        r"\(\(\s*([^()]+?\(\s*\*\s*\)\s*\([^()]*\))\s*\)\s*\(\s*g_opt_pie\s*\+\s*(DST_OFF_\w+)\s*\)\)\s*\("
    )
    # Also catch function-pointer-passed engine targets (e.g. sj_dir_ent_retire_r27
    # passing `(ent_retire_fn)(g_opt_pie + DST_OFF_DB_ENTITY_RETIRE_FN)` to a shared impl helper).
    fnptr_arg_re = re.compile(
        r"(?<!\()\(\s*(\w+)\s*\)\s*\(\s*g_opt_pie\s*\+\s*(DST_OFF_\w+)\s*\)"
    )

    for fname, fdef in all_funcs.items():
        is_db_caller = fname in helper_to_wrappers
        if not is_db_caller:
            continue
        local_typedefs = dict(file_typedefs)
        local_typedefs.update(extract_typedefs_in_text(fdef.body))

        matches = []
        matched_macro_pos: Set[Tuple[int, str]] = set()
        for m in call_re.finditer(fdef.body):
            matches.append((m.start(), m.group(1), m.group(2), None))
            matched_macro_pos.add((m.start(2), m.group(2)))
        for m in inline_call_re.finditer(fdef.body):
            matches.append((m.start(), "<inline>", m.group(2), m.group(1)))
            matched_macro_pos.add((m.start(2), m.group(2)))
        for m in fnptr_arg_re.finditer(fdef.body):
            if (m.start(2), m.group(2)) not in matched_macro_pos and m.group(1) in local_typedefs:
                matches.append((m.start(), m.group(1), m.group(2), None))
                matched_macro_pos.add((m.start(2), m.group(2)))

        for offset_in_body, td_name, rva_macro, inline_sig in matches:
            if rva_macro not in defines:
                continue
            rva_val = defines[rva_macro]
            if inline_sig:
                mi = re.match(r"(.+?)\(\s*\*\s*\)\s*\((.*)\)", inline_sig, re.S)
                ret_t, params_s = (mi.group(1).strip(), mi.group(2).strip()) if mi else ("void", "")
            elif td_name in local_typedefs:
                ret_t, params_s = local_typedefs[td_name]
            else:
                continue

            line_no = fdef.start_line + fdef.body[:offset_in_body].count("\n")
            slots, nparams, is_va = c_sig_to_abi_slots(params_s, "sysv")

            for owner in helper_to_wrappers[fname]:
                key = (owner, fname, rva_macro, line_no)
                if key in seen_sites:
                    continue
                seen_sites.add(key)
                meths = wrapper_to_methods.get(owner, [])
                has_g, g_offs, g_hlp, has_fdist = analyze_c_guard_for_wrapper(owner, rva_macro, all_funcs)
                engine_calls.append(
                    EngineCallSite(
                        platform="linux",
                        wrapper_fn=owner,
                        caller_fn=fname,
                        spec_methods=meths if meths else [owner],
                        rva_name=rva_macro,
                        rva_srv=rva_val,
                        rva_cli=None,
                        c_typedef_name=td_name,
                        c_ret_type=ret_t,
                        c_params_str=params_s,
                        c_provided_slots=slots,
                        c_param_count=nparams,
                        c_is_varargs=is_va,
                        source_line=line_no,
                        is_direct_bridge=True,
                        is_disabled=False,
                        has_reentry_guard=has_g,
                        guard_offsets=g_offs,
                        guard_helpers=g_hlp,
                        has_float_dist_guard=has_fdist,
                    )
                )

    return specs, engine_calls, dict(nofpr_wrappers)


def parse_lua_sinks(
    inject_win64_src: str, inject_linux_src: str
) -> Tuple[Dict[int, str], Dict[int, str], Dict[int, str]]:
    """
    Parse exact Lua C-API RVAs from dst/sj_dst_inject_win64.c & dst/sj_dst_inject.c.
    Returns (win64_cli_sinks, win64_srv_sinks, linux_srv_sinks): dict[rva] -> name
    """
    cli_sinks: Dict[int, str] = {}
    srv_sinks: Dict[int, str] = {}
    lin_sinks: Dict[int, str] = {}

    for m in re.finditer(
        r'\{\s*(0x[0-9a-fA-F]+)\s*,\s*(0x[0-9a-fA-F]+)\s*,\s*\{[^}]+\}\s*,\s*\(void\s*\*\)\s*\w+\s*,\s*"(lua[^"]*)"\s*\}',
        inject_win64_src,
    ):
        cli_sinks[int(m.group(1), 16)] = m.group(3)
        srv_sinks[int(m.group(2), 16)] = m.group(3)

    for m in re.finditer(
        r'\{\s*(0x[0-9a-fA-F]+)\s*,\s*\(void\s*\*\)\s*\w+\s*,\s*"(lua[^"]*)"\s*\}',
        inject_linux_src,
    ):
        lin_sinks[int(m.group(1), 16)] = m.group(2)

    return cli_sinks, srv_sinks, lin_sinks


TIER1_LUA_SINKS = {
    "lua_pcall",
    "lua_call",
    "lua_cpcall",
    "lua_error",
    "luaL_error",
    "luaL_argerror",
    "luaL_typerror",
    "luaL_callmeta",
    "lua_yield",
    "lua_resume",
    "lua_gc",
    "luaD_pcall",
    "luaD_throw",
}
