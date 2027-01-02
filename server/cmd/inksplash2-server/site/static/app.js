// Inksplash2 website: local times, countdowns, "x ago", copy button, live player count, in the page's language
// (<html lang>, i18n.go).
(function () {
  "use strict";
  var lang = document.documentElement.lang || "fr";
  var fmtFull = new Intl.DateTimeFormat(lang, { weekday: "short", day: "numeric", month: "short", hour: "2-digit", minute: "2-digit" });
  var fmtDate = new Intl.DateTimeFormat(lang, { day: "numeric", month: "long", year: "numeric" });
  var fmtTime = new Intl.DateTimeFormat(lang, { hour: "2-digit", minute: "2-digit" });
  var units = {}, rtf = null;
  try {
    ["day", "hour", "minute", "second"].forEach(function (u) {
      units[u] = new Intl.NumberFormat(lang, { style: "unit", unit: u, unitDisplay: "narrow" });
    });
    rtf = new Intl.RelativeTimeFormat(lang, { numeric: "auto", style: "long" });
  } catch (e) { units = null; }

  function unit(n, u) { return units ? units[u].format(n) : n + " " + u.charAt(0); }

  // a duration in the page's language: "2 j 3 h", "3h 05", "12 min"
  function span(ms) {
    var s = Math.max(0, Math.floor(ms / 1000));
    var d = Math.floor(s / 86400), h = Math.floor(s % 86400 / 3600), m = Math.floor(s % 3600 / 60);
    if (d > 0) return unit(d, "day") + " " + unit(h, "hour");
    if (h > 0) return unit(h, "hour") + " " + unit(m, "minute");
    if (m > 0) return unit(m, "minute");
    return unit(s, "second");
  }

  // "3 hours ago", in the largest unit
  function ago(ms) {
    var s = Math.max(0, Math.floor(ms / 1000));
    if (!rtf) return span(ms);
    if (s < 60) return rtf.format(0, "second");
    if (s < 3600) return rtf.format(-Math.floor(s / 60), "minute");
    if (s < 86400) return rtf.format(-Math.floor(s / 3600), "hour");
    if (s < 30 * 86400) return rtf.format(-Math.floor(s / 86400), "day");
    if (s < 365 * 86400) return rtf.format(-Math.floor(s / (30 * 86400)), "month");
    return rtf.format(-Math.floor(s / (365 * 86400)), "year");
  }

  function tick() {
    var now = Date.now();
    document.querySelectorAll("time[data-countdown]").forEach(function (t) {
      var at = Date.parse(t.getAttribute("datetime"));
      if (!isNaN(at)) { t.textContent = span(at - now); t.title = fmtFull.format(new Date(at)); }
    });
    document.querySelectorAll("time[data-ago]").forEach(function (t) {
      var at = Date.parse(t.getAttribute("datetime"));
      if (isNaN(at)) return;
      t.textContent = ago(now - at);
      t.title = fmtFull.format(new Date(at));
    });
  }

  document.querySelectorAll("time:not([data-countdown]):not([data-ago])").forEach(function (t) {
    var at = Date.parse(t.getAttribute("datetime"));
    if (isNaN(at)) return;
    var d = new Date(at);
    var short = t.dataset.after && new Date(t.dataset.after).toDateString() === d.toDateString(); // (the end of a period: its day only when it is another)
    t.textContent = short ? fmtTime.format(d) : t.dataset.fmt === "date" ? fmtDate.format(d) : t.dataset.fmt === "time" ? fmtTime.format(d) : fmtFull.format(d);
  });
  tick();
  setInterval(tick, 1000);

  document.querySelectorAll("[data-copy-btn]").forEach(function (b) {
    b.addEventListener("click", function () {
      var c = b.parentNode.querySelector("[data-copy]") || document.querySelector("[data-copy]"); // (its own, on a page with several)
      if (!c || !navigator.clipboard) return;
      var text = b.querySelector("span") || b, label = text.textContent;
      if (label === b.dataset.done) return;
      navigator.clipboard.writeText(c.innerText.trim()).then(function () {
        text.textContent = b.dataset.done || "✓";
        setTimeout(function () { text.textContent = label; }, 1500);
      });
    });
  });

  // the menus (language, account, a friend's): one at a time, closed by a click elsewhere or Escape
  var menus = document.querySelectorAll("details.drop");
  function closeMenus(but) { menus.forEach(function (m) { if (m !== but) m.open = false; }); }
  if (menus.length) {
    document.addEventListener("click", function (e) { closeMenus(e.target.closest("details.drop")); });
    document.addEventListener("keydown", function (e) { if (e.key === "Escape") closeMenus(); });
  }

  // back: to the page we come from when it is one of ours, else to the link's own
  document.querySelectorAll("a[data-back]").forEach(function (a) {
    a.addEventListener("click", function (e) {
      if (document.referrer.indexOf(location.origin + "/") === 0 && history.length > 1) { e.preventDefault(); history.back(); }
    });
  });

  // the choices of panes work alone (style.css); here: the ink slides from one to the next, and an address with a
  // pane's name (/rotations#salmon, /profil/1#compte) opens it
  function inks() {
    document.querySelectorAll(".seg").forEach(function (g) {
      var on = g.querySelector("label:has(input:checked)");
      if (!on || !on.offsetWidth) return;
      g.style.setProperty("--x", on.offsetLeft + "px"); g.style.setProperty("--w", on.offsetWidth + "px");
      g.classList.add("ink");
    });
  }
  function openHash() {
    var el = location.hash.length > 1 && document.getElementById(location.hash.slice(1)), panes = el && el.closest(".panes");
    if (!panes) return;
    while (el.parentNode !== panes) el = el.parentNode;
    var pick = panes.parentNode.querySelectorAll(":scope > .seg:first-child input")[Array.prototype.indexOf.call(panes.children, el)];
    if (!pick) return;
    pick.checked = true; inks();
    var said = document.readyState !== "complete" && document.querySelector(".flash[role]"); // (the answer to what was just sent, at the top)
    var top = function () { if (said) scrollTo(0, 0); else panes.parentNode.scrollIntoView(); }; // (the choices in sight too, not the pane alone)
    if (document.readyState === "complete") top(); else window.addEventListener("load", function () { setTimeout(top, 0); });
  }
  try {
    openHash(); inks();
    window.addEventListener("hashchange", openHash);
    window.addEventListener("resize", inks);
    window.addEventListener("pageshow", inks);
    document.addEventListener("change", function (e) { if (e.target.closest(".seg")) inks(); });
    if (document.fonts && document.fonts.ready) document.fonts.ready.then(inks);
  } catch (e) {} // (a browser without :has shows every pane)

  // how much of a rotation has gone by
  document.querySelectorAll(".lapse").forEach(function (b) {
    var a = Date.parse(b.dataset.from), z = Date.parse(b.dataset.to);
    b.style.setProperty("--p", Math.max(0, Math.min(100, (Date.now() - a) / (z - a) * 100)) + "%");
  });

  var live = document.querySelectorAll("[data-live-status] [data-k]");
  if (live.length) {
    setInterval(function () {
      fetch("/api/web/status").then(function (r) { return r.json(); }).then(function (s) {
        live.forEach(function (el) { el.textContent = s[el.dataset.k]; });
      }).catch(function () {});
    }, 30000);
  }

  // gear and weapon pictures (Inkipedia): one the wiki does not have leaves its place to what is under it
  document.querySelectorAll("img.gear-img, img.wpn").forEach(function (im) {
    function gone() { im.remove(); }
    if (im.complete && im.naturalWidth === 0) gone();
    else im.addEventListener("error", gone);
  });
})();
