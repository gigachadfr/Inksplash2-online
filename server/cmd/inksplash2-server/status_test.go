package main

import "testing"

// The numbers of the site, the launcher and the bot: the players who signed in with Discord, not the test accounts
func TestStatusCountsPlayers(t *testing.T) {
	st, err := OpenStore(t.TempDir())
	if err != nil {
		t.Fatal(err)
	}
	for _, id := range []string{"discord:1", "discord:2", "local:bot", ""} {
		if _, err := st.Ensure(id, "A", ""); err != nil {
			t.Fatal(err)
		}
	}
	g, err := openFriendGraph(t.TempDir())
	if err != nil {
		t.Fatal(err)
	}
	w := &Web{store: st, graph: g, clientID: "1", secret: "s", baseURL: "https://x"}
	if n := w.status().Accounts; n != 2 {
		t.Fatalf("%d players counted, 2 signed in with Discord", n)
	}
	w.clientID = ""
	if n := w.status().Accounts; n != 4 {
		t.Fatalf("local server: %d players counted instead of 4", n)
	}
}
