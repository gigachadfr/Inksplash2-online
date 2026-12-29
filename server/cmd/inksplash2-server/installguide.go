package main

// The install guide (/installer: PC and Android, for visitors without an account) and the links that give each device its own
// file (/telecharger). The game itself is never there: the installer works from the player's own copy.
// The pictures and the places of their numbers (site/static/guide, site/guide.txt) are made by server/tools/guide.py.

import (
	"fmt"
	"html/template"
	"net/http"
	"strconv"
	"strings"
)

// what each system downloads, in the release (tools/release/publish.sh, android/publish.sh)
var installFiles = map[string]string{"windows": "Inksplash2-Setup.exe", "linux": "Inksplash2-Setup-linux", "android": "Inksplash2.apk"}

var installNames = map[string]string{"windows": "Windows", "linux": "Linux", "android": "Android"}

const discordInvite = "https://discord.gg/nTvYYHFYGR"

// deviceOf: the system of the visitor's device when Inksplash2 runs there ("windows", "linux", "android"), else ""
func deviceOf(r *http.Request) string {
	ua := r.UserAgent()
	has := func(s ...string) bool {
		for _, x := range s {
			if strings.Contains(ua, x) {
				return true
			}
		}
		return false
	}
	switch {
	case has("Android"): // (it says Linux too)
		return "android"
	case has("Windows NT"):
		return "windows"
	case has("CrOS", "aarch64", "armv", "i686", "Tizen", "Web0S"): // (the Linux version is for 64-bit PCs)
		return ""
	case has("Linux"):
		return "linux"
	}
	return ""
}

type guideMark struct {
	N    int
	X, Y string
}
type guidePic struct {
	Src   string
	W, H  int
	Marks []guideMark
}

// guidePics[catalogue column + " " + picture]
var guidePics = func() map[string]guidePic {
	out := map[string]guidePic{}
	b, _ := siteFS.ReadFile("site/guide.txt")
	for _, l := range strings.Split(string(b), "\n") {
		f := strings.Fields(l)
		if len(f) < 4 || f[0] == "#" {
			continue
		}
		p := guidePic{Src: "guide/" + f[0] + "/" + f[1] + ".webp"}
		p.W, _ = strconv.Atoi(f[2])
		p.H, _ = strconv.Atoi(f[3])
		for i, m := range f[4:] {
			x, y, _ := strings.Cut(m, ",")
			p.Marks = append(p.Marks, guideMark{i + 1, x, y})
		}
		out[f[0]+" "+f[1]] = p
	}
	return out
}()

func guideFuncs(lang string) template.FuncMap {
	return template.FuncMap{
		"guidePic": func(name string) (guidePic, error) {
			p, ok := guidePics[langInfo(lang).base+" "+name]
			if !ok {
				return p, fmt.Errorf("no picture %q", name)
			}
			p.Src = assetURL(p.Src)
			return p, nil
		},
	}
}

type installData struct {
	Device, Name string // (deviceOf; "": Inksplash2 does not run on it)
	Tab          string // (the guide shown first)
	Site         string // (the address without https://)
	File         map[string]string
	Discord      string
}

func (w *Web) installRoutes(mux *http.ServeMux) {
	mux.HandleFunc("GET /installer", func(rw http.ResponseWriter, r *http.Request) {
		d := installData{Device: deviceOf(r), File: installFiles, Discord: discordInvite}
		d.Name, d.Tab = installNames[d.Device], d.Device
		if d.Tab == "" {
			d.Tab = "windows"
		}
		if _, d.Site, _ = strings.Cut(w.baseURL, "://"); d.Site == "" {
			d.Site = r.Host
		}
		w.render(rw, r, "installer", "nav.install", "installer", d)
	})
	file := func(rw http.ResponseWriter, r *http.Request, device string) {
		rw.Header().Set("Cache-Control", "no-store")
		rw.Header().Set("Vary", "User-Agent")
		if f := installFiles[device]; f != "" {
			http.Redirect(rw, r, appRelease()+f, http.StatusFound)
			return
		}
		http.Redirect(rw, r, "/installer", http.StatusSeeOther)
	}
	// one link for everyone: the installer for the visitor's PC, the app on a phone, the guide elsewhere
	mux.HandleFunc("GET /telecharger", func(rw http.ResponseWriter, r *http.Request) { file(rw, r, deviceOf(r)) })
	mux.HandleFunc("GET /download", func(rw http.ResponseWriter, r *http.Request) { file(rw, r, deviceOf(r)) })
	mux.HandleFunc("GET /telecharger/{system}", func(rw http.ResponseWriter, r *http.Request) { file(rw, r, r.PathValue("system")) })
}
