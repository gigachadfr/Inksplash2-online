// Inksplash2 website, festival editor (admin): add / move / remove dialogue lines, character counts, live colours.
(function () {
  "use strict";
  var WRAP = 40;

  function count(t) {
    var c = t.parentNode.querySelector(".count");
    if (!c) { c = document.createElement("span"); c.className = "count"; t.parentNode.appendChild(c); }
    var n = t.value.length, bubbles = Math.max(1, Math.ceil(n / (2 * WRAP)));
    c.textContent = n + " signes" + (n > 2 * WRAP ? " · environ " + bubbles + " bulles" : "");
    c.classList.toggle("warn", n > 4 * WRAP);
  }

  function wire(li) {
    li.querySelectorAll("textarea[data-count]").forEach(function (t) { count(t); t.addEventListener("input", function () { count(t); }); });
    li.querySelector("[data-del]").addEventListener("click", function () {
      var ol = li.parentNode;
      if (ol.children.length > 1 || confirm("Supprimer la dernière réplique ?")) li.remove();
    });
    li.querySelector("[data-up]").addEventListener("click", function () { if (li.previousElementSibling) li.parentNode.insertBefore(li, li.previousElementSibling); });
    li.querySelector("[data-down]").addEventListener("click", function () { if (li.nextElementSibling) li.parentNode.insertBefore(li.nextElementSibling, li); });
  }

  document.querySelectorAll("[data-line]").forEach(wire);
  document.querySelectorAll(".dialog").forEach(function (sec) {
    var tpl = sec.querySelector("template[data-tpl]"), ol = sec.querySelector("[data-lines]");
    sec.querySelector("[data-add]").addEventListener("click", function () {
      var li = tpl.content.firstElementChild.cloneNode(true);
      ol.appendChild(li); wire(li); li.querySelector("textarea").focus();
    });
  });

  document.querySelectorAll("[data-team-color]").forEach(function (inp) {
    inp.addEventListener("input", function () { inp.closest(".fteam").style.setProperty("--team", inp.value); });
  });
  document.querySelectorAll("input[type=range][data-out]").forEach(function (r) {
    var o = document.getElementById(r.dataset.out);
    function fill() { r.style.setProperty("--p", (r.value - r.min) / (r.max - r.min) * 100 + "%"); }
    fill();
    r.addEventListener("input", function () { o.textContent = Number(r.value).toFixed(2); fill(); });
  });

  // language tabs (without JS: every language one after the other)
  var tabs = document.querySelector("[data-tabs]");
  if (tabs) {
    var panels = document.querySelectorAll("[data-panel]");
    tabs.closest("section").classList.add("tabs-on");
    var show = function (code) {
      panels.forEach(function (p) { p.hidden = p.dataset.panel !== code; });
      tabs.querySelectorAll("[data-tab]").forEach(function (b) { b.setAttribute("aria-selected", b.dataset.tab === code ? "true" : "false"); });
      try { sessionStorage.setItem("fest-lang", code); } catch (e) {}
    };
    var first = "fr";
    try { first = sessionStorage.getItem("fest-lang") || "fr"; } catch (e) {}
    if (!tabs.querySelector('[data-tab="' + first + '"]')) first = "fr";
    tabs.querySelectorAll("[data-tab]").forEach(function (b) { b.addEventListener("click", function () { show(b.dataset.tab); }); });
    show(first);
  }

  // (leaving with unsaved changes)
  var form = document.getElementById("fest"), dirty = false;
  if (form) {
    form.addEventListener("input", function () { dirty = true; });
    form.addEventListener("click", function (e) { if (e.target.closest("[data-add],[data-del],[data-up],[data-down]")) dirty = true; });
    form.addEventListener("submit", function () { dirty = false; });
    window.addEventListener("beforeunload", function (e) { if (dirty) { e.preventDefault(); e.returnValue = ""; } });
  }

  // ---- the players' mods: a sound of an .inkmod file (a zip with its files as they are), QOA (runtime/qoa.h) decoded here
  var ctx = null, now = null, files = {};
  function stop() { if (now) { now.src.onended = null; now.src.stop(); now.btn.classList.remove("playing"); now = null; } }
  function unzip(buf) {
    var v = new DataView(buf), out = {}, p, e = buf.byteLength - 22, n;
    while (e >= 0 && v.getUint32(e, true) !== 0x06054b50) e--;
    if (e < 0) throw new Error("zip");
    p = v.getUint32(e + 16, true);
    for (n = v.getUint16(e + 10, true); n; n--) {
      var size = v.getUint32(p + 24, true), nl = v.getUint16(p + 28, true), at = v.getUint32(p + 42, true);
      var name = new TextDecoder().decode(new Uint8Array(buf, p + 46, nl)), from = at + 30 + v.getUint16(at + 26, true) + v.getUint16(at + 28, true);
      out[name] = new Uint8Array(buf, from, size);
      p += 46 + nl + v.getUint16(p + 30, true) + v.getUint16(p + 32, true);
    }
    return out;
  }
  var DQ = [];
  for (var q = 0; q < 16; q++) {
    var f = Math.round(Math.pow(q + 1, 2.75)), row = [];
    [0.75, -0.75, 2.5, -2.5, 4.5, -4.5, 7, -7].forEach(function (d) { row.push(d < 0 ? Math.ceil(f * d - 0.5) : Math.floor(f * d + 0.5)); });
    DQ.push(row);
  }
  function qoa(b) {
    var v = new DataView(b.buffer, b.byteOffset, b.length), left = v.getUint32(4), ch = b[8], rate = v.getUint32(8) & 0xffffff, pos = 0, p = 8, c, i;
    var out = ctx.createBuffer(ch, left, rate), pcm = [];
    for (c = 0; c < ch; c++) pcm.push(out.getChannelData(c));
    while (left > 0) {
      var m = v.getUint16(p + 4), h = [], w = [];
      p += 8;
      for (c = 0; c < ch; c++, p += 16) { h[c] = []; w[c] = []; for (i = 0; i < 4; i++) { h[c][i] = v.getInt16(p + i * 2); w[c][i] = v.getInt16(p + 8 + i * 2); } }
      for (var at = 0; at < m; at += 20) for (c = 0; c < ch; c++, p += 8) {
        var hi = v.getUint32(p), lo = v.getUint32(p + 4), dq = DQ[hi >>> 28], H = h[c], W = w[c];
        for (i = 0; i < 20; i++) {
          var sh = 57 - i * 3, r3 = sh >= 32 ? hi >>> (sh - 32) & 7 : sh > 29 ? (hi << (32 - sh) | lo >>> sh) & 7 : lo >>> sh & 7;
          if (at + i >= m) break;
          var pr = Math.floor((H[0] * W[0] + H[1] * W[1] + H[2] * W[2] + H[3] * W[3]) / 8192), r = dq[r3];
          var s = Math.max(-32768, Math.min(32767, pr + r)), d = r >> 4;
          for (var k = 0; k < 4; k++) W[k] += H[k] < 0 ? -d : d;
          H[0] = H[1]; H[1] = H[2]; H[2] = H[3]; H[3] = s;
          pcm[c][pos + at + i] = s / 32768;
        }
      }
      pos += m; left -= m;
    }
    return out;
  }
  document.querySelectorAll("[data-play]").forEach(function (b) {
    b.addEventListener("click", function () {
      var same = now && now.btn === b, url = b.closest("[data-mod]").dataset.mod;
      stop();
      if (same) return;
      ctx = ctx || new AudioContext();
      files[url] = files[url] || fetch(url).then(function (r) { if (!r.ok) throw new Error(r.status); return r.arrayBuffer(); }).then(unzip);
      files[url].then(function (z) {
        var s = JSON.parse(new TextDecoder().decode(z["mod.json"])).sounds[Number(b.dataset.play)], src = ctx.createBufferSource(), g = ctx.createGain();
        stop();
        src.buffer = qoa(z[s.file]); g.gain.value = s.gain;
        src.connect(g).connect(ctx.destination); src.start();
        src.onended = function () { b.classList.remove("playing"); now = null; };
        b.classList.add("playing"); now = { src: src, btn: b };
      }).catch(function (e) { delete files[url]; alert("Lecture impossible : " + e.message); });
    });
  });
  document.querySelectorAll("[data-sure]").forEach(function (b) { b.addEventListener("click", function (e) { if (!confirm(b.dataset.sure)) e.preventDefault(); }); });
})();
