#!/usr/bin/env python3
"""strings.py RES NAME CLEAR: the app's texts in every language (RES/values*/strings.xml), from strings.txt, the launcher's and the
site's own; the network rules (CLEAR: http to this very phone, for the debug app)."""
import os
import sys
from xml.sax.saxutils import escape

HERE = os.path.dirname(os.path.abspath(__file__))
COLS = ["fr", "en", "de", "it", "es", "nl", "ru", "ja"]


def read(path):
    out = {}
    for line in open(os.path.join(HERE, path), encoding="utf-8"):
        f = [x.strip() for x in line.rstrip("\n").split(" | ")]
        if not line.startswith("#") and len(f) == 9:
            out[f[0]] = f[1:]
    return out


launcher, site, own = read("../baseline/inksplash2-runtime/launcher/i18n.txt"), read("../server/cmd/inksplash2-server/site/i18n.txt"), read("strings.txt")
want = {k.replace(".", "_"): launcher[k] for k in
        ["note.request", "note.request_h", "note.accepted", "note.accepted_h", "note.online", "note.order_h", "note.fest_soon", "note.fest_on", "note.fest_over",
         "ntype.request", "ntype.accepted", "ntype.online", "ntype.order", "ntype.order_h", "ntype.fest", "ntype.news", "ntype.update"]}
want.update({k.replace(".", "_"): launcher[k] for k in
             ["game.preparing", "game.connecting", "game.cloud", "game.offline", "game.report_ok", "game.report_fail", "cloud.two", "cloud.newest", "cloud.other",
              "crash.head", "crash.no", "crash.always"]})
want.update({k: own[k] for k in ("game_go_on", "game_settings", "game_quit", "play_who", "play_alone", "save_here", "save_two", "sign_in_go", "save_later", "crash_send", "crash_text")})
want.update({k: v for k, v in own.items() if k.startswith(("get_", "up_"))})
want.update(get_play=site["app.play"], get_where=[" › ".join(x) for x in zip(launcher["tab.settings"], launcher["sec.install"], launcher["phone.title"])])
want.update(offline=own["offline"], offline_text=own["offline_text"], retry=launcher["c.retry"], sign_in=site["nav.login"], waiting=site["app.waiting"])

res, name, clear = sys.argv[1:4]


def text(s):  # (Android's own escapes)
    return '"' + escape(s.replace("\\", "\\\\").replace('"', '\\"').replace("'", "\\'")) + '"'


for i, c in enumerate(COLS):
    d = os.path.join(res, "values" if c == "en" else "values-" + c)
    os.makedirs(d, exist_ok=True)
    with open(os.path.join(d, "strings.xml"), "w", encoding="utf-8") as f:
        f.write('<?xml version="1.0" encoding="utf-8"?>\n<resources>\n')
        if c == "en":
            f.write('    <string name="app_name" translatable="false">%s</string>\n' % escape(name))
        for k, v in want.items():
            f.write('    <string name="%s" formatted="false">%s</string>\n' % (k, text(v[i])))
        f.write("</resources>\n")
os.makedirs(os.path.join(res, "xml"), exist_ok=True)
with open(os.path.join(res, "xml", "network.xml"), "w", encoding="utf-8") as f:
    f.write('<?xml version="1.0" encoding="utf-8"?>\n<network-security-config>\n    <base-config cleartextTrafficPermitted="false" />\n')
    if clear == "true":
        f.write('    <domain-config cleartextTrafficPermitted="true"><domain>127.0.0.1</domain></domain-config>\n')
    f.write("</network-security-config>\n")
