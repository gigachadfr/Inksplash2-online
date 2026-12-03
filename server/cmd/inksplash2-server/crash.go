package main

// Crash reports: after the game stops with an error, Play.bat / inksplash2.sh offer to send the log summary here
// (inksplash2-login -report <file>...). POST /api/crash, header "X-Inksplash-Credential: <credential>" (the login tool's
// long-lived one: only signed-in players), body = one text file, at most 8 MB, "X-Inksplash-File" its name. Stored in
// <data>/crashes/<UTC time>-<player>-<file>; 30 reports per player and day.

import (
	"fmt"
	"io"
	"log"
	"net/http"
	"os"
	"path/filepath"
	"regexp"
	"strings"
	"time"
)

const crashMaxBytes = 8 << 20
const crashPerDay = 30

var crashNameRe = regexp.MustCompile(`[^A-Za-z0-9._-]+`)

func (w *Web) crashReport(rw http.ResponseWriter, r *http.Request) {
	acc, err := w.store.CheckCredential(r.Header.Get("X-Inksplash-Credential"))
	if err != nil {
		writeJSON(rw, 401, map[string]string{"error": "login again"})
		return
	}
	day := time.Now().UTC().Format("2006-01-02")
	w.mu.Lock()
	if w.crashDay != day {
		w.crashDay, w.crashCount = day, map[uint64]int{}
	}
	w.crashCount[acc.PID]++
	n := w.crashCount[acc.PID]
	w.mu.Unlock()
	if n > crashPerDay {
		writeJSON(rw, 429, map[string]string{"error": "too many reports today"})
		return
	}
	body, err := io.ReadAll(io.LimitReader(r.Body, crashMaxBytes+1))
	if err != nil || len(body) == 0 || len(body) > crashMaxBytes {
		writeJSON(rw, 400, map[string]string{"error": "empty or too large (8 MB max)"})
		return
	}
	file := crashNameRe.ReplaceAllString(filepath.Base(r.Header.Get("X-Inksplash-File")), "_")
	if file == "" || file == "." || file == "_" {
		file = "report.log"
	}
	who := strings.Trim(crashNameRe.ReplaceAllString(acc.Name, "_"), "_.")
	if who == "" {
		who = "player"
	}
	dir := filepath.Join(w.store.dir, "crashes")
	if err := os.MkdirAll(dir, 0o700); err != nil {
		writeJSON(rw, 500, map[string]string{"error": "storage"})
		return
	}
	name := fmt.Sprintf("%s-%s-%d-%s", time.Now().UTC().Format("20060102-150405"), who, acc.PID, file)
	if err := os.WriteFile(filepath.Join(dir, name), body, 0o600); err != nil {
		writeJSON(rw, 500, map[string]string{"error": "storage"})
		return
	}
	log.Printf("[web] crash report from %s (pid %d): crashes/%s (%d KB)", acc.Name, acc.PID, name, (len(body)+1023)/1024)
	writeJSON(rw, 200, map[string]string{"saved": name})
}
