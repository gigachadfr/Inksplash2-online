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
  // the page's icons (icons.go): in the page, and drawn on the map at the height of 15 px text
  function ico(name) {
    var s = document.createElementNS("http://www.w3.org/2000/svg", "svg"), u = document.createElementNS("http://www.w3.org/2000/svg", "use");
    s.setAttribute("class", "i i-" + name); s.setAttribute("aria-hidden", "true"); u.setAttribute("href", "#i-" + name); s.appendChild(u);
    return s;
  }
  var shapes = {};
  function drawIco(name, x, y, size, c) {
    var p = document.querySelector("#i-" + name + " path");
    if (!shapes[name] && p) shapes[name] = new Path2D(p.getAttribute("d"));
    if (!shapes[name]) return;
    ctx.save(); ctx.translate(x, y); ctx.scale(size / 256, size / 256); ctx.fillStyle = c; ctx.fill(shapes[name]); ctx.restore();
  }
  function num(parent, cls, icon, title) { // an icon and its number; returns the number's element
    var s = el("span", cls), n = document.createTextNode("0");
    s.title = title; s.appendChild(ico(icon)); s.appendChild(n); parent.appendChild(s);
    return n;
  }
  function time(f) { var s = Math.floor(f / 60); return Math.floor(s / 60) + ":" + ("0" + s % 60).slice(-2); }

  // the teams' colours: this battle's own, as the game showed them; lighter where a dark one could not be read
  var coop = null; // a Salmon Run shift (coopreplay.go): its waves and its actors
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
    if (coop) return layoutCoop();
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
    box = { w: w, h: Math.max(h, w * .42), x: 0, z: 0 };
  }
  // (a shift: no bases that face each other. All that was walked, the longer side across)
  function layoutCoop() {
    var x0 = 1e9, z0 = 1e9, x1 = -1e9, z1 = -1e9, a = data.map ? data.map.area : [-1000, -1000, 1000, 1000], first = coop.waves[0].start;
    function see(x, z) { x0 = Math.min(x0, x); x1 = Math.max(x1, x); z0 = Math.min(z0, z); z1 = Math.max(z1, z); }
    players.forEach(function (p) { p.pos.forEach(function (k) { if (k[0] >= first) see(k[1], k[3]); }); });
    coop.actors.forEach(function (o) { for (var i = 0; i < o.pos.length; i += 3) see(o.pos[i + 1], o.pos[i + 2]); });
    x0 = Math.max(a[0], x0 - 90); z0 = Math.max(a[1], z0 - 90); x1 = Math.min(a[2], x1 + 90); z1 = Math.min(a[3], z1 + 90);
    var w = Math.max(150, x1 - x0) / 2, h = Math.max(150, z1 - z0) / 2;
    turn = h > w * 1.1 ? TURNS[1] : TURNS[0];
    if (h > w * 1.1) { var s = w; w = h; h = s; }
    box = { w: w, h: Math.max(h, w * .42), x: (x0 + x1) / 2, z: (z0 + z1) / 2 };
  }
  function screen(p) {
    var k = Math.min(W / (2 * box.w), H / (2 * box.h)), x = p[0] - box.x, z = p[1] - box.z;
    return [W / 2 + (turn[0] * x + turn[1] * z) * k, H / 2 + (turn[2] * x + turn[3] * z) * k, k];
  }
  function resize() {
    if (!data) return;
    var r = window.devicePixelRatio || 1;
    W = canvas.parentNode.clientWidth;
    var room = getComputedStyle(canvas.parentNode);
    H = Math.max(parseFloat(room.minHeight) || 0, Math.min(parseFloat(room.maxHeight) || 1e9, W * box.h / box.w, Math.max(320, window.innerHeight * .72)));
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
  function pale(hex, k) { return "#" + [1, 3, 5].map(function (o) { var v = parseInt(hex.substr(o, 2), 16); return ("0" + Math.round(v + (255 - v) * k).toString(16)).slice(-2); }).join(""); }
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
    g.setTransform(turn[0], turn[2], turn[1], turn[3], o[0] * r, o[1] * r); // (o: where the stage's middle is on the screen)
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
  function inside(text, x) { // the middle of a name that would be cut by the side of the picture
    ctx.font = "700 13px Rubik, system-ui, sans-serif";
    var w = ctx.measureText(text).width / 2 + 5;
    return Math.max(w, Math.min(W - w, x));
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
  // ---- squids, super jumps, splats (replaymoves.go)
  // a squid seen from above: s where, a which way (radians), r its size, c its colour, wag how its arms wave (-1..1)
  function squid(s, a, r, c, wag, alpha, eyes) {
    ctx.save(); ctx.translate(s[0], s[1]); ctx.rotate(a); ctx.scale(r, r); ctx.globalAlpha = alpha;
    ctx.beginPath();
    ctx.moveTo(1.55, 0);                                                    // the tip of its head
    ctx.quadraticCurveTo(1.05, -.5, .52, -1.02); ctx.quadraticCurveTo(.3, -.98, .3, -.56);   // a fin, the neck
    ctx.quadraticCurveTo(-.1, -.72, -.5, -.56);
    ctx.quadraticCurveTo(-1, -.62 + wag * .2, -1.5, -.66 + wag * .34); ctx.quadraticCurveTo(-1.25, -.3 + wag * .2, -.86, -.26 + wag * .1);   // the long arm, back to the body
    ctx.quadraticCurveTo(-1.1, wag * .2, -1.22, wag * .3); ctx.quadraticCurveTo(-1.02, .14 + wag * .15, -.86, .26 + wag * .1);               // the short ones
    ctx.quadraticCurveTo(-1.25, .3 + wag * .2, -1.5, .66 + wag * .34); ctx.quadraticCurveTo(-1, .62 + wag * .2, -.5, .56);
    ctx.quadraticCurveTo(-.1, .72, .3, .56);
    ctx.quadraticCurveTo(.3, .98, .52, 1.02); ctx.quadraticCurveTo(1.05, .5, 1.55, 0);
    ctx.closePath();
    ctx.lineJoin = "round"; ctx.lineWidth = .3; ctx.strokeStyle = "rgba(16,12,22,.85)"; ctx.stroke();
    ctx.fillStyle = c; ctx.fill();
    if (eyes) [-1, 1].forEach(function (k) {
      ctx.beginPath(); ctx.ellipse(-.06, k * .27, .25, .21, 0, 0, 7); ctx.fillStyle = "#fff"; ctx.fill();
      ctx.beginPath(); ctx.arc(.02, k * .25, .11, 0, 7); ctx.fillStyle = "#17101f"; ctx.fill();
    });
    ctx.restore(); ctx.globalAlpha = 1;
  }
  // how much of a squid player p is at frame f, 0..1: the change takes 8 frames
  function form(p, f) {
    for (var l = p.squid || [], a = 0, b = l.length, m; a < b;) { m = (a + b) >> 1; if (l[m][0] <= f) a = m + 1; else b = m; }
    var k = 0;
    if (a) k = Math.min(1, (f - l[a - 1][0]) / 8, 1 - (f - l[a - 1][1]) / 8);
    return Math.max(0, k);
  }
  // the super jump player p is in at frame f: [asked for, in the air, landed]; until after it, too. null: none
  function jump(p, f, after) {
    for (var l = p.jumps || [], i = l.length - 1; i >= 0; i--) if (f >= l[i][0]) return f < l[i][2] + (after || 0) ? l[i] : null;
    return null;
  }
  function aloft(j, f) { var k = (f - j[1]) / Math.max(1, j[2] - j[1]); return k <= 0 || k >= 1 ? 0 : 4 * k * (1 - k); } // its height, 0..1
  // a squid that swims: its wake, waves that widen behind it
  function wake(p, R, k) {
    var b = Math.floor(frame / 7) * 7, i, f, age, s, h;
    for (i = 0; i < 5; i++) {
      f = b - i * 7; age = (frame - f) / 35;
      if (f < 0 || age >= 1 || form(p, f) < .5 || down(p, f) || jump(p, f)) continue;
      s = position(p, f); h = position(p, f - 6);
      if (Math.hypot(s[0] - h[0], s[1] - h[1]) < 4) continue; // (it does not move)
      s = screen(s); h = heading(p, f); h = Math.atan2(h[1], h[0]);
      ctx.strokeStyle = pale(color(p), .6); ctx.lineCap = "round"; ctx.lineWidth = 2.6 * (1 - age) + .6; ctx.globalAlpha = (1 - age) * .85 * k;
      [-1, 1].forEach(function (q) { ctx.beginPath(); ctx.arc(s[0], s[1], R * (.7 + age * 1.15), h + q * 1.15, h + q * 2.5, q < 0); ctx.stroke(); });
      drop(s[0] + (rnd(f) - .5) * R * 1.9, s[1] + (rnd(f + 3) - .5) * R * 1.9, R * .2 * (1 - age), color(p));
    }
    ctx.globalAlpha = 1;
  }
  // a super jump on the ground: the place it lands at, its way, the landing
  function leap(p, j, R) {
    var c = color(p), a = screen(position(p, j[1])), b = screen(position(p, j[2])), d = frame - j[2], i, k, x, y, h, up = Math.hypot(b[0] - a[0], b[1] - a[1]) * .18 + R * 2.2, n = 26;
    if (d < 0) {
      // (the game's own sign: a ring that turns, arrows that close in)
      ctx.globalAlpha = Math.min(1, (frame - j[0]) / 12); ctx.strokeStyle = "rgba(16,12,22,.7)"; ctx.lineWidth = 6; ctx.beginPath(); ctx.arc(b[0], b[1], R * 1.55, 0, 7); ctx.stroke();
      ctx.strokeStyle = pale(c, .6); ctx.lineWidth = 3; ctx.setLineDash([R * .7, R * .38]); ctx.lineDashOffset = -frame / 2.5; ctx.beginPath(); ctx.arc(b[0], b[1], R * 1.55, 0, 7); ctx.stroke(); ctx.setLineDash([]); ctx.lineDashOffset = 0;
      k = (frame % 30) / 30; ctx.fillStyle = pale(c, .6);
      for (i = 0; i < 4; i++) { ctx.save(); ctx.translate(b[0], b[1]); ctx.rotate(Math.PI / 4 + i * Math.PI / 2); x = R * (1.25 - .6 * k); ctx.globalAlpha = Math.min(1, (frame - j[0]) / 12) * (1 - k * .6); ctx.beginPath(); ctx.moveTo(x - R * .42, 0); ctx.lineTo(x, -R * .3); ctx.lineTo(x, R * .3); ctx.fill(); ctx.restore(); }
      ctx.globalAlpha = 1;
      if (frame < j[1]) { // it gathers its strength: rings that close on it
        k = (frame - j[0]) / Math.max(1, j[1] - j[0]);
        for (i = 0; i < 3; i++) { x = (k * 2.4 + i / 3) % 1; ctx.beginPath(); ctx.arc(a[0], a[1], R * (3.1 - 2.2 * x), 0, 7); ctx.strokeStyle = pale(c, .6); ctx.lineWidth = 1 + 2.5 * x; ctx.globalAlpha = x * .9; ctx.stroke(); }
        ctx.globalAlpha = 1;
      } else { // its way through the air, behind it
        h = (frame - j[1]) / Math.max(1, j[2] - j[1]); ctx.lineCap = "round";
        for (i = 0; i < n; i++) {
          k = h - i * .016; if (k <= 0) break;
          x = screen(position(p, j[1] + k * (j[2] - j[1]))); y = x[1] - up * 4 * k * (1 - k);
          drop(x[0], y, R * .62 * (1 - i / n) + 1, c);
        }
        d = frame - j[1];
        if (d < 24) { k = d / 24; ctx.globalAlpha = 1 - k; ctx.beginPath(); ctx.arc(a[0], a[1], R * (1 + 2.2 * k), 0, 7); ctx.strokeStyle = c; ctx.lineWidth = 5 * (1 - k) + 1; ctx.stroke(); ctx.globalAlpha = 1; }
      }
      return;
    }
    if (d < 32) { // the landing: a wave, drops all around
      k = d / 32; h = 1 - (1 - k) * (1 - k);
      ctx.globalAlpha = 1 - k; ctx.strokeStyle = pale(c, .6); ctx.lineWidth = 7 * (1 - k) + 1; ctx.beginPath(); ctx.arc(b[0], b[1], R * (1 + 2.9 * h), 0, 7); ctx.stroke();
      for (i = 0; i < 14; i++) { x = i / 14 * 6.283 + rnd(j[2] + i) * .4; y = R * (1.1 + (1.6 + 1.5 * rnd(j[2] + i * 3)) * h); drop(b[0] + Math.cos(x) * y, b[1] + Math.sin(x) * y, R * (.16 + .2 * rnd(j[2] + i * 7)) * (1 - k * .6), c); }
      ctx.globalAlpha = 1;
    }
  }
  // how high above its place a player is drawn in a jump (pixels)
  function lift(p, j, f, R) {
    var a = screen(position(p, j[1])), b = screen(position(p, j[2]));
    return aloft(j, f) * (Math.hypot(b[0] - a[0], b[1] - a[1]) * .18 + R * 2.2);
  }
  // a splat: a flash, a splash of the other team's ink with drops around it; the cross stays. d: frames since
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
    if (!coop) [["rgba(16,12,22,.85)", 7], ["#fff", 3.5]].forEach(function (l) { // (a cross; a shift: the lifebuoy is there)
      ctx.strokeStyle = l[0]; ctx.lineWidth = l[1]; ctx.beginPath();
      ctx.moveTo(s[0] - 6, s[1] - 6); ctx.lineTo(s[0] + 6, s[1] + 6); ctx.moveTo(s[0] + 6, s[1] - 6); ctx.lineTo(s[0] - 6, s[1] + 6); ctx.stroke();
    });
    ctx.globalAlpha = 1;
  }
  // ... over everybody: the flash, the pieces of the one who was splatted, then the soul that leaves, as in the game
  function soul(s, c, own, d, seed, R) {
    var i, k, a, r;
    if (d < 26) {
      k = d / 26; r = 1 - (1 - k) * (1 - k);
      ctx.globalAlpha = (1 - k) * .9; ctx.lineWidth = 8 * (1 - k) + 1; ctx.strokeStyle = "#fff"; ctx.beginPath(); ctx.arc(s[0], s[1], R * (.8 + 3.6 * r), 0, 7); ctx.stroke();
      if (d < 7) { ctx.globalAlpha = 1 - d / 7; drop(s[0], s[1], R * (1.3 + d * .16), "#fff"); }
      ctx.globalAlpha = 1 - k * k;
      for (i = 0; i < 12; i++) { a = i / 12 * 6.283 + rnd(seed + i) * .5; k = R * (.6 + (2 + 2.4 * rnd(seed + i * 5)) * r); drop(s[0] + Math.cos(a) * k, s[1] + Math.sin(a) * k, R * (.16 + .2 * rnd(seed + i * 9)) * (1.1 - d / 26), i % 3 ? c : own); }
      ctx.globalAlpha = 1;
    }
    if (d >= 12 && d < 100) {
      k = (d - 12) / 88; a = Math.min(1, k * 6, (1 - k) * 2.2);
      squid([s[0] + Math.sin(d / 9) * R * .35, s[1] - R * (.6 + 3.4 * k)], -Math.PI / 2 + Math.sin(d / 9) * .16, R * (.62 + .2 * Math.min(1, k * 5)), pale(own, .35), Math.sin(d / 5), a * .92, true);
    }
  }
  // ---- Salmon Run: the Salmonids, the eggs, the waves
  function wave(f) { for (var i = coop.waves.length - 1; i > 0; i--) if (f >= coop.waves[i].start - 900) break; return Math.max(0, i); }
  function step(l, f) { var i = at(l || [], f); return i < 0 ? 0 : l[i][1]; } // (a number that jumps)
  // where the actor o is at frame f: straight lines between the moments it moved
  function spot(o, f) {
    var p = o.pos, a = 0, b = p.length / 3, m, i, k;
    while (a < b) { m = (a + b) >> 1; if (p[m * 3] <= f) a = m + 1; else b = m; }
    i = Math.max(0, a - 1) * 3;
    if (i + 3 >= p.length || p[i + 3] <= p[i]) return [p[i + 1], p[i + 2]];
    k = Math.max(0, Math.min(1, (f - p[i]) / (p[i + 3] - p[i])));
    return [p[i + 1] + (p[i + 4] - p[i + 1]) * k, p[i + 2] + (p[i + 5] - p[i + 2]) * k];
  }
  var EGG = "#ffc83d", SIZE = { SakelienSmall: .42, SakelienStandard: .62, SakelienLarge: .95 };
  function boss(o) { return /^Sake/.test(o.k) && !(o.k in SIZE); }
  function egg(x, y, r) {
    ctx.beginPath(); ctx.ellipse(x, y, r * .8, r, 0, 0, 7);
    ctx.fillStyle = EGG; ctx.fill(); ctx.lineWidth = Math.max(1, r * .22); ctx.strokeStyle = "rgba(70,38,0,.9)"; ctx.stroke();
    ctx.beginPath(); ctx.ellipse(x - r * .25, y - r * .35, r * .18, r * .28, .5, 0, 7); ctx.fillStyle = "rgba(255,255,255,.85)"; ctx.fill();
  }
  // a fish that swims: s where, h which way, r its size
  function fish(s, h, r, c, seed) {
    var wag = Math.sin(frame / 5 + seed) * .35;
    ctx.save(); ctx.translate(s[0], s[1]); ctx.rotate(Math.atan2(h[1], h[0]));
    ctx.fillStyle = c; ctx.strokeStyle = "rgba(16,12,22,.85)"; ctx.lineWidth = Math.max(1.2, r * .16); ctx.lineJoin = "round";
    ctx.beginPath(); ctx.moveTo(-r * .7, 0); ctx.lineTo(-r * 1.65, -r * .62 + wag * r); ctx.lineTo(-r * 1.35, wag * r * .6); ctx.lineTo(-r * 1.65, r * .62 + wag * r); ctx.closePath(); ctx.fill(); ctx.stroke();
    ctx.beginPath(); ctx.ellipse(0, 0, r * 1.15, r * .68, 0, 0, 7); ctx.fill(); ctx.stroke();
    ctx.fillStyle = "#fff"; ctx.beginPath(); ctx.arc(r * .55, -r * .27, r * .19, 0, 7); ctx.arc(r * .55, r * .27, r * .19, 0, 7); ctx.fill();
    ctx.fillStyle = "#1a1220"; ctx.beginPath(); ctx.arc(r * .61, -r * .27, r * .09, 0, 7); ctx.arc(r * .61, r * .27, r * .09, 0, 7); ctx.fill();
    ctx.restore();
  }
  // what makes each boss known from above. b: its number in the results, h the way it goes
  function shape(o, s, h, r, n) {
    var a = Math.atan2(h[1], h[0]), i, p, c = lighter(COLOR[1], .3), dark = "rgba(16,12,22,.85)", metal = "#9aa3b5";
    function ring(x, y, q, f, w) { ctx.beginPath(); ctx.arc(x, y, q, 0, 7); ctx.fillStyle = f; ctx.fill(); ctx.lineWidth = w || 2; ctx.strokeStyle = dark; ctx.stroke(); }
    if (o.b === 13) { // Steel Eel: a long metal body along its way
      ctx.lineCap = ctx.lineJoin = "round";
      [[dark, r * 1.15], [metal, r * .85]].forEach(function (l) {
        ctx.beginPath(); ctx.moveTo(s[0], s[1]);
        for (i = 12; i <= 264; i += 12) { p = screen(spot(o, Math.max(o.from, frame - i))); ctx.lineTo(p[0], p[1]); }
        ctx.strokeStyle = l[0]; ctx.lineWidth = l[1]; ctx.stroke();
      });
      fish(s, h, r * .85, c, n);
      return;
    }
    if (o.b === 14) { [1.15, .9, .66, .42].forEach(function (q, k) { ring(s[0] + Math.sin(frame / 14 + k) * k * .6, s[1], r * q, k & 1 ? "#6d7689" : metal); }); ring(s[0], s[1], r * .22, c, 1.5); return; } // Stinger: its pots
    if (o.b === 15) { // Maws: a mouth
      ring(s[0], s[1], r * 1.1, c); ring(s[0], s[1], r * .72, "#3a0f1a", 1);
      for (i = 0; i < 10; i++) { p = i * .628; ctx.beginPath(); ctx.moveTo(s[0] + Math.cos(p - .2) * r * .74, s[1] + Math.sin(p - .2) * r * .74); ctx.lineTo(s[0] + Math.cos(p) * r * .4, s[1] + Math.sin(p) * r * .4); ctx.lineTo(s[0] + Math.cos(p + .2) * r * .74, s[1] + Math.sin(p + .2) * r * .74); ctx.fillStyle = "#fff"; ctx.fill(); }
      return;
    }
    if (o.b === 21) { // Drizzler: its umbrella
      ctx.save(); ctx.translate(s[0], s[1]); ctx.rotate(frame / 40); ctx.beginPath();
      for (i = 0; i <= 8; i++) { p = i * Math.PI / 4; if (i) ctx.quadraticCurveTo(Math.cos(p - .39) * r * .95, Math.sin(p - .39) * r * .95, Math.cos(p) * r * 1.3, Math.sin(p) * r * 1.3); else ctx.moveTo(r * 1.3, 0); }
      ctx.fillStyle = metal; ctx.fill(); ctx.lineWidth = 2; ctx.strokeStyle = dark; ctx.stroke();
      for (i = 0; i < 4; i++) { ctx.rotate(Math.PI / 4); ctx.beginPath(); ctx.moveTo(-r * 1.25, 0); ctx.lineTo(r * 1.25, 0); ctx.lineWidth = 1.2; ctx.stroke(); }
      ctx.restore(); ring(s[0], s[1], r * .3, c, 1.5);
      return;
    }
    if (o.b === 16) { // Griller: a wheel of steel, its beam in front
      ctx.beginPath(); ctx.moveTo(s[0], s[1]); ctx.lineTo(s[0] + Math.cos(a) * r * 5, s[1] + Math.sin(a) * r * 5); ctx.lineWidth = 2; ctx.strokeStyle = "rgba(255,60,60,.6)"; ctx.stroke();
      ring(s[0], s[1], r * 1.25, metal); ctx.save(); ctx.translate(s[0], s[1]); ctx.rotate(frame / 9);
      for (i = 0; i < 6; i++) { ctx.rotate(Math.PI / 3); ctx.beginPath(); ctx.moveTo(r * .55, 0); ctx.lineTo(r * 1.15, 0); ctx.lineWidth = r * .22; ctx.strokeStyle = "#4b5263"; ctx.stroke(); }
      ctx.restore(); ring(s[0], s[1], r * .42, c, 1.5);
      return;
    }
    if (o.b === 9) { // Flyfish: a launcher on each side
      ctx.save(); ctx.translate(s[0], s[1]); ctx.rotate(a);
      [-1, 1].forEach(function (k) { ctx.beginPath(); ctx.rect(-r * .55, k * r * .98 - r * .36, r * 1.1, r * .72); ctx.fillStyle = metal; ctx.fill(); ctx.lineWidth = 2; ctx.strokeStyle = dark; ctx.stroke(); });
      ctx.restore();
    }
    fish(s, h, r, o.b === 3 ? EGG : c, n);
    if (o.b === 12) { ctx.beginPath(); ctx.arc(s[0], s[1], r * 1.3, a - .85, a + .85); ctx.lineCap = "round"; ctx.lineWidth = r * .42; ctx.strokeStyle = dark; ctx.stroke(); ctx.lineWidth = r * .26; ctx.strokeStyle = metal; ctx.stroke(); } // Scrapper: its plate
    if (o.b === 6) { i = r * (.52 + .12 * Math.sin(frame / 10)); ring(s[0] - Math.cos(a) * r * .1, s[1] - Math.sin(a) * r * .1, i, "#b8f04a"); } // Steelhead: its bomb
    if (o.b === 3) for (i = 0; i < 4; i++) { p = frame / 25 + i * 1.57; drop(s[0] + Math.cos(p) * r * 1.6, s[1] + Math.sin(p) * r * 1.6, r * .12, "#fff3c4"); }
  }
  function actors(R, small) {
    var late = [], w = coop.waves;
    coop.actors.forEach(function (o, n) {
      var d = frame - o.to, s, r, a, b, h, dx, dz;
      if (frame < o.from || d > 40) return;
      if (o.k === "CoopIkuraBank") {
        if (d >= 0) return;
        s = screen(spot(o, frame)); r = R * 1.25; // the basket
        ctx.beginPath(); ctx.arc(s[0], s[1], r * 1.5 + Math.sin(frame / 20) * 1.5, 0, 7); ctx.fillStyle = "rgba(255,200,61,.16)"; ctx.fill();
        ctx.beginPath(); ctx.arc(s[0], s[1], r, 0, 7); ctx.fillStyle = "#3a2b16"; ctx.fill(); ctx.lineWidth = 3; ctx.strokeStyle = EGG; ctx.setLineDash([5, 3]); ctx.stroke(); ctx.setLineDash([]);
        egg(s[0] - r * .3, s[1] + r * .12, r * .34); egg(s[0] + r * .3, s[1] + r * .12, r * .34); egg(s[0], s[1] - r * .25, r * .34);
        return;
      }
      if (o.k === "CoopGoldenIkura") {
        if (d >= 0) return;
        s = screen(spot(o, frame)); a = Math.max(0, 1 - (frame - o.from) / 14);
        ctx.beginPath(); ctx.arc(s[0], s[1], R * 1.1, 0, 7); ctx.fillStyle = "rgba(255,200,61,.22)"; ctx.fill();
        egg(s[0], s[1] - Math.sin(a * Math.PI) * R - a * R * .4, R * .52);
        return;
      }
      r = R * (SIZE[o.k] || 1.3); s = screen(spot(o, Math.min(frame, o.to)));
      if (d >= 0) { // splatted (or gone with the wave)
        if (w.some(function (v) { return Math.abs(o.to - v.end) < 240; })) return;
        a = 1 - d / 40; ctx.globalAlpha = a; ctx.fillStyle = COLOR[0];
        for (b = 0; b < 9; b++) { h = rnd(n + b * 3) * 6.28; dx = r * (.5 + 2.2 * rnd(n + b * 5)) * (1 - a * a); drop(s[0] + Math.cos(h) * dx, s[1] + Math.sin(h) * dx, r * (.2 + .3 * rnd(n + b * 7)) * a + 1, COLOR[0]); }
        ctx.globalAlpha = 1;
        return;
      }
      a = [turn[0], turn[2]];
      for (b = 0; b < 240; b += 20) {
        h = spot(o, Math.max(o.from, frame - b - 20)); dx = spot(o, Math.max(o.from, frame - b)); dz = dx[1] - h[1]; dx = dx[0] - h[0];
        if (Math.hypot(dx, dz) > 2) { a = [turn[0] * dx + turn[1] * dz, turn[2] * dx + turn[3] * dz]; break; }
      }
      if (boss(o)) late.push([o, s, a, r, n]); else fish(s, a, r, lighter(COLOR[1], .3), n);
    });
    late.forEach(function (l) { // the bosses on top, with their names
      var o = l[0], s = l[1], r = l[3], gold = o.b === 3;
      ctx.beginPath(); ctx.arc(s[0], s[1], r * 1.9, 0, 7); ctx.fillStyle = gold ? "rgba(255,200,61,.25)" : "rgba(255,70,60,.2)"; ctx.fill();
      ctx.lineWidth = 2; ctx.strokeStyle = gold ? EGG : "rgba(255,110,90,.85)"; ctx.stroke();
      shape(o, s, l[2], r, l[4]);
      if (o.name && !small) label(o.name, s[0], s[1] + r * 1.9 + 3, gold ? EGG : "#ffb3a6", 12, 1);
    });
  }
  // a player who waits for help: a lifebuoy
  function buoy(s, p, R) {
    var y = s[1] + Math.sin(frame / 16 + p.slot) * 2, i;
    for (i = 0; i < 8; i++) { ctx.beginPath(); ctx.arc(s[0], y, R * .85, i * Math.PI / 4, (i + 1) * Math.PI / 4); ctx.lineWidth = R * .55; ctx.strokeStyle = i & 1 ? "#fff" : "#ff5b3d"; ctx.stroke(); }
    ctx.beginPath(); ctx.arc(s[0], y, R * 1.6 + (frame % 60) / 60 * R, 0, 7); ctx.lineWidth = 2; ctx.strokeStyle = "#ff5b3d"; ctx.globalAlpha = 1 - (frame % 60) / 60; ctx.stroke(); ctx.globalAlpha = 1;
    label(p.name, s[0], y + R + 8, "#ffb3a6", 13, 1);
  }
  // the wave, its time and its eggs, top left
  function hud(small) {
    var w = coop.waves[wave(frame)], left = Math.ceil((w.end - Math.max(w.start, Math.min(frame, w.end))) / 60), got = step(w.got, frame), z = small ? .78 : 1, x = 12, y = 12, more = [], k, f;
    if (w.tide === 0 || w.tide === 2) more.push(T["tide" + w.tide]);
    if (w.event) more.push("🌙 " + (T["event" + w.event] || ""));
    ctx.textBaseline = "alphabetic"; ctx.textAlign = "left";
    f = function (s, n) { ctx.font = "900 " + n * z + "px Rubik, system-ui, sans-serif"; return ctx.measureText(s).width; };
    var a = T.wave.replace("%d", w.n + 1), b = String(left), c = got + " / " + (w.quota || "–"), wa = f(a, 15), wb = Math.max(f("100", 26), f(b, 26)), wc = f(c, 22), all = wa + wb + wc + 74 * z;
    ctx.fillStyle = "rgba(20,16,29,.86)"; ctx.beginPath(); if (ctx.roundRect) ctx.roundRect(x, y, all, 42 * z, 14); else ctx.rect(x, y, all, 42 * z); ctx.fill();
    f(a, 15); ctx.fillStyle = "#ffb27a"; ctx.fillText(a, x + 13 * z, y + 27 * z);
    f(b, 26); ctx.fillStyle = left <= 10 && frame > w.start ? "#ff6a5a" : "#fff"; ctx.textAlign = "center"; ctx.fillText(b, x + 25 * z + wa + wb / 2, y + 30 * z); ctx.textAlign = "left";
    egg(x + 45 * z + wa + wb, y + 21 * z, 10 * z);
    f(c, 22); ctx.fillStyle = w.quota && got >= w.quota ? "#c6f432" : "#fff"; ctx.fillText(c, x + 60 * z + wa + wb, y + 29 * z);
    k = Math.max(0, Math.min(1, w.quota ? got / w.quota : 0));
    ctx.fillStyle = "rgba(255,255,255,.14)"; ctx.fillRect(x + 12, y + 38 * z, all - 24, 3); ctx.fillStyle = EGG; ctx.fillRect(x + 12, y + 38 * z, (all - 24) * k, 3);
    if (more.length) { ctx.font = "700 " + 13 * z + "px Rubik, system-ui, sans-serif"; label(more.join("  ·  "), x + 8 + ctx.measureText(more.join("  ·  ")).width / 2, y + 48 * z, "#9fd0ff", 13 * z, 1); }
  }
  // under the line: each wave, and how its eggs came in
  function waves() {
    var c = root.querySelector(".rp-graph"), g = c.getContext("2d"), k = 900 / data.frames;
    c.width = 900; c.height = 72; c.hidden = false;
    coop.waves.forEach(function (w) {
      var a = Math.max(0, w.start) * k, b = Math.min(data.frames, w.end) * k, y = 72;
      g.fillStyle = "rgba(255,178,122,.16)"; g.fillRect(a, 0, b - a, 72);
      g.beginPath(); g.moveTo(a, 72);
      w.got.forEach(function (n) { var x = Math.max(a, Math.min(b, n[0] * k)); g.lineTo(x, y); y = 72 - 66 * Math.min(1, w.quota ? n[1] / w.quota : 0); g.lineTo(x, y); });
      g.lineTo(b, y); g.lineTo(b, 72); g.closePath(); g.fillStyle = EGG; g.globalAlpha = .75; g.fill(); g.globalAlpha = 1;
    });
  }

  // the last splats and specials, top right
  function feed(small) {
    var life = 260 * Math.max(1, speed / 2), y = 12, rows = [];
    data.events.forEach(function (e) {
      var d = frame - e.f;
      if (d >= 0 && d < life && (e.t === "death" || e.t === "water" || e.t === "out" || e.t === "special" || e.t === "egg" || e.t === "boss")) rows.push([e, d]);
    });
    rows.reverse().slice(0, small ? 2 : 4).forEach(function (l) {
      var e = l[0], d = l[1] / Math.max(1, speed / 2), p = bySlot[e.s], q = bySlot[e.o], bits = [], w = 22, x, k = Math.min(1, d / 10), o = Math.min(1, (260 - d) / 40);
      if (e.t === "boss") bits.push(["", "#ff8f29", 0, "fish"], [e.w, "#ffb3a6"]);
      else if (!p) return;
      else if (e.t === "egg") bits.push(["", EGG, 0, "egg"], [p.name, name(p)], ["+" + e.v, EGG]);
      else if (e.t === "death" && q) bits.push([q.name, name(q)], ["", "#fff", 0, "target"], [p.name, name(p)]);
      else bits.push(["", e.t === "special" ? "#ffe14d" : e.t === "death" ? "#ff5e6b" : "#2edbfa", 0, e.t === "special" ? "sparkle" : e.t === "death" ? "skull" : "waves"], [p.name, name(p)]);
      ctx.font = "700 13px Rubik, system-ui, sans-serif"; ctx.textAlign = "left"; ctx.textBaseline = "middle";
      bits.forEach(function (b) { b[2] = b[3] ? 16 : ctx.measureText(b[0]).width; w += b[2] + 6; });
      x = W - 12 - w + (1 - k) * (1 - k) * 60;
      ctx.globalAlpha = o * k * .88; ctx.fillStyle = "#14101d";
      ctx.beginPath(); if (ctx.roundRect) ctx.roundRect(x, y, w - 4, 28, 14); else ctx.rect(x, y, w - 4, 28); ctx.fill();
      ctx.globalAlpha = o * k; x += 11;
      bits.forEach(function (b) { if (b[3]) drawIco(b[3], x, y + 6, 16, b[1]); else { ctx.fillStyle = b[1]; ctx.fillText(b[0], x, y + 15); } x += b[2] + 6; });
      ctx.globalAlpha = 1; y += 33 * k;
    });
  }
  function name(p) { return lighter(color(p), .42); }
  // the start, the last minute, and at the end how much each team covers
  function banner() {
    var left = data.frames - frame, y = H * .5, t, k, sum, big;
    if (coop) data.events.forEach(function (e) {
      var d = frame - e.f;
      if (d >= 0 && d < 110 && (e.t === "wave" || e.t === "clear")) big = [e.t === "wave" ? T.wave.replace("%d", e.v) : T.clear, d / 110];
    });
    else if (frame < 70 && (playing || frame > 0)) big = [T.go, frame / 70];
    else if (left < 3600 && left > 3480 && data.frames > 5400) big = [T.minute, (3600 - left) / 120];
    if (big) {
      k = big[1]; t = Math.min(1, k * 6);
      ctx.save(); ctx.translate(W / 2, y - 24); ctx.rotate(-.05); ctx.scale(1.8 - .8 * t, 1.8 - .8 * t);
      label(big[0], 0, -22, "#fff", Math.min(54, W / 11), Math.min(1, (1 - k) * 5) * t);
      ctx.restore();
    }
    if (coop || left > 0 || !ink || !data.map || !data.map.ground) return;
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
    if (coop) actors(R, small);
    players.forEach(function (p) {
      if (!p.pos.length || coop) return;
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
      if (!p.pos.length) return;
      var j = jump(p, frame, 32), k = form(p, frame);
      if (j && !down(p, Math.min(frame, j[2]))) leap(p, j, R);
      if (down(p, frame) || j && frame < j[2]) return;
      if (k) wake(p, R, k);
      if (k < .5 && firing(p, frame)) spray(p, R);
    });
    if (coop) players.forEach(function (p) { if (p.pos.length && down(p, frame) && frame < data.frames) buoy(screen(position(p, down(p, frame)[0] - 1)), p, R); });
    players.forEach(function (p) {
      if (!p.pos.length || down(p, frame)) return;
      if (coop) p.img = p.coop.img[at(p.coop.weapons, frame)] || p.img; // (another weapon each wave)
      var s = screen(position(p, frame)), j = jump(p, frame), k = form(p, frame), high = 0, r = R, c = color(p), h = heading(p, frame), g = value(p.special, frame), up = null, back = -1, i, a;
      if (j && frame > j[1]) { // in the air: larger, above its shadow
        high = aloft(j, frame);
        ctx.beginPath(); ctx.ellipse(s[0], s[1], R * (1 - .35 * high), R * (.62 - .2 * high), 0, 0, 7); ctx.fillStyle = "rgba(10,7,15,.45)"; ctx.fill();
        s[1] -= lift(p, j, frame, R); r = R * (1 + .55 * high);
        k = Math.max(k, Math.min(1, (frame - j[1]) / 6, (j[2] - frame) / 10));
      } else if (j) k = Math.max(k, Math.min(1, (frame - j[0]) / 8));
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
      if (j && frame > j[1]) a = Math.atan2(s[1] - screen(position(p, frame - 2))[1] + lift(p, j, frame - 2, R), s[0] - screen(position(p, frame - 2))[0]);
      if (k > 0) squid(s, a, r * (.55 + .45 * k), pale(c, .22), Math.sin(frame / 4 + p.slot), Math.min(1, k * 2), true);
      if (k < 1) { // (the weapon in its disc: a player on two legs)
      r = R * (1 - k);
      ctx.save(); ctx.translate(s[0], s[1]); ctx.rotate(a);
      ctx.beginPath(); ctx.moveTo(r * 1.62, 0); ctx.lineTo(r * .86, -r * .62); ctx.lineTo(r * .86, r * .62); ctx.closePath();
      ctx.fillStyle = c; ctx.lineJoin = "round"; ctx.lineWidth = 3; ctx.strokeStyle = "rgba(16,12,22,.8)"; ctx.stroke(); ctx.fill();
      ctx.restore();
      ctx.beginPath(); ctx.arc(s[0], s[1], r, 0, 7);
      ctx.fillStyle = "#1d1729"; ctx.fill();
      if (p.img && p.img.complete && p.img.naturalWidth) ctx.drawImage(p.img, s[0] - r * .82, s[1] - r * .82, r * 1.64, r * 1.64);
      ctx.lineWidth = 3; ctx.strokeStyle = c; ctx.stroke();
      }
      if (g > .02 && !up && k < .5) { // the special gauge around it
        ctx.beginPath(); ctx.arc(s[0], s[1], R + 3.5, -Math.PI / 2, -Math.PI / 2 + Math.PI * 2 * Math.min(1, g));
        ctx.lineWidth = g >= 1 ? 3.5 + Math.sin(frame / 6) : 2.5; ctx.strokeStyle = "#ffe14d"; ctx.stroke();
      }
      if (coop && step(p.coop.carry, frame)) egg(s[0] + R * .85, s[1] - R * .95 + Math.sin(frame / 9), R * .55);
      if (!small || players.length < 5) label(p.name, inside(p.name, s[0]), s[1] + (k > .5 ? R * (1 + .55 * high) * 1.35 : R) + 6, "#fff", 13, 1);
      if (up && frame - up[0] < 100) { a = Math.min(1, (frame - up[0]) / 10); label(T.special, s[0], s[1] - R * 2 - 18 * a, "#ffe14d", 13 + 2 * a, Math.min(1, (100 - frame + up[0]) / 25)); }
    });
    data.events.forEach(function (e) {
      var d = frame - e.f, p = bySlot[e.s], q = bySlot[e.o];
      if (d >= 0 && d < 100 && (e.t === "death" || e.t === "water" || e.t === "out") && p && p.pos.length) soul(screen(position(p, e.f - 1)), q ? color(q) : "#6fa8ff", color(p), d, e.f + e.s, R);
    });
    if (coop) hud(small);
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
    if (coop || !ink || !data.map.ground) return;
    share.hidden = false;
    covered().forEach(function (p, t) {
      share.querySelector(".t" + t + " b").textContent = "≈ " + Math.round(p) + " %"; // (a last picture against the game's own score, 2026-12-24: 20.7 and 10.1 for 21.2 and 10.5)
      share.querySelector(".t" + t + " i").style.width = Math.min(100, p) + "%";
    });
  }
  // the whole match under its line: the ground of team 0 from below, of team 1 from above
  function graph() {
    if (coop || !ink || !data.map.ground) return;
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
      if (coop) {
        p.points.data = step(p.coop.power, frame); p.score.data = step(p.coop.golden, frame); p.falls.data = n[1];
        i = Math.max(0, at(p.coop.weapons, frame));
        if (p.wpn && p.coop.images && p.shown !== i) { p.shown = i; p.wpn.src = p.coop.images[i]; }
        return;
      }
      p.points.data = i < 0 ? 0 : p.painted[i][1];
      p.score.data = n[0]; p.falls.data = n[1];
      p.inkBar.style.transform = "scaleX(" + (dead ? 0 : value(p.ink, frame)) + ")";
      p.gaugeBar.style.transform = "scaleX(" + value(p.special, frame) + ")";
    });
    clock.textContent = time(frame) + " / " + time(data.frames);
    range.value = Math.round(frame); range.style.setProperty("--p", frame / data.frames * 100 + "%");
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
    var c = el("div", "pcard"), w, info = el("span", "pinfo"), name, s = el("span", "pstats nums");
    if (p.image) { w = el("img", "wpn"); w.src = p.image; w.alt = ""; w.title = p.weapon; w.onerror = function () { w.style.visibility = "hidden"; }; }
    else w = el("span", "wpn");
    if (p.pid) { name = el("a", "pname", p.name); name.href = "/profil/" + p.pid; } else name = el("b", "pname", p.name);
    info.appendChild(name);
    p.wpn = p.image ? w : null;
    if (!coop) {
      var ink = bar("ink", T.ink), gauge = bar("sp", T.gauge);
      info.appendChild(ink[0]); info.appendChild(gauge[0]);
      p.inkBar = ink[1]; p.gaugeBar = gauge[1];
    }
    p.score = coop ? num(s, "g", "egg", T.golden) : num(s, "k", "target", T.kills);
    p.falls = num(s, "d", "skull", T.deaths);
    p.points = coop ? num(s, "e", "egg", T.power) : num(s, "p", "drop", T.inked);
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
      if (["death", "water", "out", "special", "egg", "boss", "wave", "clear"].indexOf(e.t) < 0) return;
      var li = el("li"), b = el("button"), m = el("span", "rp-mark " + (e.t === "special" || e.t === "egg" ? "sp" : "ko"));
      b.type = "button";
      b.appendChild(el("span", "rp-at", time(e.f)));
      if (e.t === "wave" || e.t === "clear") b.appendChild(el("b", "rp-wave", e.t === "wave" ? T.wave.replace("%d", e.v) : T.clear));
      else if (e.t === "boss") { b.appendChild(ico("fish")); b.appendChild(el("b", "", e.w)); b.appendChild(el("small", "muted", T.boss)); }
      else if (e.t === "egg") { b.appendChild(ico("egg")); b.appendChild(tagged(e.s)); b.appendChild(el("small", "muted", "+" + e.v)); }
      else if (e.t === "death" && e.o >= 0) {
        b.appendChild(tagged(e.o)); b.appendChild(ico("target")); b.appendChild(tagged(e.s));
        if (e.w) b.appendChild(el("small", "muted", e.w));
      } else {
        b.appendChild(ico(e.t === "special" ? "sparkle" : e.t === "death" ? "skull" : "waves")); b.appendChild(tagged(e.s));
        if (e.t !== "death") b.appendChild(el("small", "muted", T[e.t]));
      }
      b.onclick = function () { seek(e.f - 90); root.scrollIntoView({ block: "start" }); };
      li.appendChild(b); ol.appendChild(li); log.push({ f: e.f, li: li });
      var p = bySlot[e.s];
      m.style.left = e.f / data.frames * 100 + "%";
      m.style.background = e.t === "egg" ? EGG : p ? color(p) : GREY;
      if (e.t !== "clear") marks.appendChild(m);
    });
  }

  // ---- playing
  function set(on) {
    if (on && frame >= data.frames) frame = 0;
    playing = on; last = 0;
    play.classList.toggle("on", on); play.lastElementChild.textContent = on ? T.pause : T.play; play.setAttribute("aria-label", on ? T.pause : T.play);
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
    coop = d.coop || null;
    root.parentNode.classList.toggle("shift", !!coop);
    d.players.forEach(function (p) {
      if (p.coop) p.coop.img = (p.coop.images || []).map(function (u) { var im = new Image(); im.onload = function () { if (!playing) draw(); }; im.src = u; return im; });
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
    if (coop) waves();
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
