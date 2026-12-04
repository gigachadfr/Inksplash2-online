package main

import (
	"bytes"
	"compress/zlib"
	"testing"
	"time"
)

// Every page renders with sample data, including a running Splatfest (no live one to look at).
func TestSiteTemplates(t *testing.T) {
	now := time.Now()
	fest := &Festival{ID: 1, Announce: now.Add(-48 * time.Hour), Start: now.Add(-time.Hour), End: now.Add(time.Hour), Result: now.Add(2 * time.Hour),
		Teams: []FestTeam{{Name: "Chaud", Color: "#ff4400"}, {Name: "Froid", Color: "#0044ff"}}, Mode: "Guerre de festival", Stage: &Stage{ID: 9999, Name: "Plateforme"}}
	sched := Schedule{Turf: []TurfPhase{{Start: now.Add(-time.Hour), End: now.Add(time.Hour), Mode: "Guerre de territoire", Stage: []Stage{{ID: 1, Name: "A"}, {ID: 2, Name: "B"}}}},
		Coop: []CoopPhase{{Start: now.Add(-time.Hour), End: now.Add(time.Hour), Stage: Stage{ID: 5000, Name: "C"}, Weapons: []CoopWeapon{{-1, "?"}, {0, "X"}}},
			{Start: now.Add(time.Hour), End: now.Add(3 * time.Hour), Stage: Stage{ID: 5001, Name: "D"}}}, Fest: fest}
	me := PlayerView{Name: "Moi", PID: 1, Status: "online", Activity: "En ligne", FriendCode: "SW-1234-5678-9012", Created: now}
	friend := PlayerView{Name: "Ami", PID: 2, Status: "offline", Activity: "Hors ligne", LastSeen: now.Add(-time.Hour)}
	pages := map[string]any{
		"home":      homeData{Sched: sched, Online: []PlayerView{me}, Now: now},
		"rotations": sched,
		"festival":  fest,
		"statut":    statusData{MemTotal: 8, MemUsed: 4, MemPct: 50, CheckedNow: now},
		"amis":      friendsView{Me: me, Friends: []PlayerView{friend}, Incoming: []PlayerView{friend}, Outgoing: []PlayerView{friend}},
		"profil": profileData{P: me, IsMe: true, Posts: []postView{{ID: 3, Owner: 1, Author: "Moi", Created: now}},
			Coop: []coopView{{PlayedAt: now, Stage: "S", Weapons: []string{"A", "B"}, Special: "J", GradeChange: -10, Team: []string{"X"},
				Kills: []coopKill{{"Dorax", 2}}}}},
		"plaza":     []postView{{ID: 3, Owner: 1, Author: "Moi", Created: now}},
		"connexion": map[string]any{"next": "/amis", "dev": false},
	}
	for _, state := range []string{"announced", "running", "counting", "results", "past"} {
		fest.State = state
		for name, data := range pages {
			var buf bytes.Buffer
			p := sitePage{Title: name, Nav: name, Me: &me, CSRF: "x", Data: data}
			if err := siteTemplates[name].Execute(&buf, p); err != nil {
				t.Fatalf("%s (festival %s): %v", name, state, err)
			}
		}
	}
	var buf bytes.Buffer
	if err := siteTemplates["festival"].Execute(&buf, sitePage{Data: (*Festival)(nil)}); err != nil {
		t.Fatalf("festival without one: %v", err)
	}
}

func TestPostPNG(t *testing.T) {
	var z bytes.Buffer
	zw := zlibWriter(&z)
	img := make([]byte, 4800)
	img[0] = 1 // top-left pixel
	zw.Write(img)
	zw.Close()
	out, err := postPNG(z.Bytes())
	if err != nil || !bytes.HasPrefix(out, []byte("\x89PNG")) {
		t.Fatalf("%v", err)
	}
}

func zlibWriter(b *bytes.Buffer) *zlib.Writer { return zlib.NewWriter(b) }
