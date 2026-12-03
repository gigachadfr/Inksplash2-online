package main

import (
	"fmt"
	"log"
	"os"
	"path/filepath"
	"sort"
	"time"

	"inksplash2/server/nex"
	"inksplash2/server/prudp"
)

const protoDataStore = 115

// DataStore (Splatoon 2): plaza posts ("Coconut"), battle results, SplatNet gear. Not stored yet: empty answers.
func (a *App) registerDataStore() {
	a.handle(protoDataStore, 49, "DataStore.CoconutGetObjectInfos", func(c *prudp.Conn, r *nex.Reader, w *nex.Writer) uint32 {
		log.Printf("[datastore] pid %d CoconutGetObjectInfos params %x", c.PID, r.Rest())
		w.U32(0) // infos
		w.U32(0) // results
		return nex.ResultSuccess
	})
	for _, m := range []struct {
		id   uint32
		name string
	}{{51, "UploadRegularMatchResult"}, {52, "UploadGachiMatchResult"}, {53, "UploadLeagueMatchResult"}, {54, "UploadFesMatchResult"},
		{59, "UploadFesMatchResultV2"}, {60, "UploadXMatchResult"}, {61, "UploadRegularMatchResultV2"}, {62, "UploadGachiMatchResultV2"},
		{63, "UploadLeagueMatchResultV2"}, {64, "UploadFesMatchResultV3"}, {65, "UploadXMatchResultV2"}, {68, "UploadFesMatchResultV4"},
		{69, "UploadCoopResult"}, {50, "CoconutReportViolation"}, {48, "CoconutRatePost"}} {
		m := m
		a.handle(protoDataStore, m.id, "DataStore."+m.name, func(c *prudp.Conn, r *nex.Reader, w *nex.Writer) uint32 {
			raw := r.Rest()
			if m.id >= 51 && a.resultsDir != "" {
				// match and Salmon Run results, raw until their layout is decoded (results/<pid>/<time>-<method>.bin)
				dir := filepath.Join(a.resultsDir, fmt.Sprint(c.PID))
				os.MkdirAll(dir, 0o700)
				name := fmt.Sprintf("%s-%d-%s.bin", time.Now().UTC().Format("20060102-150405.000"), m.id, m.name)
				if err := os.WriteFile(filepath.Join(dir, name), raw, 0o600); err != nil {
					log.Printf("[datastore] pid %d %s: %v", c.PID, m.name, err)
				}
				pruneResults(dir, 300)
			}
			log.Printf("[datastore] pid %d %s (%d bytes, kept)", c.PID, m.name, len(raw))
			return nex.ResultSuccess
		})
	}
}

// pruneResults keeps the newest n files of a player's results.
func pruneResults(dir string, n int) {
	files, _ := filepath.Glob(filepath.Join(dir, "*.bin"))
	if len(files) <= n {
		return
	}
	sort.Strings(files) // (names start with the UTC time)
	for _, f := range files[:len(files)-n] {
		os.Remove(f)
	}
}
