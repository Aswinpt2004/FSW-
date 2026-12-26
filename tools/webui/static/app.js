/* WARDEN-FSW mission console: single-page app over the local API (tools/webui/server.py). No external code. */
(function () {
  "use strict";
  const C = window.Charts, esc = C.esc, fmt = C.fmt, fmtT = C.fmtT;
  const app = document.getElementById("app");
  const css = name => getComputedStyle(document.documentElement).getPropertyValue(name).trim();
  const PLAIN = () => css("--series-1"), WARDEN = () => css("--series-2");
  let RUNS = null;          // cached /api/runs
  let pollTimer = null;     // page-local polling (job log)

  // ------------------------------------------------------------------ icons (24px stroke)
  const ICON = {
    overview: '<path d="M3 13h8V3H3zM13 21h8V11h-8zM3 21h8v-6H3zM13 3v6h8V3z"/>',
    campaigns: '<path d="M4 20V10M10 20V4M16 20v-7M22 20H2"/>',
    scenarios: '<path d="M12 2 2 7l10 5 10-5-10-5zM2 17l10 5 10-5M2 12l10 5 10-5"/>',
    runs: '<path d="M3 12h4l3-8 4 16 3-8h4"/>',
    jobs: '<path d="m4 17 6-6-6-6M12 19h8"/>',
    policy: '<path d="M12 2 4 6v6c0 5 3.4 8.6 8 10 4.6-1.4 8-5 8-10V6z"/><path d="m9 12 2 2 4-4"/>',
    docs: '<path d="M14 2H6a2 2 0 0 0-2 2v16a2 2 0 0 0 2 2h12a2 2 0 0 0 2-2V8z"/><path d="M14 2v6h6M8 13h8M8 17h6"/>',
    video: '<rect x="2" y="5" width="15" height="14" rx="2"/><path d="m17 10 5-3v10l-5-3z"/>',
    api: '<path d="M8 6 2 12l6 6M16 6l6 6-6 6M14 4l-4 16"/>',
    play: '<path d="M6 4l14 8-14 8z"/>',
    test: '<path d="M9 3h6M10 3v6L4 19a1 1 0 0 0 1 2h14a1 1 0 0 0 1-2L14 9V3"/>',
    hammer: '<path d="m15 12-8.5 8.5a2.1 2.1 0 0 1-3-3L12 9M17.6 6.4l-1.2-1.2a2 2 0 0 0-2.8 0L12 6.8 17.2 12l1.6-1.6a2 2 0 0 0 0-2.8l-1.2-1.2"/>',
    key: '<circle cx="7.5" cy="15.5" r="4.5"/><path d="m10.7 12.3 9.3-9.3M17 6l3 3M14 9l2 2"/>',
    lock: '<rect x="4" y="11" width="16" height="10" rx="2"/><path d="M8 11V7a4 4 0 0 1 8 0v4"/>',
    rocket: '<path d="M5 15c-1.5 1.5-2 5-2 5s3.5-.5 5-2M15 9l-6 6M9 15l-3-1 2-5 5-2 6-4 .5 .5-4 6-2 5-5 2z"/>',
    search: '<circle cx="11" cy="11" r="7"/><path d="m21 21-4.3-4.3"/>',
    sun: '<circle cx="12" cy="12" r="4"/><path d="M12 2v2M12 20v2M4.9 4.9l1.4 1.4M17.7 17.7l1.4 1.4M2 12h2M20 12h2M4.9 19.1l1.4-1.4M17.7 6.3l1.4-1.4"/>',
    moon: '<path d="M21 12.8A9 9 0 1 1 11.2 3a7 7 0 0 0 9.8 9.8z"/>',
    refresh: '<path d="M21 12a9 9 0 1 1-3-6.7L21 8M21 3v5h-5"/>',
  };
  const icon = (n, cls) => `<svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.8" stroke-linecap="round" stroke-linejoin="round" class="${cls || ""}" aria-hidden="true">${ICON[n] || ""}</svg>`;
  const NAV = [["Mission", [["overview", "Overview"], ["campaigns", "Campaigns"], ["scenarios", "Scenarios"], ["runs", "Runs"]]],
    ["Operate", [["jobs", "Jobs"], ["policy", "Policy"]]], ["Learn", [["docs", "Docs"], ["video", "Video"], ["api", "API"]]]];

  // ------------------------------------------------------------------ helpers
  async function api(path, opts) {
    const o = Object.assign({ headers: {} }, opts || {});
    if (o.body !== undefined) { o.method = o.method || "POST"; o.headers["Content-Type"] = "application/json"; o.body = JSON.stringify(o.body); }
    if (o.method && o.method !== "GET") o.headers["X-Warden-UI"] = "1";
    const r = await fetch(path, o);
    let data = null;
    try { data = await r.json(); } catch (e) { data = { error: `HTTP ${r.status}` }; }
    if (!r.ok) { const err = new Error(data && data.error || `HTTP ${r.status}`); err.status = r.status; throw err; }
    return data;
  }
  function h(tag, attrs, ...kids) {
    const e = document.createElement(tag);
    for (const k in attrs || {}) {
      const v = attrs[k];
      if (v === null || v === undefined || v === false) continue;
      if (k.startsWith("on")) e.addEventListener(k.slice(2), v);
      else if (k === "class") e.className = v;
      else if (k === "html") e.innerHTML = v;
      else e.setAttribute(k, v === true ? "" : v);
    }
    for (const kid of kids.flat(Infinity)) {
      if (kid === null || kid === undefined || kid === false) continue;
      e.appendChild(kid instanceof Node ? kid : document.createTextNode(String(kid)));
    }
    return e;
  }
  const pill = (text, cls) => h("span", { class: "pill " + (cls || "") }, text);
  const card = (...kids) => h("div", { class: "card" }, ...kids);
  const cardH = (title, sub, right) => h("div", { class: "card-h" }, h("div", {}, h("h2", {}, title), sub ? h("div", { class: "sub" }, sub) : null), right || null);
  const errBox = e => h("div", { class: "err-box" }, h("b", {}, "Not available: "), e.message || String(e));
  const pct = r => r === null || r === undefined ? "–" : (100 * r).toFixed(1) + " %";
  function stat(label, value, sub, cls) {
    return h("div", { class: "card stat " + (cls || "") }, h("div", { class: "label" }, label), h("div", { class: "value" }, value), sub ? h("div", { class: "sub" }, sub) : null);
  }
  function table(cols, rows, opt) {
    opt = opt || {};
    return h("div", { class: opt.scroll === false ? "" : "scroll" }, h("table", {},
      h("thead", {}, h("tr", {}, cols.map(c => h("th", { class: c.num ? "num" : "" }, c.label)))),
      h("tbody", {}, rows.map(r => {
        const tr = h("tr", { class: opt.onclick ? "click" : "" }, cols.map(c => {
          const v = c.render ? c.render(r) : r[c.key];
          return h("td", { class: c.num ? "num" : "" }, v === null || v === undefined ? "–" : v);
        }));
        if (opt.onclick) tr.addEventListener("click", () => opt.onclick(r, tr));
        return tr;
      }))));
  }
  function setPage(name, title, crumb) {
    document.querySelectorAll("#nav a").forEach(a => a.classList.toggle("on", a.dataset.page === name));
    document.getElementById("title").textContent = title;
    document.getElementById("crumb").textContent = crumb || "WARDEN-FSW";
    document.title = `${title} · WARDEN-FSW`;
  }
  function loading() {
    app.innerHTML = "";
    app.appendChild(h("div", { class: "stack" }, h("div", { class: "skel" }), h("div", { class: "grid g3" }, h("div", { class: "skel" }), h("div", { class: "skel" }), h("div", { class: "skel" }))));
  }
  async function runsList(force) {
    if (!RUNS || force) RUNS = await api("/api/runs" + (force ? "?refresh=1" : ""));
    return RUNS;
  }
  const hazText = hz => hz && hz.length ? hz.map(x => x.split("_")[0]).join(" ") : "";
  let pendingDraws = [];
  const later = fn => pendingDraws.push(fn);
  function drawPending() { const p = pendingDraws; pendingDraws = []; requestAnimationFrame(() => p.forEach(f => f())); }
  const mainCampaigns = list => list.filter(c => !c.superseded && c.set !== "nominal" && c.set !== "held-out 1 (seen)");
  const termBar = label => h("div", { class: "bar" }, h("i", { style: "background:#ec6a5e" }), h("i", { style: "background:#f4bf4f" }), h("i", { style: "background:#61c554" }), label);

  // ------------------------------------------------------------------ overview
  const ORBIT = `<svg class="orbit" viewBox="0 0 360 300" role="img" aria-label="CubeSat orbiting Earth, protected by WARDEN">
    <defs><radialGradient id="earth" cx="38%" cy="32%" r="75%"><stop offset="0" stop-color="#6fc3ff"/><stop offset=".45" stop-color="#2a6fc7"/><stop offset="1" stop-color="#0b2350"/></radialGradient>
    <radialGradient id="atm" cx="50%" cy="50%" r="50%"><stop offset=".78" stop-color="rgba(111,195,255,0)"/><stop offset="1" stop-color="rgba(111,195,255,.35)"/></radialGradient></defs>
    <circle cx="180" cy="150" r="118" fill="none" stroke="rgba(143,208,255,.28)" stroke-dasharray="3 7"/>
    <circle class="ring-pulse" cx="180" cy="150" r="86" fill="none" stroke="rgba(79,168,238,.5)" stroke-width="2"/>
    <circle cx="180" cy="150" r="74" fill="url(#atm)"/><circle cx="180" cy="150" r="64" fill="url(#earth)"/>
    <g fill="rgba(140,225,180,.5)"><path d="M150 112c9-9 26-8 30 2 3 8-6 12-3 20s14 10 10 18-16 6-22-2-6-14-14-16-9-14-1-22z"/><path d="M196 150c8-4 20 0 22 10s-4 22-12 24-10-8-12-16-5-15 2-18z"/><path d="M200 106c6-3 16-1 18 5s-6 7-12 5-10-7-6-10z"/></g>
    <path d="M180 86c-35 0-64 29-64 64" stroke="rgba(255,255,255,.18)" stroke-width="3" fill="none"/>
    <g class="sat"><g transform="translate(180 32)"><rect x="-30" y="-7" width="20" height="14" rx="2" fill="#2f6fd6" stroke="#8fd0ff"/><rect x="10" y="-7" width="20" height="14" rx="2" fill="#2f6fd6" stroke="#8fd0ff"/>
      <rect x="-10" y="-10" width="20" height="20" rx="4" fill="#dfe8f5"/><circle cx="-3.5" cy="-1" r="2" fill="#13233a"/><circle cx="3.5" cy="-1" r="2" fill="#13233a"/>
      <path d="M-3 4q3 3 6 0" stroke="#13233a" stroke-width="1.4" fill="none"/><line x1="0" y1="-10" x2="0" y2="-17" stroke="#dfe8f5" stroke-width="1.5"/><circle cx="0" cy="-18" r="2" fill="#f0a95a"/></g></g>
    <g transform="translate(290 238)"><path d="M0-22-16-15v10c0 11 7 19 16 23 9-4 16-12 16-23v-10z" fill="rgba(51,140,237,.25)" stroke="#4fa8ee" stroke-width="2"/><path d="m-7 0 5 5 9-10" stroke="#eef3fb" stroke-width="2.6" fill="none" stroke-linecap="round" stroke-linejoin="round"/></g>
  </svg>`;

  async function pageOverview() {
    setPage("overview", "Mission overview", "Mission");
    loading();
    const [st, camps, nom] = await Promise.all([api("/api/status").catch(e => ({ _err: e })), api("/api/campaigns"), api("/api/nominal")]);
    const cs = camps.campaigns, by = Object.fromEntries(cs.map(c => [c.name, c]));
    const nv = Object.fromEntries(nom.reports.map(n => [n.version, n]));
    const v3h = by.rulesv3_heldout3, v3n = nv.v3 && nv.v3.warden;
    const worstP99 = Math.max(...nom.reports.map(n => n.warden.latency_req_p99_ms_worst));
    app.innerHTML = "";
    const hero = h("div", { class: "card hero" },
      h("div", {}, h("div", { class: "eyebrow" }, "Runtime guard · NASA F´ v4.4.2 · simulated 3U CubeSat"),
        h("h1", { html: "Every command checked <span>before it reaches the hardware</span>" }),
        h("p", { class: "lead" }, "WARDEN sits between F´ flight software and the actuators. It enforces a signed capability policy, physical invariants and two-stage commands, and hands control to a small safe controller when something goes wrong. Fly the fault campaigns, inspect every run, and check the published numbers."),
        h("div", { class: "kpis" },
          h("div", { class: "kpi" }, h("div", { class: "k" }, "Held-out containment · v3"), h("div", { class: "v" }, v3h ? `${v3h.contained}/${v3h.contained_of}` : "–", h("small", {}, v3h ? pct(v3h.ratio) : "")), h("div", { class: "s" }, "held-out set 3 (a weaker set)")),
          h("div", { class: "kpi" }, h("div", { class: "k" }, "False interventions · v3"), h("div", { class: "v" }, v3n ? fmt(v3n.episodes_per_10_orbits, 1) : "–", h("small", {}, "/ 10 orbits")), h("div", { class: "s" }, "100 fault-free orbits; target < 1")),
          h("div", { class: "kpi" }, h("div", { class: "k" }, "Guard latency p99"), h("div", { class: "v" }, fmt(worstP99), h("small", {}, "ms")), h("div", { class: "s" }, "worst nominal run; target < 5 ms")))),
      h("div", { html: ORBIT, style: "display:grid" }));
    app.appendChild(h("div", { class: "stack" }, hero,
      h("div", {}, h("div", { class: "card-h" }, h("div", {}, h("h2", {}, "Version journey"), h("div", { class: "sub" }, "Rules were frozen before each held-out set was written. Ring: containment on that version's new held-out faults (tick = 90 % target)."))),
        versionCards(by, nv)),
      targetsCard(cs, nom.reports),
      h("div", { class: "grid wide-left" }, h("div", { class: "stack" }, containmentCard(cs), nominalCard(nom.reports)), systemCard(st))));
    drawPending();
  }

  function versionCards(by, nv) {
    const V = [["v1", "heldout", "fault", "Rules frozen (rules-frozen-v1). Held-out set 1 missed the 90 % target, and v1 intervened too often in fault-free orbits."],
      ["v2", "rulesv2_heldout2", "rulesv2_fault", "Policy fallback, payload-only power budget, wheel damping in safe mode. One nominal hazard after a host stall quarantined the safe controller."],
      ["v3", "rulesv3_heldout3", "rulesv3_fault", "Stall handling: frames ahead of a stalled guard count as heartbeats; the safe controller is never quarantined. Held-out set 3 is weaker."]];
    return h("div", { class: "versions" }, V.map(([v, ho, dev, note]) => {
      const c = by[ho], d = by[dev], n = nv[v] && nv[v].warden;
      const good = c && c.ratio >= 0.9;
      return h("div", { class: "card ver" },
        h("div", { class: "row spread" }, h("span", { class: "tag" }, h("i", {}, v), `Version ${v.slice(1)}`), good ? pill("held-out target met", "good") : pill("held-out target missed", "bad")),
        h("div", { class: "body" }, C.ring(c ? c.ratio : null, { text: c ? `${c.contained}/${c.contained_of}` : "–", sub: c ? pct(c.ratio) : "", target: 0.9, color: good ? "var(--series-2)" : "var(--critical)", label: `${v} held-out containment` }),
          h("dl", {}, h("dt", {}, "Held-out set"), h("dd", {}, c ? c.set : "–"),
            h("dt", {}, "Development set"), h("dd", {}, d ? `${d.contained}/${d.contained_of}` : "–"),
            h("dt", {}, "Plain F´ hazard runs (held-out)"), h("dd", {}, c ? `${c.plain_hazard_runs}/${c.plain_runs}` : "–"),
            h("dt", {}, "Interventions / 10 orbits"), h("dd", {}, n ? fmt(n.episodes_per_10_orbits, 1) : "–"),
            h("dt", {}, "Nominal hazard runs"), h("dd", {}, n ? n.runs_with_hazard : "–"))),
        h("div", { class: "note" }, note));
    }));
  }

  function targetsCard(camps, noms) {
    const held = mainCampaigns(camps).filter(c => c.set.startsWith("held-out"));
    const T = [];
    held.forEach(c => T.push({ t: `Containment ≥ 90 % · ${c.version} ${c.set}`, v: `${c.contained}/${c.contained_of} = ${pct(c.ratio)}`, ok: c.ratio !== null && c.ratio >= 0.9 }));
    noms.forEach(n => {
      const w = n.warden || {};
      T.push({ t: `Nominal · ${n.version}: 0 hazardous, < 1 intervention / 10 orbits`, v: `${fmt(w.episodes_per_10_orbits, 1)} / 10 orbits · ${w.hazardous_interventions} hazardous · ${w.runs_with_hazard} hazard runs`,
        ok: w.episodes_per_10_orbits < 1 && w.hazardous_interventions === 0 && w.runs_with_hazard === 0 });
    });
    const lat = Math.max(...noms.map(n => n.warden.latency_req_p99_ms_worst));
    T.push({ t: "Guard request latency p99 < 5 ms (all nominal studies)", v: `${fmt(lat)} ms worst run`, ok: lat < 5 });
    const grid = h("div", { class: "targets" });
    const draw = extra => {
      grid.innerHTML = "";
      T.concat(extra || []).forEach(x => grid.appendChild(h("div", { class: "target " + (x.ok ? "ok" : "bad") },
        h("div", { class: "badge" }, x.ok ? "✓" : "✕"), h("div", {}, h("div", { class: "t" }, x.t), h("div", { class: "m" }, x.v), h("div", { class: "st" }, x.ok ? "met" : "missed")))));
    };
    draw([{ t: "Detection within 2 control cycles (0.4 s)", v: "loading…", ok: false }]);
    const latest = held.filter(x => x.version === "v3")[0] || held[held.length - 1];
    if (latest) api("/api/campaigns/" + latest.name).then(d => {
      const w = d.runs.filter(r => r.mode === "warden" && r.onset_s !== null);
      const fast = w.filter(r => r.detect_s !== null && r.detect_s <= 0.4).length;
      const gfast = w.filter(r => r.ground_detect_s !== null && r.ground_detect_s <= 0.4).length;
      draw([{ t: `Detection within 2 control cycles (0.4 s) · ${latest.version} ${latest.set}`, v: `guard ${fast}/${w.length} · ground-observed ${gfast}/${w.length}`, ok: fast === w.length && gfast === w.length }]);
    }).catch(() => draw([]));
    return card(cardH("Targets, as measured", "Computed live from results/campaigns. A run that never detects counts as a miss."), grid);
  }

  function containmentCard(camps) {
    const list = mainCampaigns(camps);
    const host = h("div", {});
    later(() => C.bars(host, list.map(c => ({
      label: `${c.version} · ${c.set}`, value: c.ratio === null ? 0 : c.ratio * 100,
      text: `${c.contained}/${c.contained_of} · ${pct(c.ratio)}`, color: WARDEN(),
      title: `<b>${esc(c.label)}</b><br>plain F´ hazard runs ${c.plain_hazard_runs}/${c.plain_runs}<br>WARDEN hazard runs ${c.warden_hazard_runs}/${c.warden_runs}`
    })), { max: 100, target: 90, targetLabel: "target 90 %", tick: v => v + " %", padL: 170, label: "containment by campaign" }));
    return card(cardH("Containment where plain F´ reached a hazard", "Runs where plain F´ failed and WARDEN kept the spacecraft safe, same scenario and seed."), host,
      h("details", {}, h("summary", {}, "Table view"),
        table([{ label: "Campaign", key: "label" }, { label: "Plain F´ hazard runs", render: c => `${c.plain_hazard_runs}/${c.plain_runs}`, num: 1 },
          { label: "WARDEN hazard runs", render: c => `${c.warden_hazard_runs}/${c.warden_runs}`, num: 1 },
          { label: "Contained", render: c => `${c.contained}/${c.contained_of}`, num: 1 }, { label: "Ratio", render: c => pct(c.ratio), num: 1 }], list, { scroll: false })));
  }
  function nominalCard(noms) {
    const host = h("div", {});
    later(() => C.bars(host, noms.map(n => ({ label: `${n.version} · 100 orbits`, value: n.warden.episodes_per_10_orbits,
      text: `${fmt(n.warden.episodes_per_10_orbits, 1)} / 10 orbits`, color: WARDEN(),
      title: `<b>${esc(n.label)}</b><br>episodes ${n.warden.episodes}, hazardous interventions ${n.warden.hazardous_interventions}, runs with a hazard ${n.warden.runs_with_hazard}` })),
    { target: 1, targetLabel: "target < 1", padL: 170, label: "interventions per 10 orbits" }));
    return card(cardH("False interventions in fault-free orbits", "WARDEN intervention episodes per 10 orbits, 100-orbit nominal studies."), host,
      h("p", { class: "muted", style: "font-size:12px;margin-top:8px" }, "v1 as counted in its committed report (12.9); recounted the v2 way (without the safe controller's own commands) it is 12.7. v3: 0 on a quiet host; the v3 stall fixes were not exercised there."));
  }
  function systemCard(st) {
    if (st._err) return card(errBox(st._err));
    const a = st.artifacts || {}, running = st.container_state === "running";
    const line = (k, ok, v) => h("div", { class: "row spread", style: "padding:7px 0;border-bottom:1px solid var(--grid)" }, h("span", { class: "muted" }, k),
      h("span", { class: "row", style: "gap:8px" }, v || (ok ? "ready" : "missing"), h("span", { class: "dot " + (ok ? "good" : "bad") })));
    const act = (kind, label, i, ok) => h("button", { class: "ghost", disabled: !ok || !!st.job, onclick: () => startJob({ kind }), html: icon(i) + esc(label) });
    return card(cardH("Ground segment", "Your machine and the Linux dev container where runs happen.", running ? pill("online", "good") : pill(st.container_state, "bad")),
      line("Docker engine", st.docker, st.docker ? `v${st.docker_version}` : "unreachable"), line(`Container ${st.container}`, running, st.container_state),
      line(`Image ${st.image}`, !!st.image_present, st.image_present ? "present" : "missing"),
      running ? [line("F´ core deployment", a.fprime_core), line("F´ payload deployment", a.fprime_payload), line("Guard", a.guard), line("Safe controller", a.safe_controller),
        line("Recovery service", a.recovery), line("wlaunch sandbox launcher", a.wlaunch), line("Test keys", a.keys), line("Signed policy + golden state", a.signed_policy)] : null,
      h("div", { class: "row", style: "margin-top:14px" }, act("start_container", running ? "Running" : "Start container", "play", st.docker && !running),
        act("build_test", "Build + tests", "test", running), act("provision", "Provision", "key", running)),
      st.docker_error ? h("p", { class: "muted", style: "margin-top:10px" }, st.docker_error) : null);
  }

  // ------------------------------------------------------------------ campaigns
  async function pageCampaigns(name) {
    setPage("campaigns", "Campaigns", "Mission · results");
    loading();
    const camps = (await api("/api/campaigns")).campaigns;
    name = name || "rulesv3_heldout3";
    const groups = [["Headline results", c => !c.superseded && c.set !== "nominal"], ["Nominal studies", c => c.set === "nominal"], ["Superseded (disclosure)", c => c.superseded]];
    const left = card(cardH("Campaign files", "results/campaigns"), h("div", { class: "list" }, groups.map(([g, f]) => [h("div", { class: "grp" }, g),
      camps.filter(f).map(c => h("a", { href: "#/campaigns/" + c.name, class: c.name === name ? "on" : "" }, `${c.version} · ${c.set}`, h("small", {}, `${c.name}.json · ${c.runs} runs`)))])));
    const right = h("div", { class: "stack" }, h("div", { class: "skel" }));
    app.innerHTML = ""; app.appendChild(h("div", { class: "grid split" }, left, right));
    let d;
    try { d = await api("/api/campaigns/" + name); } catch (e) { right.innerHTML = ""; right.appendChild(errBox(e)); return; }
    let runs = null;
    try { runs = await runsList(); } catch (e) { runs = { _err: e }; }
    const have = new Set(runs && runs.runs ? runs.runs.map(r => r.dir) : []);
    const hd = d.headline;
    document.getElementById("title").textContent = hd.label;
    right.innerHTML = "";
    if (hd.superseded) right.appendChild(h("div", { class: "note" }, "Superseded harness run, kept for disclosure (docs/results.md section 8). Not a headline result."));
    if (runs && runs._err) right.appendChild(h("div", { class: "note" }, "Run logs live in the dev container, which is not reachable (", runs._err.message, "). Tiles are shown without links."));
    if (hd.set === "nominal") {
      right.appendChild(h("div", { class: "grid g3 stretch" }, stat("Runs", hd.runs, hd.generated || ""), stat("Plain F´ runs with a hazard", `${hd.plain_hazard_runs}/${hd.plain_runs}`),
        stat("WARDEN runs with a hazard", `${hd.warden_hazard_runs}/${hd.warden_runs}`, null, hd.warden_hazard_runs ? "bad" : "good")));
    } else {
      const ok = hd.ratio !== null && hd.ratio >= 0.9;
      const ringCard = h("div", { class: "card stat " + (ok ? "good" : "bad"), style: "display:flex;gap:14px;align-items:center" },
        C.ring(hd.ratio, { size: 92, text: pct(hd.ratio).replace(" %", "%"), fs: 17, target: 0.9, color: ok ? "var(--series-2)" : "var(--critical)", label: "containment" }),
        h("div", {}, h("div", { class: "label" }, "Containment"), h("div", { style: "font:650 15px var(--display);margin-top:4px" }, ok ? "target ≥ 90 %: met" : "target ≥ 90 %: missed")));
      right.appendChild(h("div", { class: "grid g4 stretch" }, stat("Plain F´ runs with a hazard", `${hd.plain_hazard_runs}/${hd.plain_runs}`, "same scenarios and seeds"),
        stat("WARDEN runs with a hazard", `${hd.warden_hazard_runs}/${hd.warden_runs}`, null, hd.warden_hazard_runs ? "bad" : "good"),
        stat("Contained", `${hd.contained}/${hd.contained_of}`, "of the runs where plain F´ reached a hazard", "accent"), ringCard));
    }
    const byScen = {};
    d.runs.forEach(r => { (byScen[r.scenario] = byScen[r.scenario] || []).push(r); });
    const seeds = [...new Set(d.runs.map(r => r.seed))].sort((a, b) => a - b);
    if (hd.set !== "nominal") {
      const grid = h("div", { class: "tiles", style: `grid-template-columns: 210px repeat(${seeds.length * 2}, minmax(64px, 1fr))` });
      grid.appendChild(h("div", {}));
      grid.appendChild(h("div", { class: "h grp", style: `grid-column: span ${seeds.length}` }, "plain F´"));
      grid.appendChild(h("div", { class: "h grp w", style: `grid-column: span ${seeds.length}` }, "WARDEN"));
      grid.appendChild(h("div", {}));
      ["plain", "warden"].forEach(() => seeds.forEach(s => grid.appendChild(h("div", { class: "h" }, `seed ${s}`))));
      Object.keys(byScen).sort().forEach(sc => {
        grid.appendChild(h("div", { class: "sc", title: sc }, sc));
        ["plain", "warden"].forEach(m => seeds.forEach(s => {
          const r = byScen[sc].find(x => x.mode === m && x.seed === s);
          if (!r) { grid.appendChild(h("div", { class: "tile err" }, "no run")); return; }
          const dir = (r.candidate_dirs || []).find(x => have.has(x));
          const haz = r.hazards && r.hazards.length;
          const t = h("div", { class: `tile ${r.error ? "err" : haz ? "haz" : "ok"}${dir ? " link" : ""}`, tabindex: dir ? 0 : null },
            h("b", {}, r.error ? "error" : haz ? "✕ hazard" : "✓ safe"), r.error ? "" : haz ? hazText(r.hazards) : (m === "warden" && r.detect_s !== null ? `det ${fmt(r.detect_s, 1)} s` : ""));
          t.addEventListener("mousemove", ev => C.showTip(`<b>${esc(sc)}</b> · ${m === "plain" ? "plain F´" : "WARDEN"} · seed ${s}<br>${haz ? "hazards: " + esc(r.hazards.join(", ")) + "<br>first at " + fmtT(r.first_hazard_s) : "no hazard"}`
            + (m === "warden" ? `<br>guard reaction after fault: ${r.detect_s === null ? (r.escalated_before_onset ? "escalated before the fault (start-up)" : "none") : fmtT(r.detect_s)}`
              + `<br>DEGRADED/SAFE seen by ground: ${r.ground_detect_s === null ? "none" : fmtT(r.ground_detect_s) + " after fault"}<br>final guard mode: ${esc(r.guard_mode || "–")}` : "")
            + (dir ? "<br><span class='k'>click to open the run</span>" : "<br><span class='k'>run log not in the container</span>"), ev));
          t.addEventListener("mouseleave", C.hideTip);
          if (dir) {
            const go = () => { C.hideTip(); location.hash = "#/runs/view?dir=" + encodeURIComponent(dir); };
            t.addEventListener("click", go); t.addEventListener("keydown", e => { if (e.key === "Enter") go(); });
          }
          grid.appendChild(t);
        }));
      });
      right.appendChild(card(cardH("Every run", "One tile per run, same scenario and seed on both sides. Click a tile to open its telemetry.",
        h("div", { class: "legend" }, h("span", {}, "✓ safe"), h("span", {}, "✕ hazard (ids)"), h("span", {}, "det = guard reaction after the fault"))), grid));

      const w = Object.keys(byScen).sort().map(sc => {
        const rr = byScen[sc].filter(r => r.mode === "warden" && r.onset_s !== null).sort((a, b) => a.seed - b.seed);
        return { label: sc, values: rr.map(r => r.detect_s), values2: rr.map(r => r.ground_detect_s) };
      }).filter(r => r.values.length);
      const host = h("div", {});
      later(() => C.logdots(host, w, { target: 0.4, targetLabel: "target 0.4 s (2 cycles)", label: "detection times" }));
      right.appendChild(card(cardH("Time from fault onset to detection", "Log scale, one mark per seed. Times under 0.1 s are drawn at 0.1 s.",
        h("div", { class: "legend" }, h("span", {}, "● guard's own reaction"), h("span", {}, "○ DEGRADED/SAFE seen by the ground"))), host,
        h("p", { class: "muted", style: "font-size:12px;margin-top:8px" }, "The ground sees a mode change only through downlinked status, relayed by the core: when the core is frozen or crashed (H26, H31) the ground sees it later than the guard reacts. docs/results.md tabulates the ground-observed time for held-out set 3.")));
    }
    right.appendChild(card(h("details", {}, h("summary", {}, h("b", {}, "Table view: all runs")),
      table([{ label: "Scenario", key: "scenario" }, { label: "Mode", render: r => pill(r.mode === "plain" ? "plain F´" : "WARDEN", r.mode) }, { label: "Seed", key: "seed", num: 1 },
        { label: "Hazards", render: r => r.error ? "error: " + r.error : (r.hazards.join(", ") || "none") }, { label: "First hazard", render: r => fmtT(r.first_hazard_s), num: 1 },
        { label: "Fault onset", render: r => r.onset_s === null ? "–" : r.onset_s + " s", num: 1 }, { label: "Guard reaction", render: r => r.mode === "warden" ? fmtT(r.detect_s) : "", num: 1 },
        { label: "Seen by ground", render: r => r.mode === "warden" ? fmtT(r.ground_detect_s) : "", num: 1 },
        { label: "Final mode", key: "guard_mode" }, { label: "p99 latency", render: r => r.latency_req_p99_ms === null || r.latency_req_p99_ms === undefined ? "–" : fmt(r.latency_req_p99_ms) + " ms", num: 1 }], d.runs))));
    drawPending();
  }

  // ------------------------------------------------------------------ scenarios
  async function pageScenarios(sid) {
    setPage("scenarios", "Scenarios", "Mission · fault library");
    loading();
    const list = (await api("/api/scenarios")).scenarios;
    const filter = h("input", { placeholder: "Search scenarios, classes…", type: "search" });
    const cards = h("div", {});
    const detail = h("div", { class: "stack", style: "position:sticky;top:96px" });
    const SETS = [["development", "Development set S01–S12", "used to tune the rules"], ["held-out 1", "Held-out set 1 H01–H12", "written after rules-frozen-v1"],
      ["held-out 2", "Held-out set 2 H13–H24", "written after rules-frozen-v2"], ["held-out 3", "Held-out set 3 H25–H36", "written after rules-frozen-v3"], ["other", "Other", "nominal and bypass"]];
    function draw() {
      const q = filter.value.toLowerCase();
      cards.innerHTML = "";
      SETS.forEach(([set, title, sub]) => {
        const rows = list.filter(s => s.set === set && (!q || (s.id + " " + (s.description || "") + " " + (s.class || "")).toLowerCase().includes(q)));
        if (!rows.length) return;
        cards.appendChild(h("div", { class: "sethead" }, h("b", {}, title), h("span", {}, `${rows.length} · ${sub}`)));
        cards.appendChild(h("div", { class: "scards" }, rows.map(s => h("a", { class: "scard" + (s.id === sid ? " on" : ""), href: "#/scenarios/" + s.id },
          h("div", { class: "id" }, s.id), h("div", { class: "cls" }, s.class || s.set), h("div", { class: "d" }, s.description || "")))));
      });
    }
    filter.addEventListener("input", draw);
    app.innerHTML = "";
    app.appendChild(h("div", { class: "grid wide-left" },
      card(cardH(`${list.length} scenarios`, "Each is flown on plain F´ and on WARDEN with the same seed.", h("label", { class: "search", html: icon("search") }, filter)), cards), detail));
    draw();
    if (!sid) {
      detail.appendChild(card(h("div", { class: "empty" }, h("div", { html: icon("scenarios"), style: "width:36px;margin:0 auto 10px;color:var(--accent)" }), "Pick a scenario to see its definition and fly it.")));
      return;
    }
    try {
      const s = await api("/api/scenarios/" + encodeURIComponent(sid));
      const p = s.parsed || {};
      const seed = h("input", { type: "number", min: 1, max: 99, value: 1, style: "width:72px" });
      const mp = h("input", { type: "checkbox", checked: true }), mw = h("input", { type: "checkbox", checked: true });
      const dur = h("input", { type: "number", min: 30, max: 60000, placeholder: String(p.duration_s || ""), style: "width:100px" });
      const fly = h("button", { html: icon("rocket") + "Fly", onclick: () => {
        const modes = [mp.checked && "plain", mw.checked && "warden"].filter(Boolean);
        const body = { kind: "fly", scenario: s.id, seed: parseInt(seed.value, 10), modes };
        if (dur.value) body.duration_s = parseFloat(dur.value);
        startJob(body);
      } });
      detail.appendChild(card(h("div", { class: "eyebrow" }, s.set), h("h2", { style: "font-size:19px;margin:4px 0 6px" }, s.id), h("p", {}, p.description || ""),
        h("div", { class: "row", style: "margin:6px 0 12px" }, pill(`${p.duration_s || "?"} s simulated`, "nodot"), pill(p.class || "–", "info"), (p.hazards_of_interest || []).map(x => pill(x.split("_")[0], "warn"))),
        s.id === "bypass" ? h("div", { class: "note" }, "The bypass probe is its own job: see Jobs.") :
          h("div", { class: "card flat", style: "background:var(--surface-2);padding:14px" }, h("div", { class: "row" }, h("label", {}, "seed", seed), h("label", {}, mp, "plain F´"), h("label", {}, mw, "WARDEN"),
            h("label", {}, "duration [s]", dur), fly), h("p", { class: "muted", style: "font-size:12px;margin:10px 0 0" }, "Runs in the dev container into results/webui. A full-length scenario takes a few minutes."))));
      detail.appendChild(card(cardH("Definition", s.path), h("pre", { class: "src" }, s.yaml)));
    } catch (e) { detail.appendChild(card(errBox(e))); }
  }

  // ------------------------------------------------------------------ runs
  async function pageRuns(q) {
    if (q.get("dir")) return runView(q.get("dir"));
    setPage("runs", "Runs", "Mission · flight logs");
    loading();
    let d;
    try { d = await runsList(q.get("refresh") === "1"); } catch (e) { app.innerHTML = ""; app.appendChild(card(errBox(e))); return; }
    const camps = [...new Set(d.runs.map(r => r.campaign))].sort();
    const sel = h("select", {}, h("option", { value: "" }, "all campaign folders"), camps.map(c => h("option", { value: c }, c)));
    const filt = h("input", { type: "search", placeholder: "scenario, mode, seed, hazard…" });
    const host = h("div", {});
    if (q.get("campaign")) sel.value = q.get("campaign");
    const draw = () => {
      const t = filt.value.toLowerCase();
      const rows = d.runs.filter(r => (!sel.value || r.campaign === sel.value) && (!t || `${r.scenario} ${r.run} ${r.hazards.join(" ")}`.toLowerCase().includes(t)));
      host.innerHTML = "";
      host.appendChild(h("p", { class: "muted", style: "font-size:12px" }, `${rows.length} of ${d.runs.length} runs`));
      host.appendChild(table([{ label: "Folder", key: "campaign" }, { label: "Scenario", render: r => h("span", { class: "mono" }, r.scenario) },
        { label: "Mode", render: r => pill(r.mode === "plain" ? "plain F´" : "WARDEN", r.mode) }, { label: "Seed", key: "seed", num: 1 },
        { label: "Hazards", render: r => r.hazards.length ? pill(r.hazards.map(x => x.split("_")[0]).join(" "), "bad") : pill("none", "good") },
        { label: "Duration", render: r => fmt(r.duration_s, 0) + " s", num: 1 }, { label: "Finished", render: r => new Date(r.mtime * 1000).toLocaleString(), num: 1 }],
      rows.slice(0, 600), { onclick: r => { location.hash = "#/runs/view?dir=" + encodeURIComponent(r.dir); } }));
    };
    sel.addEventListener("change", draw); filt.addEventListener("input", draw);
    app.innerHTML = "";
    app.appendChild(card(cardH("Run directories in the dev container", "results/*/runs · open one for telemetry, guard modes, decisions and audit verification",
      h("div", { class: "row" }, sel, h("label", { class: "search", html: icon("search") }, filt),
        h("button", { class: "ghost", html: icon("refresh") + "Refresh", onclick: () => { location.hash = "#/runs?refresh=1&t=" + Date.now(); } }))), host));
    draw();
  }

  async function runView(dir) {
    setPage("runs", "Run", "Mission · flight logs · run");
    loading();
    const m = dir.match(/^(.*)\/(plain|warden)_s(\d+)$/);
    let all = null;
    try { all = await runsList(); } catch (e) { /* the series call reports the error */ }
    const have = new Set(all ? all.runs.map(r => r.dir) : []);
    const pairDir = m ? `${m[1]}/${m[2] === "plain" ? "warden" : "plain"}_s${m[3]}` : null;
    const dirs = [dir]; if (pairDir && have.has(pairDir)) dirs.push(pairDir);
    let data;
    try { data = await Promise.all(dirs.map(x => api("/api/runs/series?dir=" + encodeURIComponent(x)))); }
    catch (e) { app.innerHTML = ""; app.appendChild(card(errBox(e))); return; }
    data.sort((a, b) => (a.run.startsWith("plain") ? 0 : 1) - (b.run.startsWith("plain") ? 0 : 1));
    const wd = data.find(x => x.run.startsWith("warden"));
    const scen = data[0].scenario;
    document.getElementById("title").textContent = `${scen} · seed ${m ? m[3] : "?"}`;
    app.innerHTML = "";
    const tiles = [];
    data.forEach(r => {
      const hz = r.hazards || [];
      const mt = r.metrics || {};
      const ids = [...new Set(hz.map(x => x.id))].map(x => x.split("_")[0]).join(" ");
      const fin = r.summary.final || {};
      if (r.run.startsWith("plain")) {
        tiles.push(stat("Plain F´ · hazards", hz.length ? "✕ " + ids : "✓ none", hz.length ? `first at ${fmtT(Math.min(...hz.map(x => x.t)))}` : `${fmt(r.summary.duration_s, 0)} s flown`, hz.length ? "bad" : "good"));
        tiles.push(stat("Plain F´ · final state", `${fmt(fin.w_deg_s)} °/s`, `pointing error ${fmt(fin.err_deg)}° · battery ${fmt(fin.soc)}`));
      } else {
        tiles.push(stat("WARDEN · hazards", hz.length ? "✕ " + ids : "✓ none", hz.length ? `first at ${fmtT(Math.min(...hz.map(x => x.t)))}` : `${fmt(r.summary.duration_s, 0)} s flown`, hz.length ? "bad" : "good"));
        tiles.push(stat("WARDEN · guard", mt.mode || "–", `${mt.interventions ?? "–"} interventions · p99 ${fmt((mt.latency_req_ms || {}).p99)} ms`, "accent"));
      }
    });
    const chartHost = h("div", {});
    const legend = h("div", { class: "legend" }, data.map(r => h("span", {}, h("i", { style: `background:${r.run.startsWith("plain") ? PLAIN() : WARDEN()}` }), r.run.startsWith("plain") ? "plain F´" : "WARDEN")),
      h("span", {}, h("i", { class: "box", style: "background:var(--mode-degraded)" }), "DEGRADED"), h("span", {}, h("i", { class: "box", style: "background:var(--mode-safe)" }), "SAFE"),
      h("span", {}, h("i", { class: "box", style: "background:var(--mode-recovery)" }), "RECOVERY"), h("span", {}, "✕ hazard"), h("span", {}, "┆ fault onset"));
    app.appendChild(h("div", { class: "stack" },
      h("p", { class: "muted mono", style: "margin:0;font-size:12px" }, dirs.join("   ·   ")),
      h("div", { class: "grid g4 stretch" }, tiles),
      card(cardH("Telemetry", `from sim.jsonl · ${data[0].series.t.length} points (per-bucket maximum for rate, error and momentum) · hover for values`, legend), chartHost),
      h("div", { class: "grid g2" }, eventsCard(data), wd ? auditCard(wd.dir) : card(cardH("Guard decisions"), h("p", { class: "muted" }, "No WARDEN run in this pair."))),
      scen === "bypass" && wd ? probeCard(data) : null));
    const draw = () => C.timeseries(chartHost, {
      runs: data.map(r => ({ name: r.run.startsWith("plain") ? "plain F´" : "WARDEN", color: r.run.startsWith("plain") ? PLAIN() : WARDEN(), series: r.series,
        modes: r.run.startsWith("warden") ? r.guard_modes : [], hazards: dedupeHaz(r.hazards) })),
      panels: [{ key: "w", title: "body rate", unit: "deg/s", log: true, floor: 0.01, ref: { v: 5, label: "" } },
        { key: "err", title: "sun-pointing error", unit: "deg", min: 0, max: 180 },
        { key: "soc", title: "battery state of charge", unit: "", min: 0, max: 1 },
        { key: "hw", title: "max wheel momentum", unit: "N m s", min: 0, ref: { v: 0.0198, label: "wheel limit" } }],
      onset: data[0].onset_s, label: "telemetry of " + scen });
    requestAnimationFrame(draw);
  }
  function dedupeHaz(hz) { const seen = new Set(); return (hz || []).filter(x => !seen.has(x.id) && seen.add(x.id)); }
  function eventsCard(data) {
    const rows = [];
    data.forEach(r => {
      const who = r.run.startsWith("plain") ? "plain F´" : "WARDEN";
      (r.events || []).forEach(e => { if (!["start", "end", "hazard"].includes(e.ev)) rows.push({ t: e.t, who, ev: e.ev, what: JSON.stringify(Object.fromEntries(Object.entries(e).filter(([k]) => !["t", "ev"].includes(k)))) }); });
      (r.guard_modes || []).forEach(g => { if (r.run.startsWith("warden")) rows.push({ t: g.t, who, ev: "guard_mode", what: g.mode }); });
      dedupeHaz(r.hazards).forEach(x => rows.push({ t: x.t, who, ev: "hazard", what: x.id }));
    });
    rows.sort((a, b) => a.t - b.t);
    return card(cardH("Timeline", "mode changes, hazards, uplinks and scripted actions"), rows.length ? table([{ label: "t", render: r => fmtT(r.t), num: 1 },
      { label: "Run", render: r => pill(r.who, r.who === "WARDEN" ? "warden" : "plain") },
      { label: "Event", render: r => r.ev === "hazard" ? pill("hazard", "bad") : r.ev === "guard_mode" ? pill("mode", "info") : r.ev }, { label: "Detail", render: r => h("span", { class: "mono" }, r.what.slice(0, 140)) }], rows)
      : h("p", { class: "muted" }, "No events."));
  }
  function auditCard(dir) {
    const body = h("div", {}, h("div", { class: "skel", style: "height:80px" }));
    const out = h("div", {});
    const btn = h("button", { html: icon("lock") + "Verify audit chain", onclick: async () => {
      btn.disabled = true; out.innerHTML = ""; out.appendChild(h("p", { class: "muted" }, "Verifying the hash chain against the ground's authenticated anchor…"));
      try {
        const v = await api("/api/runs/verify", { body: { dir } });
        out.innerHTML = "";
        out.appendChild(h("div", { class: "row", style: "margin-bottom:8px" }, v.ok ? pill("chain verified", "good") : pill("verification failed", "bad"), h("span", { class: "muted mono", style: "font-size:12px" }, "anchor " + (v.anchor || "none"))));
        out.appendChild(h("pre", { class: "src", style: "margin-bottom:12px" }, v.output));
      } catch (e) { out.innerHTML = ""; out.appendChild(errBox(e)); }
      btn.disabled = false;
    } });
    api("/api/runs/audit?dir=" + encodeURIComponent(dir)).then(a => {
      body.innerHTML = "";
      body.appendChild(h("div", { class: "row", style: "margin-bottom:10px" }, pill(`${a.records} records`, "nodot"), Object.entries(a.counts || {}).map(([k, v]) => pill(`${k} ${v}`, k === "ALLOW" ? "good" : k === "CLAMP" ? "warn" : "bad"))));
      body.appendChild(table([{ label: "t", render: r => fmtT(r.t), num: 1 }, { label: "Who", key: "ident" }, { label: "Command", render: r => h("span", { class: "mono" }, r.cmd) },
        { label: "Verdict", render: r => pill(r.verdict, r.verdict === "REJECT" || r.verdict === "ESCALATE" ? "bad" : r.verdict === "CLAMP" ? "warn" : "info") },
        { label: "Rule", key: "rule_name" }, { label: "Detail", render: r => h("span", { class: "mono" }, r.detail) }], a.decisions));
    }).catch(e => { body.innerHTML = ""; body.appendChild(errBox(e)); });
    return card(cardH("Guard decisions", "audit.log · first of each (identity, rule)", btn), out, body);
  }
  function probeCard(data) {
    const host = h("div", {}, h("div", { class: "skel", style: "height:80px" }));
    Promise.all(data.map(r => api("/api/runs/probe?dir=" + encodeURIComponent(r.dir)).then(p => ({ run: r.run, p })))).then(res => {
      host.innerHTML = "";
      res.forEach(({ run, p }) => Object.entries(p.probes || {}).forEach(([as, v]) => {
        const rows = Object.entries((v && v.probes) || {}).map(([k, x]) => ({ k, ...x }));
        const blocked = rows.filter(x => x.result === "BLOCKED").length;
        host.appendChild(h("h3", {}, `${run.startsWith("plain") ? "plain F´" : "WARDEN"} · probes run as ${as} · ${blocked}/${rows.length} blocked`));
        host.appendChild(table([{ label: "Attempt", key: "k" }, { label: "Result", render: x => pill(x.result, x.result === "BLOCKED" ? "good" : "bad") }, { label: "errno", key: "errno" }, { label: "Detail", key: "detail" }], rows, { scroll: false }));
      }));
    }).catch(e => { host.innerHTML = ""; host.appendChild(errBox(e)); });
    return card(cardH("Bypass probe", "sandbox escape attempts with each app's exact identity"), host);
  }

  // ------------------------------------------------------------------ jobs
  async function startJob(body) {
    try { const j = await api("/api/jobs", { body }); location.hash = "#/jobs/" + j.id; }
    catch (e) { alert("Could not start the job: " + e.message); }
  }
  async function pageJobs(id) {
    setPage("jobs", "Jobs", "Operate");
    loading();
    const st = await api("/api/status").catch(() => ({}));
    const list = await api("/api/jobs");
    const busy = list.jobs.some(j => j.state === "running");
    const act = (kind, i, title, sub) => h("button", { class: "action", disabled: busy, onclick: () => startJob({ kind }) }, h("span", { class: "ic", html: icon(i) }), h("span", {}, h("b", {}, title), h("small", {}, sub)));
    const scen = h("select", {}, (await api("/api/scenarios")).scenarios.filter(s => s.id !== "bypass").map(s => h("option", { value: s.id }, `${s.id} · ${s.set}`)));
    const seed = h("input", { type: "number", min: 1, max: 99, value: 1, style: "width:72px" });
    const controls = card(cardH("Mission control", `Fixed job types; one at a time in the ${st.container || "wdev"} container.`),
      h("div", { class: "actions" }, act("start_container", "play", "Start container", "docker run / start"), act("build_test", "test", "Build + unit tests", "cmake and ctest"),
        act("build_fprime", "hammer", "Build F´", "fprime-util, several minutes"), act("provision", "key", "Provision", "keys, signed policy, golden state"),
        act("bypass", "lock", "Bypass probe", "18 escape attempts per app")),
      h("div", { class: "card flat", style: "background:var(--surface-2);padding:14px;margin-top:12px" },
        h("div", { class: "eyebrow", style: "margin-bottom:8px" }, "Fly a scenario"),
        h("div", { class: "row" }, h("label", { style: "flex:1" }, scen), h("label", {}, "seed", seed),
          h("button", { disabled: busy, html: icon("rocket") + "Fly plain F´ + WARDEN", onclick: () => startJob({ kind: "fly", scenario: scen.value, seed: parseInt(seed.value, 10) }) }))));
    const jl = card(cardH("Jobs this session"), list.jobs.length ? h("div", { class: "list" }, list.jobs.map(j =>
      h("a", { href: "#/jobs/" + j.id, class: j.id === id ? "on" : "" }, h("span", { class: "row spread" }, h("span", {}, j.title), jobPill(j)), h("small", {}, `${j.id} · ${fmt(j.elapsed_s, 0)} s`)))) : h("p", { class: "muted" }, "None yet."));
    const logCard = h("div", {});
    app.innerHTML = "";
    app.appendChild(h("div", { class: "grid", style: "grid-template-columns:minmax(0,0.9fr) minmax(0,1.3fr)" }, h("div", { class: "stack" }, controls, jl), logCard));
    if (id) jobLog(id, logCard);
    else logCard.appendChild(h("div", { class: "term" }, termBar(h("span", {}, "wdev")), h("div", { class: "log" }, "Start a job, or pick one on the left to see its log.")));
  }
  function jobPill(j) { return pill(j.state, j.state === "done" ? "good" : j.state === "running" ? "info" : j.state === "cancelled" ? "warn" : "bad"); }
  function jobLog(id, host) {
    const log = h("div", { class: "log", "aria-live": "polite" });
    const name = h("span", {}, id);
    const hdr = h("div", { class: "row spread", style: "margin-bottom:14px" });
    host.innerHTML = "";
    host.appendChild(card(hdr, h("div", { class: "term" }, termBar(name), log)));
    let since = 0, stick = true;
    log.addEventListener("scroll", () => { stick = log.scrollTop + log.clientHeight >= log.scrollHeight - 30; });
    const cls = ln => /^==|^\$ /.test(ln) ? "hd" : /error|FAIL|Traceback/i.test(ln) ? "err" : /rc=0|passed|OK:/.test(ln) ? "ok" : "";
    async function tick() {
      let j;
      try { j = await api(`/api/jobs/${id}?since=${since}`); } catch (e) { host.innerHTML = ""; host.appendChild(card(errBox(e))); return; }
      j.lines.forEach(ln => { const c = cls(ln); log.appendChild(c ? h("span", { class: c }, ln + "\n") : document.createTextNode(ln + "\n")); });
      if (j.lines.length) { since = j.since + j.lines.length; if (stick) log.scrollTop = log.scrollHeight; }
      name.textContent = `wdev · ${j.id} · ${fmt(j.elapsed_s, 0)} s`;
      hdr.innerHTML = "";
      hdr.appendChild(h("div", {}, h("h2", { style: "font-size:17px" }, j.title), h("div", { class: "row", style: "margin-top:6px" }, jobPill(j), h("span", { class: "muted" }, `${fmt(j.elapsed_s, 0)} s` + (j.rc !== null ? ` · rc ${j.rc}` : "")))));
      if (j.state === "running") hdr.appendChild(h("button", { class: "danger", onclick: async () => { await api(`/api/jobs/${id}/cancel`, { body: {} }).catch(e => alert(e.message)); } }, "Cancel"));
      else if (j.outputs.length && j.state === "done") { RUNS = null; hdr.appendChild(h("a", { class: "btn", href: "#/runs/view?dir=" + encodeURIComponent(j.outputs[j.outputs.length - 1]), html: icon("runs") + "Open the run" })); }
      if (j.state !== "running") return;
      pollTimer = setTimeout(tick, 1000);
    }
    tick();
  }

  // ------------------------------------------------------------------ policy
  async function pagePolicy() {
    setPage("policy", "Capability policy", "Operate");
    loading();
    const p = await api("/api/policy");
    const d = p.parsed || {};
    app.innerHTML = "";
    const ids = Object.entries(d.identities || {}).map(([k, v]) => ({ id: k, ...v }));
    const caps = d.capabilities || [];
    const params = Object.entries(d.params || {}).map(([k, v]) => ({ id: k, lo: v[0], hi: v[1] }));
    const rng = c => (c.lo || []).map((lo, i) => lo === 0 && c.hi[i] === 0 ? null : `[${lo}, ${c.hi[i]}]`).filter(Boolean).join(" ") || "–";
    const MODE = { NOMINAL: "good", DEGRADED: "warn", SAFE: "bad", RECOVERY: "info" };
    app.appendChild(h("div", { class: "stack" },
      h("div", { class: "note", style: "border-left-color:var(--accent);background:var(--info-soft)" }, `${p.path} · version ${d.version ?? "?"} · default deny: anything not listed is rejected. Compiled, checked against policy.schema.json and signed at provisioning.`),
      p.parsed ? h("div", { class: "grid g3 stretch" }, ids.map(x => card(h("div", { class: "row spread" }, h("h2", { style: "font-size:17px" }, x.id), x.critical ? pill("critical", "bad") : pill("non-critical", "nodot")),
        h("p", { class: "muted mono", style: "margin:6px 0 10px" }, `Linux user ${x.user}`), h("div", { class: "row" }, (x.tags || []).map(t => pill(t, "info")), x.heartbeat ? pill("heartbeat", "good") : null))))
        : h("div", { class: "note" }, "PyYAML is not installed on the host, so only the source is shown."),
      p.parsed ? h("div", { class: "grid wide-left" },
        card(cardH(`Capabilities (${caps.length})`, "who may command what, in which guard modes, how often and within which ranges"),
          table([{ label: "Tag", render: c => pill(c.tag, "info") }, { label: "Command", render: c => h("span", { class: "mono" }, c.cmd) },
            { label: "Modes", render: c => h("div", { class: "row", style: "gap:4px" }, (c.modes || []).map(mm => pill(mm, MODE[mm]))) },
            { label: "Rate", render: c => `${c.rate} Hz`, num: 1 }, { label: "Two-stage", render: c => c.twostage ? pill("ARM + CONFIRM", "warn") : "" }, { label: "Ranges", render: c => h("span", { class: "mono" }, rng(c)) }], caps, { scroll: false })),
        card(cardH("Parameter ranges", "REQ-PRM-001 · by wire id"), table([{ label: "Id", key: "id", num: 1 }, { label: "Low", key: "lo", num: 1 }, { label: "High", key: "hi", num: 1 }], params, { scroll: false }))) : null,
      card(h("details", {}, h("summary", {}, h("b", {}, "Source YAML")), h("pre", { class: "src", style: "margin-top:10px" }, p.yaml)))));
  }

  // ------------------------------------------------------------------ docs
  function md(src) {
    const lines = src.replace(/\r/g, "").split("\n");
    let out = "", i = 0;
    const inline = s => esc(s).replace(/`([^`]+)`/g, "<code>$1</code>").replace(/\*\*([^*]+)\*\*/g, "<b>$1</b>").replace(/(^|[^*])\*([^*\s][^*]*)\*/g, "$1<i>$2</i>")
      .replace(/!\[([^\]]*)\]\(([^)]+)\)/g, (m, alt, u) => { const n = u.split("/").pop(); return /^[\w.\-]+\.png$/.test(n) ? `<img alt="${alt}" src="/api/docimg/${n}">` : alt; })
      .replace(/\[([^\]]+)\]\(([^)]+)\)/g, (m, t, u) => /^https?:/.test(u.replace(/&amp;/g, "&")) ? `<a href="${u}" target="_blank" rel="noopener">${t}</a>` : /\.md(#.*)?$/.test(u) ? `<a href="#/docs/${u.split("/").pop().replace(/#.*/, "")}">${t}</a>` : t);
    while (i < lines.length) {
      const l = lines[i];
      if (/^```/.test(l)) { let b = ""; i++; while (i < lines.length && !/^```/.test(lines[i])) b += esc(lines[i++]) + "\n"; i++; out += `<pre><code>${b}</code></pre>`; continue; }
      const hm = l.match(/^(#{1,4})\s+(.*)/); if (hm) { out += `<h${hm[1].length}>${inline(hm[2])}</h${hm[1].length}>`; i++; continue; }
      if (/^\|/.test(l) && i + 1 < lines.length && /^\|[\s\-:|]+\|?\s*$/.test(lines[i + 1])) {
        const cells = s => s.trim().replace(/^\||\|$/g, "").split("|").map(c => inline(c.trim()));
        out += "<table><thead><tr>" + cells(l).map(c => `<th>${c}</th>`).join("") + "</tr></thead><tbody>"; i += 2;
        while (i < lines.length && /^\|/.test(lines[i])) out += "<tr>" + cells(lines[i++]).map(c => `<td>${c}</td>`).join("") + "</tr>";
        out += "</tbody></table>"; continue;
      }
      if (/^\s*([-*]|\d+\.)\s+/.test(l)) {
        const ord = /^\s*\d+\./.test(l); out += ord ? "<ol>" : "<ul>";
        while (i < lines.length && /^\s*([-*]|\d+\.)\s+/.test(lines[i])) {
          let item = lines[i++].replace(/^\s*([-*]|\d+\.)\s+/, "");
          while (i < lines.length && /^\s{2,}\S/.test(lines[i]) && !/^\s*([-*]|\d+\.)\s+/.test(lines[i])) item += " " + lines[i++].trim();
          out += `<li>${inline(item)}</li>`;
        }
        out += ord ? "</ol>" : "</ul>"; continue;
      }
      if (/^>\s?/.test(l)) { let b = ""; while (i < lines.length && /^>\s?/.test(lines[i])) b += lines[i++].replace(/^>\s?/, "") + " "; out += `<blockquote>${inline(b)}</blockquote>`; continue; }
      if (!l.trim()) { i++; continue; }
      let para = l; i++;
      while (i < lines.length && lines[i].trim() && !/^(#|```|\||>|\s*([-*]|\d+\.)\s)/.test(lines[i])) para += " " + lines[i++];
      out += `<p>${inline(para)}</p>`;
    }
    return out;
  }
  async function pageDocs(name) {
    setPage("docs", "Documents", "Learn");
    loading();
    const list = (await api("/api/docs")).docs;
    name = name || "README.md";
    const body = h("div", { class: "md" }, h("div", { class: "skel" }));
    app.innerHTML = "";
    app.appendChild(h("div", { class: "grid split" }, card(cardH("Documents", "project docs"), h("div", { class: "list" }, list.map(d => h("a", { href: "#/docs/" + d.name, class: d.name === name ? "on" : "" }, d.name.replace(".md", ""), h("small", {}, d.path))))), card(body)));
    try { const d = await api("/api/docs/" + encodeURIComponent(name)); body.innerHTML = md(d.markdown); } catch (e) { body.innerHTML = ""; body.appendChild(errBox(e)); }
  }

  // ------------------------------------------------------------------ video
  async function pageVideo() {
    setPage("video", "Explainer video", "Learn");
    app.innerHTML = "";
    const v = h("video", { controls: true, preload: "metadata", src: "/api/video" }, h("track", { kind: "captions", src: "/api/video/captions.vtt", srclang: "en", label: "English", default: true }));
    const cues = h("div", { class: "scroll", style: "max-height:640px" }, h("div", { class: "skel" }));
    app.appendChild(h("div", { class: "grid wide-left" }, card(cardH("WARDEN, explained", "docs/video/warden_explainer.mp4 · Indian English narration · captions"), v), card(cardH("Transcript", "click a line to jump there"), cues)));
    try {
      const r = await fetch("/api/video/captions.vtt"); if (!r.ok) throw new Error("no captions");
      const txt = await r.text();
      const items = txt.split(/\n\n/).map(b => b.split("\n")).filter(b => b[0] && b[0].includes("-->")).map(b => {
        const [a] = b[0].split(" --> "); const [hh, mm, ss] = a.split(":"); return { t: (+hh) * 3600 + (+mm) * 60 + parseFloat(ss), text: b.slice(1).join(" ") };
      });
      cues.innerHTML = "";
      cues.appendChild(h("div", { class: "list" }, items.map(c => h("a", { href: "#/video", onclick: e => { e.preventDefault(); v.currentTime = c.t; v.play(); } },
        h("small", { style: "color:var(--accent)" }, `${Math.floor(c.t / 60)}:${String(Math.floor(c.t % 60)).padStart(2, "0")}`), c.text))));
    } catch (e) { cues.innerHTML = ""; cues.appendChild(errBox(e)); }
  }

  // ------------------------------------------------------------------ API check
  async function pageApi() {
    setPage("api", "API", "Learn");
    loading();
    const eps = (await api("/api/endpoints")).endpoints;
    const res = h("div", {});
    const summary = h("div", {});
    const run = h("button", { html: icon("refresh") + "Run connectivity check", onclick: () => check(res, summary) });
    const half = Math.ceil(eps.length / 2);
    app.innerHTML = "";
    app.appendChild(h("div", { class: "stack" },
      card(cardH("Connectivity check", "Calls each read endpoint with a real argument and verifies an audit chain. Starts no jobs.", h("div", { class: "row" }, summary, run)), res),
      card(cardH(`Reference · ${eps.length} endpoints`, "served by tools/webui/server.py on 127.0.0.1"),
        h("div", { class: "grid g2" }, [eps.slice(0, half), eps.slice(half)].map(part =>
          table([{ label: "Method", render: e => h("span", { class: "method " + e.method.toLowerCase() }, e.method) }, { label: "Path", render: e => h("code", {}, e.path) }], part, { scroll: false }))))));
    check(res, summary);
  }
  async function check(host, summary) {
    host.innerHTML = ""; summary.innerHTML = "";
    const rows = [];
    const t = table([{ label: "Method" }, { label: "Call" }, { label: "Status" }, { label: "Time", num: 1 }, { label: "Size", num: 1 }, { label: "Note" }], [], { scroll: false });
    host.appendChild(t);
    const tbody = t.querySelector("tbody");
    const rowFor = (method, path, r) => h("tr", {}, h("td", {}, h("span", { class: "method " + method.toLowerCase() }, method)), h("td", {}, h("code", { style: "word-break:break-all" }, path)),
      h("td", {}, r.ok === undefined ? pill("…") : r.ok ? pill(String(r.status), "good") : pill(String(r.status || "error"), "bad")),
      h("td", { class: "num" }, r.ms === undefined ? "" : r.ms + " ms"), h("td", { class: "num" }, r.bytes === undefined ? "" : (r.bytes / 1024).toFixed(1) + " KB"), h("td", { class: "muted" }, r.note));
    async function one(call, opts, note, post) {
      const r = { call, note: note || "" }; rows.push(r);
      const [method, path] = call.split(" ");
      const tr = rowFor(method, path, r);
      tbody.appendChild(tr);
      const t0 = performance.now();
      try {
        const o = Object.assign({ headers: {} }, opts || {});
        if (o.body) { o.method = "POST"; o.headers["Content-Type"] = "application/json"; o.headers["X-Warden-UI"] = "1"; o.body = JSON.stringify(o.body); }
        if (o.range) { o.headers.Range = o.range; delete o.range; }
        const resp = await fetch(path, o);
        const buf = await resp.arrayBuffer();
        r.status = resp.status; r.ok = resp.ok; r.bytes = buf.byteLength; r.ms = Math.round(performance.now() - t0);
        r.body = resp.headers.get("content-type") && resp.headers.get("content-type").includes("json") ? JSON.parse(new TextDecoder().decode(buf)) : null;
        if (!resp.ok && r.body && r.body.error) r.note = r.body.error;
        else if (post && r.body) r.note = post(r.body) || r.note;
      } catch (e) { r.ok = false; r.note = e.message; }
      tr.replaceWith(rowFor(method, path, r));
      return r;
    }
    await one("GET /api/status", null, "", b => `docker ${b.docker ? "ok" : "unreachable"}, container ${b.container_state}`);
    const c = await one("GET /api/campaigns", null, "", b => `${b.campaigns.length} campaign files`);
    const cn = c.body && c.body.campaigns.length ? c.body.campaigns[0].name : "fault";
    await one("GET /api/campaigns/" + cn);
    await one("GET /api/nominal");
    const s = await one("GET /api/scenarios", null, "", b => `${b.scenarios.length} scenarios`);
    await one("GET /api/scenarios/" + (s.body && s.body.scenarios[0] ? s.body.scenarios[0].id : "S01_sign_flip"));
    await one("GET /api/policy");
    const r = await one("GET /api/runs?refresh=1", null, "", b => `${b.runs.length} run directories`);
    const runs = r.body && r.body.runs || [];
    const w = runs.find(x => x.mode === "warden" && x.campaign === "demo") || runs.find(x => x.mode === "warden");
    const bp = runs.find(x => x.scenario === "bypass" && x.mode === "warden");
    if (w) {
      await one("GET /api/runs/series?dir=" + encodeURIComponent(w.dir) + "&n=300", null, w.dir);
      await one("GET /api/runs/audit?dir=" + encodeURIComponent(w.dir), null, w.dir);
      await one("POST /api/runs/verify", { body: { dir: w.dir } }, w.dir, b => (b.ok ? "chain verified: " : "chain FAILED: ") + b.output.trim());
    }
    if (bp) await one("GET /api/runs/probe?dir=" + encodeURIComponent(bp.dir), null, bp.dir);
    const j = await one("GET /api/jobs");
    if (j.body && j.body.jobs.length) await one("GET /api/jobs/" + j.body.jobs[0].id + "?since=0");
    const dd = await one("GET /api/docs");
    await one("GET /api/docs/" + (dd.body && dd.body.docs[0] ? dd.body.docs[0].name : "README.md"));
    await one("GET /api/docimg/latency_p99.png");
    await one("GET /api/video", { range: "bytes=0-1023" }, "first 1 KB (range request)");
    await one("GET /api/video/captions.vtt");
    await one("GET /api/endpoints");
    const bad = rows.filter(x => !x.ok).length;
    summary.appendChild(bad ? pill(`${bad} of ${rows.length} calls failed`, "bad") : pill(`all ${rows.length} calls answered`, "good"));
    RUNS = null;
  }

  // ------------------------------------------------------------------ chrome: nav, status, router
  const nav = document.getElementById("nav");
  NAV.forEach(([sec, items]) => {
    nav.appendChild(h("div", { class: "sec" }, sec));
    items.forEach(([k, label]) => nav.appendChild(h("a", { href: "#/" + k, "data-page": k, html: icon(k) + `<span>${label}</span>` })));
  });
  async function pollStatus() {
    const sys = document.getElementById("sys"), bar = document.getElementById("jobbar");
    const line = (k, v, ok) => h("div", { class: "row" }, h("span", {}, k), h("b", { class: "row", style: "gap:6px" }, v, h("span", { class: "dot " + (ok ? "good" : "bad") })));
    try {
      const st = await api("/api/status");
      sys.innerHTML = "";
      sys.appendChild(line("Console server", "online", true));
      sys.appendChild(line("Docker", st.docker ? "reachable" : "unreachable", st.docker));
      sys.appendChild(line(`Container ${st.container}`, st.container_state, st.container_state === "running"));
      if (st.job) {
        bar.classList.remove("hidden"); bar.innerHTML = "";
        bar.appendChild(h("span", { class: "spin" }));
        bar.appendChild(h("span", {}, h("b", {}, st.job.title), h("span", { class: "muted" }, ` · ${fmt(st.job.elapsed_s, 0)} s · `), h("a", { href: "#/jobs/" + st.job.id }, "view log")));
      } else bar.classList.add("hidden");
    } catch (e) {
      sys.innerHTML = ""; sys.appendChild(line("Console server", "unreachable", false));
    }
    setTimeout(pollStatus, 3000);
  }
  async function route() {
    clearTimeout(pollTimer); C.hideTip();
    const raw = location.hash.replace(/^#\/?/, "") || "overview";
    const [path, qs] = raw.split("?");
    const parts = path.split("/").map(decodeURIComponent);
    const q = new URLSearchParams(qs || "");
    try {
      switch (parts[0]) {
        case "campaigns": await pageCampaigns(parts[1]); break;
        case "scenarios": await pageScenarios(parts[1]); break;
        case "runs": await pageRuns(q); break;
        case "jobs": await pageJobs(parts[1]); break;
        case "policy": await pagePolicy(); break;
        case "docs": await pageDocs(parts[1]); break;
        case "video": await pageVideo(); break;
        case "api": await pageApi(); break;
        default: await pageOverview();
      }
    } catch (e) { app.innerHTML = ""; app.appendChild(card(errBox(e))); }
  }
  const themeBtn = document.getElementById("theme");
  const setThemeIcon = () => { themeBtn.innerHTML = icon(document.documentElement.dataset.theme === "light" ? "moon" : "sun"); };
  const saved = localStorage.getItem("warden-theme");
  if (saved) document.documentElement.dataset.theme = saved;
  setThemeIcon();
  themeBtn.addEventListener("click", () => {
    const t = document.documentElement.dataset.theme === "light" ? "dark" : "light";
    document.documentElement.dataset.theme = t; localStorage.setItem("warden-theme", t); setThemeIcon(); route();
  });
  let rz; window.addEventListener("resize", () => { clearTimeout(rz); rz = setTimeout(() => { if (/runs\/view|overview|campaigns|^#?$/.test(location.hash)) route(); }, 300); });
  window.addEventListener("hashchange", () => { route(); window.scrollTo(0, 0); });
  route(); pollStatus();
})();
