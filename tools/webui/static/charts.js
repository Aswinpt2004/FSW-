/* Small SVG chart kit for the WARDEN console: no libraries, works offline.
   Thin 2px lines, recessive grid, one y-axis per panel, shared crosshair + tooltip across stacked panels,
   status overlays (mode band, hazard markers, fault onset) always labelled in text. */
(function () {
  "use strict";
  const NS = "http://www.w3.org/2000/svg";
  const tip = () => document.getElementById("tip");

  function el(name, attrs, parent) {
    const e = document.createElementNS(NS, name);
    for (const k in attrs || {}) e.setAttribute(k, attrs[k]);
    if (parent) parent.appendChild(e);
    return e;
  }
  function txt(parent, x, y, s, attrs) {
    const t = el("text", Object.assign({ x, y }, attrs || {}), parent);
    t.textContent = s;
    return t;
  }
  function niceTicks(lo, hi, n) {
    if (!(hi > lo)) { hi = lo + 1; }
    const span = hi - lo, raw = span / Math.max(1, n);
    const mag = Math.pow(10, Math.floor(Math.log10(raw)));
    const step = [1, 2, 2.5, 5, 10].map(m => m * mag).find(s => s >= raw) || raw;
    const out = [];
    for (let v = Math.ceil(lo / step) * step; v <= hi + step * 1e-9; v += step) out.push(+v.toFixed(10));
    return out;
  }
  function fmt(v, d) {
    if (v === null || v === undefined || Number.isNaN(v)) return "–";
    if (v === 0) return "0";
    const a = Math.abs(v);
    if (d !== undefined) return v.toFixed(d);
    if (a >= 1000) return v.toFixed(0);
    if (a >= 10) return v.toFixed(1);
    if (a >= 1) return v.toFixed(2);
    if (a >= 0.01) return v.toFixed(3);
    return v.toExponential(1);
  }
  function fmtT(s) {
    if (s === null || s === undefined) return "–";
    return s >= 600 ? `${s.toFixed(0)} s (${(s / 60).toFixed(1)} min)` : `${s.toFixed(1)} s`;
  }
  function nearest(arr, x) {
    let lo = 0, hi = arr.length - 1;
    while (hi - lo > 1) { const m = (lo + hi) >> 1; if (arr[m] < x) lo = m; else hi = m; }
    return Math.abs(arr[lo] - x) <= Math.abs(arr[hi] - x) ? lo : hi;
  }
  function showTip(html, ev) {
    const t = tip();
    t.innerHTML = html;
    t.classList.remove("hidden");
    const w = t.offsetWidth, h = t.offsetHeight;
    let x = ev.clientX + 14, y = ev.clientY + 14;
    if (x + w > window.innerWidth - 8) x = ev.clientX - w - 14;
    if (y + h > window.innerHeight - 8) y = ev.clientY - h - 14;
    t.style.left = x + "px"; t.style.top = y + "px";
  }
  function hideTip() { tip().classList.add("hidden"); }
  const esc = s => String(s).replace(/[&<>"']/g, c => ({ "&": "&amp;", "<": "&lt;", ">": "&gt;", '"': "&quot;", "'": "&#39;" }[c]));

  /* Stacked time-series panels.
     opts.runs: [{name, color, series:{t:[], key:[]}, modes:[{t,mode}], hazards:[{id,t}]}]
     opts.panels: [{key, title, unit, log, min, max, ref:{v,label}}]
     opts.onset: seconds or null */
  function timeseries(host, opts) {
    host.innerHTML = "";
    host.classList.add("chart");
    const W = Math.max(480, host.clientWidth || 900), padL = 62, padR = 16, ph = 118, gap = 26, bandH = 16;
    const runs = opts.runs.filter(r => r.series && r.series.t && r.series.t.length);
    const tmax = Math.max(1, ...runs.map(r => r.series.t[r.series.t.length - 1]));
    const top = 18 + runs.length * (bandH + 4) + 6;
    const H = top + opts.panels.length * (ph + gap) + 18;
    const svg = el("svg", { viewBox: `0 0 ${W} ${H}`, height: H, role: "img", "aria-label": opts.label || "telemetry" }, host);
    const x = t => padL + (t / tmax) * (W - padL - padR);

    // guard-mode bands, one per run, labelled
    const MODE_FILL = { NOMINAL: "var(--mode-nominal)", BOOT: "var(--surface-3)", DEGRADED: "var(--mode-degraded)",
      SAFE: "var(--mode-safe)", RECOVERY: "var(--mode-recovery)" };
    runs.forEach((r, i) => {
      const y = 18 + i * (bandH + 4);
      txt(svg, padL - 6, y + 12, r.name, { "text-anchor": "end" });
      if (!r.modes || !r.modes.length) {
        el("rect", { x: padL, y, width: W - padL - padR, height: bandH, fill: "var(--surface-2)", rx: 3 }, svg);
        txt(svg, padL + 6, y + 12, "no guard (plain F´): no mode changes", {});
        return;
      }
      r.modes.forEach((m, j) => {
        const t0 = m.t, t1 = j + 1 < r.modes.length ? r.modes[j + 1].t : tmax;
        const w = Math.max(1, x(t1) - x(t0));
        const rect = el("rect", { x: x(t0), y, width: w, height: bandH, fill: MODE_FILL[m.mode] || "var(--surface-3)" }, svg);
        rect.addEventListener("mousemove", ev => showTip(`<b>${esc(r.name)}</b>: guard mode <b>${esc(m.mode)}</b><br><span class="k">from</span> ${fmtT(t0)} <span class="k">to</span> ${fmtT(t1)}`, ev));
        rect.addEventListener("mouseleave", hideTip);
        if (w > 60) txt(svg, x(t0) + 5, y + 12, m.mode, { fill: m.mode === "NOMINAL" || m.mode === "BOOT" ? "var(--text-secondary)" : "#0b0b0b", "font-weight": 600, "pointer-events": "none" });
      });
    });

    const panels = [];
    opts.panels.forEach((p, i) => {
      const y0 = top + i * (ph + gap) + 14, y1 = y0 + ph - 14;
      let lo = p.min, hi = p.max;
      const vals = [];
      runs.forEach(r => (r.series[p.key] || []).forEach(v => { if (v !== null && isFinite(v)) vals.push(v); }));
      if (lo === undefined) lo = p.log ? Math.max(p.floor || 1e-3, Math.min(...vals.filter(v => v > 0))) : Math.min(0, ...vals);
      if (hi === undefined) hi = Math.max(...vals, p.ref ? p.ref.v : -Infinity);
      if (!(hi > lo)) hi = lo + 1;
      let yv;
      let ticks;
      if (p.log) {
        const l0 = Math.floor(Math.log10(lo)), l1 = Math.ceil(Math.log10(hi));
        yv = v => y1 - (Math.log10(Math.max(v, Math.pow(10, l0))) - l0) / Math.max(1, l1 - l0) * (y1 - y0);
        ticks = []; for (let k = l0; k <= l1; k++) ticks.push(Math.pow(10, k));
      } else {
        ticks = niceTicks(lo, hi, 4); lo = Math.min(lo, ticks[0]); hi = Math.max(hi, ticks[ticks.length - 1]);
        yv = v => y1 - (v - lo) / (hi - lo) * (y1 - y0);
      }
      txt(svg, padL, y0 - 4, p.title + (p.unit ? ` [${p.unit}]` : ""), { class: "ttl" });
      const g = el("g", { class: "grid" }, svg);
      ticks.forEach(tv => {
        const yy = yv(tv);
        el("line", { x1: padL, x2: W - padR, y1: yy, y2: yy }, g);
        txt(svg, padL - 6, yy + 4, p.log ? (tv >= 1 ? String(tv) : tv.toExponential(0)) : fmt(tv), { "text-anchor": "end" });
      });
      el("line", { class: "axis", x1: padL, x2: W - padR, y1: y1, y2: y1 }, svg);
      if (p.ref) {
        el("line", { x1: padL, x2: W - padR, y1: yv(p.ref.v), y2: yv(p.ref.v), stroke: "var(--text-secondary)", "stroke-dasharray": "2 4" }, svg);
        txt(svg, W - padR, yv(p.ref.v) - 4, p.ref.label, { "text-anchor": "end" });
      }
      runs.forEach(r => {
        const t = r.series.t, v = r.series[p.key] || [];
        let d = "";
        for (let k = 0; k < t.length; k++) {
          if (v[k] === null || !isFinite(v[k])) continue;
          d += (d ? "L" : "M") + x(t[k]).toFixed(1) + "," + yv(v[k]).toFixed(1);
        }
        el("path", { d, fill: "none", stroke: r.color, "stroke-width": 2, "stroke-linejoin": "round", "stroke-linecap": "round" }, svg);
      });
      panels.push({ p, y0, y1, yv });
    });

    // x axis
    const yb = top + opts.panels.length * (ph + gap) - gap + 4;
    niceTicks(0, tmax, 8).forEach(tv => txt(svg, x(tv), yb + 12, tv >= 1000 ? `${(tv / 1000).toFixed(tv % 1000 ? 1 : 0)}k` : String(tv), { "text-anchor": "middle" }));
    txt(svg, W - padR, yb + 12, "time [s]", { "text-anchor": "end" });

    // fault onset + hazard markers (text labels, not colour alone)
    const ytop = top, ybot = yb - 4;
    if (opts.onset !== null && opts.onset !== undefined) {
      el("line", { x1: x(opts.onset), x2: x(opts.onset), y1: ytop, y2: ybot, stroke: "var(--warning)", "stroke-width": 1.5, "stroke-dasharray": "5 4" }, svg);
      txt(svg, x(opts.onset) + 4, ytop + 10, `fault at ${opts.onset} s`, { fill: "var(--text-primary)" });
    }
    let hz = 0;
    runs.forEach(r => (r.hazards || []).forEach(h => {
      const xx = x(h.t);
      el("line", { x1: xx, x2: xx, y1: ytop, y2: ybot, stroke: r.color, "stroke-width": 1, "stroke-dasharray": "1 3" }, svg);
      const lab = txt(svg, xx + 3, ytop + 24 + (hz++ % 4) * 12, `✕ ${h.id.split("_")[0]} (${r.name})`, { fill: "var(--text-primary)" });
      lab.addEventListener("mousemove", ev => showTip(`<b>Hazard ${esc(h.id)}</b><br>${esc(r.name)} at ${fmtT(h.t)}`, ev));
      lab.addEventListener("mouseleave", hideTip);
    }));

    // shared crosshair + tooltip
    const xh = el("line", { class: "xhair", y1: ytop, y2: ybot, x1: -10, x2: -10 }, svg);
    const hit = el("rect", { x: padL, y: ytop, width: W - padL - padR, height: ybot - ytop, fill: "transparent" }, svg);
    hit.addEventListener("mousemove", ev => {
      const box = svg.getBoundingClientRect();
      const px = (ev.clientX - box.left) * (W / box.width);
      const t = Math.max(0, Math.min(tmax, (px - padL) / (W - padL - padR) * tmax));
      xh.setAttribute("x1", x(t)); xh.setAttribute("x2", x(t));
      let html = `<b>t = ${fmtT(t)}</b>`;
      runs.forEach(r => {
        const k = nearest(r.series.t, t);
        html += `<div><i style="background:${r.color}"></i><b>${esc(r.name)}</b></div>`;
        opts.panels.forEach(pp => { html += `<div><span class="k">${esc(pp.title)}:</span> ${fmt(r.series[pp.key][k])} ${esc(pp.unit || "")}</div>`; });
        if (r.modes && r.modes.length) {
          let m = r.modes[0].mode; r.modes.forEach(mm => { if (mm.t <= t) m = mm.mode; });
          html += `<div><span class="k">guard mode:</span> ${esc(m)}</div>`;
        }
      });
      showTip(html, ev);
    });
    hit.addEventListener("mouseleave", () => { xh.setAttribute("x1", -10); xh.setAttribute("x2", -10); hideTip(); });
    hit.parentNode.insertBefore(hit, xh);   // crosshair drawn above the hit area
  }

  /* Horizontal bars with a target line. items: [{label, value, text, color, title}] */
  function bars(host, items, opt) {
    host.innerHTML = ""; host.classList.add("chart");
    const W = Math.max(360, host.clientWidth || 600), padL = opt.padL || 210, padR = 70, bh = 18, gap = 10;
    const H = 24 + items.length * (bh + gap) + 18;
    const svg = el("svg", { viewBox: `0 0 ${W} ${H}`, height: H, role: "img", "aria-label": opt.label || "bars" }, host);
    const max = opt.max || Math.max(...items.map(i => i.value), opt.target || 0) * 1.1 || 1;
    const x = v => padL + v / max * (W - padL - padR);
    niceTicks(0, max, 5).forEach(tv => {
      if (tv > max) return;
      el("line", { x1: x(tv), x2: x(tv), y1: 16, y2: H - 18, stroke: "var(--grid)" }, svg);
      txt(svg, x(tv), H - 4, opt.tick ? opt.tick(tv) : fmt(tv), { "text-anchor": "middle" });
    });
    items.forEach((it, i) => {
      const y = 22 + i * (bh + gap);
      txt(svg, padL - 8, y + 13, it.label, { "text-anchor": "end", fill: "var(--text-primary)" });
      el("rect", { x: padL, y, width: W - padL - padR, height: bh, rx: 4, fill: "var(--grid)" }, svg);
      const w = Math.max(2, x(it.value) - padL);
      const r = el("rect", { x: padL, y, width: w, height: bh, rx: 4, fill: it.color }, svg);
      r.addEventListener("mousemove", ev => showTip(it.title || `${esc(it.label)}: ${esc(it.text)}`, ev));
      r.addEventListener("mouseleave", hideTip);
      txt(svg, padL + w + 6, y + 13, it.text, { fill: "var(--text-primary)" });
    });
    if (opt.target !== undefined) {
      el("line", { x1: x(opt.target), x2: x(opt.target), y1: 12, y2: H - 18, stroke: "var(--text-primary)", "stroke-dasharray": "4 3" }, svg);
      txt(svg, x(opt.target) + 4, 12, opt.targetLabel || "target", { fill: "var(--text-primary)" });
    }
  }

  /* Dots on a log time axis. rows: [{label, values:[s|null], note}] */
  function logdots(host, rows, opt) {
    host.innerHTML = ""; host.classList.add("chart");
    const W = Math.max(420, host.clientWidth || 700), padL = 190, padR = 120, rh = 24;
    const H = 26 + rows.length * rh + 22;
    const svg = el("svg", { viewBox: `0 0 ${W} ${H}`, height: H, role: "img", "aria-label": opt.label || "detection times" }, host);
    const l0 = -1, l1 = 4, x = v => padL + (Math.log10(Math.max(v, 0.1)) - l0) / (l1 - l0) * (W - padL - padR);
    [0.1, 1, 10, 100, 1000, 10000].forEach(tv => {
      el("line", { x1: x(tv), x2: x(tv), y1: 18, y2: H - 20, stroke: "var(--grid)" }, svg);
      txt(svg, x(tv), H - 6, tv >= 1000 ? `${tv / 1000}k s` : `${tv} s`, { "text-anchor": "middle" });
    });
    if (opt.target) {
      el("line", { x1: x(opt.target), x2: x(opt.target), y1: 12, y2: H - 20, stroke: "var(--text-primary)", "stroke-dasharray": "4 3" }, svg);
      txt(svg, x(opt.target) + 4, 12, opt.targetLabel, { fill: "var(--text-primary)" });
    }
    rows.forEach((r, i) => {
      const y = 30 + i * rh;
      txt(svg, padL - 8, y + 4, r.label, { "text-anchor": "end", fill: "var(--text-primary)" });
      el("line", { x1: padL, x2: W - padR, y1: y, y2: y, stroke: "var(--grid)" }, svg);
      (r.values2 || []).forEach(v => {
        if (v === null || v === undefined) return;
        const c = el("circle", { cx: x(v), cy: y, r: 6, fill: "none", stroke: "var(--text-primary)", "stroke-width": 2 }, svg);
        c.addEventListener("mousemove", ev => showTip(`<b>${esc(r.label)}</b><br>DEGRADED/SAFE seen by the ground ${fmtT(v)} after the fault`, ev));
        c.addEventListener("mouseleave", hideTip);
      });
      const got = r.values.filter(v => v !== null && v !== undefined);
      got.forEach(v => {
        const c = el("circle", { cx: x(v), cy: y, r: 5, fill: "var(--series-2)", stroke: "var(--surface-1)", "stroke-width": 2 }, svg);
        c.addEventListener("mousemove", ev => showTip(`<b>${esc(r.label)}</b><br>guard reaction ${fmtT(v)} after the fault`, ev));
        c.addEventListener("mouseleave", hideTip);
      });
      const miss = r.values.length - got.length;
      txt(svg, W - padR + 8, y + 4, r.note || (miss ? `${miss}/${r.values.length}: no guard reaction` : ""), { fill: "var(--text-secondary)" });
    });
  }

  /* Ring gauge: value 0..1 against a target, big number in the centre (text, never colour alone). */
  function ring(value, opt) {
    opt = opt || {};
    const S = opt.size || 120, r = S / 2 - 9, c = 2 * Math.PI * r;
    const svg = el("svg", { viewBox: `0 0 ${S} ${S}`, width: S, height: S, class: "ring", role: "img", "aria-label": opt.label || "gauge" });
    const g = el("g", { transform: `rotate(-90 ${S / 2} ${S / 2})` }, svg);
    el("circle", { cx: S / 2, cy: S / 2, r, fill: "none", stroke: "var(--grid)", "stroke-width": 9 }, g);
    const v = Math.max(0, Math.min(1, value || 0));
    if (value !== null && value !== undefined)
      el("circle", { cx: S / 2, cy: S / 2, r, fill: "none", stroke: opt.color || "var(--series-2)", "stroke-width": 9, "stroke-linecap": "round",
        "stroke-dasharray": `${(v * c).toFixed(1)} ${c.toFixed(1)}` }, g);
    if (opt.target !== undefined) {
      const a = opt.target * 2 * Math.PI - Math.PI / 2, x1 = S / 2 + (r - 8) * Math.cos(a), y1 = S / 2 + (r - 8) * Math.sin(a);
      const x2 = S / 2 + (r + 8) * Math.cos(a), y2 = S / 2 + (r + 8) * Math.sin(a);
      el("line", { x1, y1, x2, y2, stroke: "var(--text-primary)", "stroke-width": 2 }, svg);
    }
    txt(svg, S / 2, S / 2 + 2, opt.text || "", { "text-anchor": "middle", "font-size": opt.fs || 22, "font-weight": 700, fill: "var(--text-primary)" });
    if (opt.sub) txt(svg, S / 2, S / 2 + 20, opt.sub, { "text-anchor": "middle", "font-size": 10.5, fill: "var(--text-secondary)" });
    return svg;
  }

  window.Charts = { timeseries, bars, logdots, ring, fmt, fmtT, esc, showTip, hideTip };
})();
