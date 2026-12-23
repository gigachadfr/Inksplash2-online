package main

import (
	"net/http"
	"net/http/httptest"
	"testing"
)

func TestDiscordFriends(t *testing.T) {
	status := 200
	srv := httptest.NewServer(http.HandlerFunc(func(rw http.ResponseWriter, r *http.Request) {
		if r.URL.Path != "/users/@me/relationships" || r.Header.Get("Authorization") != "Bearer tok" {
			http.NotFound(rw, r)
			return
		}
		rw.WriteHeader(status)
		// 2, 3: friends here; 4: blocked; 99: no account; 5: friend given by "id" alone
		rw.Write([]byte(`[{"id":"2","type":1,"user":{"id":"2"}},{"id":"3","type":1,"user":{"id":"3"}},{"id":"4","type":2,"user":{"id":"4"}},{"id":"99","type":1,"user":{"id":"99"}},{"id":"5","type":1}]`))
	}))
	defer srv.Close()
	old := discordAPI
	discordAPI = srv.URL
	defer func() { discordAPI = old }()
	dir := t.TempDir()
	st, err := OpenStore(dir)
	if err != nil {
		t.Fatal(err)
	}
	g, err := openFriendGraph(dir)
	if err != nil {
		t.Fatal(err)
	}
	pid := map[string]uint64{}
	var me *Account
	for _, id := range []string{"1", "2", "3", "4", "5"} {
		a, err := st.Ensure("discord:"+id, "P"+id, "")
		if err != nil {
			t.Fatal(err)
		}
		pid[id] = a.PID
		if id == "1" {
			me = a
		}
	}
	w := &Web{store: st, graph: g}
	want := func(step string, ids ...string) {
		t.Helper()
		f := g.Friends(me.PID)
		if len(f) != len(ids) {
			t.Fatalf("%s: %d friends, want %d", step, len(f), len(ids))
		}
		for _, id := range ids {
			if _, ok := f[pid[id]]; !ok {
				t.Fatalf("%s: %s missing", step, id)
			}
		}
	}
	status = 403
	w.syncDiscordFriends(*me, "tok")
	want("refused")
	status = 200
	g.Request(pid["2"], me.PID)
	w.syncDiscordFriends(*me, "tok")
	want("first", "2", "3", "5")
	if in, out := g.Pending(me.PID); len(in)+len(out) != 0 {
		t.Fatal("request left between friends")
	}
	w.syncDiscordFriends(*me, "tok")
	want("again", "2", "3", "5")

	// removed by a player: stays removed, also after a restart
	if err := g.Remove(pid["3"], me.PID); err != nil {
		t.Fatal(err)
	}
	if g, err = openFriendGraph(dir); err != nil {
		t.Fatal(err)
	}
	w.graph = g
	w.syncDiscordFriends(*me, "tok")
	want("removed", "2", "5")

	// asked and accepted again: friends, and the mark is gone
	g.Request(me.PID, pid["3"])
	if err := g.Accept(pid["3"], me.PID); err != nil {
		t.Fatal(err)
	}
	if want("accepted", "2", "3", "5"); len(g.Removed) != 0 {
		t.Fatal("mark kept")
	}

	t.Setenv("INKSPLASH_DISCORD_FRIENDS", "0")
	if discordScope() != "identify" {
		t.Fatal("scope with the friends off")
	}
}

// Declining a request counts as a refusal; cancelling one's own does not.
func TestDeclinedNotAdded(t *testing.T) {
	g, _ := openFriendGraph(t.TempDir())
	g.Request(1, 2)
	g.Decline(1, 2) // cancelled
	g.Request(3, 1)
	g.Decline(1, 3) // refused
	if n, err := g.AddKnown(1, []uint64{1, 2, 3}); n != 1 || err != nil || !g.AreFriends(1, 2) || g.AreFriends(1, 3) {
		t.Fatalf("added %d, %v", n, err)
	}
	g.Remove(1, 2)
	g.Forget(1)
	if len(g.Removed) != 0 {
		t.Fatal("marks of a deleted account kept")
	}
}
