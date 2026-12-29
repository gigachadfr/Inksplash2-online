// Inksplash2 in the Android app (appmode.go, android/): what the pages ask of the app (window.Inksplash, Bridge.java) and what the
// app asks of them (window.inkApp). Runs before the page is drawn: the size of the screen's edges is known from the first picture.
(function () {
  "use strict";
  var A = window.Inksplash, R = document.documentElement, D = document, SIDE = 844;
  if (!A) { // (a browser that says it is the app: the tests)
    var kept = {};
    A = { ui: function () { return JSON.stringify({ t: 0, r: 0, b: 0, l: 0, w: innerWidth, land: innerWidth > innerHeight }); }, get: function (k) { return kept[k] || ""; }, set: function (k, v) { kept[k] = v; },
      device: function () { return "{}"; }, notesAllowed: function () { return true; }, askNotes: function () {}, menu: function () {}, tick: function () {}, share: function () {}, signOut: function () {}, copy: function () {}, play: function () { return "none"; }, install: function () {} };
    window.addEventListener("resize", function () { ui(); });
  }

  // the edges of the screen (camera, gesture bar). Held sideways, a phone gets the launcher's layout, at least SIDE pixels wide
  function ui() {
    var u = JSON.parse(A.ui()), w = u.land ? Math.max(u.w, SIDE) : u.w, f = u.w ? w / u.w : 1;
    var view = D.querySelector("meta[name=viewport]"), want = f > 1 ? "width=" + w + ", viewport-fit=cover" : "width=device-width, initial-scale=1, viewport-fit=cover";
    if (view && view.content !== want) view.content = want;
    R.classList.toggle("land", u.land); R.classList.toggle("keys", !!u.keys);
    [["--sat", u.t], ["--sar", u.r], ["--sab", u.b], ["--sal", u.l]].forEach(function (e) { R.style.setProperty(e[0], Math.round(e[1] * f) + "px"); });
  }
  ui();

  function seen(el) { return el && el.offsetParent !== null; }
  function open() { return D.querySelector("dialog[open], details.drop[open]"); }
  function menus() { A.menu(!!open()); }
  window.inkApp = {
    ui: ui,
    back: function () { // the phone's back: 1 when the page has done something with it, 0 at the end (the home page)
      var o = open(), b = Array.prototype.filter.call(D.querySelectorAll("a[data-back]"), seen)[0];
      if (o) { if (o.close) o.close(); else o.open = false; menus(); } else if (b) b.click(); else if (location.pathname !== "/") location.href = "/"; else return 0;
      return 1;
    },
    settings: settings
  };

  function each(q, f) { Array.prototype.forEach.call(D.querySelectorAll(q), f); }
  function settings() {
    each("[data-set]", function (i) { var v = A.get(i.dataset.set); if (i.type === "radio") i.checked = i.value === v; else i.checked = v === "1"; });
    var here = !!A.game && A.game(); // (an app from before the game: it is not there)
    each("[data-game]", function (e) { e.hidden = (e.dataset.game === "yes") !== here; });
    each("[data-install-row]", function (e) { e.hidden = !A.install; }); // (an app that cannot receive the game)
    each("[data-notes-off]", function (e) { e.hidden = A.notesAllowed(); });
    each("[data-version-card]", function (c) { // (the app's own version; an app from before its updates has none of this)
      c.hidden = !A.version;
      if (c.hidden) return;
      var v = JSON.parse(A.version()), b = c.querySelector("[data-update]");
      c.querySelector("[data-version]").textContent = v.version;
      c.querySelector("[data-version-text]").textContent = v.text;
      b.textContent = v.button; b.hidden = !v.button;
    });
    window.dispatchEvent(new Event("resize")); // (the ink of the choices, app.js)
  }

  D.addEventListener("DOMContentLoaded", function () {
    settings();
    each("[data-device]", function (l) {
      var v = JSON.parse(A.device()), text = [];
      Array.prototype.forEach.call(l.querySelectorAll("[data-k]"), function (e) { e.textContent = v[e.dataset.k] || "–"; text.push(e.parentNode.querySelector("dt").textContent + " : " + e.textContent); });
      each("[data-copy-device]", function (b) {
        b.addEventListener("click", function () {
          var s = b.querySelector("span"), label = s.textContent;
          if (label === b.dataset.done) return;
          A.copy(text.join("\n")); s.textContent = b.dataset.done;
          setTimeout(function () { s.textContent = label; }, 1500);
        });
      });
    });
    each("form[action='/deconnexion']", function (f) { f.addEventListener("submit", function () { A.signOut(); }); });
    var ask = D.getElementById("play");
    if (ask) {
      ask.addEventListener("close", menus);
      ask.addEventListener("click", function (e) { if (e.target === ask) ask.close(); });
    }
  });
  try { navigator.clipboard.writeText = function (t) { A.copy(t); return Promise.resolve(); }; } catch (e) {} // (the app's own: no permission asked)

  D.addEventListener("change", function (e) {
    var i = e.target, k = i.dataset && i.dataset.set;
    if (i.closest(".seg")) A.tick();
    if (!k) return;
    A.set(k, i.type === "radio" ? i.value : i.checked ? "1" : "0");
    if (k.indexOf("note_") === 0 && i.checked && !A.notesAllowed()) A.askNotes();
  });
  D.addEventListener("toggle", menus, true);
  D.addEventListener("click", function (e) {
    var t = e.target.closest("a, button");
    if (!t) return;
    if (t.closest(".nav")) {
      A.tick();
      if (t.getAttribute("aria-current") && location.pathname === t.pathname) { e.preventDefault(); scrollTo({ top: 0, behavior: "smooth" }); } // (the tab we are on: back to its top)
    } else if (t.hasAttribute("data-play")) {
      A.tick();
      if (A.play() !== "started") { D.getElementById("play").showModal(); menus(); }
    } else if (t.hasAttribute("data-install")) A.install();
    else if (t.hasAttribute("data-update")) A.update();
    else if (t.hasAttribute("data-allow")) A.askNotes();
    else if (t.hasAttribute("data-share")) A.share(location.origin + location.pathname, t.dataset.share);
  });

  // pulled down from its top, the page is asked again; also when the app comes back after a while
  var from = null, pull = 0, mark = null, born = Date.now(), FULL = 84;
  function quiet() { return !D.querySelector(".replay, form.fest") && !open() && !(D.activeElement && /INPUT|TEXTAREA/.test(D.activeElement.tagName) && D.activeElement.value); }
  function draw(moving) {
    if (!mark) { mark = D.createElement("img"); mark.className = "pull"; mark.src = "/static/splat.png"; mark.alt = ""; D.body.appendChild(mark); }
    mark.classList.toggle("back", !moving);
    mark.classList.toggle("on", pull >= FULL);
    mark.style.transform = "translate(-50%," + Math.min(pull, FULL + 14) + "px) rotate(" + pull * 2 + "deg)";
    mark.style.opacity = Math.min(1, pull / FULL);
  }
  D.addEventListener("touchstart", function (e) {
    from = e.touches.length === 1 && scrollY <= 0 && quiet() && !e.target.closest(".scroll-x, .nav, input[type=range]") ? { x: e.touches[0].clientX, y: e.touches[0].clientY } : null;
  }, { passive: true });
  D.addEventListener("touchmove", function (e) {
    if (!from) return;
    var y = e.touches[0].clientY - from.y, x = Math.abs(e.touches[0].clientX - from.x);
    if (!pull && (y < -4 || x > 12 && x > y || scrollY > 0)) { from = null; return; }
    if (y < 14 && !pull) return;
    var was = pull; pull = Math.max(0, (y - 14) * .5); draw(true);
    if (was < FULL && pull >= FULL) A.tick();
  }, { passive: true });
  function end() {
    if (from && pull >= FULL) { mark.classList.add("turn"); location.reload(); } else if (pull) { pull = 0; draw(false); }
    from = null; pull = 0;
  }
  D.addEventListener("touchend", end); D.addEventListener("touchcancel", function () { pull = Math.min(pull, 1); end(); });
  D.addEventListener("visibilitychange", function () { if (!D.hidden && Date.now() - born > 180000 && quiet()) location.reload(); });
})();
