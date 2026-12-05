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
    t.textContent = t.dataset.fmt === "date" ? fmtDate.format(d) : t.dataset.fmt === "time" ? fmtTime.format(d) : fmtFull.format(d);
  });
  tick();
  setInterval(tick, 1000);

  document.querySelectorAll("[data-copy-btn]").forEach(function (b) {
    b.addEventListener("click", function () {
      var c = document.querySelector("[data-copy]");
      if (!c || !navigator.clipboard) return;
      var label = b.textContent;
      navigator.clipboard.writeText(c.textContent.trim()).then(function () {
        b.textContent = b.dataset.done || "✓";
        setTimeout(function () { b.textContent = label; }, 1500);
      });
    });
  });

  // the language menu: closes on a click elsewhere or Escape
  var langMenu = document.querySelector("details.lang");
  if (langMenu) {
    document.addEventListener("click", function (e) { if (!langMenu.contains(e.target)) langMenu.open = false; });
    document.addEventListener("keydown", function (e) { if (e.key === "Escape") langMenu.open = false; });
  }

  var live = document.querySelector("[data-live-status]");
  if (live) {
    setInterval(function () {
      fetch("/api/web/status").then(function (r) { return r.json(); }).then(function (s) {
        live.querySelectorAll("[data-k]").forEach(function (el) { el.textContent = s[el.dataset.k]; });
      }).catch(function () {});
    }, 30000);
  }

  // gear pictures (Inkipedia): a piece the wiki has no picture for loses its empty frame
  document.querySelectorAll("img.gear-img").forEach(function (im) {
    function gone() { im.remove(); }
    if (im.complete && im.naturalWidth === 0) gone();
    else im.addEventListener("error", gone);
  });
})();
