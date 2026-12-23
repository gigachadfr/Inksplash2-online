package main

// Friend lists: requests and accepted pairs, in <data>/friends.json. The game's friend list (GET /api/friends) holds only
// accepted friends; the Discord bot (internal.go) and the website send, accept, decline and remove. Each account gets a
// friend code (SW-1234-5678-9012) the first time it is asked for, to add someone without Discord.

import (
	"crypto/rand"
	"encoding/binary"
	"encoding/json"
	"errors"
	"fmt"
	"os"
	"path/filepath"
	"sort"
	"strings"
	"sync"
	"time"
)

const maxPendingRequests = 50
const maxFriends = 300 // (the console's limit)

type friendReq struct {
	From uint64    `json:"from"`
	To   uint64    `json:"to"`
	At   time.Time `json:"at"`
}

type friendPair struct {
	A     uint64    `json:"a"`
	B     uint64    `json:"b"`
	Since time.Time `json:"since"`
}

type friendGraph struct {
	mu       sync.Mutex
	path     string
	Pairs    []friendPair `json:"pairs"`
	Requests []friendReq  `json:"requests"`
	Removed  []friendPair `json:"removed,omitempty"` // undone by a player: not added again from Discord
}

// (French: the bot's replies; the website shows friendErrText's translation)
var (
	errFriendSelf     = errors.New("c'est toi")
	errFriendAlready  = errors.New("vous êtes déjà amis")
	errFriendPending  = errors.New("demande déjà envoyée")
	errFriendTooMany  = errors.New("trop de demandes en attente")
	errFriendFull     = errors.New("liste d'amis pleine")
	errFriendNoReq    = errors.New("aucune demande de ce joueur")
	errFriendNotFound = errors.New("pas dans tes amis")
	errFriendUnknown  = errors.New("joueur introuvable (il doit s'être connecté une fois au serveur)")
)

func openFriendGraph(dir string) (*friendGraph, error) {
	g := &friendGraph{path: filepath.Join(dir, "friends.json")}
	b, err := os.ReadFile(g.path)
	if err == nil {
		if err := json.Unmarshal(b, g); err != nil {
			return nil, fmt.Errorf("friends.json: %w", err)
		}
	} else if !os.IsNotExist(err) {
		return nil, err
	}
	return g, nil
}

func (g *friendGraph) saveLocked() error {
	b, _ := json.MarshalIndent(g, "", " ")
	tmp := g.path + ".tmp"
	if err := os.WriteFile(tmp, b, 0o600); err != nil {
		return err
	}
	return os.Rename(tmp, g.path)
}

func (g *friendGraph) pairIndex(a, b uint64) int {
	for i, p := range g.Pairs {
		if (p.A == a && p.B == b) || (p.A == b && p.B == a) {
			return i
		}
	}
	return -1
}

func (g *friendGraph) reqIndex(from, to uint64) int {
	for i, r := range g.Requests {
		if r.From == from && r.To == to {
			return i
		}
	}
	return -1
}

func (g *friendGraph) countLocked(pid uint64) int {
	n := 0
	for _, p := range g.Pairs {
		if p.A == pid || p.B == pid {
			n++
		}
	}
	return n
}

// Request: from asks to. If to had already asked from, they become friends at once ("accepted").
func (g *friendGraph) Request(from, to uint64) (accepted bool, err error) {
	if from == to {
		return false, errFriendSelf
	}
	g.mu.Lock()
	defer g.mu.Unlock()
	if g.pairIndex(from, to) >= 0 {
		return false, errFriendAlready
	}
	if i := g.reqIndex(to, from); i >= 0 {
		return true, g.acceptLocked(to, from, i)
	}
	if g.reqIndex(from, to) >= 0 {
		return false, errFriendPending
	}
	out := 0
	for _, r := range g.Requests {
		if r.From == from {
			out++
		}
	}
	if out >= maxPendingRequests {
		return false, errFriendTooMany
	}
	if g.countLocked(from) >= maxFriends {
		return false, errFriendFull
	}
	g.Requests = append(g.Requests, friendReq{from, to, time.Now().UTC()})
	return false, g.saveLocked()
}

func (g *friendGraph) acceptLocked(from, to uint64, i int) error {
	if g.countLocked(from) >= maxFriends || g.countLocked(to) >= maxFriends {
		return errFriendFull
	}
	if j := g.removedIndex(from, to); j >= 0 {
		g.Removed = append(g.Removed[:j], g.Removed[j+1:]...)
	}
	g.Requests = append(g.Requests[:i], g.Requests[i+1:]...)
	if j := g.reqIndex(to, from); j >= 0 {
		g.Requests = append(g.Requests[:j], g.Requests[j+1:]...)
	}
	g.Pairs = append(g.Pairs, friendPair{from, to, time.Now().UTC()})
	return g.saveLocked()
}

// Accept: me accepts the request from.
func (g *friendGraph) Accept(me, from uint64) error {
	g.mu.Lock()
	defer g.mu.Unlock()
	i := g.reqIndex(from, me)
	if i < 0 {
		return errFriendNoReq
	}
	return g.acceptLocked(from, me, i)
}

// Decline: me refuses the request from (or cancels its own request to from).
func (g *friendGraph) Decline(me, other uint64) error {
	g.mu.Lock()
	defer g.mu.Unlock()
	i := g.reqIndex(other, me)
	if i >= 0 {
		g.markRemoved(me, other)
	} else {
		i = g.reqIndex(me, other)
	}
	if i < 0 {
		return errFriendNoReq
	}
	g.Requests = append(g.Requests[:i], g.Requests[i+1:]...)
	return g.saveLocked()
}

func (g *friendGraph) Remove(me, other uint64) error {
	g.mu.Lock()
	defer g.mu.Unlock()
	i := g.pairIndex(me, other)
	if i < 0 {
		return errFriendNotFound
	}
	g.Pairs = append(g.Pairs[:i], g.Pairs[i+1:]...)
	g.markRemoved(me, other)
	return g.saveLocked()
}

func (g *friendGraph) AreFriends(a, b uint64) bool {
	g.mu.Lock()
	defer g.mu.Unlock()
	return g.pairIndex(a, b) >= 0
}

// Friends of pid, with the date each pair was made.
func (g *friendGraph) Friends(pid uint64) map[uint64]time.Time {
	g.mu.Lock()
	defer g.mu.Unlock()
	out := map[uint64]time.Time{}
	for _, p := range g.Pairs {
		if p.A == pid {
			out[p.B] = p.Since
		} else if p.B == pid {
			out[p.A] = p.Since
		}
	}
	return out
}

// Pending: requests received by pid (in) and sent by pid (out), oldest first.
func (g *friendGraph) Pending(pid uint64) (in, out []friendReq) {
	g.mu.Lock()
	defer g.mu.Unlock()
	for _, r := range g.Requests {
		if r.To == pid {
			in = append(in, r)
		} else if r.From == pid {
			out = append(out, r)
		}
	}
	return
}

// Forget: an account removed from the server loses its pairs and requests.
func (g *friendGraph) Forget(pid uint64) error {
	g.mu.Lock()
	defer g.mu.Unlock()
	pairs := g.Pairs[:0]
	for _, p := range g.Pairs {
		if p.A != pid && p.B != pid {
			pairs = append(pairs, p)
		}
	}
	g.Pairs = pairs
	removed := g.Removed[:0]
	for _, p := range g.Removed {
		if p.A != pid && p.B != pid {
			removed = append(removed, p)
		}
	}
	g.Removed = removed
	reqs := g.Requests[:0]
	for _, r := range g.Requests {
		if r.From != pid && r.To != pid {
			reqs = append(reqs, r)
		}
	}
	g.Requests = reqs
	return g.saveLocked()
}

// AllFriends: every pair of the given players becomes friends (the "friends-all" command, for the switch from
// "everyone is a friend").
func (g *friendGraph) AllFriends(pids []uint64) (int, error) {
	g.mu.Lock()
	defer g.mu.Unlock()
	n := 0
	for i := range pids {
		for j := i + 1; j < len(pids); j++ {
			if g.pairIndex(pids[i], pids[j]) < 0 {
				g.Pairs = append(g.Pairs, friendPair{pids[i], pids[j], time.Now().UTC()})
				n++
			}
		}
	}
	return n, g.saveLocked()
}

// ---- friend codes

// FormatFriendCode: "123456789012" -> "SW-1234-5678-9012"
func FormatFriendCode(c string) string {
	if len(c) != 12 {
		return c
	}
	return "SW-" + c[0:4] + "-" + c[4:8] + "-" + c[8:12]
}

// ParseFriendCode accepts "SW-1234-5678-9012", "1234 5678 9012", "123456789012".
func ParseFriendCode(s string) (string, bool) {
	s = strings.TrimPrefix(strings.ToUpper(strings.TrimSpace(s)), "SW")
	var d strings.Builder
	for _, c := range s {
		switch {
		case c >= '0' && c <= '9':
			d.WriteRune(c)
		case c == '-' || c == ' ':
		default:
			return "", false
		}
	}
	if d.Len() != 12 {
		return "", false
	}
	return d.String(), true
}

// FriendCode returns the account's code, making one the first time.
func (s *Store) FriendCode(pid uint64) string {
	s.mu.Lock()
	defer s.mu.Unlock()
	var acc *Account
	used := map[string]bool{}
	for _, a := range s.byNSA {
		if a.PID == pid {
			acc = a
		}
		if a.FriendCode != "" {
			used[a.FriendCode] = true
		}
	}
	if acc == nil {
		return ""
	}
	if acc.FriendCode == "" {
		for {
			var b [8]byte
			rand.Read(b[:])
			c := fmt.Sprintf("%012d", binary.LittleEndian.Uint64(b[:])%1_000_000_000_000)
			if !used[c] && c[0] != '0' {
				acc.FriendCode = c
				break
			}
		}
		s.saveLocked()
	}
	return acc.FriendCode
}

func (s *Store) ByFriendCode(code string) *Account {
	s.mu.Lock()
	defer s.mu.Unlock()
	for _, a := range s.byNSA {
		if a.FriendCode == code {
			c := *a
			return &c
		}
	}
	return nil
}

// ByDiscord: the account of a Discord user id (the bot's interactions).
func (s *Store) ByDiscord(id string) *Account {
	s.mu.Lock()
	defer s.mu.Unlock()
	for _, a := range s.byNSA {
		if a.DiscordID == "discord:"+id {
			c := *a
			return &c
		}
	}
	return nil
}

// sortedPIDs: map keys in order (stable output).
func sortedPIDs[V any](m map[uint64]V) []uint64 {
	out := make([]uint64, 0, len(m))
	for k := range m {
		out = append(out, k)
	}
	sort.Slice(out, func(i, j int) bool { return out[i] < out[j] })
	return out
}
