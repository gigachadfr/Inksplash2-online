package main

import (
	"bytes"
	"image"
	"image/color"
	"image/png"
	"io"
	"mime/multipart"
	"net/http"
	"net/url"
	"os"
	"path/filepath"
	"strings"
	"testing"
	"time"
)

// A festival made from nothing in the editor, as a browser does it. (Its first save stopped on a nil map until 2026-12-31, and the lock
// kept by it held up every later one.) INKSPLASH_TEST_FEST_BASE=<a BCAT folder with fesdata/>: built too, with the real fest.py.
func TestFestivalFromNothing(t *testing.T) {
	w, s, _ := appServer(t)
	dir := t.TempDir()
	w.fests = newFestStore(dir, os.Getenv("INKSPLASH_TEST_FEST_BASE"))
	if d, err := filepath.Abs("../../tools/fest.py"); err == nil {
		w.fests.tool = d
	}
	t.Setenv("INKSPLASH_ADMINS", "1")
	var me *Account
	if a, err := w.store.Ensure("discord:1", "Ana", ""); err != nil {
		t.Fatal(err)
	} else {
		me = a
	}
	sess := w.sessionValue(me.PID, time.Now().Add(time.Hour))
	c := &http.Client{Timeout: 100 * time.Second, CheckRedirect: func(*http.Request, []*http.Request) error { return http.ErrUseLastResponse }}
	do := func(method, path, ct string, body io.Reader) (*http.Response, string) {
		t.Helper()
		req, _ := http.NewRequest(method, s.URL+path, body)
		req.AddCookie(&http.Cookie{Name: "isw", Value: sess})
		if ct != "" {
			req.Header.Set("Content-Type", ct)
		}
		resp, err := c.Do(req)
		if err != nil {
			t.Fatalf("%s %s: %v", method, path, err)
		}
		defer resp.Body.Close()
		b, _ := io.ReadAll(resp.Body)
		return resp, string(b)
	}
	resp, body := do("POST", "/admin/festivals", "application/x-www-form-urlencoded",
		strings.NewReader(url.Values{"csrf": {w.csrfToken(sess)}, "op": {"new"}, "title": {"Nouvel an, thé ou café"}}.Encode()))
	page := resp.Header.Get("Location")
	if resp.StatusCode != http.StatusSeeOther || page != "/admin/festivals/nouvel-an-the-ou-cafe" {
		t.Fatalf("new: %d %s %s", resp.StatusCode, page, body)
	}
	slug := filepath.Base(page)
	// the file as an older server left it
	if err := os.WriteFile(w.fests.path(slug, "fest.json"), []byte(`{"title":"Nouvel an","enabled":false,"id":5002,"special":"SEL","announce":"","start":"","end":"","result":"","tee_tint":0.45,
		"teams":[{"name":null,"short":null,"color":"#ff4fa3","art":""},{"name":null,"short":null,"color":"#c6f432","art":""}],"script":{}}`), 0o600); err != nil {
		t.Fatal(err)
	}
	if resp, body = do("GET", page, "", nil); resp.StatusCode != 200 || !strings.Contains(body, `name="texts"`) {
		t.Fatalf("page: %d", resp.StatusCode)
	}
	save := func(op string, files map[string][]byte) {
		t.Helper()
		var buf bytes.Buffer
		m := multipart.NewWriter(&buf)
		for k, v := range map[string]string{"csrf": w.csrfToken(sess), "op": op, "title": "Nouvel an", "id": "5002", "special": "HAR", "tint": "0.45",
			"announce": "2027-01-01T10:00", "start": "2027-01-02T10:00", "end": "2027-01-03T10:00", "result": "2027-01-03T11:00", "t0_color": "#ff4fa3", "t1_color": "#C6F432"} {
			m.WriteField(k, v)
		}
		for _, l := range festLangs { // (the editor's empty lines)
			for i := range 2 {
				m.WriteField(l.Code+"_t"+string(rune('0'+i))+"_name", enNameOf(w, slug, i, l.Code))
				m.WriteField(l.Code+"_t"+string(rune('0'+i))+"_short", "")
			}
			for _, k := range festKinds {
				sp := w.fests
				lines := []festLine{{Speaker: "Left", Emotion: "Happy"}}
				if f, err := sp.load(slug); err == nil && len(f.Script[l.Code][k.Key]) > 0 {
					lines = f.Script[l.Code][k.Key]
				}
				for _, ln := range lines {
					m.WriteField(l.Code+"_"+k.Key+"_speaker", ln.Speaker)
					m.WriteField(l.Code+"_"+k.Key+"_emotion", ln.Emotion)
					m.WriteField(l.Code+"_"+k.Key+"_text", ln.Text)
				}
			}
		}
		for name, b := range files {
			field := "texts"
			if strings.HasSuffix(name, ".png") {
				field = strings.TrimSuffix(name, ".png")
			}
			f, _ := m.CreateFormFile(field, name)
			f.Write(b)
		}
		m.Close()
		if resp, body := do("POST", page, m.FormDataContentType(), &buf); resp.StatusCode != http.StatusSeeOther {
			t.Fatalf("save: %d %s", resp.StatusCode, body)
		}
	}
	save("save", nil)
	text := func(lang string) []byte {
		return []byte("\ufefflangue: " + lang + "\r\n\r\néquipe 1: Thé " + lang + "\r\ncourt 1: T " + lang + "\r\néquipe 2: Café " + lang + "\r\n\r\n[annonce]\r\nPerle (joyeuse): Yo !\r\nMarina: Salut.\r\n[début]\r\nPerle: C'est parti !\r\n" +
			"[victoire équipe 1]\r\nMarina: Le thé gagne.\r\n[victoire équipe 2]\r\nPerle: Le café gagne.\r\n")
	}
	save("save", map[string][]byte{"textes.txt": text("fr")}) // (one language alone, the others empty)
	f, err := w.fests.load(slug)
	if err != nil || f.Teams[0].Name["fr"] != "Thé fr" || f.Teams[0].Short["fr"] != "T fr" || len(f.Script["fr"]["Announce"]) != 2 || f.Special != "HAR" || f.Teams[1].Color != "#c6f432" {
		t.Fatalf("texts: %v %+v", err, f)
	}
	pic := func(c color.Color) []byte {
		im := image.NewRGBA(image.Rect(0, 0, 300, 300))
		for y := 60; y < 240; y++ {
			for x := 60; x < 240; x++ {
				im.Set(x, y, c)
			}
		}
		var b bytes.Buffer
		png.Encode(&b, im)
		return b.Bytes()
	}
	save("save", map[string][]byte{"en.txt": text("en"), "de.txt": text("de"), "t0_art.png": pic(color.RGBA{200, 40, 90, 255}), "t1_art.png": pic(color.RGBA{60, 160, 20, 255})})
	if f, _ = w.fests.load(slug); len(f.problems(nil)) != 0 || f.Teams[0].Name["fr"] != "Thé fr" || f.Teams[1].Name["de"] != "Café de" {
		t.Fatalf("not ready: %v %+v", f.problems(nil), f.Teams)
	}
	if w.fests.bcat != "" {
		save("build", nil)
		b, _ := os.ReadFile(w.fests.path(slug, "build.log"))
		if w.fests.built(slug) == nil {
			t.Fatalf("not built: %s", b)
		}
		t.Logf("built: %s", b)
	}
	if resp, _ = do("GET", page, "", nil); resp.StatusCode != 200 {
		t.Fatalf("page: %d", resp.StatusCode)
	}
}

func enNameOf(w *Web, slug string, team int, code string) string {
	f, err := w.fests.load(slug)
	if err != nil {
		return ""
	}
	return f.Teams[team].Name[code]
}

// A panic in a handler gives the lock back.
func TestFestivalLockAfterPanic(t *testing.T) {
	fs := newFestStore(t.TempDir(), "")
	func() {
		defer func() { recover() }()
		unlock := fs.lock()
		defer unlock()
		panic("test")
	}()
	if !fs.mu.TryLock() {
		t.Fatal("still locked")
	}
}
