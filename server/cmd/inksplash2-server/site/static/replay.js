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
  var data, players = [], bySlot = {}, frame = 0, playing = false, speed = 1, last = 0, ended = 0, turn, box, W = 0, H = 0, log = [];
  var mapImg = null, reliefImg = null, layer = document.createElement("canvas"), style = "simple"; // (the stage and its ink, put together)
  var inkBox = root.querySelector(".rp-ink"), styles = root.querySelectorAll(".rp-style button"), speeds = root.querySelectorAll(".rp-speed [data-x]"), share = root.querySelector(".rp-share");

  function el(tag, cls, text) {
    var e = document.createElement(tag);
    if (cls) e.className = cls;
    if (text !== undefined) e.textContent = text;
    return e;
  }
  function time(f) { var s = Math.floor(f / 60); return Math.floor(s / 60) + ":" + ("0" + s % 60).slice(-2); }

  // the teams' colours: this battle's own, as the game showed them; lighter where a dark one could not be read
  function lum(c) { var v = parseInt(c.slice(1), 16); return ((v >> 16) * .3 + (v >> 8 & 255) * .59 + (v & 255) * .11) / 255; }
  function lighter(c, least) {
    for (var i = 0; i < 12 && lum(c) < least; i++) c = "#" + [1, 3, 5].map(function (o) { var v = parseInt(c.substr(o, 2), 16); return ("0" + Math.round(v + (255 - v) * .12).toString(16)).slice(-2); }).join("");
    return c;
  }
  function colours(c) {
    if (!c || c.length !== 2) return;
    COLOR = c;
    c.forEach(function (v, i) {
      root.parentNode.style.setProperty("--t" + i, v);
      root.parentNode.style.setProperty("--n" + i, lighter(v, .42)); // (names)
    });
  }
  // always the same "random" number for n: the same drops when a moment is seen again
  function rnd(n) { var x = Math.sin(n * 127.1 + 11.7) * 43758.5453; return x - Math.floor(x); }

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
    return [curve(l, i, f, 1), curve(l, i, f, 3)];
  }
  // between two recorded positions: a curve through them (a straight line over long gaps and jumps back to the base)
  function curve(l, i, f, c) {
    var a = l[i], b = l[i + 1], d = b[0] - a[0], k = (f - a[0]) / d, p = l[i - 1], n = l[i + 2];
    if (d > 90 || !p || !n || a[0] - p[0] > 90 || n[0] - b[0] > 90 || Math.abs(b[c] - a[c]) > 250 || Math.abs(a[c] - p[c]) > 250 || Math.abs(n[c] - b[c]) > 250) return a[c] + (b[c] - a[c]) * k;
    var m0 = (b[c] - p[c]) / (b[0] - p[0]) * d, m1 = (n[c] - a[c]) / (n[0] - a[0]) * d, k2 = k * k, k3 = k2 * k;
    return (2 * k3 - 3 * k2 + 1) * a[c] + (k3 - 2 * k2 + k) * m0 + (3 * k2 - 2 * k3) * b[c] + (k3 - k2) * m1;
  }
  // where p goes around frame f (on the screen, a unit vector): the last clear movement, else the middle of the stage
  function heading(p, f) {
    for (var b = 0; b < 300; b += 15) {
      var u = position(p, f - b - 8), v = position(p, f - b + 8), dx = v[0] - u[0], dz = v[1] - u[1], d = Math.hypot(dx, dz);
      if (d > 3 && d < 300) return [(turn[0] * dx + turn[1] * dz) / d, (turn[2] * dx + turn[3] * dz) / d];
    }
    return [p.team ? -1 : 1, 0];
  }
  function firing(p, f) { return p.ink && value(p.ink, f + 12) - value(p.ink, f - 12) < -.012; } // (the tank goes down)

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
    H = Math.max(parseFloat(getComputedStyle(canvas.parentNode).minHeight) || 0, Math.min(W * box.h / box.w, Math.max(320, window.innerHeight * .72)));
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
    var a = ink.cells, S = ink.side, dark = [0, rgba(shade(COLOR[0], .74)), rgba(shade(COLOR[1], .74))], glow = [0, rgba(shade(COLOR[0], 1.28)), rgba(shade(COLOR[1], 1.28))], v;
    for (i = 0; i < n; i++) {
      v = a[i];
      c.inked[v]++;
      // (thick ink: light on its upper left edge, dark on the other)
      px[i] = !v ? 0 : a[i + S] !== v || a[i + 1] !== v || a[i + S + 1] !== v ? dark[v] : a[i - S - S] !== v || a[i - 2] !== v ? glow[v] : tint[v];
    }
    g.putImageData(im, 0, 0);
  }
  function shade(hex, k) { return "#" + [1, 3, 5].map(function (o) { return ("0" + Math.min(255, Math.round(parseInt(hex.substr(o, 2), 16) * k + (k > 1 ? 18 : 0))).toString(16)).slice(-2); }).join(""); }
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
  function label(text, x, y, c, size, alpha) {
    ctx.font = "700 " + size + "px Rubik, system-ui, sans-serif"; ctx.textAlign = "center"; ctx.textBaseline = "top";
    ctx.globalAlpha = alpha; ctx.lineJoin = "round";
    ctx.lineWidth = 4; ctx.strokeStyle = "rgba(16,12,22,.9)"; ctx.strokeText(text, x, y);
    ctx.fillStyle = c; ctx.fillText(text, x, y);
    ctx.globalAlpha = 1;
  }
  function drop(x, y, r, c) { ctx.beginPath(); ctx.arc(x, y, r, 0, 7); ctx.fillStyle = c; ctx.fill(); }
  // shots that hit: drops from one player to the other. t: 0..1
  function jet(a, b, c, t, seed, R) {
    for (var i = 0; i < 9; i++) {
      var k = t * 1.5 - i * .06, w = (rnd(seed + i) - .5) * R * .5;
      if (k < 0 || k > 1) continue;
      drop(a[0] + (b[0] - a[0]) * k + w, a[1] + (b[1] - a[1]) * k + (rnd(seed + i + 40) - .5) * R * .5, R * (.16 + .16 * rnd(seed + i + 80)), c);
    }
    if (t > .45) { ctx.beginPath(); ctx.arc(b[0], b[1], R * (.9 + t * .8), 0, 7); ctx.strokeStyle = c; ctx.lineWidth = 3; ctx.globalAlpha = 1 - t; ctx.stroke(); ctx.globalAlpha = 1; }
  }
  // the ink a player shoots: drops that leave the weapon, one every 3 frames
  function spray(p, R) {
    var b = Math.floor(frame / 3) * 3, i, f, age, h, s, r, side;
    for (i = 0; i < 9; i++) {
      f = b - i * 3; age = (frame - f) / 27;
      if (f < 0 || age > 1) continue;
      h = heading(p, f); s = screen(position(p, f)); side = (rnd(f + p.slot * 50) - .5) * .7;
      r = R * (1.1 + age * 2.3);
      ctx.globalAlpha = 1 - age * age;
      drop(s[0] + (h[0] - h[1] * side) * r, s[1] + (h[1] + h[0] * side) * r, R * (.30 - .14 * age) * (.7 + .6 * rnd(f + 9)), color(p));
    }
    ctx.globalAlpha = 1;
  }
  // a splat: a splash of the other team's ink, drops around it. d: frames since
  function burst(s, c, own, d, seed, R) {
    var grow = 1 - Math.pow(1 - Math.min(1, d / 14), 3), fade = Math.min(1, (260 - d) / 110), n = 11, i, a, r, k;
    if (fade <= 0) return;
    ctx.globalAlpha = fade * .92; ctx.fillStyle = c; ctx.beginPath();
    for (i = 0; i <= n * 2; i++) {
      a = i / (n * 2) * Math.PI * 2; k = i % (n * 2);
      r = R * grow * (k % 2 ? 1.05 + .25 * rnd(seed + k) : 1.6 + 1.1 * rnd(seed + k));
      if (i) ctx.quadraticCurveTo(s[0] + Math.cos(a - Math.PI / n / 2) * r * .82, s[1] + Math.sin(a - Math.PI / n / 2) * r * .82, s[0] + Math.cos(a) * r, s[1] + Math.sin(a) * r);
      else ctx.moveTo(s[0] + r, s[1]);
    }
    ctx.fill();
    for (i = 0; i < 8; i++) { a = rnd(seed + i * 3) * 6.28; r = R * (1.6 + 2.6 * rnd(seed + i * 5)) * grow; drop(s[0] + Math.cos(a) * r, s[1] + Math.sin(a) * r, R * (.14 + .2 * rnd(seed + i * 7)), c); }
    ctx.lineCap = "round";
    [["rgba(16,12,22,.85)", 7], ["#fff", 3.5]].forEach(function (l) {
      ctx.strokeStyle = l[0]; ctx.lineWidth = l[1]; ctx.beginPath();
      ctx.moveTo(s[0] - 6, s[1] - 6); ctx.lineTo(s[0] + 6, s[1] + 6); ctx.moveTo(s[0] + 6, s[1] - 6); ctx.lineTo(s[0] - 6, s[1] + 6); ctx.stroke();
    });
    ctx.globalAlpha = 1;
  }
  // the last splats and specials, top right
  function feed(small) {
    var life = 260 * Math.max(1, speed / 2), y = 12, rows = [];
    data.events.forEach(function (e) {
      var d = frame - e.f;
      if (d >= 0 && d < life && (e.t === "death" || e.t === "water" || e.t === "out" || e.t === "special")) rows.push([e, d]);
    });
    rows.reverse().slice(0, small ? 2 : 4).forEach(function (l) {
      var e = l[0], d = l[1] / Math.max(1, speed / 2), p = bySlot[e.s], q = bySlot[e.o], bits = [], w = 22, x, k = Math.min(1, d / 10), o = Math.min(1, (260 - d) / 40);
      if (!p) return;
      if (e.t === "death" && q) bits.push([q.name, name(q)], ["🎯", "#fff"], [p.name, name(p)]);
      else bits.push([e.t === "special" ? "✨" : e.t === "death" ? "💀" : "🌊", "#fff"], [p.name, name(p)]);
      ctx.font = "700 13px Rubik, system-ui, sans-serif"; ctx.textAlign = "left"; ctx.textBaseline = "middle";
      bits.forEach(function (b) { b[2] = ctx.measureText(b[0]).width; w += b[2] + 6; });
      x = W - 12 - w + (1 - k) * (1 - k) * 60;
      ctx.globalAlpha = o * k * .88; ctx.fillStyle = "#14101d";
      ctx.beginPath(); if (ctx.roundRect) ctx.roundRect(x, y, w - 4, 28, 14); else ctx.rect(x, y, w - 4, 28); ctx.fill();
      ctx.globalAlpha = o * k; x += 11;
      bits.forEach(function (b) { ctx.fillStyle = b[1]; ctx.fillText(b[0], x, y + 15); x += b[2] + 6; });
      ctx.globalAlpha = 1; y += 33 * k;
    });
  }
  function name(p) { return lighter(color(p), .42); }
  // the start, the last minute, and at the end how much each team covers
  function banner() {
    var left = data.frames - frame, y = H * .5, t, k, sum, big;
    if (frame < 70 && (playing || frame > 0)) big = [T.go, frame / 70];
    else if (left < 3600 && left > 3480 && data.frames > 5400) big = [T.minute, (3600 - left) / 120];
    if (big) {
      k = big[1]; t = Math.min(1, k * 6);
      ctx.save(); ctx.translate(W / 2, y - 24); ctx.rotate(-.05); ctx.scale(1.8 - .8 * t, 1.8 - .8 * t);
      label(big[0], 0, -22, "#fff", Math.min(54, W / 11), Math.min(1, (1 - k) * 5) * t);
      ctx.restore();
    }
    if (left > 0 || !ink || !data.map || !data.map.ground) return;
    t = Math.min(1, Math.max(0, (performance.now() - ended) / 900)); k = 1 - Math.pow(1 - t, 3); sum = covered();
    var z = Math.max(.5, Math.min(1, W / 700)), w = Math.min(W * .84, 620), x = (W - w) / 2, all = Math.max(.01, sum[0] + sum[1]), win = sum[0] > sum[1] ? 0 : 1;
    y = H - 58 * z; // (over the bottom: the finished stage stays in sight)
    ctx.fillStyle = "rgba(16,12,22,.8)"; ctx.fillRect(0, y - 54 * z, W, 112 * z);
    [0, 1].forEach(function (i) {
      var c = COLOR[i], l = w * sum[i] / all * k, s = (i === win ? 46 : 34) * z;
      ctx.fillStyle = c; ctx.fillRect(i ? x + w - l : x, y + 18 * z, l, 20 * z);
      ctx.textAlign = i ? "right" : "left"; ctx.textBaseline = "alphabetic";
      ctx.font = "900 " + s + "px Rubik, system-ui, sans-serif";
      ctx.fillStyle = lighter(c, .42); ctx.fillText("≈ " + (sum[i] * k).toFixed(1) + " %", i ? x + w : x, y + 6 * z);
    });
    if (t < 1) requestAnimationFrame(function () { if (!playing && frame >= data.frames) draw(); });
  }
  function draw() {
    if (!data || !W) return;
    background();
    var R = Math.max(9, Math.min(17, W / 60)), small = W < 560;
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
    data.events.forEach(function (e) {
      var d = frame - e.f, p = bySlot[e.s], q = bySlot[e.o];
      if (d < 0 || d > 260) return;
      if (e.t === "hit" && d < 16 && p && q && p.pos.length && q.pos.length) jet(screen(position(p, e.f)), screen(position(q, e.f)), color(p), d / 16, e.f, R);
      if ((e.t === "death" || e.t === "water" || e.t === "out") && p && p.pos.length) burst(screen(position(p, e.f - 1)), q ? color(q) : "#6fa8ff", color(p), d, e.f + e.s, R);
    });
    players.forEach(function (p) {
      if (p.pos.length && !down(p, frame) && firing(p, frame)) spray(p, R);
    });
    players.forEach(function (p) {
      if (!p.pos.length || down(p, frame)) return;
      var s = screen(position(p, frame)), c = color(p), h = heading(p, frame), g = value(p.special, frame), up = null, back = -1, i, a;
      p.supers.forEach(function (v) { if (frame >= v[0] && frame < v[1]) up = v; });
      p.down.forEach(function (v) { if (frame >= v[1] && frame - v[1] < 45) back = (frame - v[1]) / 45; });
      if (up) { // the special: rays that turn, in a light
        ctx.save(); ctx.translate(s[0], s[1]); ctx.rotate(frame / 45);
        ctx.fillStyle = c; ctx.globalAlpha = .34;
        for (i = 0; i < 9; i++) { ctx.rotate(Math.PI * 2 / 9); ctx.beginPath(); ctx.moveTo(0, 0); ctx.lineTo(R * 2.7, -R * .42); ctx.lineTo(R * 2.7, R * .42); ctx.fill(); }
        ctx.restore();
        ctx.beginPath(); ctx.arc(s[0], s[1], R * 1.55 + Math.sin(frame / 8) * 2, 0, 7);
        ctx.fillStyle = c; ctx.globalAlpha = .4; ctx.fill(); ctx.globalAlpha = 1;
      }
      if (back >= 0) { // back from the base
        ctx.beginPath(); ctx.arc(s[0], s[1], R * (3.6 - 2.4 * back), 0, 7);
        ctx.strokeStyle = c; ctx.lineWidth = 4 * back + 1; ctx.globalAlpha = 1 - back * .5; ctx.stroke(); ctx.globalAlpha = 1;
      }
      // the way the player goes
      a = Math.atan2(h[1], h[0]);
      ctx.save(); ctx.translate(s[0], s[1]); ctx.rotate(a);
      ctx.beginPath(); ctx.moveTo(R * 1.62, 0); ctx.lineTo(R * .86, -R * .62); ctx.lineTo(R * .86, R * .62); ctx.closePath();
      ctx.fillStyle = c; ctx.lineJoin = "round"; ctx.lineWidth = 3; ctx.strokeStyle = "rgba(16,12,22,.8)"; ctx.stroke(); ctx.fill();
      ctx.restore();
      ctx.beginPath(); ctx.arc(s[0], s[1], R, 0, 7);
      ctx.fillStyle = "#1d1729"; ctx.fill();
      if (p.img && p.img.complete && p.img.naturalWidth) ctx.drawImage(p.img, s[0] - R * .82, s[1] - R * .82, R * 1.64, R * 1.64);
      ctx.lineWidth = 3; ctx.strokeStyle = c; ctx.stroke();
      if (g > .02 && !up) { // the special gauge around it
        ctx.beginPath(); ctx.arc(s[0], s[1], R + 3.5, -Math.PI / 2, -Math.PI / 2 + Math.PI * 2 * Math.min(1, g));
        ctx.lineWidth = g >= 1 ? 3.5 + Math.sin(frame / 6) : 2.5; ctx.strokeStyle = "#ffe14d"; ctx.stroke();
      }
      if (!small || players.length < 5) label(p.name, s[0], s[1] + R + 6, "#fff", 13, 1);
      if (up && frame - up[0] < 100) { a = Math.min(1, (frame - up[0]) / 10); label("✨ " + T.special, s[0], s[1] - R * 2 - 18 * a, "#ffe14d", 13 + 2 * a, Math.min(1, (100 - frame + up[0]) / 25)); }
    });
    feed(small);
    banner();
    cards();
  }

  // how much of the ground each team's ink covers
  function covered() { // of 100, team 0 and 1
    var more = inkAt(frame), a = data.ink_area, cell = (a[2] - a[0]) * (a[3] - a[1]) / (ink.side * ink.side);
    return [1, 2].map(function (t) {
      var n = (ink.now.inked || [0, 0, 0])[t];
      if (more > 0) n += (ink.next.inked[t] - n) * more;
      return n * cell / data.map.ground * 100;
    });
  }
  function shares() {
    if (!ink || !data.map.ground) return;
    share.hidden = false;
    covered().forEach(function (p, t) {
      share.querySelector(".t" + t + " b").textContent = "≈ " + Math.round(p) + " %"; // (a last picture against the game's own score, 2026-12-24: 20.7 and 10.1 for 21.2 and 10.5)
      share.querySelector(".t" + t + " i").style.width = Math.min(100, p) + "%";
    });
  }
  // the whole match under its line: the ground of team 0 from below, of team 1 from above
  function graph() {
    if (!ink || !data.map.ground) return;
    var box = root.querySelector(".rp-graph"), g = box.getContext("2d"), n = ink.pics.length, cells = new Uint8Array(ink.side * ink.side), b = ink.bytes, num = [0, 0, 0], line = [], i = 0;
    var a = data.ink_area, k = (a[2] - a[0]) * (a[3] - a[1]) / (ink.side * ink.side) / data.map.ground;
    box.width = 900; box.height = 72; box.hidden = false;
    (function some() { // (a few pictures at a time: the page stays quick)
      for (var stop = performance.now() + 8; i < n && performance.now() < stop; i++) {
        for (var o = ink.pics[i][1], end = ink.pics[i][2], c = 0; o < end;) {
          var v = 0, s = 0, what, e;
          for (; b[o] > 127; s += 7) v |= (b[o++] & 127) << s;
          v |= b[o++] << s; what = v & 3; e = c + (v >>> 2);
          if (what < 3) { for (; c < e; c++) { num[cells[c]]--; cells[c] = what; } num[what] += v >>> 2; }
          c = e;
        }
        line.push([ink.pics[i][0], num[1] * k, num[2] * k]);
      }
      g.clearRect(0, 0, 900, 72);
      [1, 2].forEach(function (t) {
        var y0 = t === 1 ? 72 : 0, d = t === 1 ? -1 : 1;
        g.beginPath(); g.moveTo(0, y0);
        line.forEach(function (l) { g.lineTo(l[0] / data.frames * 900, y0 + d * Math.min(1, l[t]) * 72); });
        g.lineTo((line.length ? line[line.length - 1][0] : 0) / data.frames * 900, y0); g.closePath();
        g.fillStyle = COLOR[t - 1]; g.fill();
      });
      if (i < n) setTimeout(some, 0);
    })();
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
    if (frame >= data.frames) { ended = performance.now(); set(false); }
    draw();
    if (playing) requestAnimationFrame(tick);
  }
  function seek(f) { if (f >= data.frames && frame < data.frames) ended = performance.now(); frame = Math.max(0, Math.min(data.frames, f)); big.hidden = playing || frame > 0; draw(); }

  function start(d) {
    data = d;
    colours(d.colours);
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
        .then(function (b) { readInk(b); inkBox.parentNode.hidden = false; draw(); graph(); }).catch(function () { ink = null; });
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
