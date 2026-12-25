/* WARDEN-FSW console: single-page app over the local API (tools/webui/server.py). No external code. */
(function () {
  "use strict";
  const C = window.Charts, esc = C.esc, fmt = C.fmt, fmtT = C.fmtT;
  const app = document.getElementById("app");
  const css = name => getComputedStyle(document.documentElement).getPropertyValue(name).trim();
  const PLAIN = () => css("--series-1"), WARDEN = () => css("--series-2");
  let RUNS = null;          // cached /api/runs
  let pollTimer = null;     // page-local polling (job log)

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
  const errBox = e => h("div", { class: "err-box" }, h("b", {}, "Not available: "), e.message || String(e));
  const pct = r => r === null || r === undefined ? "–" : (100 * r).toFixed(1) + " %";
  function stat(label, value, sub) {
    return h("div", { class: "card stat" }, h("div", { class: "label" }, label), h("div", { class: "value" }, value), sub ? h("div", { class: "sub" }, sub) : null);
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
  function setPage(name) {
    document.querySelectorAll("#nav a").forEach(a => a.classList.toggle("on", a.dataset.page === name));
  }
  function loading(msg) { app.innerHTML = ""; app.appendChild(h("div", { class: "empty" }, msg || "Loading…")); }
  async function runsList(force) {
    if (!RUNS || force) RUNS = await api("/api/runs" + (force ? "?refresh=1" : ""));
    return RUNS;
  }
  const hazText = hz => hz && hz.length ? hz.map(x => x.split("_")[0]).join(" ") : "";

  // ------------------------------------------------------------------ overview
  async function pageOverview() {
    setPage("overview"); loading();
    const [st, camps, nom] = await Promise.all([api("/api/status").catch(e => ({ _err: e })), api("/api/campaigns"), api("/api/nominal")]);
    app.innerHTML = "";
    app.appendChild(h("div", { class: "stack" },
      h("div", {}, h("h1", {}, "WARDEN-FSW console"),
        h("p", { class: "muted" }, "Runtime guard for NASA F´ flight software on a simulated 3U CubeSat. Fly scenarios on plain F´ and on WARDEN, inspect every run, and check the published results. Research prototype; not flight-ready.")),
      statusCards(st),
      targetsCard(camps.campaigns, nom.reports),
      h("div", { class: "grid g2" }, containmentCard(camps.campaigns), nominalCard(nom.reports))));
    drawPending();
  }
  let pendingDraws = [];
  function later(fn) { pendingDraws.push(fn); }
  function drawPending() { const p = pendingDraws; pendingDraws = []; requestAnimationFrame(() => p.forEach(f => f())); }

  function statusCards(st) {
    if (st._err) return card(errBox(st._err));
    const a = st.artifacts || {};
    const ok = v => v ? pill("yes", "good") : pill("no", "bad");
    const running = st.container_state === "running";
    const act = (kind, label, enabled, cls) => h("button", { class: cls || "ghost", disabled: !enabled || !!st.job, onclick: () => startJob({ kind }) }, label);
    return h("div", { class: "grid g3" },
      card(h("h2", {}, "Docker"),
        h("div", { class: "row" }, st.docker ? pill("engine reachable " + (st.docker_version || ""), "good") : pill("engine not reachable", "bad")),
        st.docker_error ? h("p", { class: "muted" }, st.docker_error) : null,
        h("p", { class: "muted" }, `image ${st.image}: `, st.image_present === null ? "unknown" : st.image_present ? "present" : "missing")),
      card(h("h2", {}, "Dev container ", h("code", {}, st.container)),
        h("div", { class: "row" }, running ? pill("running", "good") : pill(st.container_state, "bad"),
          act("start_container", running ? "Running" : "Start container", st.docker && !running, "")),
        h("p", { class: "muted" }, "Linux runs (cgroups, seccomp, per-process users) happen in this container.")),
      card(h("h2", {}, "Build"),
        running ? h("table", {}, h("tbody", {},
          [["F´ core deployment", a.fprime_core], ["F´ payload deployment", a.fprime_payload], ["guard", a.guard], ["safe controller", a.safe_controller],
           ["recovery", a.recovery], ["wlaunch sandbox launcher", a.wlaunch], ["test keys", a.keys], ["signed policy + golden state", a.signed_policy]]
            .map(([k, v]) => h("tr", {}, h("td", {}, k), h("td", {}, ok(v)))))) : h("p", { class: "muted" }, "Start the container to see build state."),
        h("div", { class: "row", style: "margin-top:10px" },
          act("build_test", "Build + unit tests", running), act("build_fprime", "Build F´", running), act("provision", "Provision", running))));
  }

  function mainCampaigns(list) {
    return list.filter(c => !c.superseded && c.set !== "nominal" && c.set !== "held-out 1 (seen)");
  }
  function targetsCard(camps, noms) {
    const held = mainCampaigns(camps).filter(c => c.set.startsWith("held-out"));
    const rows = [];
    held.forEach(c => rows.push({ t: `Containment ≥ 90 % (${c.label})`, v: `${c.contained}/${c.contained_of} = ${pct(c.ratio)}`, ok: c.ratio !== null && c.ratio >= 0.9 }));
    noms.forEach(n => {
      const w = n.warden || {};
      rows.push({ t: `Nominal: 0 hazardous interventions, < 1 intervention per 10 orbits (${n.version})`,
        v: `${fmt(w.episodes_per_10_orbits, 1)} per 10 orbits, ${w.hazardous_interventions} hazardous, ${w.runs_with_hazard} runs with a hazard`,
        ok: w.episodes_per_10_orbits < 1 && w.hazardous_interventions === 0 && w.runs_with_hazard === 0 });
      rows.push({ t: `Guard request latency p99 < 5 ms (${n.version} nominal, worst run)`, v: `${fmt(w.latency_req_p99_ms_worst)} ms`, ok: w.latency_req_p99_ms_worst < 5 });
    });
    const c = card(h("h2", {}, "Targets, as measured"), h("p", { class: "muted" }, "Computed live from results/campaigns. The detection target (within 2 control cycles = 0.4 s) is checked per run on the Campaigns page."),
      table([{ label: "Target", key: "t" }, { label: "Measured", key: "v" }, { label: "Status", render: r => r.ok ? pill("met", "good") : pill("missed", "bad") }], rows, { scroll: false }));
    const det = h("div", {}, h("div", { class: "muted" }, "Loading detection times…"));
    c.appendChild(det);
    const latest = held.filter(x => x.version === "v3")[0] || held[held.length - 1];
    if (latest) api("/api/campaigns/" + latest.name).then(d => {
      const w = d.runs.filter(r => r.mode === "warden" && r.onset_s !== null);
      const fast = w.filter(r => r.detect_s !== null && r.detect_s <= 0.4).length;
      const gfast = w.filter(r => r.ground_detect_s !== null && r.ground_detect_s <= 0.4).length;
      det.innerHTML = "";
      det.appendChild(h("p", {}, h("b", {}, `Detection within 2 control cycles = 0.4 s (${latest.label}): `),
        `guard's own reaction ${fast}/${w.length} WARDEN runs, as seen by the ground ${gfast}/${w.length} `,
        fast === w.length && gfast === w.length ? pill("met", "good") : pill("missed", "bad"),
        h("span", { class: "muted" }, " (runs never detected count as missed; definitions on the Campaigns page)")));
    }).catch(e => { det.innerHTML = ""; det.appendChild(errBox(e)); });
    return c;
  }
  function containmentCard(camps) {
    const list = mainCampaigns(camps);
    const host = h("div", {});
    later(() => C.bars(host, list.map(c => ({
      label: c.label.replace(/ \(.*\)/, ""), value: c.ratio === null ? 0 : c.ratio * 100,
      text: `${c.contained}/${c.contained_of}  ${pct(c.ratio)}`, color: WARDEN(),
      title: `<b>${esc(c.label)}</b><br>plain F´ hazard runs ${c.plain_hazard_runs}/${c.plain_runs}<br>WARDEN hazard runs ${c.warden_hazard_runs}/${c.warden_runs}`
    })), { max: 100, target: 90, targetLabel: "target 90 %", tick: v => v + " %", label: "containment by campaign" }));
    return card(h("h2", {}, "Containment where plain F´ reached a hazard"), host,
      h("details", {}, h("summary", { class: "muted" }, "Table view"),
        table([{ label: "Campaign", key: "label" }, { label: "Plain F´ hazard runs", render: c => `${c.plain_hazard_runs}/${c.plain_runs}`, num: 1 },
          { label: "WARDEN hazard runs", render: c => `${c.warden_hazard_runs}/${c.warden_runs}`, num: 1 },
          { label: "Contained", render: c => `${c.contained}/${c.contained_of}`, num: 1 }, { label: "Ratio", render: c => pct(c.ratio), num: 1 }], list, { scroll: false })),
      h("p", { class: "muted" }, "Held-out set 3 is weaker: most of its faults are hazard-free even on plain F´. See docs/results.md."));
  }
  function nominalCard(noms) {
    const host = h("div", {});
    later(() => C.bars(host, noms.map(n => ({ label: `${n.version} nominal (100 orbits)`, value: n.warden.episodes_per_10_orbits,
      text: `${fmt(n.warden.episodes_per_10_orbits, 1)} / 10 orbits`, color: WARDEN(),
      title: `<b>${esc(n.label)}</b><br>episodes ${n.warden.episodes}, hazardous interventions ${n.warden.hazardous_interventions}, runs with a hazard ${n.warden.runs_with_hazard}` })),
    { target: 1, targetLabel: "target < 1", padL: 170, label: "interventions per 10 orbits" }));
    return card(h("h2", {}, "Nominal study: interventions per 10 orbits (WARDEN)"), host,
      table([{ label: "Version", key: "version" }, { label: "Episodes", render: n => n.warden.episodes, num: 1 },
        { label: "Hazardous interventions", render: n => n.warden.hazardous_interventions, num: 1 },
        { label: "Runs with hazard", render: n => n.warden.runs_with_hazard, num: 1 },
        { label: "p99 latency (worst run)", render: n => fmt(n.warden.latency_req_p99_ms_worst) + " ms", num: 1 }], noms, { scroll: false }),
      h("p", { class: "muted" }, "v1 is shown as counted in its committed report (12.9). The v2 report stopped counting the safe controller's own commands; recounted that way v1 is 12.7 (docs/results.md). v3: 0 interventions on a quiet host; the v3 stall fixes were not exercised in that study."));
  }

  // ------------------------------------------------------------------ campaigns
  async function pageCampaigns(name) {
    setPage("campaigns"); loading();
    const camps = (await api("/api/campaigns")).campaigns;
    name = name || mainCampaigns(camps).filter(c => c.set.startsWith("held-out")).slice(-1)[0].name;
    const left = card(h("h2", {}, "Campaign files"), h("div", { class: "list" }, camps.map(c =>
      h("a", { href: "#/campaigns/" + c.name, class: c.name === name ? "on" : "" }, c.label, h("small", {}, `${c.name}.json · ${c.runs} runs`)))));
    const right = h("div", { class: "stack" }, h("div", { class: "empty" }, "Loading…"));
    app.innerHTML = ""; app.appendChild(h("div", { class: "grid side" }, left, right));
    let d;
    try { d = await api("/api/campaigns/" + name); } catch (e) { right.innerHTML = ""; right.appendChild(errBox(e)); return; }
    let runs = null;
    try { runs = await runsList(); } catch (e) { runs = { _err: e }; }
    const have = new Set(runs && runs.runs ? runs.runs.map(r => r.dir) : []);
    const hd = d.headline;
    right.innerHTML = "";
    right.appendChild(h("div", {}, h("h1", {}, hd.label), h("p", { class: "muted" }, `results/campaigns/${hd.name}.json · generated ${hd.generated || "–"}`)));
    if (hd.set === "nominal") {
      right.appendChild(h("div", { class: "grid g3" }, stat("Runs", hd.runs), stat("Plain F´ runs with a hazard", `${hd.plain_hazard_runs}/${hd.plain_runs}`), stat("WARDEN runs with a hazard", `${hd.warden_hazard_runs}/${hd.warden_runs}`)));
    } else {
      right.appendChild(h("div", { class: "grid g4" }, stat("Plain F´ runs with a hazard", `${hd.plain_hazard_runs}/${hd.plain_runs}`),
        stat("WARDEN runs with a hazard", `${hd.warden_hazard_runs}/${hd.warden_runs}`),
        stat("Contained", `${hd.contained}/${hd.contained_of}`, "of the runs where plain F´ reached a hazard"),
        stat("Containment", pct(hd.ratio), hd.ratio !== null ? (hd.ratio >= 0.9 ? "target ≥ 90 %: met" : "target ≥ 90 %: missed") : "")));
    }
    if (hd.superseded) right.appendChild(h("div", { class: "note" }, "Superseded harness run, kept for disclosure (docs/results.md section 8). Not a headline result."));
    if (runs && runs._err) right.appendChild(h("div", { class: "note" }, "Run logs are in the dev container, which is not reachable: ", runs._err.message, ". Tiles are shown without links."));

    // tile grid
    const byScen = {};
    d.runs.forEach(r => { (byScen[r.scenario] = byScen[r.scenario] || []).push(r); });
    const seeds = [...new Set(d.runs.map(r => r.seed))].sort((a, b) => a - b);
    if (hd.set !== "nominal") {
      const grid = h("div", { class: "tiles", style: `grid-template-columns: 190px repeat(${seeds.length * 2}, minmax(58px, 1fr))` });
      grid.appendChild(h("div", {}));
      ["plain", "warden"].forEach(m => seeds.forEach(s => grid.appendChild(h("div", { class: "h" }, `${m === "plain" ? "plain F´" : "WARDEN"} s${s}`))));
      Object.keys(byScen).sort().forEach(sc => {
        grid.appendChild(h("div", { class: "sc", title: sc }, sc));
        ["plain", "warden"].forEach(m => seeds.forEach(s => {
          const r = byScen[sc].find(x => x.mode === m && x.seed === s);
          if (!r) { grid.appendChild(h("div", { class: "tile err" }, "no run")); return; }
          const dir = (r.candidate_dirs || []).find(x => have.has(x));
          const haz = r.hazards && r.hazards.length;
          const t = h("div", { class: `tile ${r.error ? "err" : haz ? "haz" : "ok"}${dir ? " link" : ""}`, tabindex: dir ? 0 : null },
            h("b", {}, r.error ? "error" : haz ? "✕ hazard" : "✓ safe"), r.error ? "" : haz ? hazText(r.hazards) : (m === "warden" && r.detect_s !== null ? `det ${fmt(r.detect_s, 1)} s` : ""));
          t.addEventListener("mousemove", ev => C.showTip(`<b>${esc(sc)}</b> · ${m} · seed ${s}<br>${haz ? "hazards: " + esc(r.hazards.join(", ")) + "<br>first at " + fmtT(r.first_hazard_s) : "no hazard"}`
            + (m === "warden" ? `<br>guard reaction after fault: ${r.detect_s === null ? (r.escalated_before_onset ? "escalated before the fault (start-up)" : "none") : fmtT(r.detect_s)}`
              + `<br>DEGRADED/SAFE seen by ground: ${r.ground_detect_s === null ? "none" : fmtT(r.ground_detect_s) + " after fault"}<br>final guard mode: ${esc(r.guard_mode || "–")}` : "")
            + (dir ? "<br><span class='k'>click to open the run</span>" : "<br><span class='k'>run log not in the container</span>"), ev));
          t.addEventListener("mouseleave", C.hideTip);
          if (dir) { const go = () => { C.hideTip(); location.hash = "#/runs/view?dir=" + encodeURIComponent(dir); }; t.addEventListener("click", go); t.addEventListener("keydown", e => { if (e.key === "Enter") go(); }); }
          grid.appendChild(t);
        }));
      });
      right.appendChild(card(h("div", { class: "row spread" }, h("h2", {}, "Every run"),
        h("div", { class: "legend" }, h("span", {}, "✓ safe: no hazard"), h("span", {}, "✕ hazard: ids shown"), h("span", {}, "det: guard reaction after the fault"))), grid));

      const w = Object.keys(byScen).sort().map(sc => {
        const rr = byScen[sc].filter(r => r.mode === "warden" && r.onset_s !== null).sort((a, b) => a.seed - b.seed);
        return { label: sc, values: rr.map(r => r.detect_s), values2: rr.map(r => r.ground_detect_s) };
      }).filter(r => r.values.length);
      const host = h("div", {});
      later(() => C.logdots(host, w, { target: 0.4, targetLabel: "target 0.4 s (2 cycles)", label: "detection times" }));
      right.appendChild(card(h("div", { class: "row spread" }, h("h2", {}, "WARDEN: time from fault onset to detection"),
        h("div", { class: "legend" }, h("span", {}, "● guard's own reaction (first non-ALLOW verdict or escalation)"), h("span", {}, "○ DEGRADED/SAFE seen by the ground"))), host,
        h("p", { class: "muted" }, "Log scale, one mark per seed; times under 0.1 s are drawn at 0.1 s. The ground sees a mode change only through downlinked status, which is relayed by the core: when the core is frozen or crashed (H26, H31) the ground sees it later than the guard reacts. docs/results.md tabulates the ground-observed time for held-out set 3.")));
    }
    right.appendChild(card(h("details", {}, h("summary", {}, h("b", {}, "Table view: all runs")),
      table([{ label: "Scenario", key: "scenario" }, { label: "Mode", key: "mode" }, { label: "Seed", key: "seed", num: 1 },
        { label: "Hazards", render: r => r.error ? "error: " + r.error : (r.hazards.join(", ") || "none") }, { label: "First hazard", render: r => fmtT(r.first_hazard_s), num: 1 },
        { label: "Fault onset", render: r => r.onset_s === null ? "–" : r.onset_s + " s", num: 1 }, { label: "Guard reaction", render: r => r.mode === "warden" ? fmtT(r.detect_s) : "", num: 1 },
        { label: "Seen by ground", render: r => r.mode === "warden" ? fmtT(r.ground_detect_s) : "", num: 1 },
        { label: "Guard final mode", key: "guard_mode" }, { label: "p99 latency", render: r => r.latency_req_p99_ms === null || r.latency_req_p99_ms === undefined ? "–" : fmt(r.latency_req_p99_ms) + " ms", num: 1 }], d.runs))));
    drawPending();
  }

  // ------------------------------------------------------------------ scenarios
  async function pageScenarios(sid) {
    setPage("scenarios"); loading();
    const list = (await api("/api/scenarios")).scenarios;
    const filter = h("input", { placeholder: "Filter scenarios…", type: "search" });
    const tbl = h("div", {});
    const detail = h("div", { class: "stack" });
    function draw() {
      const q = filter.value.toLowerCase();
      const rows = list.filter(s => !q || (s.id + " " + (s.description || "") + " " + (s.class || "") + " " + s.set).toLowerCase().includes(q));
      tbl.innerHTML = "";
      tbl.appendChild(table([{ label: "Scenario", key: "id" }, { label: "Set", key: "set" }, { label: "Class", key: "class" },
        { label: "Description", key: "description" }], rows, { onclick: s => { location.hash = "#/scenarios/" + s.id; } }));
    }
    filter.addEventListener("input", draw);
    app.innerHTML = "";
    app.appendChild(h("div", { class: "stack" }, h("div", {}, h("h1", {}, "Scenarios"),
      h("p", { class: "muted" }, "Fault scenarios flown on plain F´ and on WARDEN with the same seed. Held-out sets were written after the rules were frozen.")),
    h("div", { class: "grid g2" }, card(h("div", { class: "row spread" }, h("h2", {}, `${list.length} scenarios`), filter), tbl), detail)));
    draw();
    if (!sid) { detail.appendChild(card(h("div", { class: "empty" }, "Select a scenario to see its definition and fly it."))); return; }
    try {
      const s = await api("/api/scenarios/" + encodeURIComponent(sid));
      const seed = h("input", { type: "number", min: 1, max: 99, value: 1, style: "width:70px" });
      const mp = h("input", { type: "checkbox", checked: true }), mw = h("input", { type: "checkbox", checked: true });
      const dur = h("input", { type: "number", min: 30, max: 60000, placeholder: String(s.parsed && s.parsed.duration_s || ""), style: "width:100px" });
      const fly = h("button", { onclick: () => {
        const modes = [mp.checked && "plain", mw.checked && "warden"].filter(Boolean);
        const body = { kind: "fly", scenario: s.id, seed: parseInt(seed.value, 10), modes };
        if (dur.value) body.duration_s = parseFloat(dur.value);
        startJob(body);
      } }, "Fly");
      const p = s.parsed || {};
      detail.appendChild(card(h("h2", {}, s.id), h("p", {}, p.description || ""),
        h("p", { class: "muted" }, `${s.set} · ${s.path} · ${p.duration_s || "?"} s simulated`),
        p.hazards_of_interest ? h("div", { class: "row" }, p.hazards_of_interest.map(x => pill(x))) : null,
        s.id === "bypass" ? h("div", { class: "note" }, "The bypass probe is a separate job: see Jobs.") :
          h("div", { class: "row", style: "margin-top:12px" }, h("label", {}, "seed", seed), h("label", {}, mp, "plain F´"), h("label", {}, mw, "WARDEN"),
            h("label", {}, "duration [s]", dur), fly),
        h("p", { class: "muted" }, "Runs in the dev container (tools/campaign.py) into results/webui. A full-length scenario takes a few minutes.")));
      detail.appendChild(card(h("h2", {}, "Definition"), h("pre", { class: "src" }, s.yaml)));
    } catch (e) { detail.appendChild(card(errBox(e))); }
  }

  // ------------------------------------------------------------------ runs
  async function pageRuns(q) {
    setPage("runs");
    if (q.get("dir")) return runView(q.get("dir"));
    loading("Reading run directories in the container…");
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
      host.appendChild(h("p", { class: "muted" }, `${rows.length} of ${d.runs.length} runs`));
      host.appendChild(table([{ label: "Folder", key: "campaign" }, { label: "Scenario", key: "scenario" },
        { label: "Mode", render: r => pill(r.mode === "plain" ? "plain F´" : "WARDEN", r.mode) }, { label: "Seed", key: "seed", num: 1 },
        { label: "Hazards", render: r => r.hazards.length ? pill(r.hazards.join(", "), "bad") : pill("none", "good") },
        { label: "Duration", render: r => fmt(r.duration_s, 0) + " s", num: 1 }, { label: "Finished", render: r => new Date(r.mtime * 1000).toLocaleString(), num: 1 }],
      rows.slice(0, 600), { onclick: r => { location.hash = "#/runs/view?dir=" + encodeURIComponent(r.dir); } }));
    };
    sel.addEventListener("change", draw); filt.addEventListener("input", draw);
    app.innerHTML = "";
    app.appendChild(h("div", { class: "stack" }, h("div", {}, h("h1", {}, "Runs"), h("p", { class: "muted" }, "Every run directory in the dev container (results/*/runs). Open one to see its telemetry, the guard's modes and decisions, and to verify its audit chain.")),
      card(h("div", { class: "row" }, sel, filt, h("button", { class: "ghost", onclick: () => { location.hash = "#/runs?refresh=1&t=" + Date.now(); } }, "Refresh")), host)));
    draw();
  }

  async function runView(dir) {
    loading("Loading run…");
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
    app.innerHTML = "";
    const head = h("div", {}, h("h1", {}, scen, " ", h("small", { class: "muted" }, `seed ${m ? m[3] : "?"}`)),
      h("p", { class: "muted" }, dirs.join("  ·  ")));
    const summ = h("div", { class: "grid g" + Math.min(4, data.length * 2) },
      data.map(r => {
        const name = r.run.startsWith("plain") ? "plain F´" : "WARDEN";
        const hz = r.hazards || [];
        const mt = r.metrics || {};
        return [stat(`${name}: hazards`, hz.length ? [...new Set(hz.map(x => x.id))].map(x => x.split("_")[0]).join(" ") : "none",
          hz.length ? `first at ${fmtT(Math.min(...hz.map(x => x.t)))}` : `${fmt(r.summary.duration_s, 0)} s flown`),
        r.run.startsWith("warden") ? stat("WARDEN: guard", mt.mode || "–", `${mt.interventions ?? "–"} interventions · p99 ${fmt((mt.latency_req_ms || {}).p99)} ms`)
          : stat("plain F´: final state", `${fmt(r.summary.final && r.summary.final.w_deg_s)} °/s`, `pointing error ${fmt(r.summary.final && r.summary.final.err_deg)}° · SoC ${fmt(r.summary.final && r.summary.final.soc)}`)];
      }));
    const chartHost = h("div", {});
    const legend = h("div", { class: "legend" }, data.map(r => h("span", {}, h("i", { style: `background:${r.run.startsWith("plain") ? PLAIN() : WARDEN()}` }), r.run.startsWith("plain") ? "plain F´" : "WARDEN")),
      h("span", {}, h("i", { class: "box", style: "background:var(--mode-degraded)" }), "DEGRADED"), h("span", {}, h("i", { class: "box", style: "background:var(--mode-safe)" }), "SAFE"),
      h("span", {}, h("i", { class: "box", style: "background:var(--mode-recovery)" }), "RECOVERY"), h("span", {}, "✕ hazard"), h("span", {}, "dashed: fault onset"));
    app.appendChild(h("div", { class: "stack" }, head, summ,
      card(h("div", { class: "row spread" }, h("h2", {}, "Telemetry (from sim.jsonl)"), legend), chartHost,
        h("p", { class: "muted" }, `Downsampled to ${data[0].series.t.length} points (per-bucket maximum for rate, error and momentum). Hover for values.`)),
      h("div", { class: "grid g2" }, eventsCard(data), wd ? auditCard(wd.dir) : card(h("h2", {}, "Guard decisions"), h("p", { class: "muted" }, "No WARDEN run in this pair."))),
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
  function dedupeHaz(hz) {
    const seen = new Set(); return (hz || []).filter(x => !seen.has(x.id) && seen.add(x.id));
  }
  function eventsCard(data) {
    const rows = [];
    data.forEach(r => {
      const who = r.run.startsWith("plain") ? "plain F´" : "WARDEN";
      (r.events || []).forEach(e => { if (!["start", "end", "hazard"].includes(e.ev)) rows.push({ t: e.t, who, ev: e.ev, what: JSON.stringify(Object.fromEntries(Object.entries(e).filter(([k]) => !["t", "ev"].includes(k)))) }); });
      (r.guard_modes || []).forEach(g => { if (r.run.startsWith("warden")) rows.push({ t: g.t, who, ev: "guard_mode", what: g.mode }); });
      dedupeHaz(r.hazards).forEach(x => rows.push({ t: x.t, who, ev: "hazard", what: x.id }));
    });
    rows.sort((a, b) => a.t - b.t);
    return card(h("h2", {}, "Timeline"), rows.length ? table([{ label: "t", render: r => fmtT(r.t), num: 1 }, { label: "Run", key: "who" },
      { label: "Event", render: r => r.ev === "hazard" ? pill("hazard", "bad") : r.ev === "guard_mode" ? pill("mode", "info") : r.ev }, { label: "Detail", render: r => h("span", { class: "mono" }, r.what.slice(0, 140)) }], rows)
      : h("p", { class: "muted" }, "No events."));
  }
  function auditCard(dir) {
    const body = h("div", {}, h("p", { class: "muted" }, "Loading audit log…"));
    const out = h("div", {});
    const btn = h("button", { onclick: async () => {
      btn.disabled = true; out.innerHTML = ""; out.appendChild(h("p", { class: "muted" }, "Verifying hash chain against the ground's authenticated anchor…"));
      try {
        const v = await api("/api/runs/verify", { body: { dir } });
        out.innerHTML = ""; out.appendChild(h("div", { class: "row" }, v.ok ? pill("chain verified", "good") : pill("verification failed", "bad"), h("span", { class: "muted" }, "anchor " + (v.anchor || "none"))));
        out.appendChild(h("pre", { class: "src" }, v.output));
      } catch (e) { out.innerHTML = ""; out.appendChild(errBox(e)); }
      btn.disabled = false;
    } }, "Verify audit chain");
    api("/api/runs/audit?dir=" + encodeURIComponent(dir)).then(a => {
      body.innerHTML = "";
      body.appendChild(h("p", { class: "muted" }, `${a.records} records · ` + Object.entries(a.counts || {}).map(([k, v]) => `${k} ${v}`).join(" · ") + " · first of each (identity, rule) shown"));
      body.appendChild(table([{ label: "t", render: r => fmtT(r.t), num: 1 }, { label: "Who", key: "ident" }, { label: "Command", key: "cmd" },
        { label: "Verdict", render: r => pill(r.verdict, r.verdict === "REJECT" || r.verdict === "ESCALATE" ? "bad" : r.verdict === "CLAMP" ? "warn" : "info") },
        { label: "Rule", key: "rule_name" }, { label: "Detail", render: r => h("span", { class: "mono" }, r.detail) }], a.decisions));
    }).catch(e => { body.innerHTML = ""; body.appendChild(errBox(e)); });
    return card(h("div", { class: "row spread" }, h("h2", {}, "Guard decisions (audit.log)"), btn), out, body);
  }
  function probeCard(data) {
    const host = h("div", {}, h("p", { class: "muted" }, "Loading probe results…"));
    Promise.all(data.map(r => api("/api/runs/probe?dir=" + encodeURIComponent(r.dir)).then(p => ({ run: r.run, p })))).then(res => {
      host.innerHTML = "";
      res.forEach(({ run, p }) => Object.entries(p.probes || {}).forEach(([as, v]) => {
        const rows = Object.entries((v && v.probes) || {}).map(([k, x]) => ({ k, ...x }));
        host.appendChild(h("h3", {}, `${run.startsWith("plain") ? "plain F´" : "WARDEN"}: probes run as ${as}`));
        host.appendChild(table([{ label: "Attempt", key: "k" }, { label: "Result", render: x => pill(x.result, x.result === "BLOCKED" ? "good" : "bad") }, { label: "errno", key: "errno" }, { label: "Detail", key: "detail" }], rows, { scroll: false }));
      }));
    }).catch(e => { host.innerHTML = ""; host.appendChild(errBox(e)); });
    return card(h("h2", {}, "Bypass probe results"), host);
  }

  // ------------------------------------------------------------------ jobs
  async function startJob(body) {
    try {
      const j = await api("/api/jobs", { body });
      location.hash = "#/jobs/" + j.id;
    } catch (e) { alert("Could not start the job: " + e.message); }
  }
  async function pageJobs(id) {
    setPage("jobs"); loading();
    const st = await api("/api/status").catch(() => ({}));
    const list = await api("/api/jobs");
    const busy = list.jobs.some(j => j.state === "running");
    const b = (kind, label, extra) => h("button", { class: "ghost", disabled: busy, onclick: () => startJob(Object.assign({ kind }, extra || {})) }, label);
    const scen = h("select", {}, (await api("/api/scenarios")).scenarios.filter(s => s.id !== "bypass").map(s => h("option", { value: s.id }, `${s.id} (${s.set})`)));
    const seed = h("input", { type: "number", min: 1, max: 99, value: 1, style: "width:64px" });
    const controls = card(h("h2", {}, "Start a job"), h("p", { class: "muted" }, "Fixed job types only; one runs at a time in the dev container (" + (st.container || "wdev") + ")."),
      h("div", { class: "row" }, b("start_container", "Start container"), b("build_test", "Build + unit tests"), b("build_fprime", "Build F´"), b("provision", "Provision"),
        b("bypass", "Bypass probe")),
      h("div", { class: "row", style: "margin-top:10px" }, h("label", {}, "Fly", scen), h("label", {}, "seed", seed),
        h("button", { disabled: busy, onclick: () => startJob({ kind: "fly", scenario: scen.value, seed: parseInt(seed.value, 10) }) }, "Fly on plain F´ + WARDEN")));
    const jl = card(h("h2", {}, "Jobs from this session"), list.jobs.length ? h("div", { class: "list" }, list.jobs.map(j =>
      h("a", { href: "#/jobs/" + j.id, class: j.id === id ? "on" : "" }, h("span", { class: "row" }, jobPill(j), j.title), h("small", {}, `${j.id} · ${fmt(j.elapsed_s, 0)} s`)))) : h("p", { class: "muted" }, "None yet."));
    const logCard = h("div", {});
    app.innerHTML = "";
    app.appendChild(h("div", { class: "stack" }, h("h1", {}, "Jobs"), h("div", { class: "grid side" }, h("div", { class: "stack" }, controls, jl), logCard)));
    if (id) jobLog(id, logCard); else logCard.appendChild(card(h("div", { class: "empty" }, "Start a job, or pick one on the left to see its log.")));
  }
  function jobPill(j) { return pill(j.state, j.state === "done" ? "good" : j.state === "running" ? "info" : j.state === "cancelled" ? "warn" : "bad"); }
  function jobLog(id, host) {
    const log = h("div", { class: "log", "aria-live": "polite" });
    const hdr = h("div", { class: "row spread" });
    const outs = h("div", {});
    host.innerHTML = ""; host.appendChild(card(hdr, log, outs));
    let since = 0, stick = true;
    log.addEventListener("scroll", () => { stick = log.scrollTop + log.clientHeight >= log.scrollHeight - 30; });
    async function tick() {
      let j;
      try { j = await api(`/api/jobs/${id}?since=${since}`); } catch (e) { host.innerHTML = ""; host.appendChild(card(errBox(e))); return; }
      if (j.lines.length) { log.appendChild(document.createTextNode(j.lines.join("\n") + "\n")); since = j.since + j.lines.length; if (stick) log.scrollTop = log.scrollHeight; }
      hdr.innerHTML = "";
      hdr.appendChild(h("div", {}, h("h2", {}, j.title), h("div", { class: "row" }, jobPill(j), h("span", { class: "muted" }, `${j.id} · ${fmt(j.elapsed_s, 0)} s` + (j.rc !== null ? ` · rc ${j.rc}` : "")))));
      if (j.state === "running") hdr.appendChild(h("button", { class: "danger", onclick: async () => { await api(`/api/jobs/${id}/cancel`, { body: {} }).catch(e => alert(e.message)); } }, "Cancel"));
      if (j.state !== "running") {
        outs.innerHTML = "";
        if (j.outputs.length && j.state === "done") {
          RUNS = null;
          outs.appendChild(h("div", { class: "row", style: "margin-top:10px" }, h("b", {}, "Results: "),
            h("a", { class: "btn", href: "#/runs/view?dir=" + encodeURIComponent(j.outputs[j.outputs.length - 1]) }, "Open the run")));
        }
        return;
      }
      pollTimer = setTimeout(tick, 1000);
    }
    tick();
  }

  // ------------------------------------------------------------------ policy
  async function pagePolicy() {
    setPage("policy"); loading();
    const p = await api("/api/policy");
    const d = p.parsed || {};
    app.innerHTML = "";
    const ids = Object.entries(d.identities || {}).map(([k, v]) => ({ id: k, ...v }));
    const caps = d.capabilities || [];
    const params = Object.entries(d.params || {}).map(([k, v]) => ({ id: k, lo: v[0], hi: v[1] }));
    const rng = c => (c.lo || []).map((lo, i) => lo === 0 && c.hi[i] === 0 ? null : `[${lo}, ${c.hi[i]}]`).filter(Boolean).join(" ") || "–";
    app.appendChild(h("div", { class: "stack" }, h("div", {}, h("h1", {}, "Capability policy"), h("p", { class: "muted" }, `${p.path} · version ${d.version ?? "?"} · default deny: anything not listed is rejected. Compiled, schema-checked and signed at provisioning.`)),
      p.parsed ? h("div", { class: "grid g2" },
        card(h("h2", {}, "Identities"), table([{ label: "Identity", key: "id" }, { label: "Linux user", key: "user" }, { label: "Capability tags", render: r => (r.tags || []).join(", ") },
          { label: "Heartbeat", render: r => r.heartbeat ? "yes" : "no" }, { label: "Critical", render: r => r.critical ? "yes" : "no" }], ids, { scroll: false })),
        card(h("h2", {}, "Parameter ranges (REQ-PRM-001)"), table([{ label: "Wire id", key: "id", num: 1 }, { label: "Low", key: "lo", num: 1 }, { label: "High", key: "hi", num: 1 }], params, { scroll: false })))
        : h("div", { class: "note" }, "PyYAML is not installed on the host, so only the source is shown."),
      p.parsed ? card(h("h2", {}, `Capabilities (${caps.length})`), table([{ label: "Tag", key: "tag" }, { label: "Command", key: "cmd" }, { label: "Allowed in modes", render: c => (c.modes || []).join(", ") },
        { label: "Rate [Hz]", key: "rate", num: 1 }, { label: "Kind", key: "kind" }, { label: "Two-stage", render: c => c.twostage ? "ARM + CONFIRM" : "" }, { label: "Argument ranges", render: rng }], caps)) : null,
      card(h("details", {}, h("summary", {}, h("b", {}, "Source")), h("pre", { class: "src" }, p.yaml)))));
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
        while (i < lines.length && /^\s*([-*]|\d+\.)\s+/.test(lines[i])) { let item = lines[i++].replace(/^\s*([-*]|\d+\.)\s+/, ""); while (i < lines.length && /^\s{2,}\S/.test(lines[i]) && !/^\s*([-*]|\d+\.)\s+/.test(lines[i])) item += " " + lines[i++].trim(); out += `<li>${inline(item)}</li>`; }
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
    setPage("docs"); loading();
    const list = (await api("/api/docs")).docs;
    name = name || "README.md";
    const body = h("div", { class: "md" }, "Loading…");
    app.innerHTML = "";
    app.appendChild(h("div", { class: "grid side" }, card(h("h2", {}, "Documents"), h("div", { class: "list" }, list.map(d => h("a", { href: "#/docs/" + d.name, class: d.name === name ? "on" : "" }, d.name, h("small", {}, d.path))))), card(body)));
    try { const d = await api("/api/docs/" + encodeURIComponent(name)); body.innerHTML = md(d.markdown); } catch (e) { body.innerHTML = ""; body.appendChild(errBox(e)); }
  }

  // ------------------------------------------------------------------ video
  async function pageVideo() {
    setPage("video");
    app.innerHTML = "";
    const v = h("video", { controls: true, preload: "metadata", src: "/api/video" }, h("track", { kind: "captions", src: "/api/video/captions.vtt", srclang: "en", label: "English", default: true }));
    const cues = h("div", { class: "scroll", style: "max-height:600px" }, h("p", { class: "muted" }, "Loading captions…"));
    app.appendChild(h("div", { class: "stack" }, h("h1", {}, "Explainer video"), h("p", { class: "muted" }, "docs/video/warden_explainer.mp4 with captions. Click a line to jump there."),
      h("div", { class: "grid", style: "grid-template-columns: minmax(0,2fr) minmax(0,1fr)" }, card(v), card(h("h2", {}, "Transcript"), cues))));
    try {
      const r = await fetch("/api/video/captions.vtt"); if (!r.ok) throw new Error("no captions");
      const txt = await r.text();
      const items = txt.split(/\n\n/).map(b => b.split("\n")).filter(b => b[0] && b[0].includes("-->")).map(b => {
        const [a] = b[0].split(" --> "); const [hh, mm, ss] = a.split(":"); return { t: (+hh) * 3600 + (+mm) * 60 + parseFloat(ss), text: b.slice(1).join(" ") };
      });
      cues.innerHTML = "";
      cues.appendChild(h("div", { class: "list" }, items.map(c => h("a", { href: "#/video", onclick: e => { e.preventDefault(); v.currentTime = c.t; v.play(); } },
        h("small", {}, `${Math.floor(c.t / 60)}:${String(Math.floor(c.t % 60)).padStart(2, "0")}`), c.text))));
    } catch (e) { cues.innerHTML = ""; cues.appendChild(errBox(e)); }
  }

  // ------------------------------------------------------------------ API check
  async function pageApi() {
    setPage("api"); loading();
    const eps = (await api("/api/endpoints")).endpoints;
    const res = h("div", {});
    const run = h("button", { onclick: () => check(res) }, "Run connectivity check");
    app.innerHTML = "";
    app.appendChild(h("div", { class: "stack" }, h("div", {}, h("h1", {}, "API"), h("p", { class: "muted" }, "Every endpoint the console uses. The check calls each read endpoint with a real argument and verifies an audit chain; it starts no jobs.")),
      card(h("div", { class: "row spread" }, h("h2", {}, `${eps.length} endpoints`), run), res),
      card(h("h2", {}, "Reference"), table([{ label: "Method", key: "method" }, { label: "Path", render: e => h("code", {}, e.path) }], eps, { scroll: false }))));
    check(res);
  }
  async function check(host) {
    host.innerHTML = "";
    const rows = [];
    const t = table([{ label: "Call", render: r => h("code", {}, r.call) }, { label: "Status", render: r => r.ok === undefined ? pill("…") : r.ok ? pill(String(r.status), "good") : pill(String(r.status || "error"), "bad") },
      { label: "Time", render: r => r.ms === undefined ? "" : r.ms + " ms", num: 1 }, { label: "Size", render: r => r.bytes === undefined ? "" : (r.bytes / 1024).toFixed(1) + " KB", num: 1 }, { label: "Note", key: "note" }], []);
    host.appendChild(t);
    const tbody = t.querySelector("tbody");
    async function one(call, opts, note, post) {
      const r = { call, note: note || "" }; rows.push(r);
      const tr = h("tr", {}); tbody.appendChild(tr);
      const t0 = performance.now();
      try {
        const o = Object.assign({ headers: {} }, opts || {});
        if (o.body) { o.method = "POST"; o.headers["Content-Type"] = "application/json"; o.headers["X-Warden-UI"] = "1"; o.body = JSON.stringify(o.body); }
        if (o.range) { o.headers.Range = o.range; delete o.range; }
        const resp = await fetch(call.replace(/^(GET|POST|HEAD) /, ""), o);
        const buf = await resp.arrayBuffer();
        r.status = resp.status; r.ok = resp.ok; r.bytes = buf.byteLength; r.ms = Math.round(performance.now() - t0);
        r.body = resp.headers.get("content-type") && resp.headers.get("content-type").includes("json") ? JSON.parse(new TextDecoder().decode(buf)) : null;
        if (!resp.ok && r.body && r.body.error) r.note = r.body.error;
        else if (post && r.body) r.note = post(r.body) || r.note;
      } catch (e) { r.ok = false; r.note = e.message; }
      tr.replaceWith(h("tr", {}, [h("td", {}, h("code", {}, call)), h("td", {}, r.ok ? pill(String(r.status), "good") : pill(String(r.status || "error"), "bad")),
        h("td", { class: "num" }, (r.ms ?? "") + " ms"), h("td", { class: "num" }, r.bytes === undefined ? "" : (r.bytes / 1024).toFixed(1) + " KB"), h("td", {}, r.note)]));
      return r;
    }
    await one("GET /api/status", null, "", b => `docker ${b.docker ? "ok" : "unreachable"}, container ${b.container_state}`);
    const c = await one("GET /api/campaigns");
    const cn = c.body && c.body.campaigns.length ? c.body.campaigns[0].name : "fault";
    await one("GET /api/campaigns/" + cn);
    await one("GET /api/nominal");
    const s = await one("GET /api/scenarios");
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
    host.insertBefore(h("p", {}, bad ? pill(`${bad} of ${rows.length} calls failed`, "bad") : pill(`all ${rows.length} calls answered`, "good")), host.firstChild);
    // the series and verify rows above reread the run in the container: refresh the cache for other pages
    RUNS = null;
  }

  // ------------------------------------------------------------------ status bar, router
  async function pollStatus() {
    const conn = document.getElementById("conn"), bar = document.getElementById("jobbar");
    try {
      const st = await api("/api/status");
      conn.className = "pill " + (st.container_state === "running" ? "good" : st.docker ? "warn" : "bad");
      conn.textContent = st.container_state === "running" ? `server ok · ${st.container} running` : st.docker ? `server ok · container ${st.container_state}` : "server ok · Docker unreachable";
      if (st.job) {
        bar.classList.remove("hidden"); bar.innerHTML = "";
        bar.appendChild(h("span", { class: "bar" }, h("i", {})));
        bar.appendChild(h("span", {}, h("b", {}, "Running: "), st.job.title, ` · ${fmt(st.job.elapsed_s, 0)} s · `, h("a", { href: "#/jobs/" + st.job.id }, "log")));
      } else bar.classList.add("hidden");
    } catch (e) { conn.className = "pill bad"; conn.textContent = "server unreachable"; }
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
        case "runs": await pageRuns(new URLSearchParams(parts[1] === "view" ? qs : qs || "")); break;
        case "jobs": await pageJobs(parts[1]); break;
        case "policy": await pagePolicy(); break;
        case "docs": await pageDocs(parts[1]); break;
        case "video": await pageVideo(); break;
        case "api": await pageApi(); break;
        default: await pageOverview();
      }
    } catch (e) { app.innerHTML = ""; app.appendChild(card(errBox(e))); }
  }
  const saved = localStorage.getItem("warden-theme");
  if (saved) document.documentElement.dataset.theme = saved;
  document.getElementById("theme").addEventListener("click", () => {
    const t = document.documentElement.dataset.theme === "light" ? "dark" : "light";
    document.documentElement.dataset.theme = t; localStorage.setItem("warden-theme", t); route();
  });
  let rz; window.addEventListener("resize", () => { clearTimeout(rz); rz = setTimeout(() => { if (/runs\/view|overview|campaigns|^#?$/.test(location.hash)) route(); }, 300); });
  window.addEventListener("hashchange", route);
  route(); pollStatus();
})();
