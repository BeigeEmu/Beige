/* Beige website: the machine on the home page, the hardware list, the screenshot viewer. */
(() => {
  "use strict";
  const $ = (s, r = document) => r.querySelector(s);
  const $$ = (s, r = document) => [...r.querySelectorAll(s)];
  const still = matchMedia("(prefers-reduced-motion: reduce)").matches;

  /* What sits in each bracket's opening */
  const holes = (n, f) => Array.from({ length: n }, (_, i) => f(i)).join("");
  const PORTS = {
    machines: `<rect x="3" y="4" width="30" height="84" rx="3"/>${holes(8, i => `<circle class="pin" cx="12" cy="${14 + i * 9}" r="2"/><circle class="pin" cx="23" cy="${14 + i * 9}" r="2"/>`)}`,
    cpus: `<rect x="3" y="14" width="60" height="60" rx="3"/>${holes(36, i => `<circle class="pin" cx="${13 + (i % 6) * 8}" cy="${24 + Math.floor(i / 6) * 8}" r="1.8"/>`)}`,
    video: `<path d="M6 10h22l5 6v60l-5 6H6l-3-4V14z"/>${holes(15, i => `<circle class="pin" cx="${10 + Math.floor(i / 5) * 8}" cy="${24 + (i % 5) * 11}" r="2.3"/>`)}`,
    capture: `<circle cx="20" cy="24" r="17"/><circle class="pin" cx="20" cy="24" r="4"/><circle cx="20" cy="70" r="13"/><circle class="pin" cx="20" cy="70" r="3"/>`,
    sound: holes(3, i => `<circle cx="17" cy="${15 + i * 30}" r="12" style="fill:${["#2f6fb0", "#c9567a", "#4b9a53"][i]}"/><circle cx="17" cy="${15 + i * 30}" r="5"/>`),
    network: `<path d="M3 8h34v60H27v9H13v-9H3z"/>${holes(8, i => `<rect class="pin" x="${8 + i * 3.1}" y="13" width="1.6" height="15"/>`)}`,
    storage: `<rect x="3" y="3" width="26" height="86" rx="3"/>${holes(10, i => `<rect class="pin" x="9" y="${9 + i * 7.8}" width="4" height="4"/><rect class="pin" x="19" y="${9 + i * 7.8}" width="4" height="4"/>`)}`,
  };
  const port = k => `<svg viewBox="0 0 66 92" aria-hidden="true" fill="#1d1f1e"><style>.pin{fill:#c9a94a}</style>${PORTS[k]}</svg>`;
  $$(".slots [data-k]").forEach(s => s.insertAdjacentHTML("afterbegin", port(s.dataset.k)));

  /* Home: the monitor, its power button, the turbo button and the speed display */
  const mon = $("#mon");
  if (mon) {
    const shots = $$(".tube img", mon), seg = $("#seg"), cap = $("figcaption", mon), power = $("#power");
    const SEG = ["M4 0h16l-3 4H7z", "M21 1v19l-4-3V5z", "M21 23v19l-4-4V26z", "M4 43h16l-3-4H7z", "M3 23v19l4-4V26z", "M3 1v19l4-3V5z", "M5 21.5l3-2h8l3 2-3 2H8z"];
    const ON = { 0: "012345", 1: "12", 2: "01346", 3: "01236", 4: "1256", 5: "02356", 6: "023456", 7: "012", 8: "0123456", 9: "012356", "-": "6" };
    let at = 0, off = false;
    const speed = t => {
      seg.innerHTML = [...t].map(c => `<svg viewBox="0 0 24 43" aria-hidden="true">${SEG.map((d, i) => `<path d="${d}"${ON[c].includes(i) ? ' class="lit"' : ""}/>`).join("")}</svg>`).join("") + "MHz";
      seg.setAttribute("aria-label", off ? "Off" : t + " MHz");
    };
    const show = n => {
      shots[at].classList.remove("on");
      at = n % shots.length;
      shots[at].classList.add("on");
      cap.textContent = shots[at].alt;
      speed(shots[at].dataset.mhz);
    };
    const toggle = on => {
      off = !on;
      mon.classList.toggle("off", off);
      power.setAttribute("aria-pressed", String(on));
      speed(off ? "---" : shots[at].dataset.mhz);
    };
    power.onclick = () => toggle(off);
    $("#turbo").onclick = () => { if (off) toggle(true); show(at + 1); };
    show(0);
    if (!still) setInterval(() => { if (!off && !document.hidden && !mon.matches(":hover")) show(at + 1); }, 5000);
  }

  /* Help wanted: the e-mail address is only put together when somebody asks for it */
  const mail = $("#mail");
  if (mail) {
    mail.hidden = false;
    mail.onclick = () => {
      const to = [...atob(mail.dataset.m)].map((c, i) => String.fromCharCode(c.charCodeAt(0) ^ (37 + i))).reverse().join("");
      const a = document.createElement("a");
      a.className = "key";
      a.href = "mailto:" + to;
      a.textContent = to;
      mail.replaceWith(a);
      a.focus();
    };
  }

  /* Hardware list */
  const list = $("#hw");
  const DATA = window.BEIGE_HW;
  if (DATA) $$("[data-count]").forEach(e => { e.textContent = DATA[e.dataset.count].length; });
  if (list && DATA) {
    const KINDS = {
      machines: { name: "Motherboards", cols: ["Board", "Processor socket", "Chipset", "Most memory", "Processors"], filter: [1, "Any processor socket"], second: [2, "Any chipset"] },
      cpus: { name: "Processors", cols: ["Processor", "Maker"], filter: [1, "Any maker"] },
      video: { name: "Graphics cards", cols: ["Card", "Bus"], filter: [1, "Any bus"] },
      capture: { name: "TV and capture", cols: ["Card", "Bus"], filter: [1, "Any bus"] },
      sound: { name: "Sound cards", cols: ["Card", "Bus"], filter: [1, "Any bus"] },
      network: { name: "Network cards", cols: ["Card", "Bus"], filter: [1, "Any bus"] },
      storage: { name: "Disk controllers", cols: ["Controller", "Bus"], filter: [1, "Any bus"] },
    };
    const keys = Object.keys(KINDS), tabs = $("#tabs"), q = $("#q"), f1 = $("#f1"), f2 = $("#f2"), smp = $("#smp");
    const esc = s => String(s).replace(/[&<>"]/g, c => ({ "&": "&amp;", "<": "&lt;", ">": "&gt;", '"': "&quot;" }[c]));
    let kind = "machines";

    tabs.innerHTML = keys.map(k => `<button class="slot" role="tab" id="t-${k}" aria-controls="panel" data-k="${k}">${port(k)}<b></b>${KINDS[k].name}</button>`).join("");

    const words = () => q.value.toLowerCase().split(/\s+/).filter(Boolean);
    const hit = (row, ws) => { const t = row.join(" ").toLowerCase(); return ws.every(w => t.includes(w)); };
    const mark = (s, ws) => {
      if (!ws.length) return esc(s);
      const re = new RegExp("(" + ws.map(w => w.replace(/[.*+?^${}()|[\]\\]/g, "\\$&")).join("|") + ")", "gi");
      return String(s).split(re).map((p, i) => i % 2 ? `<mark>${esc(p)}</mark>` : esc(p)).join("");
    };
    const options = (el, spec) => {
      el.hidden = !spec;
      if (!spec) { el.innerHTML = ""; return; }
      const found = [...new Set(DATA[kind].map(r => r[spec[0]]))];
      const order = kind === "machines" && spec[0] === 1 ? DATA.sockets : found.sort((a, b) => a.localeCompare(b, "en", { numeric: true }));
      el.innerHTML = `<option value="">${spec[1]}</option>` + order.map(o => `<option>${esc(o)}</option>`).join("");
    };
    const draw = () => {
      const ws = words(), K = KINDS[kind];
      keys.forEach(k => { $("#t-" + k + " b").textContent = DATA[k].filter(r => hit(r, ws)).length; });
      const rows = DATA[kind].filter(r => hit(r, ws) && (!f1.value || r[K.filter[0]] === f1.value) && (f2.hidden || !f2.value || r[K.second[0]] === f2.value) && (kind !== "machines" || !smp.checked || r[4] > 1));
      $("#count").textContent = `${rows.length} of ${DATA[kind].length}`;
      list.innerHTML = rows.length
        ? `<table class="list"><thead><tr>${K.cols.map(c => `<th scope="col">${c}</th>`).join("")}</tr></thead><tbody>${rows.map(r => "<tr>" + r.map((c, i) => `<td>${i === 4 ? (c > 1 ? "up to " + c : "1") : mark(c, ws)}</td>`).join("") + "</tr>").join("")}</tbody></table>`
        : `<p class="none">Nothing here matches. The numbers on the other cards show where your search does.</p>`;
    };
    const pick = (k, focus) => {
      kind = k;
      keys.forEach(x => { const t = $("#t-" + x), on = x === k; t.setAttribute("aria-selected", on); t.tabIndex = on ? 0 : -1; if (on && focus) t.focus(); });
      tabs.scrollLeft = $("#t-" + k).offsetLeft - tabs.offsetLeft - 40;
      $("#panel").setAttribute("aria-labelledby", "t-" + k);
      options(f1, KINDS[k].filter); options(f2, KINDS[k].second);
      smp.closest("label").hidden = k !== "machines"; smp.checked = false;
      draw();
    };
    tabs.onclick = e => { const b = e.target.closest("[data-k]"); if (b) { history.replaceState(null, "", "#" + b.dataset.k); pick(b.dataset.k); } };
    tabs.onkeydown = e => {
      const d = { ArrowRight: 1, ArrowLeft: -1 }[e.key];
      if (d) { e.preventDefault(); const k = keys[(keys.indexOf(kind) + d + keys.length) % keys.length]; history.replaceState(null, "", "#" + k); pick(k, true); }
    };
    q.oninput = f1.onchange = f2.onchange = smp.onchange = draw;
    const fromHash = () => pick(KINDS[location.hash.slice(1)] ? location.hash.slice(1) : "machines");
    addEventListener("hashchange", fromHash);
    fromHash();
  }

  /* Screenshot viewer */
  const dlg = $("#viewer");
  if (dlg && dlg.showModal) {
    const all = $$("a.frame"), img = $("img", dlg);
    let at = 0;
    const show = n => {
      at = (n + all.length) % all.length;
      img.src = all[at].href; img.alt = $("img", all[at]).alt;
      $("p", dlg).textContent = $("img", all[at]).alt;
    };
    all.forEach((a, i) => { a.onclick = e => { if (e.ctrlKey || e.metaKey || e.shiftKey) return; e.preventDefault(); show(i); dlg.showModal(); }; });
    $("#prev").onclick = () => show(at - 1);
    $("#next").onclick = () => show(at + 1);
    $("#close").onclick = () => dlg.close();
    dlg.onclick = e => { if (e.target === dlg) dlg.close(); };
    dlg.onkeydown = e => { if (e.key === "ArrowLeft") show(at - 1); if (e.key === "ArrowRight") show(at + 1); };
  }
})();
