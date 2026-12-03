package main

import (
	"os"
	"path/filepath"
	"testing"
	"time"
)

func TestFriendGraph(t *testing.T) {
	dir := t.TempDir()
	g, err := openFriendGraph(dir)
	if err != nil {
		t.Fatal(err)
	}
	if _, err := g.Request(1, 1); err != errFriendSelf {
		t.Fatalf("self: %v", err)
	}
	if acc, err := g.Request(1, 2); acc || err != nil {
		t.Fatalf("request: %v %v", acc, err)
	}
	if _, err := g.Request(1, 2); err != errFriendPending {
		t.Fatalf("duplicate: %v", err)
	}
	if g.AreFriends(1, 2) {
		t.Fatal("friends before accepting")
	}
	if err := g.Accept(1, 2); err != errFriendNoReq { // (1 asked, 1 can't accept its own request)
		t.Fatalf("accept own: %v", err)
	}
	if err := g.Accept(2, 1); err != nil {
		t.Fatal(err)
	}
	if !g.AreFriends(2, 1) {
		t.Fatal("not friends after accept")
	}
	if _, err := g.Request(2, 1); err != errFriendAlready {
		t.Fatalf("already: %v", err)
	}
	// crossed requests: friends at once
	g.Request(3, 4)
	if acc, err := g.Request(4, 3); !acc || err != nil {
		t.Fatalf("crossed: %v %v", acc, err)
	}
	if in, out := g.Pending(3); len(in)+len(out) != 0 {
		t.Fatalf("pending left: %v %v", in, out)
	}
	g.Request(5, 1)
	if in, _ := g.Pending(1); len(in) != 1 || in[0].From != 5 {
		t.Fatalf("incoming: %v", in)
	}
	if err := g.Decline(1, 5); err != nil {
		t.Fatal(err)
	}
	if err := g.Remove(1, 2); err != nil || g.AreFriends(1, 2) {
		t.Fatalf("remove: %v", err)
	}
	// saved and read back
	g2, err := openFriendGraph(dir)
	if err != nil {
		t.Fatal(err)
	}
	if !g2.AreFriends(3, 4) || g2.AreFriends(1, 2) || len(g2.Requests) != 0 {
		t.Fatalf("reload: %+v", g2)
	}
	if f := g2.Friends(4); len(f) != 1 || f[3].IsZero() {
		t.Fatalf("friends of 4: %v", f)
	}
}

func TestFriendCode(t *testing.T) {
	s, err := OpenStore(t.TempDir())
	if err != nil {
		t.Fatal(err)
	}
	a, _ := s.Ensure("discord:42", "Inkling", "")
	c := s.FriendCode(a.PID)
	if len(c) != 12 || s.FriendCode(a.PID) != c {
		t.Fatalf("code %q", c)
	}
	f := FormatFriendCode(c)
	for _, in := range []string{f, c, c[0:4] + " " + c[4:8] + " " + c[8:], "sw-" + c} {
		p, ok := ParseFriendCode(in)
		if !ok || p != c {
			t.Fatalf("parse %q: %q %v", in, p, ok)
		}
	}
	if _, ok := ParseFriendCode("SW-12"); ok {
		t.Fatal("short code accepted")
	}
	if b := s.ByFriendCode(c); b == nil || b.PID != a.PID {
		t.Fatal("ByFriendCode")
	}
	if b := s.ByDiscord("42"); b == nil || b.PID != a.PID {
		t.Fatal("ByDiscord")
	}
}

// The real BCAT files (copies): INKSPLASH_TEST_BCAT=<dir with vsdata, coopdata, fesdata>, names optional.
func TestSchedule(t *testing.T) {
	dir := os.Getenv("INKSPLASH_TEST_BCAT")
	if dir == "" {
		t.Skip("INKSPLASH_TEST_BCAT not set")
	}
	data := t.TempDir()
	if n := os.Getenv("INKSPLASH_TEST_NAMES"); n != "" {
		b, _ := os.ReadFile(n)
		os.WriteFile(filepath.Join(data, "names.json"), b, 0o600)
	}
	s := newScheduler(dir, data)
	now := time.Date(2026, 12, 4, 13, 0, 0, 0, time.UTC)
	sc := s.Get(now)
	if len(sc.Turf) == 0 || len(sc.Turf[0].Stage) != 2 || !sc.Turf[0].Start.Before(now) {
		t.Fatalf("turf: %+v", sc.Turf)
	}
	if len(sc.Coop) == 0 || sc.Coop[0].End.Before(now) || len(sc.Coop[0].Weapons) != 4 {
		t.Fatalf("coop: %+v", sc.Coop)
	}
	if sc.Fest == nil || len(sc.Fest.Teams) != 2 || sc.Fest.Start.IsZero() {
		t.Fatalf("fest: %+v", sc.Fest)
	}
	t.Logf("turf %s: %s / %s", sc.Turf[0].Mode, sc.Turf[0].Stage[0].Name, sc.Turf[0].Stage[1].Name)
	t.Logf("coop %s -> %s: %s %v", sc.Coop[0].Start, sc.Coop[0].End, sc.Coop[0].Stage.Name, sc.Coop[0].Weapons)
	t.Logf("fest %d %s: %s (%s) vs %s (%s), %s", sc.Fest.ID, sc.Fest.State, sc.Fest.Teams[0].Name, sc.Fest.Teams[0].Color,
		sc.Fest.Teams[1].Name, sc.Fest.Teams[1].Color, sc.Fest.Mode)
}
