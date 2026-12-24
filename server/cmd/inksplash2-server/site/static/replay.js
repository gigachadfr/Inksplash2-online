// Inksplash2 website, replay of a match seen from above (/replay/<id>): the players' paths, splats, falls and specials the
// consoles recorded (replayview.go), 60 frames per second.
(function () {
  "use strict";
  var root = document.getElementById("replay");
  if (!root) return;
  var T = root.dataset, COLOR = ["#ff4fa3", "#c6f432"], GREY = "#a99fbc", FLAT = "#5d566d";
  var canvas = root.querySelector("canvas"), ctx = canvas.getContext("2d");
  var big = root.querySelector(".rp-big"), play = root.querySelector(".rp-play"), range = root.querySelector("input[type=range]");
  var clock = root.querySelector(".rp-time"), msg = root.querySelector(".rp-msg"), paths = root.querySelector(".rp-paths");
  var data, players = [], bySlot = {}, frame = 0, playing = false, speed = 1, last = 0, turn, box, W = 0, H = 0, log = [];
  var mapImg = null, reliefImg = null, layer = document.createElement("canvas"), style = "simple"; // (the stage and its ink, put together)
  var inkBox = root.querySelector(".rp-ink"), styles = root.querySelectorAll(".rp-style button"), speeds = root.querySelectorAll(".rp-speed [data-x]"), share = root.querySelector(".rp-share");

  function el(tag, cls, text) {
    var e = document.createElement(tag);
    if (cls) e.className = cls;
    if (text !== undefined) e.textContent = text;
    return e;
  }
  function time(f) { var s = Math.floor(f / 60); return Math.floor(s / 60) + ":" + ("0" + s % 60).slice(-2); }

  // index of the last entry at or before frame f (-1: none yet)
  function at(list, f) {
    var a = 0, b = list.length;
    while (a < b) { var m = (a + b) >> 1; if (list[m][0] <= f) a = m + 1; else b = m; }
    return a - 1;
  }
  function value(list, f) {
    if (!list || !list.length) return 0;
    var i = at(list, f);
    if (i < 0) return list[0][1];
    if (i + 1 >= list.length || list[i + 1][0] === list[i][0]) return list[i][1];
    return list[i][1] + (list[i + 1][1] - list[i][1]) * (f - list[i][0]) / (list[i + 1][0] - list[i][0]);
  }
  function position(p, f) {
    var l = p.pos, i = at(l, f);
    if (!l.length) return null;
    if (i < 0) return [l[0][1], l[0][3]];
    if (i + 1 >= l.length || l[i + 1][0] === l[i][0]) return [l[i][1], l[i][3]];
    var k = (f - l[i][0]) / (l[i + 1][0] - l[i][0]);
    return [l[i][1] + (l[i + 1][1] - l[i][1]) * k, l[i][3] + (l[i + 1][3] - l[i][3]) * k];
  }

  // ---- from the stage to the screen: a quarter turn that puts the first team's base on the left, like the game's own map
  var TURNS = [[1, 0, 0, 1], [0, -1, 1, 0], [-1, 0, 0, -1], [0, 1, -1, 0]]; // (across = a x + b z, down = c x + d z)
  function layout() {
    var base = [[0, 0, 0], [0, 0, 0]], x0 = 1e9, z0 = 1e9, x1 = -1e9, z1 = -1e9;
    players.forEach(function (p) {
      if (!p.pos.length) return;
      if (base[p.team]) { base[p.team][0] += p.pos[0][1]; base[p.team][1] += p.pos[0][3]; base[p.team][2]++; }
      p.pos.forEach(function (k) { x0 = Math.min(x0, k[1]); x1 = Math.max(x1, k[1]); z0 = Math.min(z0, k[3]); z1 = Math.max(z1, k[3]); });
    });
    var a = base[0], b = base[1], dx, dz;
    if (a[2] && b[2]) { dx = b[0] / b[2] - a[0] / a[2]; dz = b[1] / b[2] - a[1] / a[2]; }
    else if (a[2]) { dx = -a[0] / a[2]; dz = -a[1] / a[2]; } // (the other base is on the other side of the middle)
    else { dx = b[0] / (b[2] || 1); dz = b[1] / (b[2] || 1); }
    turn = TURNS.reduce(function (m, t) { return t[0] * dx + t[1] * dz > m[0] * dx + m[1] * dz ? t : m; });
    // the whole stage is the same on both sides of its middle: as much room on each side, whatever was walked
    var rx = Math.max(Math.abs(x0), Math.abs(x1)) + 90, rz = Math.max(Math.abs(z0), Math.abs(z1)) + 90;
    var w = Math.abs(turn[0]) * rx + Math.abs(turn[1]) * rz, h = Math.abs(turn[2]) * rx + Math.abs(turn[3]) * rz;
    box = { w: w, h: Math.max(h, w * .42) };
  }
  function screen(p) {
    var k = Math.min(W / (2 * box.w), H / (2 * box.h));
    return [W / 2 + (turn[0] * p[0] + turn[1] * p[1]) * k, H / 2 + (turn[2] * p[0] + turn[3] * p[1]) * k, k];
  }
  function resize() {
    if (!data) return;
    var r = window.devicePixelRatio || 1;
    W = canvas.parentNode.clientWidth;
    H = Math.min(W * box.h / box.w, Math.max(320, window.innerHeight * .72));
    canvas.style.height = H + "px";
    canvas.width = Math.round(W * r); canvas.height = Math.round(H * r);
    ctx.setTransform(r, 0, 0, r, 0, 0);
    draw();
  }

  // ---- the ink (replayink.go): pictures of the floor a second apart, each one as what changed since the one before
  var ink = null;
  function readInk(buf) {
    var v = new DataView(buf), n = v.getUint16(6, true), o = 8, i, size;
    ink = { side: v.getUint16(4, true), bytes: new Uint8Array(buf), pics: [], at: -2, now: canvasOf(), next: canvasOf(), nextAt: -1 };
    ink.cells = new Uint8Array(ink.side * ink.side);
    for (i = 0; i < n; i++, o += 6 + size) { size = v.getUint32(o + 2, true); ink.pics.push([v.getUint16(o, true), o + 6, o + 6 + size]); }
    function canvasOf() { var c = document.createElement("canvas"); c.width = c.height = v.getUint16(4, true); return c; }
  }
  function applyInk(i) { // cells: from picture i - 1 to picture i
    var b = ink.bytes, o = ink.pics[i][1], end = ink.pics[i][2], c = 0, v, s, what;
    while (o < end) {
      for (v = 0, s = 0; b[o] > 127; s += 7) v |= (b[o++] & 127) << s;
      v |= b[o++] << s;
      what = v & 3;
      if (what < 3) ink.cells.fill(what, c, c + (v >>> 2));
      c += v >>> 2;
    }
  }
  function paintInk(c) {
    var g = c.getContext("2d"), im = g.createImageData(ink.side, ink.side), px = new Uint32Array(im.data.buffer);
    var tint = [0, rgba(COLOR[0]), rgba(COLOR[1])], n = ink.cells.length, i;
    c.inked = [0, 0, 0];
    for (i = 0; i < n; i++) { px[i] = tint[ink.cells[i]]; c.inked[ink.cells[i]]++; }
    g.putImageData(im, 0, 0);
  }
  function rgba(hex) { var v = parseInt(hex.slice(1), 16); return (255 << 24 | (v & 255) << 16 | (v >> 8 & 255) << 8 | v >> 16) >>> 0; }
  // the pictures around frame f: ink.now, and ink.next with how much of it already shows
  function inkAt(f) {
    var i = at(ink.pics, f), t;
    if (i !== ink.at) {
      if (i === ink.nextAt && i >= 0) { t = ink.now; ink.now = ink.next; ink.next = t; }
      else {
        ink.cells.fill(0);
        for (t = 0; t <= i; t++) applyInk(t);
        paintInk(ink.now);
      }
      ink.at = i;
      ink.nextAt = -1;
      if (i + 1 < ink.pics.length) { applyInk(i + 1); paintInk(ink.next); ink.nextAt = i + 1; }
    }
    if (ink.nextAt < 0) return 0;
    t = i < 0 ? 0 : ink.pics[i][0];
    return Math.max(0, Math.min(1, (f - t) / Math.max(1, ink.pics[ink.nextAt][0] - t)));
  }

  // ---- drawing
  // the stage: one flat colour or the drawn map, the ink on its ground only, then the relief on top of both; put together again
  // only when it changes (the ink: in 8 steps from one picture to the next)
  var stageKey = "";
  function stage() {
    var inked = ink && inkBox.checked, more = inked ? Math.round(inkAt(frame) * 8) / 8 : 0;
    var key = [style, inked && ink.at, more, !!reliefImg, canvas.width, canvas.height].join();
    if (key !== stageKey) { stageKey = key; compose(inked, more); }
    ctx.save();
    ctx.setTransform(1, 0, 0, 1, 0, 0);
    ctx.drawImage(layer, 0, 0);
    ctx.restore();
  }
  function compose(inked, more) {
    var g = layer.getContext("2d"), r = canvas.width / W, o = screen([0, 0]), k = o[2] * r, a = data.map.area;
    function put(im, b) { g.drawImage(im, b[0] * k, b[1] * k, (b[2] - b[0]) * k, (b[3] - b[1]) * k); }
    if (layer.width !== canvas.width || layer.height !== canvas.height) { layer.width = canvas.width; layer.height = canvas.height; }
    g.setTransform(1, 0, 0, 1, 0, 0);
    g.globalCompositeOperation = "source-over"; g.globalAlpha = 1;
    g.clearRect(0, 0, layer.width, layer.height);
    g.setTransform(turn[0], turn[2], turn[1], turn[3], o[0] * r, o[1] * r);
    put(mapImg, a);
    g.globalCompositeOperation = "source-atop";
    if (style === "simple" && reliefImg) { g.fillStyle = FLAT; g.fillRect(a[0] * k, a[1] * k, (a[2] - a[0]) * k, (a[3] - a[1]) * k); }
    if (inked) {
      put(ink.now, data.ink_area);
      if (more > 0) { g.globalAlpha = more; put(ink.next, data.ink_area); g.globalAlpha = 1; }
    }
    if (reliefImg && (style === "simple" || inked)) put(reliefImg, a);
  }
  function background() {
    ctx.fillStyle = "#17121f";
    ctx.fillRect(0, 0, W, H);
    var o = screen([0, 0]), k = o[2];
    if (mapImg) { stage(); return; }
    ctx.lineWidth = 1;
    for (var g = -2000; g <= 2000; g += 100) {
      ctx.strokeStyle = g ? "rgba(255,255,255,.045)" : "rgba(255,255,255,.13)";
      ctx.beginPath();
      ctx.moveTo(Math.round(o[0] + g * k) + .5, 0); ctx.lineTo(Math.round(o[0] + g * k) + .5, H);
      ctx.moveTo(0, Math.round(o[1] + g * k) + .5); ctx.lineTo(W, Math.round(o[1] + g * k) + .5);
      ctx.stroke();
    }
  }
  function color(p) { return COLOR[p.team] || GREY; }
  // the dead time of player p around frame f: [from, to], or null
  function down(p, f) {
    for (var i = 0; i < p.down.length; i++) if (f >= p.down[i][0] && f < p.down[i][1]) return p.down[i];
    return null;
  }
  function trail(p, from, to, alpha, width) {
    var l = p.pos, i = Math.max(0, at(l, from)), pen = false, a, d;
    ctx.strokeStyle = color(p);
    ctx.lineJoin = ctx.lineCap = "round";
    ctx.lineWidth = width;
    ctx.globalAlpha = alpha;
    ctx.beginPath();
    function to2(f, pt) {
      d = down(p, f);
      if (d) { pen = false; return; }
      a = screen(pt);
      if (pen) ctx.lineTo(a[0], a[1]); else ctx.moveTo(a[0], a[1]);
      pen = true;
    }
    to2(Math.max(from, l[0][0]), position(p, from));
    for (i++; i < l.length && l[i][0] <= to; i++) if (l[i][0] > from) to2(l[i][0], [l[i][1], l[i][3]]);
    to2(to, position(p, to));
    ctx.stroke();
    ctx.globalAlpha = 1;
  }
  function draw() {
    if (!data || !W) return;
    background();
    var R = Math.max(11, Math.min(17, W / 60)), small = W < 560;
    players.forEach(function (p) {
      if (!p.pos.length) return;
      var b = screen([p.pos[0][1], p.pos[0][3]]);
      ctx.beginPath(); ctx.arc(b[0], b[1], R * 1.7, 0, 7);
      ctx.fillStyle = color(p); ctx.globalAlpha = .13; ctx.fill();
      ctx.globalAlpha = .5; ctx.lineWidth = 1.5; ctx.strokeStyle = color(p); ctx.setLineDash([4, 4]); ctx.stroke(); ctx.setLineDash([]);
      ctx.globalAlpha = 1;
    });
    players.forEach(function (p) {
      if (!p.pos.length) return;
      if (paths.checked) trail(p, 0, frame, .28, 3);
      for (var s = 0; s < 6; s++) trail(p, Math.max(0, frame - (6 - s) * 60), Math.max(0, frame - (5 - s) * 60), .12 + s * .1, 3 + s * .6);
    });
    // what has just happened
    data.events.forEach(function (e) {
      var d = frame - e.f, a, b, p = bySlot[e.s], q = bySlot[e.o];
      if (d < 0) return;
      if (e.t === "hit" && d < 14 && p && q && p.pos.length && q.pos.length) {
        a = screen(position(p, e.f)); b = screen(position(q, e.f));
        ctx.strokeStyle = color(p); ctx.lineWidth = 3; ctx.globalAlpha = 1 - d / 14;
        ctx.beginPath(); ctx.moveTo(a[0], a[1]); ctx.lineTo(b[0], b[1]); ctx.stroke();
        ctx.globalAlpha = 1;
      }
      if ((e.t === "death" || e.t === "water" || e.t === "out") && d < 150 && p && p.pos.length) {
        b = screen(position(p, e.f - 1));
        ctx.globalAlpha = Math.min(1, (150 - d) / 60);
        ctx.strokeStyle = q ? color(q) : "#8fb7ff"; ctx.lineWidth = 3;
        ctx.beginPath(); ctx.arc(b[0], b[1], R * (.6 + Math.min(d, 30) / 22), 0, 7); ctx.stroke();
        ctx.beginPath();
        ctx.moveTo(b[0] - 6, b[1] - 6); ctx.lineTo(b[0] + 6, b[1] + 6); ctx.moveTo(b[0] + 6, b[1] - 6); ctx.lineTo(b[0] - 6, b[1] + 6);
        ctx.strokeStyle = color(p); ctx.stroke();
        ctx.globalAlpha = 1;
      }
    });
    players.forEach(function (p) {
      if (!p.pos.length || down(p, frame)) return;
      var s = screen(position(p, frame)), c = color(p);
      if (p.supers.some(function (v) { return frame >= v[0] && frame < v[1]; })) {
        ctx.beginPath(); ctx.arc(s[0], s[1], R * 1.55 + Math.sin(frame / 8) * 2, 0, 7);
        ctx.fillStyle = c; ctx.globalAlpha = .35; ctx.fill(); ctx.globalAlpha = 1;
      }
      ctx.beginPath(); ctx.arc(s[0], s[1], R, 0, 7);
      ctx.fillStyle = "#1d1729"; ctx.fill();
      if (p.img && p.img.complete && p.img.naturalWidth) ctx.drawImage(p.img, s[0] - R * .82, s[1] - R * .82, R * 1.64, R * 1.64);
      ctx.lineWidth = 3; ctx.strokeStyle = c; ctx.stroke();
      if (!small || players.length < 5) {
        ctx.font = "700 13px Rubik, system-ui, sans-serif"; ctx.textAlign = "center"; ctx.textBaseline = "top";
        ctx.lineWidth = 4; ctx.strokeStyle = "rgba(16,12,22,.9)"; ctx.strokeText(p.name, s[0], s[1] + R + 4);
        ctx.fillStyle = "#fff"; ctx.fillText(p.name, s[0], s[1] + R + 4);
      }
    });
    cards();
  }

  // how much of the ground each team's ink covers
  function shares() {
    if (!ink || !data.map.ground) return;
    var more = inkAt(frame), a = data.ink_area, cell = (a[2] - a[0]) * (a[3] - a[1]) / (ink.side * ink.side);
    share.hidden = false;
    [1, 2].forEach(function (t) {
      var n = (ink.now.inked || [0, 0, 0])[t], p;
      if (more > 0) n += (ink.next.inked[t] - n) * more;
      p = n * cell / data.map.ground * 100;
      share.querySelector(".t" + (t - 1) + " b").textContent = "≈ " + Math.round(p) + " %"; // (a last picture against the game's own score, 2026-12-24: 20.7 and 10.1 for 21.2 and 10.5)
      share.querySelector(".t" + (t - 1) + " i").style.width = Math.min(100, p) + "%";
    });
  }

  // ---- the players' cards, the line and the list of events
  function cards() {
    shares();
    players.forEach(function (p) {
      if (!p.card) return;
      var i = at(p.painted || [], frame), dead = !!down(p, frame), n = [0, 0];
      p.scored.forEach(function (f) { if (f <= frame) n[0]++; });
      p.down.forEach(function (d) { if (d[0] <= frame) n[1]++; });
      p.card.classList.toggle("dead", dead);
      p.points.textContent = "🖌️ " + (i < 0 ? 0 : p.painted[i][1]);
      p.score.textContent = "🎯 " + n[0] + " · 💀 " + n[1];
      p.inkBar.style.transform = "scaleX(" + (dead ? 0 : value(p.ink, frame)) + ")";
      p.gaugeBar.style.transform = "scaleX(" + value(p.special, frame) + ")";
    });
    clock.textContent = time(frame) + " / " + time(data.frames);
    range.value = Math.round(frame);
    var now = -1;
    log.forEach(function (l, k) { if (l.f <= frame) now = k; });
    log.forEach(function (l, k) { l.li.classList.toggle("now", k === now); l.li.classList.toggle("later", l.f > frame); });
  }
  function bar(cls, title) {
    var b = el("span", "rp-gauge " + cls), f = el("i");
    b.title = title; b.appendChild(f);
    return [b, f];
  }
  function buildCard(p) {
    var c = el("div", "pcard"), w, info = el("span", "pinfo"), name, s = el("span", "pstats");
    if (p.image) { w = el("img", "wpn"); w.src = p.image; w.alt = ""; w.title = p.weapon; w.onerror = function () { w.style.visibility = "hidden"; }; }
    else w = el("span", "wpn");
    if (p.pid) { name = el("a", "pname", p.name); name.href = "/profil/" + p.pid; } else name = el("b", "pname", p.name);
    info.appendChild(name);
    var ink = bar("ink", T.ink), gauge = bar("sp", T.gauge);
    info.appendChild(ink[0]); info.appendChild(gauge[0]);
    p.inkBar = ink[1]; p.gaugeBar = gauge[1];
    p.score = el("span"); p.score.title = T.kills + " / " + T.deaths;
    p.points = el("span"); p.points.title = T.inked;
    s.appendChild(p.score); s.appendChild(p.points);
    c.appendChild(w); c.appendChild(info); c.appendChild(s);
    p.card = c;
    root.querySelector(".rp-team.t" + p.team).appendChild(c);
  }
  function tagged(slot) {
    var p = bySlot[slot], b = el("b", p && p.team >= 0 ? "t" + p.team : "", p ? p.name : "?");
    return b;
  }
  function buildEvents() {
    var ol = document.querySelector(".rp-events"), marks = root.querySelector(".rp-marks");
    data.events.forEach(function (e) {
      if (["death", "water", "out", "special"].indexOf(e.t) < 0) return;
      var li = el("li"), b = el("button"), m = el("span", "rp-mark " + (e.t === "special" ? "sp" : "ko"));
      b.type = "button";
      b.appendChild(el("span", "rp-at", time(e.f)));
      if (e.t === "death" && e.o >= 0) {
        b.appendChild(tagged(e.o)); b.appendChild(el("span", "", "🎯")); b.appendChild(tagged(e.s));
        if (e.w) b.appendChild(el("small", "muted", e.w));
      } else {
        b.appendChild(el("span", "", e.t === "special" ? "✨" : e.t === "death" ? "💀" : "🌊")); b.appendChild(tagged(e.s));
        if (e.t !== "death") b.appendChild(el("small", "muted", T[e.t]));
      }
      b.onclick = function () { seek(e.f - 90); root.scrollIntoView({ block: "start" }); };
      li.appendChild(b); ol.appendChild(li); log.push({ f: e.f, li: li });
      var p = bySlot[e.s];
      m.style.left = e.f / data.frames * 100 + "%";
      m.style.background = p ? color(p) : GREY;
      marks.appendChild(m);
    });
  }

  // ---- playing
  function set(on) {
    if (on && frame >= data.frames) frame = 0;
    playing = on; last = 0;
    play.textContent = on ? T.pause : T.play;
    big.hidden = on || frame > 0;
    if (on) requestAnimationFrame(tick);
  }
  function tick(t) {
    if (!playing) return;
    if (last) frame = Math.min(data.frames, frame + Math.min(t - last, 250) * .06 * speed);
    last = t;
    if (frame >= data.frames) set(false);
    draw();
    if (playing) requestAnimationFrame(tick);
  }
  function seek(f) { frame = Math.max(0, Math.min(data.frames, f)); big.hidden = playing || frame > 0; draw(); }

  function start(d) {
    data = d;
    d.events = d.events || [];
    d.players.forEach(function (p) {
      p.down = []; p.scored = []; p.supers = [];
      bySlot[p.slot] = p;
      if (p.image) { p.img = new Image(); p.img.onload = function () { if (!playing) draw(); }; p.img.src = p.image; }
    });
    var open = {};
    d.events.forEach(function (e) {
      var p = bySlot[e.s];
      if (!p) return;
      if (e.t === "death" || e.t === "water" || e.t === "out") {
        if (!open[e.s]) { open[e.s] = [e.f, d.frames + 1]; p.down.push(open[e.s]); }
        if (e.t === "death" && bySlot[e.o]) bySlot[e.o].scored.push(e.f);
      } else if (e.t === "spawn" && open[e.s]) { open[e.s][1] = e.f; open[e.s] = null; }
      else if (e.t === "special") p.supers.push([e.f, d.frames]);
      else if (e.t === "special_end" && p.supers.length) p.supers[p.supers.length - 1][1] = e.f;
    });
    players = d.players.filter(function (p) { return p.pos.length && p.team >= 0; });
    players.forEach(buildCard);
    var gone = d.players.filter(function (p) { return !p.pos.length; }).map(function (p) { return p.name; });
    if (gone.length) { var g = root.querySelector(".rp-missing"); g.hidden = false; g.textContent = T.missing + " " + gone.join(", "); }
    buildEvents();
    layout();
    msg.hidden = true; big.hidden = false;
    range.max = d.frames; range.disabled = play.disabled = false;
    function picture(url, done) { var im = new Image(); im.onload = function () { done(im); draw(); }; im.src = url; }
    if (d.map) picture(d.map.url, function (im) { mapImg = im; });
    if (d.map && d.map.relief) picture(d.map.relief, function (im) { reliefImg = im; root.querySelector(".rp-style").hidden = false; });
    if (d.map && d.ink) {
      fetch(d.ink, { credentials: "same-origin" }).then(function (r) { if (!r.ok) throw r.status; return r.arrayBuffer(); })
        .then(function (b) { readInk(b); inkBox.parentNode.hidden = false; draw(); }).catch(function () { ink = null; });
    }
    document.querySelector(d.ink ? ".rp-with-ink" : ".rp-no-ink").hidden = false;
    resize();
    window.addEventListener("resize", resize);
    if (document.fonts && document.fonts.ready) document.fonts.ready.then(draw);
    var t = /^#t=(\d+)$/.exec(location.hash); // (a moment of the match in the address, in seconds)
    if (t) seek(+t[1] * 60);
  }

  play.onclick = function () { set(!playing); };
  big.onclick = canvas.onclick = function () { if (data) set(!playing); };
  range.oninput = function () { seek(+range.value); };
  paths.onchange = inkBox.onchange = draw;
  styles.forEach(function (b) {
    b.onclick = function () {
      style = b.dataset.style;
      styles.forEach(function (o) { o.setAttribute("aria-pressed", o === b); });
      draw();
    };
  });
  speeds.forEach(function (b) {
    b.onclick = function () {
      speed = +b.dataset.x;
      speeds.forEach(function (o) { o.setAttribute("aria-pressed", o === b); });
    };
  });
  document.addEventListener("keydown", function (e) {
    if (!data || e.ctrlKey || e.altKey || e.metaKey || /^(INPUT|BUTTON|A|SUMMARY|TEXTAREA)$/.test(e.target.tagName)) return;
    if (e.key === " ") { set(!playing); e.preventDefault(); }
    if (e.key === "ArrowLeft") seek(frame - 300);
    if (e.key === "ArrowRight") seek(frame + 300);
  });
  fetch(T.src, { credentials: "same-origin" }).then(function (r) { if (!r.ok) throw r.status; return r.json(); }).then(start)
    .catch(function () { msg.textContent = T.error; });
})();
