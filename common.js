// EmuSuNi's pages: what both share - the language (English / Spanish), the theme, the numbers' formats, the
// statistics' address, bars and charts (inline SVG). Plain JavaScript, no library. Every text that comes from the
// data is put in with textContent: nothing of it is read as HTML.
var EmuSuNi = (function () {
  "use strict";

  var REPO = "arturofuentes1988/EmuSuNi";
  // The public statistics' repository (stats.json, rankings.json, p/: published by the online server every 5
  // minutes). ?base=<url>: another place, for tests.
  var BASE = "https://raw.githubusercontent.com/arturofuentes1988/emusuni-stats/main/";
  try {
    var asked = new URLSearchParams(location.search).get("base");
    if (asked) BASE = asked.replace(/\/?$/, "/");
  } catch (e) {}

  // Each page shown counts as a visit on EmuSuNi's own server (only its day, the page and the country: no
  // cookies, no address kept, no third party), which answers the site's total. A browser that asks not to be tracked
  // (Global Privacy Control, Do Not Track) only reads the total. ?visits=<url>: another server, for tests (then a page
  // off emusuni.com counts too).
  var VISITS = "https://panel.emusuni.com/v";
  var VISITS_ASKED = false;
  try {
    var other = new URLSearchParams(location.search).get("visits");
    if (other) { VISITS = other; VISITS_ASKED = true; }
  } catch (e) {}

  var CONSOLES = [
    ["snes", "Super Nintendo", "Snes9x"], ["nes", "NES", "FCEUmm"], ["n64", "Nintendo 64", "Mupen64Plus-Next"],
    ["gb", "Game Boy", "mGBA"], ["gbc", "Game Boy Color", "mGBA"], ["gba", "Game Boy Advance", "mGBA"],
    ["ps1", "PlayStation", "SwanStation"], ["nds", "Nintendo DS", "melonDS DS"], ["3ds", "Nintendo 3DS", "Azahar"],
    ["gamecube", "GameCube", "Dolphin"], ["psp", "PSP", "PPSSPP"], ["psvita", "PS Vita", "Vita3K"], ["dc", "Dreamcast", "Flycast"], ["naomi", "NAOMI", "Flycast"],
    ["atomiswave", "Atomiswave", "Flycast"], ["sg1000", "SG-1000", "Genesis Plus GX"],
    ["sms", "Master System", "Genesis Plus GX"], ["gg", "Game Gear", "Genesis Plus GX"],
    ["md", "Genesis / Mega Drive", "Genesis Plus GX"], ["saturn", "Saturn", "YabaSanshiro"],
    ["pce", "PC Engine", "Beetle PCE Fast"], ["atari2600", "Atari 2600", "Stella"],
    ["atari7800", "Atari 7800", "ProSystem"], ["atarijaguar", "Atari Jaguar", "Virtual Jaguar"],
    ["arcade", "Arcade", "FinalBurn Neo"], ["openbor", "OpenBOR", "OpenBOR"]
  ];
  var CONSOLE_NAME = {};
  CONSOLES.forEach(function (c) { CONSOLE_NAME[c[0]] = c[1]; });

  var T = { en: {}, es: {} };
  var lang = "en";
  var listeners = [];

  function store(key, value) { try { localStorage.setItem(key, value); } catch (e) {} }
  function stored(key) { try { return localStorage.getItem(key); } catch (e) { return null; } }
  function t(key) { return (T[lang] && T[lang][key]) || T.en[key] || key; }
  function fmt(key) {
    var text = t(key);
    for (var i = 1; i < arguments.length; i++) text = text.replace("{}", arguments[i]);
    return text;
  }
  function locale() { return lang === "es" ? "es-ES" : "en-US"; }
  function num(n) { try { return new Intl.NumberFormat(locale()).format(n); } catch (e) { return String(n); } }
  function hours(h) {
    return fmt("hours_n", h < 10 ? (Math.round(h * 10) / 10).toLocaleString(locale()) : num(Math.round(h)));
  }
  function el(tag, cls, text) {
    var e = document.createElement(tag);
    if (cls) e.className = cls;
    if (text !== undefined && text !== null) e.textContent = String(text);
    return e;
  }
  function byId(id) { return document.getElementById(id); }
  function clear(node) { while (node && node.firstChild) node.removeChild(node.firstChild); }
  function flag(cc) {
    if (!/^[A-Z]{2}$/.test(cc || "")) return "";
    return String.fromCodePoint(0x1F1E6 + cc.charCodeAt(0) - 65, 0x1F1E6 + cc.charCodeAt(1) - 65);
  }
  function countryName(cc) {
    try { return new Intl.DisplayNames([lang], { type: "region" }).of(cc) || cc; } catch (e) { return cc; }
  }
  function consoleName(key) { return CONSOLE_NAME[key] || key || "?"; }
  function date(text, withTime) {
    var d = new Date(text);
    if (isNaN(d)) return text || "";
    return withTime ? d.toLocaleString(locale(), { dateStyle: "medium", timeStyle: "short" }) :
                      d.toLocaleDateString(locale(), { dateStyle: "medium" });
  }

  // ---- Language and theme ----
  function applyLanguage() {
    document.documentElement.lang = lang;
    var nodes = document.querySelectorAll("[data-i18n]");
    for (var i = 0; i < nodes.length; i++) {
      var key = nodes[i].getAttribute("data-i18n");
      if (nodes[i].hasAttribute("data-html")) nodes[i].innerHTML = t(key);  // (our own strings, with <b> and <code>)
      else nodes[i].textContent = t(key);
    }
    var button = byId("lang");
    if (button) button.textContent = t("lang_button");
    listeners.forEach(function (f) { f(); });
  }
  function applyTheme(theme) {
    if (theme === "light" || theme === "dark") document.documentElement.setAttribute("data-theme", theme);
    else document.documentElement.removeAttribute("data-theme");
  }
  function currentTheme() {
    var set = document.documentElement.getAttribute("data-theme");
    if (set) return set;
    return window.matchMedia && window.matchMedia("(prefers-color-scheme: dark)").matches ? "dark" : "light";
  }
  function start(strings, onLanguage) {
    Object.keys(strings.en).forEach(function (k) { T.en[k] = strings.en[k]; });
    Object.keys(strings.es).forEach(function (k) { T.es[k] = strings.es[k]; });
    if (onLanguage) listeners.push(onLanguage);
    var chosen = stored("emusuni-lang");
    lang = chosen === "es" || chosen === "en" ? chosen :
      ((navigator.languages && navigator.languages[0]) || navigator.language || "en").toLowerCase().indexOf("es") === 0 ? "es" : "en";
    var theme = stored("emusuni-theme");
    if (theme) applyTheme(theme);
    var langButton = byId("lang");
    if (langButton) langButton.addEventListener("click", function () {
      lang = lang === "es" ? "en" : "es";
      store("emusuni-lang", lang);
      applyLanguage();
    });
    var themeButton = byId("theme");
    if (themeButton) themeButton.addEventListener("click", function () {
      var next = currentTheme() === "dark" ? "light" : "dark";
      applyTheme(next);
      store("emusuni-theme", next);
    });
    listeners.push(showVisits);
    applyLanguage();
    countVisit();
  }

  // ---- The visit ----
  var visits = -1;
  function pageName() {
    var file = location.pathname.split("/").pop();
    return file === "stats.html" ? "stats" : file === "compat.html" ? "compat" : "home";
  }
  function showVisits() {
    var box = byId("visits");
    if (!box) return;
    box.hidden = visits < 0;
    if (visits >= 0) box.textContent = fmt(visits === 1 ? "visits_one" : "visits_n", num(visits));
  }
  function countVisit() {
    if (!window.fetch) return;
    var untracked = navigator.globalPrivacyControl === true || navigator.doNotTrack === "1" || window.doNotTrack === "1";
    var count = !untracked && (location.hostname === "emusuni.com" || VISITS_ASKED);
    // (A plain text body: a "simple" request, no preflight; no cookies either way.)
    var asked = count ? fetch(VISITS, { method: "POST", body: "page=" + pageName(), credentials: "omit", cache: "no-store" }) :
                        fetch(VISITS, { credentials: "omit" });
    asked.then(function (r) {
      if (!r.ok) throw new Error(r.status);
      return r.json();
    }).then(function (answer) {
      if (answer && typeof answer.views === "number" && answer.views >= 0) { visits = answer.views; showVisits(); }
    }).catch(function () {});
  }

  // ---- Data ----
  function getJson(file) {
    var url = BASE + file + (file.indexOf("?") < 0 ? "?" : "&") + "t=" + Math.floor(Date.now() / 60000);
    return fetch(url, { cache: "no-store" }).then(function (r) {
      if (!r.ok) throw new Error(r.status);
      return r.json();
    });
  }
  // (v00.27, the owner: "mantén las estadísticas de las versiones anteriores y las descargas totales, no borres esos
  // datos") GitHub keeps only the newest release, so stats.json's downloads count only it. Each release taken off
  // GitHub keeps here its downloads when it went (v00.17 to v00.24: stats.json's last day before 2026-12-01; v00.25 and
  // v00.26: GitHub's count when deleted on 2026-12-02), from that day on: in each day's total, in the total and in the
  // list by version. A version's count is the most ever seen of it (history, today, this list).
  var GONE = {
    "v00.17": [966, "2026-12-01"], "v00.18": [286, "2026-12-01"], "v00.19": [842, "2026-12-01"],
    "v00.20": [2941, "2026-12-01"], "v00.21": [6662, "2026-12-01"], "v00.22": [8127, "2026-12-01"],
    "v00.23": [12916, "2026-12-01"], "v00.24": [17440, "2026-12-01"],
    "v00.25": [14592, "2026-12-02"], "v00.26": [1256, "2026-12-02"]
  };
  function goneSum(except) {
    var sum = 0;
    Object.keys(GONE).forEach(function (tag) { if (!except || !except[tag]) sum += GONE[tag][0]; });
    return sum;
  }
  function keepDownloads(s) {
    var dl = s && s.downloads;
    if (!dl) return s;
    var most = {};  // tag -> the most seen so far
    var history = (dl.history || []).slice().sort(function (a, b) { return a.date < b.date ? -1 : a.date > b.date ? 1 : 0; });
    function seen(tag, n) { if (typeof n === "number" && n > (most[tag] || 0)) most[tag] = n; }
    function dayTotal(date) {
      var sum = 0;
      Object.keys(GONE).forEach(function (tag) { if (date >= GONE[tag][1]) seen(tag, GONE[tag][0]); });
      Object.keys(most).forEach(function (tag) { sum += most[tag]; });
      return sum;
    }
    history.forEach(function (d) {
      var by = d.by_version || {};
      Object.keys(by).forEach(function (tag) { seen(tag, by[tag]); });
      d.total = Math.max(d.total || 0, dayTotal(d.date));
    });
    (dl.by_version || []).forEach(function (r) { seen(r.tag, r.total); });
    var today = dl.date || (history.length ? history[history.length - 1].date : "9999-12-31");
    dl.total = Math.max(dl.total || 0, dayTotal(today > "2026-12-02" ? today : "2026-12-02"));
    dl.history = history;
    dl.by_version = Object.keys(most).map(function (tag) { return { tag: tag, total: most[tag] }; })
      .sort(function (a, b) { return a.tag < b.tag ? 1 : a.tag > b.tag ? -1 : 0; });
    return s;
  }
  function getStats() { return getJson("stats.json").then(keepDownloads); }
  // (00.95) stats.json counts only the versions published on GitHub: none of them has sent a heartbeat yet (the first
  // one that does is v00.23) - no players to show, only the downloads.
  function hasPlayers(s) {
    var active = (s && s.active) || {};
    return (active.last_30_days || 0) > 0 || (active.today || 0) > 0 || (((s && s.online) || {}).now || 0) > 0 ||
           ((s && s.daily) || []).length > 0;
  }
  // (v00.24) The rooms open now, from stats.json: the public ones (listed, with their players) and the private ones
  // (only counted: waiting, or their match on) - the published versions' only. null: no numbers, or the online server
  // not answering (its rooms then aren't known).
  function rooms(s) {
    if (!s || (s.online && s.online.current === false)) return null;
    var list = s.public_rooms || [], p = s.private_rooms || {};
    var out = { listed: list.length, hidden: (p.open || 0) + (p.playing || 0), playing: p.playing || 0, players: 0 };
    list.forEach(function (r) { out.players += r.players || 0; if (r.playing) out.playing++; });
    out.total = out.listed + out.hidden;
    return out;
  }

  // ---- Bars: a label, its number, a bar (one series: the accent) ----
  function bars(list, rows, labelOf, valueOf, extraOf) {
    clear(list);
    if (!rows || !rows.length) { list.appendChild(el("li", "empty", t("no_data"))); return; }
    var max = 0;
    rows.forEach(function (r) { max = Math.max(max, valueOf(r)); });
    rows.forEach(function (r) {
      var li = el("li");
      var text = num(valueOf(r)) + (extraOf ? " · " + extraOf(r) : "");
      li.appendChild(el("span", "label", labelOf(r)));
      li.appendChild(el("span", "value", text));
      var track = el("span", "track");
      var fill = el("span", "fill");
      fill.style.width = (max > 0 ? Math.max(1, 100 * valueOf(r) / max) : 0) + "%";
      track.appendChild(fill);
      li.appendChild(track);
      li.title = labelOf(r) + ": " + text;
      list.appendChild(li);
    });
  }

  // ---- Charts (inline SVG, one series each): a line over time, or bars over time; a recessive grid, the first and
  // last dates, a crosshair and a tooltip. ----
  var NS = "http://www.w3.org/2000/svg";
  function niceTop(v) {
    var p = Math.pow(10, Math.floor(Math.log10(v)));
    var steps = [1, 1.5, 2, 3, 5, 7.5, 10];
    for (var i = 0; i < steps.length; i++) if (steps[i] * p >= v) return steps[i] * p;
    return 10 * p;
  }
  function compact(v) {
    if (v >= 1e6) return (v / 1e6).toFixed(v % 1e6 ? 1 : 0) + "M";
    if (v >= 1e3) return (v / 1e3).toFixed(v % 1e3 ? 1 : 0) + "k";
    return String(Math.round(v));
  }
  function chart(box, points, kind, label) {
    clear(box);
    if (!points.length) { box.appendChild(el("p", "empty", t("no_data"))); return; }
    var W = Math.max(300, Math.min(1000, Math.round(box.clientWidth || 640))), H = 200, L = 48, R = 12, Tp = 10, B = 24;
    var max = 0;
    points.forEach(function (p) { max = Math.max(max, p.y); });
    var top = max <= 0 ? 1 : niceTop(max);
    var n = points.length;
    var step = (W - L - R) / Math.max(1, kind === "bars" ? n : n - 1);
    function x(i) { return kind === "bars" ? L + step * (i + 0.5) : (n === 1 ? L + (W - L - R) / 2 : L + i * step); }
    function y(v) { return Tp + (H - Tp - B) * (1 - v / top); }
    var svg = document.createElementNS(NS, "svg");
    svg.setAttribute("viewBox", "0 0 " + W + " " + H);
    svg.setAttribute("role", "img");
    svg.setAttribute("aria-label", label + ": " + num(points[n - 1].y));
    function add(tag, attrs, text) {
      var e = document.createElementNS(NS, tag);
      for (var k in attrs) e.setAttribute(k, attrs[k]);
      if (text !== undefined) e.textContent = text;
      svg.appendChild(e);
      return e;
    }
    for (var g = 0; g <= 3; g++) {
      var v = top * g / 3;
      add("line", { x1: L, x2: W - R, y1: y(v), y2: y(v), "class": "grid-line" });
      add("text", { x: L - 6, y: y(v) + 4, "text-anchor": "end", "class": "axis-text" }, compact(v));
    }
    add("text", { x: L, y: H - 6, "text-anchor": "start", "class": "axis-text" }, points[0].x);
    if (n > 1) add("text", { x: W - R, y: H - 6, "text-anchor": "end", "class": "axis-text" }, points[n - 1].x);
    if (kind === "bars") {
      var w = Math.max(1, step - 2);  // (a 2px gap between bars)
      points.forEach(function (p, i) {
        var h = Math.max(0, y(0) - y(p.y));
        if (h > 0) add("rect", { x: x(i) - w / 2, y: y(p.y), width: w, height: h, rx: Math.min(4, w / 2), "class": "bar" });
      });
    } else {
      var d = "";
      points.forEach(function (p, i) { d += (i ? "L" : "M") + x(i).toFixed(1) + " " + y(p.y).toFixed(1); });
      add("path", { d: d + "L" + x(n - 1).toFixed(1) + " " + y(0) + "L" + x(0).toFixed(1) + " " + y(0) + "Z", "class": "area" });
      add("path", { d: d, "class": "line" });
      add("circle", { cx: x(n - 1), cy: y(points[n - 1].y), r: 4, "class": "dot" });
    }
    var cross = add("line", { x1: 0, x2: 0, y1: Tp, y2: H - B, "class": "cross", visibility: "hidden" });
    var dot = add("circle", { cx: 0, cy: 0, r: 4, "class": "dot", visibility: "hidden" });
    var hit = add("rect", { x: L, y: 0, width: W - L - R, height: H, fill: "transparent" });
    var tip = byId("tooltip");
    function move(ev) {
      var rect = svg.getBoundingClientRect();
      var px = (ev.clientX - rect.left) * W / rect.width;
      var i = kind === "bars" ? Math.floor((px - L) / step) : (n === 1 ? 0 : Math.round((px - L) / step));
      i = Math.max(0, Math.min(n - 1, i));
      cross.setAttribute("x1", x(i)); cross.setAttribute("x2", x(i)); cross.setAttribute("visibility", "visible");
      dot.setAttribute("cx", x(i)); dot.setAttribute("cy", y(points[i].y)); dot.setAttribute("visibility", "visible");
      if (tip) {
        tip.textContent = points[i].x + " · " + num(points[i].y);
        tip.hidden = false;
        tip.style.left = Math.min(window.innerWidth - tip.offsetWidth - 8, ev.clientX + 12) + "px";
        tip.style.top = (ev.clientY - 36) + "px";
      }
    }
    function leave() {
      cross.setAttribute("visibility", "hidden");
      dot.setAttribute("visibility", "hidden");
      if (tip) tip.hidden = true;
    }
    hit.addEventListener("pointermove", move);
    hit.addEventListener("pointerdown", move);
    hit.addEventListener("pointerleave", leave);
    box.appendChild(svg);
  }

  return {
    REPO: REPO, BASE: function () { return BASE; }, CONSOLES: CONSOLES, start: start, t: t, fmt: fmt, num: num,
    hours: hours, el: el, byId: byId, clear: clear, flag: flag, countryName: countryName, consoleName: consoleName,
    date: date, getJson: getJson, getStats: getStats, goneSum: goneSum, hasPlayers: hasPlayers, rooms: rooms, bars: bars, chart: chart,
    lang: function () { return lang; }, NS: NS
  };
})();
