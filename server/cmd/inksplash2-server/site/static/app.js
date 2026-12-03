// Inksplash2 website: local times, countdowns, "x ago", copy button, live player count.
(function () {
  "use strict";
  var fmtFull = new Intl.DateTimeFormat("fr-FR", { weekday: "short", day: "numeric", month: "short", hour: "2-digit", minute: "2-digit" });
  var fmtDate = new Intl.DateTimeFormat("fr-FR", { day: "numeric", month: "long", year: "numeric" });

  function span(ms) {
    var s = Math.max(0, Math.floor(ms / 1000));
    var d = Math.floor(s / 86400), h = Math.floor(s % 86400 / 3600), m = Math.floor(s % 3600 / 60);
    if (d > 0) return d + " j " + h + " h";
    if (h > 0) return h + " h " + String(m).padStart(2, "0");
    if (m > 0) return m + " min";
    return s + " s";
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
      var d = now - at;
      t.textContent = d < 60000 ? "à l'instant" : "il y a " + span(d);
      t.title = fmtFull.format(new Date(at));
    });
  }

  document.querySelectorAll("time:not([data-countdown]):not([data-ago])").forEach(function (t) {
    var at = Date.parse(t.getAttribute("datetime"));
    if (isNaN(at)) return;
    t.textContent = t.dataset.fmt === "date" ? fmtDate.format(new Date(at)) : fmtFull.format(new Date(at));
  });
  tick();
  setInterval(tick, 1000);

  document.querySelectorAll("[data-copy-btn]").forEach(function (b) {
    b.addEventListener("click", function () {
      var c = document.querySelector("[data-copy]");
      if (!c || !navigator.clipboard) return;
      navigator.clipboard.writeText(c.textContent.trim()).then(function () {
        b.textContent = "Copié !";
        setTimeout(function () { b.textContent = "Copier"; }, 1500);
      });
    });
  });

  var live = document.querySelector("[data-live-status]");
  if (live) {
    setInterval(function () {
      fetch("/api/web/status").then(function (r) { return r.json(); }).then(function (s) {
        live.querySelectorAll("[data-k]").forEach(function (el) { el.textContent = s[el.dataset.k]; });
      }).catch(function () {});
    }, 30000);
  }
})();
