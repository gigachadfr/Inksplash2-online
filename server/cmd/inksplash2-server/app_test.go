package main

import (
	"bytes"
	"compress/gzip"
	"encoding/binary"
	"encoding/json"
	"io"
	"net/http"
	"net/http/httptest"
	"os"
	"path/filepath"
	"regexp"
	"sort"
	"strings"
	"testing"
	"time"
)

// Every address of the website has its equivalent in the launcher (but the administrators' pages): a page added to the
// site has to be added here, and to the launcher.
func TestLauncherHasTheWholeSite(t *testing.T) {
	same := map[string]string{
		"GET /{$}":                "GET /api/app/rotations", // (page Jouer; with the feed)
		"GET /rotations":          "GET /api/app/rotations",
		"GET /festival":           "GET /api/app/rotations",
		"GET /statut":             "GET /api/app/status",
		"GET /amis":               "GET /api/app/friends",
		"POST /amis":              "POST /api/app/friends/{op}",
		"GET /compte":             "GET /api/app/cross",
		"POST /compte":            "POST /api/app/cross",
		"POST /pseudo":            "POST /api/app/name",
		"POST /commander":         "POST /api/app/order",
		"GET /profil":             "GET /api/app/profile/{pid}",
		"GET /profil/{pid}":       "GET /api/app/profile/{pid}",
		"GET /plaza":              "GET /api/app/plaza",
		"GET /post/{file}":        "GET /api/app/post/{id}",
		"GET /classements":        "GET /api/app/rankings",
		"GET /replay/{id}":        "GET /api/app/replay/{id}",
		"GET /replay/{id}/data":   "GET /api/app/replay/{id}",
		"GET /replay/{id}/{file}": "GET /api/app/replay/{id}/{file}",
		// done by the launcher itself: its own sign-in (inksplash2-login), language, pictures of the stages (the game's files)
		"GET /connexion": "", "POST /deconnexion": "", "GET /langue": "", "GET /stage/{file}": "", "GET /stage/code/{code}": "",
		"GET /app": "", "GET /android": "", "GET /android/version": "", "GET /.well-known/assetlinks.json": "", // (appmode.go: the Android app)
		"GET /installer": "", "GET /telecharger": "", "GET /telecharger/{system}": "", "GET /download": "", // (installguide.go: how to get the launcher)
		"GET /static/": "", "GET /favicon.ico": "", "GET /auth/discord/start": "", "GET /auth/discord/callback": "", "GET /auth/dev": "", "GET /login": "",
	}
	files, _ := filepath.Glob("*.go")
	re := regexp.MustCompile(`mux\.Handle(?:Func)?\("([A-Z]+ /[^"]*)"|(?:open|mine)\("([A-Z]+ /[^"]*)"`)
	have := map[string]bool{}
	for _, f := range files {
		if strings.HasSuffix(f, "_test.go") {
			continue
		}
		b, _ := os.ReadFile(f)
		for _, m := range re.FindAllStringSubmatch(string(b), -1) {
			have[m[1]+m[2]] = true
		}
	}
	if len(have) < 40 {
		t.Fatalf("only %d routes found", len(have))
	}
	var all []string
	for r := range have {
		all = append(all, r)
	}
	sort.Strings(all)
	for _, r := range all {
		path := r[strings.Index(r, " ")+1:]
		if strings.HasPrefix(path, "/api/") || strings.HasPrefix(path, "/internal/") || strings.HasPrefix(path, "/admin/") || strings.HasPrefix(path, "/bcat/") || strings.HasPrefix(path, "/ds/") {
			continue
		}
		app, ok := same[r]
		if !ok {
			t.Errorf("%s: a page of the site without its equivalent in the launcher (app.go)", r)
		} else if app != "" && !have[app] {
			t.Errorf("%s: %s is missing", r, app)
		}
	}
}

func appServer(t *testing.T) (*Web, *httptest.Server, map[string]string) {
	t.Helper()
	dir := t.TempDir()
	store, err := OpenStore(dir)
	if err != nil {
		t.Fatal(err)
	}
	w := newWeb(store, "", "")
	if w.graph, err = openFriendGraph(dir); err != nil {
		t.Fatal(err)
	}
	w.sched = newScheduler(filepath.Join(dir, "bcat"), dir)
	w.app = &App{store: store, orders: openOrderStore(filepath.Join(dir, "orders.json"))}
	w.app.resultsDir = filepath.Join(dir, "results")
	w.openApp(dir)
	siteNames = w.sched.NamesFor
	creds := map[string]string{}
	for i, n := range []string{"Ana", "Bob", "Zoe"} {
		a, err := store.Ensure("discord:"+string(rune('1'+i)), n, "")
		if err != nil {
			t.Fatal(err)
		}
		creds[n] = store.IssueCredential(a, time.Hour)
	}
	mux := http.NewServeMux()
	w.routes(mux)
	s := httptest.NewServer(mux)
	t.Cleanup(s.Close)
	return w, s, creds
}

func ask(t *testing.T, s *httptest.Server, cred, method, path, body string, head ...string) (int, map[string]any, http.Header) {
	t.Helper()
	req, _ := http.NewRequest(method, s.URL+path, strings.NewReader(body))
	if cred != "" {
		req.Header.Set("X-Inksplash-Credential", cred)
	}
	for i := 0; i+1 < len(head); i += 2 {
		req.Header.Set(head[i], head[i+1])
	}
	resp, err := http.DefaultTransport.RoundTrip(req)
	if err != nil {
		t.Fatal(err)
	}
	defer resp.Body.Close()
	var rd io.Reader = resp.Body
	if resp.Header.Get("Content-Encoding") == "gzip" {
		if rd, err = gzip.NewReader(rd); err != nil {
			t.Fatal(err)
		}
	}
	out := map[string]any{}
	json.NewDecoder(rd).Decode(&out)
	return resp.StatusCode, out, resp.Header
}

func TestAppRoutes(t *testing.T) {
	w, s, c := appServer(t)
	for _, p := range []string{"/api/app/rotations", "/api/app/status", "/api/app/names?lang=de", "/api/app/feed"} {
		if code, _, _ := ask(t, s, "", "GET", p, ""); code != 200 {
			t.Errorf("%s without an account: %d", p, code)
		}
	}
	for _, p := range []string{"GET /api/app/friends", "GET /api/app/profile/0", "GET /api/app/battles/0", "GET /api/app/cross", "POST /api/app/cross", "POST /api/app/order",
		"GET /api/app/rankings", "GET /api/app/plaza", "GET /api/app/save", "PUT /api/app/save", "DELETE /api/app/save", "POST /api/app/friends/request"} {
		m, path, _ := strings.Cut(p, " ")
		if code, _, _ := ask(t, s, "", m, path, "{}"); code != 401 {
			t.Errorf("%s without an account: %d, not 401", p, code)
		}
		if code, _, _ := ask(t, s, "x.y.z", m, path, "{}"); code != 401 {
			t.Errorf("%s with a false credential: %d, not 401", p, code)
		}
	}
	for _, p := range []string{"/api/app/friends", "/api/app/profile/0", "/api/app/battles/0", "/api/app/cross", "/api/app/rankings", "/api/app/plaza"} {
		code, _, h := ask(t, s, c["Ana"], "GET", p, "")
		if code != 200 {
			t.Errorf("%s: %d", p, code)
		}
		if code, _, _ := ask(t, s, c["Ana"], "GET", p, "", "If-None-Match", "W/"+h.Get("ETag")); code != 304 {
			t.Errorf("%s again: %d, not 304", p, code)
		}
	}
	// a friend request, seen by the other's feed at once
	_, f, _ := ask(t, s, c["Bob"], "GET", "/api/app/feed", "")
	done := make(chan map[string]any)
	go func() {
		_, g, _ := ask(t, s, c["Bob"], "GET", "/api/app/feed?wait="+f["hash"].(string), "")
		done <- g
	}()
	bob := w.store.ByDiscord("2")
	code, a, _ := ask(t, s, c["Ana"], "POST", "/api/app/friends/request?lang=en-US", `{"code":"`+FormatFriendCode(w.store.FriendCode(bob.PID))+`"}`)
	if code != 200 || a["result"] != "sent" || a["text"] != "Request sent to Bob." {
		t.Fatalf("request: %d %v", code, a)
	}
	select {
	case g := <-done:
		if in := g["friends"].(map[string]any)["incoming"].([]any); len(in) != 1 || in[0].(map[string]any)["name"] != "Ana" {
			t.Fatalf("feed: %v", g)
		}
	case <-time.After(8 * time.Second):
		t.Fatal("the feed did not answer")
	}
	if code, a, _ = ask(t, s, c["Ana"], "POST", "/api/app/friends/request?lang=fr", `{"code":"abc"}`); code != 409 || strings.Contains(a["error"].(string), "❌") {
		t.Fatalf("bad code: %d %v", code, a)
	}
	ana := w.store.ByDiscord("1")
	b, _ := json.Marshal(map[string]any{"pid": ana.PID})
	if code, a, _ = ask(t, s, c["Bob"], "POST", "/api/app/friends/accept", string(b)); code != 200 || !w.graph.AreFriends(ana.PID, bob.PID) {
		t.Fatalf("accept: %d %v", code, a)
	}
	// cross-device
	if code, a, _ = ask(t, s, c["Ana"], "POST", "/api/app/cross", `{"mode":"on"}`); code != 200 || a["mode"] != "on" || w.store.ByPID(ana.PID).Cross != "on" {
		t.Fatalf("cross: %d %v", code, a)
	}
	if code, _, _ = ask(t, s, c["Ana"], "POST", "/api/app/cross", `{"mode":"maybe"}`); code != 400 {
		t.Fatalf("cross, not a mode: %d", code)
	}
	if code, a, _ = ask(t, s, c["Ana"], "POST", "/api/app/cross", `{"mode":"auto"}`); code != 200 || w.store.ByPID(ana.PID).Cross != "" {
		t.Fatalf("cross, automatic: %d %v", code, a)
	}
	if code, _, _ = ask(t, s, c["Ana"], "POST", "/api/app/order", `{"pid":1,"kind":0}`); code != 409 {
		t.Fatalf("order of nothing: %d", code)
	}
}

func testSave(dat []byte, extra string) []byte {
	var b bytes.Buffer
	b.WriteString("INKSAV1\n")
	add := func(name string, d []byte) {
		binary.Write(&b, binary.LittleEndian, uint16(len(name)))
		b.WriteString(name)
		binary.Write(&b, binary.LittleEndian, uint32(len(d)))
		binary.Write(&b, binary.LittleEndian, uint32(len(d)))
		b.Write(d)
	}
	add("save/save.dat", dat)
	if extra != "" {
		add(extra, []byte("x"))
	}
	binary.Write(&b, binary.LittleEndian, uint16(0))
	return b.Bytes()
}

func TestSaves(t *testing.T) {
	w, s, c := appServer(t)
	dat := bytes.Repeat([]byte{1, 2, 3, 4}, saveDatSize/4)
	one := string(testSave(dat, "amiibo/a.bin"))
	if code, a, _ := ask(t, s, c["Ana"], "GET", "/api/app/save", ""); code != 200 || a["rev"].(float64) != 0 || a["pid"].(float64) == 0 {
		t.Fatalf("no save yet: %d %v", code, a)
	}
	for name, bad := range map[string]string{"empty": "", "zero": string(testSave(make([]byte, saveDatSize), "")), "short": string(testSave(dat[:100], "")),
		"cut": one[:len(one)-50], "outside": string(testSave(dat, "../x")), "more": one + "x"} {
		if code, _, _ := ask(t, s, c["Ana"], "PUT", "/api/app/save", bad, "If-Match", "0"); code != 400 {
			t.Errorf("%s save: %d, not 400", name, code)
		}
	}
	if code, _, _ := ask(t, s, c["Ana"], "PUT", "/api/app/save", one); code != 428 {
		t.Errorf("no If-Match: %d", code)
	}
	if code, a, _ := ask(t, s, c["Ana"], "PUT", "/api/app/save", one, "If-Match", "0", "X-Inksplash-Device", "PC"); code != 200 || a["rev"].(float64) != 1 {
		t.Fatalf("first save: %d %v", code, a)
	}
	if code, a, _ := ask(t, s, c["Ana"], "PUT", "/api/app/save", one, "If-Match", "0"); code != 200 || a["rev"].(float64) != 1 {
		t.Fatalf("the same again: %d %v", code, a)
	}
	dat[9]++
	two := string(testSave(dat, ""))
	if code, a, _ := ask(t, s, c["Ana"], "PUT", "/api/app/save", two, "If-Match", "0"); code != 409 || a["rev"].(float64) != 1 {
		t.Fatalf("made from an old one: %d %v", code, a)
	}
	if code, a, _ := ask(t, s, c["Ana"], "PUT", "/api/app/save", two, "If-Match", "1"); code != 200 || a["rev"].(float64) != 2 {
		t.Fatalf("second save: %d %v", code, a)
	}
	req, _ := http.NewRequest("GET", s.URL+"/api/app/save/1", nil)
	req.Header.Set("X-Inksplash-Credential", c["Ana"])
	resp, _ := http.DefaultClient.Do(req)
	got, _ := io.ReadAll(resp.Body)
	resp.Body.Close()
	if string(got) != one {
		t.Fatal("version 1 is not what was sent")
	}
	if code, _, _ := ask(t, s, c["Bob"], "GET", "/api/app/save/1", ""); code != 404 {
		t.Fatalf("somebody else's save: %d", code)
	}
	if code, a, _ := ask(t, s, c["Ana"], "DELETE", "/api/app/save", ""); code != 200 || a["rev"].(float64) != 0 {
		t.Fatalf("delete: %d %v", code, a)
	}
	if f, _ := os.ReadDir(filepath.Join(w.saves.dir, "")); len(f) != 0 {
		t.Fatalf("left after delete: %v", f)
	}
	// what is kept: the 10 newest, then one a day for 7 days
	now, st := time.Now().UTC(), &saveStore{dir: t.TempDir()}
	for i := 0; i < 60; i++ { // (four a day over 15 days)
		if _, err := st.put(7, int64(i), []byte{byte(i)}, "", now.Add(time.Duration(i-59)*6*time.Hour)); err != nil {
			t.Fatal(err)
		}
	}
	v := st.versions(7)
	files, _ := filepath.Glob(filepath.Join(st.dir, "7", "*.sav"))
	if len(v) != len(files) || len(v) < saveKeep+4 || len(v) > saveKeep+saveDays || v[0].Rev != 60 {
		t.Fatalf("%d versions, %d files", len(v), len(files))
	}
}

func TestTelemetry(t *testing.T) {
	w, s, _ := appServer(t)
	id := strings.Repeat("ab", 16)
	if code, _, _ := ask(t, s, "", "POST", "/api/telemetry", `{"id":"me","gpu":"x"}`); code != 400 {
		t.Fatalf("bad id: %d", code)
	}
	for _, f := range []string{"60", "50", "58"} {
		if code, _, _ := ask(t, s, "", "POST", "/api/telemetry", `{"id":"`+id+`","gpu":"Card","os":"linux","seconds":600,"fps":`+f+`,"fps_low":40,"stalls":2}`); code != 200 {
			t.Fatal(code)
		}
	}
	if g := w.telemetry.summary(); len(g) != 1 || g[0].FPS != 58 || g[0].Installs != 1 || g[0].Games != 3 || g[0].StallsPerHour != 12 {
		t.Fatalf("summary: %+v", g)
	}
	old := filepath.Join(w.telemetry.dir, time.Now().UTC().AddDate(0, -8, 0).Format("2006-01"))
	os.MkdirAll(old, 0o700)
	w.telemetry.day = ""
	ask(t, s, "", "POST", "/api/telemetry", `{"id":"`+id+`"}`)
	if _, err := os.Stat(old); err == nil {
		t.Fatal("figures older than 6 months are still there")
	}
	if code, a, _ := ask(t, s, "", "DELETE", "/api/telemetry", `{"id":"`+id+`"}`); code != 200 || a["files"].(float64) != 1 || len(w.telemetry.summary()) != 0 {
		t.Fatalf("erase: %d %v", code, a)
	}
}
