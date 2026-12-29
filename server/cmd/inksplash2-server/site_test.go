package main

import (
	"bytes"
	"compress/zlib"
	"net/http/httptest"
	"regexp"
	"strings"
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
	ranked := []TurfPhase{{Start: now, End: now.Add(2 * time.Hour), Rule: "cVar", Mode: "Splat Zones", Stage: []Stage{{ID: 1, Name: "A"}, {ID: 2, Name: "B"}}}}
	sched2 := sched
	sched2.Ranked, sched2.League, sched2.RankedKnown = ranked, ranked, true
	me := PlayerView{Name: "Moi", PID: 1, Status: "online", Activity: "En ligne", FriendCode: "SW-1234-5678-9012", Created: now}
	friend := PlayerView{Name: "Ami", PID: 2, Status: "offline", Activity: "Hors ligne", LastSeen: now.Add(-time.Hour)}
	var battles []vsView
	for i := 0; i < 8; i++ {
		battles = append(battles, vsView{Start: now, Kind: []string{"mode.regular", "mode.ranked"}[i%2], Rule: "R", Stage: "S", Win: i%3 == 0,
			Team: []vsPlayerView{{Name: "a", Me: true}}, Opponents: []vsPlayerView{{Name: "b"}}})
	}
	pages := map[string]any{
		"home":       homeData{Sched: sched, Online: []PlayerView{me}, Now: now},
		"home2":      homeData{Sched: sched2, Now: now},
		"rotations":  sched,
		"rotations2": sched2,
		"festival":   fest,
		"statut":     statusData{MemTotal: 8, MemUsed: 4, MemPct: 50, CheckedNow: now},
		"amis":       friendsView{Me: me, Friends: []PlayerView{friend}, Incoming: []PlayerView{friend}, Outgoing: []PlayerView{friend}},
		"profil": profileData{P: me, IsMe: true, Controls: &controlsView{Choice: "on", KBM: true, On: true}, Posts: []postView{{ID: 3, Owner: 1, Author: "Moi", Created: now}},
			Coop: []coopView{{PlayedAt: now, Stage: "S", Weapons: []string{"A", "B"}, Special: "J", GradeChange: -10, Team: []string{"X"},
				Kills: []coopKill{{"Dorax", 2}}}}, CoopMore: []coopView{{PlayedAt: now, Stage: "S"}},
			VS: battles, VSGroups: groupBattles(battles), Gear: []gearView{{Slot: "x", Name: "y", Subs: []string{"a", ""}}, {Slot: "z", Name: "Aloha Shirt", Wiki: "https://splatoonwiki.org/wiki/Aloha_Shirt", Image: "https://cdn.wikimg.net/a.png", Kind: 1, ID: 1, Skill: 3, Price: 1200}},
			Order: &orderView{Name: "Aloha Shirt", Slot: "x", Ability: "Run Speed Up", Price: 1200, From: "A", At: now}},
		"plaza": []postView{{ID: 3, Owner: 1, Author: "Moi", Created: now}},
		"classements": rankingsData{Boards: []rankBoard{{Key: "rank.splats", Unit: "rank.unit_splats", Periods: []rankPeriod{
			{Key: "rank.today", Entries: []rankEntry{{Pos: 1, PID: 1000, Name: "A", Value: 12, Battles: 3}, {Pos: 2, Name: "B", Value: 3, Battles: 1}}},
			{Key: "rank.week"}, {Key: "rank.all"}}}},
			League: []leagueView{{ID: "L1", Updated: now, Teams: []leagueTeamView{{Pos: 1, Point: 1800, Members: []string{"A", "B"}}}}}},
		"classements2": rankingsData{},
		"connexion":    map[string]any{"next": "/amis", "dev": false, "friends": true},
	}
	for _, l := range siteLangs {
		for _, state := range []string{"announced", "running", "counting", "results", "past"} {
			fest.State = state
			for name, data := range pages {
				var buf bytes.Buffer
				p := sitePage{Title: name, Nav: name, Me: &me, CSRF: "x", Data: data, Lang: l.Code, Path: "/amis?x=1"}
				if err := siteTemplates[l.Code][strings.TrimSuffix(name, "2")].Execute(&buf, p); err != nil {
					t.Fatalf("%s %s (festival %s): %v", l.Code, name, state, err)
				}
				if name == "profil" && !strings.Contains(buf.String(), `<a class="gear-name" href="https://splatoonwiki.org/wiki/Aloha_Shirt"`) {
					t.Fatalf("%s: no gear link", l.Code)
				}
				if name == "profil" && (strings.Count(buf.String(), `action="/commander"`) != 2 || !strings.Contains(buf.String(), `name="kind" value="1"`)) {
					t.Fatalf("%s: SplatNet order forms missing", l.Code)
				}
				if strings.Contains(buf.String(), "%!") {
					t.Fatalf("%s %s: bad format argument in %q", l.Code, name, buf.String())
				}
			}
		}
		var buf bytes.Buffer
		if err := siteTemplates[l.Code]["festival"].Execute(&buf, sitePage{Data: (*Festival)(nil), Lang: l.Code}); err != nil {
			t.Fatalf("festival without one: %v", err)
		}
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

// Every catalog line has the same placeholders in every language, and every language has a flag.
func TestCatalog(t *testing.T) {
	ph := regexp.MustCompile(`%[sd]`)
	for key, m := range catalog {
		want := strings.Join(ph.FindAllString(m["fr"], -1), "")
		for _, c := range catalogCols {
			if m[c] == "" {
				t.Errorf("%s: no %s text", key, c)
			}
			if got := strings.Join(ph.FindAllString(m[c], -1), ""); got != want {
				t.Errorf("%s (%s): placeholders %q, not %q", key, c, got, want)
			}
		}
	}
	for _, l := range siteLangs {
		if flagSVG[l.Flag] == "" {
			t.Errorf("%s: no flag %s", l.Code, l.Flag)
		}
	}
}

func TestLanguageChoice(t *testing.T) {
	for h, want := range map[string]string{
		"": "fr", "fr-FR,fr;q=0.9,en;q=0.8": "fr", "en-US,en;q=0.9": "en-US", "en-AU": "en-GB", "pt-BR,pt;q=0.9,es;q=0.5": "es",
		"es-MX": "es-419", "fr-CA": "fr-CA", "de-AT;q=0.5,ja;q=0.9": "ja", "zh-CN": "en-US", "ru": "ru", "nl-BE": "nl",
	} {
		if got := acceptLang(h); got != want {
			t.Errorf("Accept-Language %q: %s, not %s", h, got, want)
		}
	}
	r := httptest.NewRequest("GET", "/", nil)
	r.Header.Set("Accept-Language", "de")
	r.Header.Set("Cookie", "lang=it")
	if got := langOf(r); got != "it" {
		t.Errorf("cookie: %s", got)
	}
	r.Header.Set("Cookie", "lang=xx")
	if got := langOf(r); got != "de" {
		t.Errorf("bad cookie: %s", got)
	}
	for p, want := range map[string]string{"/amis": "/amis", "//evil.example": "/", "https://evil.example": "/", "/\\evil": "/", "": "/", "/a?b=c": "/a?b=c"} {
		if got := localPath(p); got != want {
			t.Errorf("localPath(%q) = %q", p, got)
		}
	}
}

func TestGroupBattles(t *testing.T) {
	var vs []vsView
	for i := 0; i < 12; i++ {
		vs = append(vs, vsView{Kind: "mode.ranked"})
	}
	vs = append(vs, vsView{Kind: "mode.regular"})
	g := groupBattles(vs)
	if len(g) != 2 || g[0].Kind != "mode.regular" || len(g[1].Shown) != 5 || len(g[1].More) != 7 {
		t.Fatalf("%+v", g)
	}
}

// The League of an ID the game makes, the pages of the sign-in from the launcher, and icons that exist.
func TestSitePages(t *testing.T) {
	if s, n := leagueTimes("26122903P"); n != 2 || s.Format("2006-01-02 15") != "2026-12-29 03" {
		t.Fatalf("league: %v %d", s, n)
	}
	if _, n := leagueTimes("L1"); n != 0 {
		t.Fatal("league: not one of the game's")
	}
	rw := httptest.NewRecorder()
	page(rw, "fr", "<Titre>", "<p>Texte</p>")
	b := rw.Body.String()
	for _, want := range []string{"&lt;Titre&gt;</h1><p>Texte</p>", `<symbol id="i-splat0"`, "/static/style.css?v="} {
		if !strings.Contains(b, want) {
			t.Fatalf("page: no %q in %s", want, b)
		}
	}
	if css, _ := siteFS.ReadFile("site/static/style.css"); bytes.ContainsFunc(css, func(r rune) bool { return r > 126 }) {
		t.Fatal("style.css: ASCII only")
	}
}
