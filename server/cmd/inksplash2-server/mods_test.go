package main

import (
	"archive/zip"
	"bytes"
	"encoding/binary"
	"encoding/json"
	"fmt"
	"image"
	"image/png"
	"io"
	"net/http"
	"os"
	"path/filepath"
	"strings"
	"testing"
	"time"
)

func testQOA(samples uint32, ch int) []byte {
	b := binary.BigEndian.AppendUint32([]byte("qoaf"), samples)
	for left := samples; left > 0; {
		n := min(left, 5120)
		size := 8 + 16*ch + 8*ch*int((n+19)/20)
		f := make([]byte, size)
		f[0], f[2], f[3] = byte(ch), 0x7d, 0x00 // 32000 Hz
		binary.BigEndian.PutUint16(f[4:], uint16(n))
		binary.BigEndian.PutUint16(f[6:], uint16(size))
		b = append(b, f...)
		left -= n
	}
	return b
}

type testPart struct {
	name string
	data []byte
}

func testMod(id, name, sounds string, method uint16, more ...testPart) string {
	var o bytes.Buffer
	z := zip.NewWriter(&o)
	parts := append([]testPart{{"mod.json", []byte(`{"format":1,"kind":"audio","id":"` + id + `","name":"` + name + `","author":"The King","description":"Hi\u202e","sounds":[` + sounds + `]}`)},
		{"sounds/0.qoa", testQOA(12000, 2)}}, more...)
	for _, p := range parts {
		w, _ := z.CreateHeader(&zip.FileHeader{Name: p.name, Method: method})
		w.Write(p.data)
	}
	z.Close()
	return o.String()
}

func TestMods(t *testing.T) {
	t.Setenv("INKSPLASH_ADMINS", "3") // Zoe
	w, s, c := appServer(t)
	const id, one = "00112233445566aa", `{"name":"STRM_Lobby","file":"sounds/0.qoa","gain":1.5,"loop_start":10,"loop_end":9000}`
	good := testMod(id, "Jazz", one, zip.Store)
	for name, bad := range map[string]string{
		"empty": "", "no zip": strings.Repeat("x", 500), "packed": testMod(id, "Jazz", one, zip.Deflate), "no sound": testMod(id, "Jazz", "", zip.Store),
		"id": testMod("../../../../etc", "Jazz", one, zip.Store), "no name": testMod(id, " ", one, zip.Store),
		"missing": testMod(id, "Jazz", `{"name":"A","file":"sounds/9.qoa"}`, zip.Store), "twice": testMod(id, "Jazz", one+","+one, zip.Store),
		"name of a path": testMod(id, "Jazz", `{"name":"../A","file":"sounds/0.qoa"}`, zip.Store),
		"not qoa":        testMod(id, "Jazz", `{"name":"A","file":"a.wav"}`, zip.Store, testPart{"a.wav", []byte("RIFF....WAVEfmt data")}),
		"cut qoa":        testMod(id, "Jazz", `{"name":"A","file":"a.qoa"}`, zip.Store, testPart{"a.qoa", testQOA(12000, 2)[:3000]}),
		"long qoa":       testMod(id, "Jazz", `{"name":"A","file":"a.qoa"}`, zip.Store, testPart{"a.qoa", append(testQOA(12000, 2), 0)}),
		"picture":        testMod(id, "Jazz", one, zip.Store, testPart{"icon.png", []byte("not a picture")}),
	} {
		if code, _, _ := ask(t, s, c["Ana"], "PUT", "/api/app/mods", bad); code != 400 {
			t.Errorf("%s: %d, not 400", name, code)
		}
	}
	if code, _, _ := ask(t, s, "", "PUT", "/api/app/mods", good); code != 401 {
		t.Errorf("without an account: %d", code)
	}
	if code, _, _ := ask(t, s, c["Ana"], "PUT", "/api/app/mods", strings.Repeat("x", modMaxBytes+1)); code != 413 {
		t.Errorf("too large: %d", code)
	}
	var pic bytes.Buffer
	png.Encode(&pic, image.NewRGBA(image.Rect(0, 0, 64, 64)))
	good = testMod(id, "Jazz", one, zip.Store, testPart{"icon.png", pic.Bytes()}, testPart{"secret.exe", []byte("MZ-something-else")})
	if code, a, _ := ask(t, s, c["Ana"], "PUT", "/api/app/mods", good); code != 200 || a["state"] != "wait" {
		t.Fatalf("sent: %d %v", code, a)
	}
	get := func(who, path string) (int, []byte) {
		req, _ := http.NewRequest("GET", s.URL+path, nil)
		req.Header.Set("X-Inksplash-Credential", c[who])
		r, err := http.DefaultClient.Do(req)
		if err != nil {
			t.Fatal(err)
		}
		defer r.Body.Close()
		b, _ := io.ReadAll(r.Body)
		return r.StatusCode, b
	}
	list := func(who string) (live, mine []any, all map[string]any) {
		_, all, _ = ask(t, s, c[who], "GET", "/api/app/mods", "")
		return all["mods"].([]any), all["mine"].([]any), all
	}
	// it waits: its author alone has it
	if live, mine, a := list("Bob"); len(live) != 0 || len(mine) != 0 || a["waiting"] != nil {
		t.Fatalf("Bob sees it: %v", a)
	}
	if _, mine, _ := list("Ana"); len(mine) != 1 || mine[0].(map[string]any)["state"] != "wait" {
		t.Fatalf("Ana: %v", mine)
	}
	if _, _, a := list("Zoe"); a["waiting"].(float64) != 1 {
		t.Fatalf("administrator: %v", a)
	}
	if code, _ := get("Bob", "/api/app/mods/"+id+"/file"); code != 404 {
		t.Errorf("Bob takes one that waits: %d", code)
	}
	if code, _ := get("Bob", "/api/app/mods/"+id+"/icon"); code != 404 {
		t.Errorf("Bob sees the picture of one that waits: %d", code)
	}
	if code, _ := get("Ana", "/api/app/mods/"+id+"/file"); code != 200 {
		t.Errorf("Ana takes hers: %d", code)
	}
	if code, _, _ := ask(t, s, c["Bob"], "PUT", "/api/app/mods", testMod(id, "Mine now", one, zip.Store)); code != 409 {
		t.Errorf("somebody else's id: %d", code)
	}
	if code, _, _ := ask(t, s, c["Bob"], "DELETE", "/api/app/mods/"+id, ""); code != 404 {
		t.Errorf("Bob takes Ana's away: %d", code)
	}
	if w.mods.decide(id, 7, true, "", time.Now()) == nil {
		t.Error("another version than the one listened to was accepted")
	}
	if err := w.mods.decide(id, 1, true, "", time.Now()); err != nil {
		t.Fatal(err)
	}
	live, _, _ := list("Bob")
	if len(live) != 1 {
		t.Fatalf("accepted: %v", live)
	}
	if m := live[0].(map[string]any); m["name"] != "Jazz" || m["by"] != "Ana" || m["about"] != "Hi" || m["icon"] != true || m["state"] != nil {
		t.Fatalf("accepted: %v", m)
	}
	code, b := get("Bob", "/api/app/mods/"+id+"/file")
	get("Bob", "/api/app/mods/"+id+"/file")
	m, err := readMod(b)
	if code != 200 || err != nil || m.Author != "Ana" || m.Version != "1" || m.Sounds[0].Gain != 1.5 || m.Sounds[0].LoopEnd != 9000 || !bytes.Equal(m.files[0], testQOA(12000, 2)) {
		t.Fatalf("the file: %d %v %+v", code, err, m)
	}
	if bytes.Contains(b, []byte("something-else")) || bytes.Contains(b, []byte("King")) {
		t.Error("what was not checked is still in the file")
	}
	if live, _, _ = list("Bob"); live[0].(map[string]any)["downloads"].(float64) != 1 {
		t.Errorf("downloads: %v", live[0])
	}
	if code, _, _ := ask(t, s, c["Bob"], "POST", "/api/app/mods/"+id+"/report", `{"text":"too loud"}`); code != 200 || len(w.mods.get(id).Reports) != 1 {
		t.Errorf("report: %d", code)
	}
	// a new version: the old one stays until it is accepted; refused: it stays
	if code, a, _ := ask(t, s, c["Ana"], "PUT", "/api/app/mods", testMod(id, "Jazz 2", one, zip.Store)); code != 200 || a["rev"].(float64) != 2 {
		t.Fatalf("version 2: %d %v", code, a)
	}
	if live, _, _ = list("Bob"); live[0].(map[string]any)["name"] != "Jazz" {
		t.Error("version 2 shows before it is accepted")
	}
	w.mods.decide(id, 2, false, "too loud", time.Now())
	live, _, _ = list("Bob")
	_, mine, _ := list("Ana")
	if len(live) != 1 || mine[0].(map[string]any)["why"] != "too loud" || mine[0].(map[string]any)["state"] != "refused" {
		t.Errorf("refused: %v %v", live, mine)
	}
	if _, f, _ := ask(t, s, c["Ana"], "GET", "/api/app/feed", ""); f["mods"].(map[string]any)["mine"].(map[string]any)[id] != "refused 2 Jazz 2" {
		t.Errorf("feed: %v", f["mods"])
	}
	if f, _ := filepath.Glob(filepath.Join(w.mods.dir, id, "*.inkmod")); len(f) != 1 {
		t.Errorf("files kept: %v", f)
	}
	// the server starts again
	if again := openMods(w.mods.dir); again.get(id) == nil || again.get(id).Live.Rev != 1 || again.get(id).Downloads != 1 {
		t.Error("not read again")
	}
	if code, _, _ := ask(t, s, c["Ana"], "DELETE", "/api/app/mods/"+id, ""); code != 200 {
		t.Errorf("take away: %d", code)
	}
	if _, err := os.Stat(filepath.Join(w.mods.dir, id)); err == nil {
		t.Error("its folder stays")
	}
	// not too many in a day
	last := 0
	for i := 0; i < modsPerDay+1; i++ {
		b, _ := json.Marshal(i)
		last, _, _ = ask(t, s, c["Bob"], "PUT", "/api/app/mods", testMod("00000000000000a"+string("0123456789abcdef"[i]), "Mod "+string(b), one, zip.Store))
	}
	if last != 429 {
		t.Errorf("one too many: %d", last)
	}
	// the administrators' page is theirs
	r, _ := http.Get(s.URL + "/admin/mods")
	page, _ := io.ReadAll(r.Body)
	r.Body.Close()
	if bytes.Contains(page, []byte("envoyés par les joueurs")) {
		t.Error("/admin/mods without an account")
	}
	if r, _ := http.Get(s.URL + "/admin/mods/" + id + "/1/file"); strings.HasPrefix(r.Header.Get("Content-Type"), "application/octet") {
		t.Error("an administrator's file without an account")
	}
}

// several sounds of the game replaced by one file: it is read, kept and given once
func TestModSharedFile(t *testing.T) {
	var l []string
	for i := range 300 {
		l = append(l, fmt.Sprintf(`{"name":"S%d","file":"sounds/0.qoa","gain":%d,"loop_start":0,"loop_end":%d}`, i, i%4, 9000+i))
	}
	l = append(l, `{"name":"Other","file":"b.qoa","gain":1}`)
	b := []byte(testMod("00112233445566bb", "Same", strings.Join(l, ","), zip.Store, testPart{"b.qoa", testQOA(5000, 1)}))
	m, err := readMod(b)
	if err != nil || len(m.files) != 2 || len(m.Sounds) != 301 {
		t.Fatalf("read: %v", err)
	}
	out := m.write()
	if len(out) > len(b)+2000 {
		t.Errorf("%d bytes became %d", len(b), len(out))
	}
	n, err := readMod(out)
	if err != nil || len(n.files) != 2 || !bytes.Equal(n.files[1], testQOA(5000, 1)) || n.uses[299] != 0 || n.uses[300] != 1 || n.Sounds[7].Gain != 3 || n.Sounds[7].LoopEnd != 9007 || n.Sounds[300].Seconds != 0.16 {
		t.Fatalf("written: %v %+v", err, n.Sounds[300])
	}
}
