package main

import (
	"bytes"
	"crypto/rand"
	"encoding/binary"
	"io"
	"net/http"
	"net/http/httptest"
	"os"
	"path/filepath"
	"slices"
	"strings"
	"testing"
	"time"
)

func testKeys() *saveKeys { // (made up: the real table is not in the repository)
	k := &saveKeys{}
	b := make([]byte, 256)
	rand.Read(b)
	for i := range k {
		k[i] = binary.LittleEndian.Uint32(b[4*i:])
	}
	return k
}

const testShop = 138

// guardSave: a player with these weapons (and that many pieces of gear, the first `triples` of them with one bonus three times)
func guardSave(weapons, gear, triples int, rank int32, money, level uint32) saveBytes {
	b := saveBytes(make([]byte, saveBody))
	for i := 0; i < svWeaponN; i++ {
		b.set(svWeapon+i*svWeaponSize, svNone, svNone, svNone)
	}
	for i := 0; i < 3*svGearN; i++ {
		b.set(svGear+i*svGearSize, svNone)
	}
	for i := 0; i < testShop; i++ {
		b.set(svShop+12*i, uint32(svFirst+i), 1)
	}
	b.set(svShop+12*testShop, svNone)
	for i := 0; i < weapons; i++ {
		b.set(svWeapon+i*svWeaponSize, uint32(svFirst+i), 2, 3, 500)
		b.set(svShop+12*i+4, 0x1010001)
	}
	copy(b[svHeld:], b[svWeapon+(weapons-1)*svWeaponSize:][:16])
	for i := 0; i < gear; i++ {
		b.set(svGear+(i%3*svGearN+i/3)*svGearSize, uint32(1000+i), 4, 4, 5, 1, 2, 3, 77)
		if i < triples {
			b.set(svGear+(i%3*svGearN+i/3)*svGearSize+16, 9, 9, 9)
		}
	}
	for i := 0; i < 4; i++ {
		b.setRank(i, rank)
	}
	b.set(svMoney, money, 3)
	b.set(svLevel, level, 0, 0)
	return b
}

func guardServer(t *testing.T) (*Web, *httptest.Server, map[string]string, func(name, body string) (int, string)) {
	w, s, c := appServer(t)
	w.guard.keys = testKeys()
	toks := map[string]string{}
	for _, n := range []string{"Ana", "Bob"} {
		a, err := w.store.CheckCredential(c[n])
		if err != nil {
			t.Fatal(err)
		}
		toks[n] = w.store.IssueToken(a, time.Hour)
	}
	return w, s, c, func(name, body string) (int, string) {
		r, _ := http.NewRequest("POST", s.URL+"/api/save/guard", strings.NewReader(body))
		r.Header.Set("Authorization", "Bearer "+toks[name])
		a, err := http.DefaultClient.Do(r)
		if err != nil {
			t.Fatal(err)
		}
		defer a.Body.Close()
		b, _ := io.ReadAll(a.Body)
		return a.StatusCode, string(b)
	}
}

func shutSave(k *saveKeys, b saveBytes) []byte {
	f := make([]byte, saveDatSize)
	f[0] = 8
	rand.Read(f[len(f)-48:])
	return k.shut(b, f)
}

func TestSaveCodec(t *testing.T) {
	k := testKeys()
	for i := 0; i < 20; i++ {
		b := guardSave(1+i, i, 0, -1, uint32(i), 1)
		f := shutSave(k, b)
		d, err := k.open(f)
		if err != nil || !bytes.Equal(d, b) {
			t.Fatal(i, err)
		}
		f[5000+i*777] ^= 1
		if _, err := k.open(f); err == nil {
			t.Fatal("a changed byte went through")
		}
	}
}

func TestSaveGuard(t *testing.T) {
	w, _, _, post := guardServer(t)
	k := w.guard.keys
	send := func(who string, b saveBytes) (string, saveBytes, string) { // like the game's start
		f := shutSave(k, slices.Clone(b))
		sha := shaOf(f)
		if _, a := post(who, "check "+sha+"\n"); a != "send\n" {
			return strings.TrimSpace(a), b, sha
		}
		code, a := post(who, "file "+sha+"\n"+string(f))
		line, rest, _ := strings.Cut(a, "\n")
		if code != 200 {
			t.Fatal(code, a)
		}
		if line == "ok" {
			return line, b, sha
		}
		d, err := k.open([]byte(rest))
		if err != nil {
			t.Fatal(line, err)
		}
		if _, a := post(who, "check "+shaOf([]byte(rest))+"\n"); a != "ok\n" {
			t.Fatal("the put-right save is not known: " + a)
		}
		if _, a := post(who, "check "+sha+"\n"); a != "send\n" {
			t.Fatal("the edited save is known: " + a)
		}
		return line, d, shaOf([]byte(rest))
	}
	same := func(a, b saveBytes, but ...[2]int) { // the rest of the save is untouched
		t.Helper()
		for i := range a {
			if a[i] != b[i] && !slices.ContainsFunc(but, func(r [2]int) bool { return i >= r[0] && i < r[1] }) {
				t.Fatalf("%#x changed", i)
			}
		}
	}
	// a normal player; then the ways to a save nobody knows
	if a, _, _ := send("Ana", guardSave(9, 40, 1, 3, 50000, 7)); a != "ok" {
		t.Fatal(a)
	}
	if a, _, _ := send("Ana", guardSave(19, 60, 2, 9, 900000, 12)); a != "ok" { // (a long time offline)
		t.Fatal(a)
	}
	if a, _, _ := send("Ana", guardSave(5, 20, 0, 1, 100, 3)); a != "ok" { // (an old backup)
		t.Fatal(a)
	}
	if a, _, _ := send("Ana", guardSave(21, 60, 2, 9, 900000, 12)); a != "ok" { // (and the newest again: what was once had stays had)
		t.Fatal(a)
	}
	// edited: only what is too much goes back
	e := guardSave(testShop, 300, 290, rankX, 9999999, 98)
	a, d, _ := send("Ana", e)
	f := d.facts()
	if !strings.HasPrefix(a, "fixed weapons 117, gear 288, rank 0,") || len(f.Weapons) != 21 || len(f.Triples) != 2 || f.Ranks != [4]int32{9, 9, 9, 9} || f.Money != 900000 || f.Level != 12 || f.Gear != 300 {
		t.Fatal(a, f)
	}
	same(e, d, [2]int{svHeld, svWorn}, [2]int{svGear, svGear + 3*svGearN*svGearSize}, [2]int{svMoney, svMoney + 4}, [2]int{svLevel, svPower + 64}, [2]int{svShop, svShop + 12*testShop})
	if d.u(svHeld) != svFirst || d.u(svShop+12*130+4) != 1 || d.u(svShop+12*5+4) != 0x1010001 {
		t.Fatal("weapon in hand / shop")
	}
	// only bonuses
	if a, d, _ := send("Ana", guardSave(21, 60, 12, 9, 900000, 12)); a != "fixed gear 10" || len(d.weapons()) != 21 {
		t.Fatal(a)
	}
	// the first save of an account: only beyond doubt. All that the level offers is not all there is
	if a, _, _ := send("Bob", guardSave(testShop-1, 40, 1, 12, 9999999, 60)); a != "ok" {
		t.Fatal(a)
	}
	os.Remove(w.guard.path(guardPID(t, w, "Bob")))
	a, d, _ = send("Bob", e)
	if f := d.facts(); !strings.HasPrefix(a, "fixed weapons 137, gear 290, rank 0") || len(f.Weapons) != 1 || len(f.Triples) != 0 || f.Ranks != [4]int32{-1, -1, -1, -1} || f.Money != 9999999 || f.Level != 98 {
		t.Fatal(a, f)
	}
	same(e, d, [2]int{svHeld, svWorn}, [2]int{svGear, svGear + 3*svGearN*svGearSize}, [2]int{svRank, svPower + 64}, [2]int{svShop, svShop + 12*testShop})
	// what the game writes: known when it comes from a known one
	_, _, known := send("Bob", d)
	n1, n2 := strings.Repeat("1a", 32), strings.Repeat("2b", 32)
	for _, x := range [][2]string{{"seal " + n2 + " " + n1, "unknown\n"}, {"seal " + n1 + " " + known, "ok\n"}, {"seal " + n2 + " " + n1, "ok\n"}, {"check " + n2, "ok\n"}} {
		if _, a := post("Bob", x[0]+"\n"); a != x[1] {
			t.Fatal(x, a)
		}
	}
	if _, a := post("Ana", "check "+n2+"\n"); a != "send\n" {
		t.Fatal("known to somebody else")
	}
	// nonsense
	for _, x := range []string{"", "check\n", "check xyz\n", "file " + n1 + "\nabc", "seal " + n1 + "\n", "other " + n1 + "\n"} {
		if c, _ := post("Ana", x); c != 400 {
			t.Error(x, c)
		}
	}
	// old facts: the game is asked for the file, without waiting
	pid := guardPID(t, w, "Bob")
	g := w.guard.load(pid)
	g.At = g.At.Add(-48 * time.Hour)
	w.guard.store(pid, g)
	if _, a := post("Bob", "check "+n2+"\n"); a != "ok send\n" {
		t.Fatal(a)
	}
	// without the keys: nothing happens
	w.guard.keys = nil
	if _, a := post("Ana", "check "+n1+"\n"); a != "ok\n" {
		t.Fatal(a)
	}
}

func guardPID(t *testing.T, w *Web, name string) uint64 {
	for pid := uint64(1000); pid < 1100; pid++ {
		if a := w.store.ByPID(pid); a != nil && a.Name == name {
			return a.PID
		}
	}
	t.Fatal("no " + name)
	return 0
}

func TestSaveGuardUpload(t *testing.T) { // an old game: the launcher's copy is what the server sees
	w, s, c, _ := guardServer(t)
	k := w.guard.keys
	put := func(b saveBytes, from string) (int, map[string]any) {
		code, a, _ := ask(t, s, c["Ana"], "PUT", "/api/app/save", string(testSave(shutSave(k, b), "amiibo/a.bin")), "If-Match", from)
		return code, a
	}
	if code, a := put(guardSave(5, 20, 0, -1, 100, 3), "0"); code != 200 || a["rev"].(float64) != 1 {
		t.Fatal(code, a)
	}
	if code, a := put(guardSave(testShop, 300, 290, rankX, 9999999, 98), "1"); code != 200 || a["rev"].(float64) != 2 {
		t.Fatal(code, a)
	}
	pid := guardPID(t, w, "Ana")
	v := w.saves.versions(pid)
	if len(v) != 2 || v[0].Rev != 3 || v[1].Rev != 1 {
		t.Fatalf("%+v", v)
	}
	if _, err := os.Stat(filepath.Join(filepath.Dir(w.saves.dir), "saves-edited", filepath.Base(filepath.Dir(w.saves.path(pid, "x"))), "2.sav")); err != nil {
		t.Fatal(err)
	}
	b, _ := os.ReadFile(w.saves.path(pid, "3.sav"))
	if err := checkSave(b); err != nil || !bytes.Contains(b, []byte("amiibo/a.bin")) {
		t.Fatal(err)
	}
	dat, _ := packedSave(b)
	d, err := k.open(dat)
	if err != nil || len(saveBytes(d).weapons()) != 5 {
		t.Fatal(err)
	}
	if code, a := put(guardSave(6, 21, 0, 0, 300, 3), "3"); code != 200 || a["rev"].(float64) != 4 {
		t.Fatal(code, a)
	}
}
