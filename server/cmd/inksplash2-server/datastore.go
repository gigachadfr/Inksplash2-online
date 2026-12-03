package main

import (
	"log"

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
			log.Printf("[datastore] pid %d %s (%d bytes, not stored)", c.PID, m.name, r.Remaining())
			return nex.ResultSuccess
		})
	}
}
