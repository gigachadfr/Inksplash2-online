package main

// Performance figures of the players who said yes in the launcher (Settings, Privacy): hardware, settings, frame rate, stalls,
// shaders compiled, memory, of one game. No account and no address: "id" is a random number of the install. Kept 6 months in
// <data>/telemetry/<year-month>/<id>.jsonl; DELETE with the id erases everything it sent.
//
//	POST   /api/telemetry   {"id":"<32 hex digits>", ...} (tools/logsum.py -json), 64 KB at most
//	DELETE /api/telemetry   {"id":"..."}

import (
	"bytes"
	"encoding/json"
	"io"
	"log"
	"net/http"
	"os"
	"path/filepath"
	"regexp"
	"sort"
	"strings"
	"sync"
	"time"
)

const telemetryMax = 64 << 10
const telemetryPerDay = 60   // (games of one install)
const telemetryAllDay = 5000 // (of everybody: the disk)
const telemetryMonths = 6

var telemetryID = regexp.MustCompile(`^[0-9a-f]{32}$`)

type telemetryStore struct {
	dir string
	mu  sync.Mutex
	day string
	n   map[string]int
	all int
}

// add: one game's figures; false when there are too many today
func (s *telemetryStore) add(id string, line []byte, now time.Time) (bool, error) {
	s.mu.Lock()
	defer s.mu.Unlock()
	if d := now.UTC().Format("2006-01-02"); s.day != d {
		s.day, s.n, s.all = d, map[string]int{}, 0
		s.pruneLocked(now)
	}
	s.n[id]++
	s.all++
	if s.n[id] > telemetryPerDay || s.all > telemetryAllDay {
		return false, nil
	}
	dir := filepath.Join(s.dir, now.UTC().Format("2006-01"))
	if err := os.MkdirAll(dir, 0o700); err != nil {
		return true, err
	}
	f, err := os.OpenFile(filepath.Join(dir, id+".jsonl"), os.O_CREATE|os.O_APPEND|os.O_WRONLY, 0o600)
	if err != nil {
		return true, err
	}
	defer f.Close()
	_, err = f.Write(append(line, '\n'))
	return true, err
}

func (s *telemetryStore) pruneLocked(now time.Time) {
	first := now.UTC().AddDate(0, -telemetryMonths, 0).Format("2006-01")
	months, _ := os.ReadDir(s.dir)
	for _, m := range months {
		if _, err := time.Parse("2006-01", m.Name()); err == nil && m.Name() < first {
			os.RemoveAll(filepath.Join(s.dir, m.Name()))
		}
	}
}

func (s *telemetryStore) erase(id string) int {
	s.mu.Lock()
	defer s.mu.Unlock()
	files, _ := filepath.Glob(filepath.Join(s.dir, "*", id+".jsonl"))
	for _, f := range files {
		os.Remove(f)
	}
	return len(files)
}

func (w *Web) telemetryRoutes(mux *http.ServeMux) {
	read := func(rw http.ResponseWriter, r *http.Request) (string, []byte) {
		b, err := io.ReadAll(io.LimitReader(r.Body, telemetryMax+1))
		var q struct {
			ID string `json:"id"`
		}
		if err != nil || len(b) > telemetryMax || json.Unmarshal(b, &q) != nil || !telemetryID.MatchString(q.ID) || w.telemetry == nil {
			writeJSON(rw, 400, map[string]string{"error": "bad request"})
			return "", nil
		}
		return q.ID, b
	}
	mux.HandleFunc("POST /api/telemetry", func(rw http.ResponseWriter, r *http.Request) {
		id, b := read(rw, r)
		if id == "" {
			return
		}
		var one bytes.Buffer
		if json.Compact(&one, b) != nil {
			writeJSON(rw, 400, map[string]string{"error": "bad request"})
			return
		}
		ok, err := w.telemetry.add(id, one.Bytes(), time.Now())
		switch {
		case err != nil:
			log.Printf("[telemetry] %v", err)
			writeJSON(rw, 500, map[string]string{"error": "storage"})
		case !ok:
			writeJSON(rw, 429, map[string]string{"error": "too many today"})
		default:
			writeJSON(rw, 200, map[string]bool{"ok": true})
		}
	})
	mux.HandleFunc("GET /admin/performances", func(rw http.ResponseWriter, r *http.Request) {
		if w.admin(rw, r) != nil {
			w.render(rw, r, "admin-perf", "Performances", "admin", w.telemetry.summary())
		}
	})
	mux.HandleFunc("DELETE /api/telemetry", func(rw http.ResponseWriter, r *http.Request) {
		if id, _ := read(rw, r); id != "" {
			writeJSON(rw, 200, map[string]int{"files": w.telemetry.erase(id)})
		}
	})
}

// ---- the summary for the administrators (/admin/performances): one line per graphics card

type perfGPU struct {
	Name             string
	OS               string
	Installs, Games  int
	FPS, Low         float64 // (medians of the games' averages, and of their 5 % lowest seconds)
	StallsPerHour    float64
	Minutes          float64
	Crashes          int
	fps, low, stalls []float64
	ids              map[string]bool
}

func (g *perfGPU) Hours() float64 { return g.Minutes / 60 }

func median(v []float64) float64 {
	if len(v) == 0 {
		return 0
	}
	s := append([]float64(nil), v...)
	sort.Float64s(s)
	return s[len(s)/2]
}

func (s *telemetryStore) summary() []*perfGPU {
	by := map[string]*perfGPU{}
	files, _ := filepath.Glob(filepath.Join(s.dir, "*", "*.jsonl"))
	for _, f := range files {
		b, err := os.ReadFile(f)
		if err != nil {
			continue
		}
		for _, l := range bytes.Split(b, []byte("\n")) {
			var g struct {
				ID, OS, GPU string
				Seconds     float64
				Fps         float64
				FpsLow      float64 `json:"fps_low"`
				Stalls      float64
				Crash       bool
			}
			if json.Unmarshal(l, &g) != nil || g.GPU == "" || g.Seconds < 60 {
				continue
			}
			k := g.GPU + "|" + g.OS
			x := by[k]
			if x == nil {
				x = &perfGPU{Name: g.GPU, OS: g.OS, ids: map[string]bool{}}
				by[k] = x
			}
			x.ids[g.ID] = true
			x.Games++
			x.Minutes += g.Seconds / 60
			if g.Crash {
				x.Crashes++
			}
			x.fps, x.low = append(x.fps, g.Fps), append(x.low, g.FpsLow)
			x.stalls = append(x.stalls, g.Stalls*3600/g.Seconds)
		}
	}
	out := []*perfGPU{}
	for _, x := range by {
		x.Installs, x.FPS, x.Low, x.StallsPerHour = len(x.ids), median(x.fps), median(x.low), median(x.stalls)
		out = append(out, x)
	}
	sort.Slice(out, func(i, j int) bool {
		if out[i].Games != out[j].Games {
			return out[i].Games > out[j].Games
		}
		return strings.Compare(out[i].Name, out[j].Name) < 0
	})
	return out
}
