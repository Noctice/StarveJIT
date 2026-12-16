"""Interactive offline SVG flamegraph & Speedscope JSON exporters."""
from __future__ import annotations

import collections
import html as html_mod
import json
import re
from pathlib import Path
from typing import Any

from ..models import ALLOC_TYPE_NAMES, ProfileData

# ---- Interactive Offline SVG Flamegraph Exporter --------------------------

def _collect_zone_stacks(
    prof: ProfileData,
    start_ns: int | None,
    end_ns: int | None,
) -> dict[tuple[str, ...], int]:
    """Reconstruct exact self-time (microseconds) per main-thread zone stack."""
    main_th = next((th for th in prof.threads if th.is_main), None)
    if not main_th:
        return {}
    evs = [e for e in main_th.events if e.kind == 1 and e.dur_ns > 0]
    if not evs:
        return {}
    evs.sort(key=lambda e: (e.ts_ns, -e.dur_ns, e.depth))

    # Build interval tree via stack and accumulate self_ns per exact stack path
    stacks_ns: dict[tuple[str, ...], int] = collections.Counter()
    # stack entries: [start_ns, end_ns, name, child_ns]
    stk: list[list[Any]] = []

    def close_top() -> None:
        s0, e0, nm, ch_ns = stk.pop()
        self_ns = max(0, (e0 - s0) - ch_ns)
        if self_ns > 0:
            path = tuple([x[2] for x in stk] + [nm])
            stacks_ns[path] += self_ns
        if stk:
            stk[-1][3] += (e0 - s0)

    for ev in evs:
        s0 = ev.ts_ns
        e0 = ev.ts_ns + ev.dur_ns
        if start_ns is not None and e0 <= start_ns:
            continue
        if end_ns is not None and s0 >= end_ns:
            continue
        if start_ns is not None and s0 < start_ns:
            s0 = start_ns
        if end_ns is not None and e0 > end_ns:
            e0 = end_ns
        if e0 <= s0:
            continue
        while stk and stk[-1][1] <= s0:
            close_top()
        if stk and e0 > stk[-1][1]:
            e0 = stk[-1][1]
        if e0 <= s0:
            continue
        nm = prof.s(ev.name_id) or "<zone>"
        stk.append([s0, e0, nm, 0])
    while stk:
        close_top()

    # Convert ns -> integer microseconds (rounding up small nonzero leaves to >=1us)
    out: dict[tuple[str, ...], int] = collections.Counter()
    for path, ns in stacks_ns.items():
        us = max(1, (ns + 500) // 1000)
        out[path] += us
    return out


def _svg_frame_color(name: str, kind: str) -> str:
    if name == "root" or name.startswith("all "):
        return "#30363d"
    if name.startswith("[JIT #"):
        h = sum(ord(c) * (i + 1) for i, c in enumerate(name)) % 22
        return f"hsl({130 + h},55%,36%)"
    if name.startswith("[JIT Compiler]") or name.startswith("JIT:"):
        return "#8957e5"
    if name.startswith("GC:"):
        return "#da3633"
    if name.startswith("[C]") or name.startswith("[VM/C"):
        h = sum(ord(c) * (i + 1) for i, c in enumerate(name)) % 24
        return f"hsl({205 + h},68%,42%)"
    if name.startswith("[builtin"):
        return "#7c3aed"
    h = 0
    for ch in name:
        h = (h * 31 + ord(ch)) & 0xFFFFFFFF
    if kind == "alloc":
        return f"hsl({175 + (h % 35)},60%,36%)"
    if kind == "zones":
        return f"hsl({25 + (h % 35)},68%,42%)"
    return f"hsl({12 + (h % 44)},72%,42%)"


def _fmt_fg_unit(val: int, kind: str, sample_us: int) -> str:
    if kind == "alloc":
        if val >= 1024 * 1024:
            return f"{val / (1024.0 * 1024.0):.2f} MB"
        if val >= 1024:
            return f"{val / 1024.0:.1f} KB"
        return f"{val} B"
    if kind == "zones":
        if val >= 1000:
            return f"{val / 1000.0:.2f} ms"
        return f"{val} us"
    if sample_us > 0:
        est_ms = (val * sample_us) / 1000.0
        return f"{val:,} samples (~{est_ms:.1f} ms)"
    return f"{val:,} samples"


def export_flamegraph(
    profs: list[ProfileData],
    out_path: str | Path,
    kind: str = "lua",
    title: str | None = None,
    width: int = 1400,
    min_pct: float = 0.1,
    start_ms: float | None = None,
    end_ms: float | None = None,
    vm_states: set[str] | None = None,
    exclude_vm: set[str] | None = None,
    alloc_type: str | None = None,
    icicle: bool = False,
) -> dict[str, Any]:
    """Export a 100% offline, standalone interactive SVG flamegraph."""
    if kind not in ("lua", "zones", "alloc"):
        raise ValueError(f"unsupported flamegraph kind: {kind!r} (expected lua, zones, or alloc)")

    start_ns = int(start_ms * 1e6) if start_ms is not None else None
    end_ns = int(end_ms * 1e6) if end_ms is not None else None
    alloc_type_idx: int | None = None
    if alloc_type:
        if alloc_type not in ALLOC_TYPE_NAMES:
            raise ValueError(f"unknown alloc_type {alloc_type!r}; valid: {', '.join(ALLOC_TYPE_NAMES)}")
        alloc_type_idx = ALLOC_TYPE_NAMES.index(alloc_type)

    collapsed: dict[tuple[str, ...], int] = collections.Counter()
    sample_us = profs[0].sample_interval_us if (profs and len({p.sample_interval_us for p in profs}) == 1) else 0

    for prof in profs:
        if kind == "lua":
            for sp in prof.samples:
                if start_ns is not None and sp.ts_ns < start_ns:
                    continue
                if end_ns is not None and sp.ts_ns > end_ns:
                    continue
                if vm_states and sp.vmstate not in vm_states:
                    continue
                if exclude_vm and sp.vmstate in exclude_vm:
                    continue
                if not sp.frames:
                    continue
                names = tuple(prof.s(fid) or "<unknown>" for fid in sp.frames)
                collapsed[names] += sp.weight
        elif kind == "zones":
            z_stacks = _collect_zone_stacks(prof, start_ns, end_ns)
            for st, us in z_stacks.items():
                collapsed[st] += us
        elif kind == "alloc":
            for asmp in prof.alloc_samples:
                if start_ns is not None and asmp.ts_ns < start_ns:
                    continue
                if end_ns is not None and asmp.ts_ns > end_ns:
                    continue
                if alloc_type_idx is not None and asmp.obj_type != alloc_type_idx:
                    continue
                if not asmp.frames:
                    continue
                names = tuple(prof.s(fid) or "<unknown>" for fid in asmp.frames)
                collapsed[names] += asmp.bytes

    # Build trie
    root: dict[str, Any] = {"n": "all", "v": 0, "self": 0, "c": {}}
    for st, val in collapsed.items():
        root["v"] += val
        cur = root
        for fn in st:
            ch = cur["c"].get(fn)
            if ch is None:
                ch = {"n": fn, "v": 0, "self": 0, "c": {}}
                cur["c"][fn] = ch
            ch["v"] += val
            cur = ch
        cur["self"] += val

    total_v = root["v"]
    min_val = (total_v * max(0.0, min_pct) / 100.0) if total_v > 0 else 0.0

    # Layout rectangles: (x_frac, w_frac, depth, name, val, self_val)
    rects: list[tuple[float, float, int, str, int, int]] = []
    max_depth = 1

    def layout(node: dict[str, Any], x0: float, depth: int) -> None:
        nonlocal max_depth
        if depth + 1 > max_depth:
            max_depth = depth + 1
        w_frac = (node["v"] / total_v) if total_v > 0 else 1.0
        rects.append((x0, w_frac, depth, node["n"], node["v"], node["self"]))
        cx = x0
        for ch in sorted(node["c"].values(), key=lambda k: (-k["v"], k["n"])):
            if ch["v"] < min_val:
                continue
            layout(ch, cx, depth + 1)
            cx += ch["v"] / total_v

    if total_v > 0:
        layout(root, 0.0, 0)

    W = max(600, int(width))
    pad_x = 12
    plot_w = W - 2 * pad_x
    hdr_h = 62
    row_h = 19
    ftr_h = 34
    H = hdr_h + max(max_depth, 4) * row_h + ftr_h + 12

    kind_title = {"lua": "Lua + JIT CPU", "zones": "Native C++ & Lua Zones", "alloc": "Sampled Lua Allocations"}[kind]
    if title:
        main_title = title
    else:
        pnames = " + ".join(p.display_name for p in profs[:3])
        if len(profs) > 3:
            pnames += f" (+{len(profs) - 3})"
        main_title = f"StarveJIT Flamegraph — {kind_title} ({pnames})"

    sub_parts = [f"Total: {_fmt_fg_unit(total_v, kind, sample_us)}", f"Frames rendered: {len(rects):,}"]
    if start_ms is not None or end_ms is not None:
        s_txt = f"{start_ms:.0f}" if start_ms is not None else "0"
        e_txt = f"{end_ms:.0f}" if end_ms is not None else "end"
        sub_parts.append(f"Window: {s_txt}..{e_txt}ms")
    if alloc_type:
        sub_parts.append(f"Type: {alloc_type}")
    if vm_states:
        sub_parts.append(f"VM: {','.join(sorted(vm_states))}")
    if exclude_vm:
        sub_parts.append(f"Exclude VM: {','.join(sorted(exclude_vm))}")
    subtitle = " | ".join(sub_parts)

    _RE_XML_BAD = re.compile(r"[\x00-\x08\x0b\x0c\x0e-\x1f\x7f]")

    def xesc(s: str) -> str:
        clean = _RE_XML_BAD.sub("?", s).replace("\n", " ").replace("\r", " ").replace("\t", " ")
        return html_mod.escape(clean, quote=True)

    svg: list[str] = []
    svg.append('<?xml version="1.0" encoding="UTF-8" standalone="no"?>')
    svg.append(
        f'<svg version="1.1" width="{W}" height="{H}" viewBox="0 0 {W} {H}" '
        f'xmlns="http://www.w3.org/2000/svg">'
    )
    svg.append("<style>")
    svg.append(
        "text{font-family:-apple-system,BlinkMacSystemFont,'Segoe UI',Roboto,monospace;}"
        ".f{cursor:pointer;}"
        ".f rect{stroke:#0d1117;stroke-width:0.6;rx:2;ry:2;}"
        ".f:hover rect{stroke:#e6edf3;stroke-width:1.2;}"
        ".btn{cursor:pointer;}"
        ".btn rect{fill:#21262d;stroke:#30363d;stroke-width:1;rx:4;ry:4;}"
        ".btn:hover rect{fill:#30363d;stroke:#58a6ff;}"
    )
    svg.append("</style>")
    svg.append(f'<rect x="0" y="0" width="{W}" height="{H}" fill="#0d1117"/>')
    svg.append(
        f'<text x="{pad_x}" y="24" fill="#58a6ff" font-size="15" font-weight="700">{xesc(main_title)}</text>'
    )
    svg.append(
        f'<text x="{pad_x}" y="44" fill="#8b949e" font-size="11">{xesc(subtitle)}</text>'
    )
    # Interactive buttons
    bx_reset = W - pad_x - 210
    bx_search = W - pad_x - 102
    svg.append(
        f'<g class="btn" id="btn-reset" onclick="resetZoom()">'
        f'<rect x="{bx_reset}" y="12" width="98" height="24"/>'
        f'<text x="{bx_reset + 49}" y="28" fill="#e6edf3" font-size="11" text-anchor="middle">Reset Zoom</text></g>'
    )
    svg.append(
        f'<g class="btn" id="btn-search" onclick="promptSearch()">'
        f'<rect x="{bx_search}" y="12" width="102" height="24"/>'
        f'<text x="{bx_search + 51}" y="28" fill="#e6edf3" font-size="11" text-anchor="middle">Search (Ctrl+F)</text></g>'
    )
    svg.append(f'<g id="frames" data-total="{total_v}" data-plot-w="{plot_w}" data-pad-x="{pad_x}">')

    if total_v == 0:
        svg.append(
            f'<text x="{W // 2}" y="{hdr_h + 40}" fill="#8b949e" font-size="13" text-anchor="middle">'
            f'No {xesc(kind)} data matched the selected filters.</text>'
        )
    else:
        for x_frac, w_frac, depth, name, val, self_v in rects:
            rx = pad_x + x_frac * plot_w
            rw = max(0.6, w_frac * plot_w)
            if icicle:
                ry = hdr_h + depth * row_h
            else:
                ry = hdr_h + (max_depth - 1 - depth) * row_h
            pct = (val * 100.0 / total_v) if total_v else 0.0
            spct = (self_v * 100.0 / total_v) if total_v else 0.0
            fill = _svg_frame_color(name, kind)
            val_s = _fmt_fg_unit(val, kind, sample_us)
            self_s = _fmt_fg_unit(self_v, kind, sample_us)
            tip = f"{name} — Total: {val_s} ({pct:.2f}%), Self: {self_s} ({spct:.2f}%)"
            max_chars = int((rw - 6) / 6.7)
            lbl = ""
            if max_chars >= 3:
                lbl = name if len(name) <= max_chars else (name[:max_chars - 2] + "..")
            svg.append(
                f'<g class="f" data-x="{x_frac:.10f}" data-w="{w_frac:.10f}" data-d="{depth}" '
                f'data-v="{val}" data-n="{xesc(name)}" data-tip="{xesc(tip)}" data-fill="{fill}">'
                f'<title>{xesc(tip)}</title>'
                f'<rect x="{rx:.2f}" y="{ry}" width="{rw:.2f}" height="{row_h - 1}" fill="{fill}"/>'
                f'<text x="{rx + 3:.2f}" y="{ry + 13}" fill="#f0f6fc" font-size="11">{xesc(lbl)}</text></g>'
            )

    svg.append("</g>")
    fy = H - 12
    svg.append(
        f'<text id="details" x="{pad_x}" y="{fy}" fill="#e6edf3" font-size="12">'
        f'Hover a frame for details, click to zoom, Ctrl+F to search.</text>'
    )
    svg.append(
        f'<text id="matched" x="{W - pad_x}" y="{fy}" fill="#fde047" font-size="12" text-anchor="end"></text>'
    )
    svg.append(r"""<script type="application/ecmascript"><![CDATA[
(function(){
  var g = document.getElementById("frames");
  var details = document.getElementById("details");
  var matched = document.getElementById("matched");
  if(!g) return;
  var total = parseFloat(g.getAttribute("data-total")) || 1;
  var plotW = parseFloat(g.getAttribute("data-plot-w")) || 1000;
  var padX = parseFloat(g.getAttribute("data-pad-x")) || 12;
  var nodes = Array.prototype.slice.call(g.querySelectorAll("g.f"));
  var searchRe = null;

  function fitLabel(textEl, name, rw){
    var mc = Math.floor((rw - 6) / 6.7);
    if(mc < 3){ textEl.textContent = ""; return; }
    textEl.textContent = (name.length <= mc) ? name : (name.slice(0, mc - 2) + "..");
  }

  function zoomTo(zNode){
    var zx = zNode ? parseFloat(zNode.getAttribute("data-x")) : 0;
    var zw = zNode ? parseFloat(zNode.getAttribute("data-w")) : 1;
    var zd = zNode ? parseInt(zNode.getAttribute("data-d"), 10) : -1;
    if(zw <= 0) zw = 1;
    for(var i = 0; i < nodes.length; i++){
      var nd = nodes[i];
      var nx = parseFloat(nd.getAttribute("data-x"));
      var nw = parseFloat(nd.getAttribute("data-w"));
      var ndp = parseInt(nd.getAttribute("data-d"), 10);
      var rect = nd.querySelector("rect");
      var txt = nd.querySelector("text");
      var nm = nd.getAttribute("data-n");
      var eps = 1e-7;
      if(ndp < zd){
        if(nx <= zx + eps && nx + nw >= zx + zw - eps){
          nd.style.display = "";
          nd.style.opacity = "0.45";
          rect.setAttribute("x", padX.toFixed(2));
          rect.setAttribute("width", plotW.toFixed(2));
          txt.setAttribute("x", (padX + 3).toFixed(2));
          fitLabel(txt, nm, plotW);
        } else {
          nd.style.display = "none";
        }
      } else {
        if(nx + nw <= zx + eps || nx >= zx + zw - eps){
          nd.style.display = "none";
        } else {
          nd.style.display = "";
          nd.style.opacity = "1";
          var sx = Math.max(0, (nx - zx) / zw);
          var ex = Math.min(1, (nx + nw - zx) / zw);
          var rx = padX + sx * plotW;
          var rw = Math.max(0.6, (ex - sx) * plotW);
          rect.setAttribute("x", rx.toFixed(2));
          rect.setAttribute("width", rw.toFixed(2));
          txt.setAttribute("x", (rx + 3).toFixed(2));
          fitLabel(txt, nm, rw);
        }
      }
    }
  }

  function applySearch(q){
    searchRe = null;
    if(q){
      try { searchRe = new RegExp(q, "i"); } catch(e) { searchRe = null; }
    }
    var intervals = [];
    for(var i = 0; i < nodes.length; i++){
      var nd = nodes[i];
      var rect = nd.querySelector("rect");
      var txt = nd.querySelector("text");
      var nm = nd.getAttribute("data-n");
      var orig = nd.getAttribute("data-fill");
      var hit = searchRe ? searchRe.test(nm) : (q ? nm.toLowerCase().indexOf(q.toLowerCase()) >= 0 : false);
      if(q && hit){
        rect.setAttribute("fill", "#eab308");
        txt.setAttribute("fill", "#0d1117");
        var x = parseFloat(nd.getAttribute("data-x"));
        var w = parseFloat(nd.getAttribute("data-w"));
        intervals.push([x, x + w]);
      } else {
        rect.setAttribute("fill", orig);
        txt.setAttribute("fill", "#f0f6fc");
      }
    }
    if(!q){ matched.textContent = ""; return; }
    intervals.sort(function(a,b){ return a[0] - b[0]; });
    var covered = 0, curS = -1, curE = -1;
    for(var j = 0; j < intervals.length; j++){
      var a = intervals[j][0], b = intervals[j][1];
      if(a > curE){ if(curE > curS) covered += (curE - curS); curS = a; curE = b; }
      else if(b > curE){ curE = b; }
    }
    if(curE > curS) covered += (curE - curS);
    matched.textContent = "Matched: " + (covered * 100).toFixed(2) + "% (" + q + ")";
  }

  for(var i = 0; i < nodes.length; i++){
    (function(nd){
      nd.addEventListener("mouseenter", function(){ details.textContent = nd.getAttribute("data-tip") || ""; });
      nd.addEventListener("click", function(){ zoomTo(nd); });
    })(nodes[i]);
  }
  window.resetZoom = function(){ zoomTo(null); };
  window.promptSearch = function(){
    var q = window.prompt("Highlight frames matching regex or substring (empty clears):", "");
    if(q !== null) applySearch(q.trim());
  };
  window.addEventListener("keydown", function(e){
    if((e.ctrlKey || e.metaKey) && (e.key === "f" || e.key === "F")){
      e.preventDefault();
      window.promptSearch();
    } else if(e.key === "Escape"){
      applySearch("");
      zoomTo(null);
    }
  });
})();
]]></script>""")
    svg.append("</svg>\n")

    out_p = Path(out_path)
    out_p.parent.mkdir(parents=True, exist_ok=True)
    out_p.write_text("\n".join(svg), encoding="utf-8")
    return {"frames": len(rects), "total": total_v, "kind": kind}


# ---- Speedscope Flamegraph JSON Exporter ----------------------------------

def export_speedscope(prof: ProfileData, out_path: str | Path, include_alloc: bool = False) -> dict[str, int]:
    frame_index: dict[str, int] = {}
    frames_list: list[dict[str, Any]] = []

    def intern_frame(name: str) -> int:
        idx = frame_index.get(name)
        if idx is None:
            idx = len(frames_list)
            frame_index[name] = idx
            frames_list.append({"name": name})
        return idx

    profiles: list[dict[str, Any]] = []

    # Profile 1: Sampled Lua + JIT Call Stacks
    if prof.samples:
        ss_samples = []
        ss_weights = []
        step_us = max(prof.sample_interval_us, 1)
        for sp in prof.samples:
            if not sp.frames:
                continue
            ss_samples.append([intern_frame(prof.s(fid) or "<unknown>") for fid in sp.frames])
            ss_weights.append(sp.weight * step_us)
        if ss_samples:
            profiles.append({
                "type": "sampled",
                "name": f"Lua + JIT Call Stacks ({prof.display_name})",
                "unit": "microseconds",
                "startValue": 0,
                "endValue": sum(ss_weights),
                "samples": ss_samples,
                "weights": ss_weights,
            })

    # Profile 2: Main-thread Native C++ & Lua Zones (evented O/C)
    main_th = next((th for th in prof.threads if th.is_main), None)
    if main_th:
        zone_evs = [e for e in main_th.events if e.kind == 1 and e.dur_ns > 0]
        if zone_evs:
            # Build strictly well-nested O/C stream from non-overlapping interval tree
            zone_evs.sort(key=lambda e: (e.ts_ns, -e.dur_ns, e.depth))
            oc: list[dict[str, Any]] = []
            active_stack: list[tuple[int, int]] = []  # (end_ns, frame_idx)
            for ev in zone_evs:
                start_ns = ev.ts_ns
                end_ns = ev.ts_ns + ev.dur_ns
                while active_stack and active_stack[-1][0] <= start_ns:
                    a_end, a_fid = active_stack.pop()
                    oc.append({"type": "C", "frame": a_fid, "at": round(a_end / 1000.0, 3)})
                if active_stack and end_ns > active_stack[-1][0]:
                    end_ns = active_stack[-1][0]
                if end_ns <= start_ns:
                    continue
                fid = intern_frame(prof.s(ev.name_id) or "<zone>")
                oc.append({"type": "O", "frame": fid, "at": round(start_ns / 1000.0, 3)})
                active_stack.append((end_ns, fid))
            while active_stack:
                a_end, a_fid = active_stack.pop()
                oc.append({"type": "C", "frame": a_fid, "at": round(a_end / 1000.0, 3)})
            if oc:
                profiles.append({
                    "type": "evented",
                    "name": f"Native C++ & Lua Zones ({prof.display_name})",
                    "unit": "microseconds",
                    "startValue": oc[0]["at"],
                    "endValue": oc[-1]["at"],
                    "events": oc,
                })

    # Optional Profile 3: Sampled Lua Allocations (bytes)
    if include_alloc and prof.alloc_samples:
        al_samples = []
        al_weights = []
        for asmp in prof.alloc_samples:
            if not asmp.frames:
                continue
            al_samples.append([intern_frame(prof.s(fid) or "<unknown>") for fid in asmp.frames])
            al_weights.append(asmp.bytes)
        if al_samples:
            profiles.append({
                "type": "sampled",
                "name": f"Lua Allocations ({prof.display_name})",
                "unit": "bytes",
                "startValue": 0,
                "endValue": sum(al_weights),
                "samples": al_samples,
                "weights": al_weights,
            })

    doc = {
        "$schema": "https://www.speedscope.app/file-format-schema.json",
        "version": "0.0.1",
        "shared": {"frames": frames_list},
        "profiles": profiles,
        "name": f"StarveJIT Profile — {prof.display_name}",
        "exporter": "StarveJIT SJProf 2.0",
    }
    Path(out_path).parent.mkdir(parents=True, exist_ok=True)
    with open(out_path, "w", encoding="utf-8") as fp:
        json.dump(doc, fp, separators=(",", ":"))
    return {"profiles": len(profiles), "frames": len(frames_list)}

__all__ = [
    "export_flamegraph",
    "export_speedscope",
]
