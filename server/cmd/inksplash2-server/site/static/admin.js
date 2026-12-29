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
})();
