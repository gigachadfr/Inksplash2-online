package main

// Discord friends: at each Discord sign-in, the player's Discord friends who have an account here become friends in the game.
// The sign-in asks for sdk.social_layer_presence (Discord's Social SDK, enabled on the application), which lets the server read
// the list with the player's token. Only matching accounts are used: neither the list nor the token is kept. A pair the players
// removed, or a request one of them declined, is not made again (friendGraph.Removed).
//
// INKSPLASH_DISCORD_FRIENDS=0 goes back to "identify" alone: without the Social SDK on the application, Discord refuses the
// whole sign-in.

import (
	"encoding/json"
	"fmt"
	"io"
	"log"
	"net/http"
	"os"
	"time"
)

func discordFriendsOn() bool { return os.Getenv("INKSPLASH_DISCORD_FRIENDS") != "0" }

func discordScope() string {
	if discordFriendsOn() {
		return "identify sdk.social_layer_presence"
	}
	return "identify"
}

// discordFriends: the user ids of the token owner's Discord friends.
func discordFriends(token string) ([]string, error) {
	req, err := http.NewRequest("GET", discordAPI+"/users/@me/relationships", nil)
	if err != nil {
		return nil, err
	}
	req.Header.Set("Authorization", "Bearer "+token)
	req.Header.Set("User-Agent", "DiscordBot (https://discord.com, 1.0)")
	resp, err := avatarHTTP.Do(req)
	if err != nil {
		return nil, err
	}
	defer resp.Body.Close()
	if resp.StatusCode != 200 {
		return nil, fmt.Errorf("HTTP %d", resp.StatusCode)
	}
	var rel []struct {
		ID   string `json:"id"`
		Type int    `json:"type"` // 1: friend (others: blocked, requests)
		User struct {
			ID string `json:"id"`
		} `json:"user"`
	}
	if err := json.NewDecoder(io.LimitReader(resp.Body, 16<<20)).Decode(&rel); err != nil {
		return nil, err
	}
	var out []string
	for _, r := range rel {
		id := r.User.ID
		if id == "" {
			id = r.ID
		}
		if r.Type == 1 && id != "" {
			out = append(out, id)
		}
	}
	return out, nil
}

// syncDiscordFriends never fails a sign-in: a problem is logged, and the next sign-in tries again.
func (w *Web) syncDiscordFriends(acc Account, token string) {
	if !discordFriendsOn() || token == "" {
		return
	}
	ids, err := discordFriends(token)
	if err != nil {
		log.Printf("[friends] pid %d: Discord friends: %v", acc.PID, err)
		return
	}
	byID := map[string]uint64{}
	for _, a := range w.store.All() {
		byID[a.DiscordID] = a.PID
	}
	var pids []uint64
	for _, id := range ids {
		if pid, ok := byID["discord:"+id]; ok {
			pids = append(pids, pid)
		}
	}
	n, err := w.graph.AddKnown(acc.PID, pids)
	if err != nil {
		log.Printf("[friends] save: %v", err)
	}
	log.Printf("[friends] pid %d: %d Discord friends play here, %d added", acc.PID, len(pids), n)
}

// AddKnown makes me and each of others friends, except the pairs undone by a player before. Returns how many were added.
func (g *friendGraph) AddKnown(me uint64, others []uint64) (int, error) {
	g.mu.Lock()
	defer g.mu.Unlock()
	n := 0
	for _, o := range others {
		if o == me || g.pairIndex(me, o) >= 0 || g.removedIndex(me, o) >= 0 ||
			g.countLocked(me) >= maxFriends || g.countLocked(o) >= maxFriends {
			continue
		}
		g.dropRequests(me, o)
		g.Pairs = append(g.Pairs, friendPair{me, o, time.Now().UTC()})
		n++
	}
	if n == 0 {
		return 0, nil
	}
	return n, g.saveLocked()
}

func (g *friendGraph) dropRequests(a, b uint64) {
	for _, p := range [2][2]uint64{{a, b}, {b, a}} {
		if i := g.reqIndex(p[0], p[1]); i >= 0 {
			g.Requests = append(g.Requests[:i], g.Requests[i+1:]...)
		}
	}
}

func (g *friendGraph) removedIndex(a, b uint64) int {
	for i, p := range g.Removed {
		if (p.A == a && p.B == b) || (p.A == b && p.B == a) {
			return i
		}
	}
	return -1
}

func (g *friendGraph) markRemoved(a, b uint64) {
	if g.removedIndex(a, b) < 0 {
		g.Removed = append(g.Removed, friendPair{a, b, time.Now().UTC()})
	}
}
