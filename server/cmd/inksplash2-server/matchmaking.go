package main

import (
	"io"
	"log"
	"net/http"
	"os"
	"slices"
	"strconv"
	"strings"
	"sync"
	"sync/atomic"
	"time"

	"inksplash2/server/nex"
	"inksplash2/server/prudp"
)

const (
	protoNotification       = 14
	protoMatchMaking        = 21
	protoMatchMakingExt     = 50
	protoMatchmakeExtension = 109

	notifParticipant         = 3001
	notifParticipationCancel = 3002
	notifDisconnected        = 3007
	notifEnded               = 3008
	notifOwnerChanged        = 4000
	gatherVerbose            = 0x400 // GatheringFlags.VerboseParticipants
	gatherVerboseEx          = 0x800 // GatheringFlags.VerboseParticipantsEx
	notifUnregistered        = 109000
	notifHostChanged         = 110000
)

// Session is a matchmake session (NEX 4.0 MatchmakeSession, Gathering).
type Session struct {
	ID                uint32
	Owner, Host       uint64
	MinP, MaxP        uint16
	Policy, PolicyArg uint32
	Flags, State      uint32
	Description       string
	GameMode          uint32
	Attribs           []uint32
	Open              bool
	SystemType        uint32
	AppBuffer         []byte
	ProgressScore     uint8
	SessionKey        []byte
	Option0           uint32
	ParamVer          uint8
	Param             []byte // MatchmakeParam (raw)
	Started           uint64
	UserPassword      string
	ReferGID          uint32
	UserPwEnabled     bool
	SystemPwEnabled   bool
	SystemPassword    string
	Codeword          string
	Participants      []uint64
	Created           time.Time
	Opened            bool      // its host opened it at least once (a new versus session starts closed: awaitOpening)
	Camp              uint32    // Splatfest versus session: attribute 3 when it was created (campMatches)
	Auto              bool      // made by a search, not by a player who opens a room (crossinput.go)
	Over              time.Time // its battle has just ended, it opens again soon (inBattle)
}

type matchmaker struct {
	mu       sync.Mutex
	next     uint32
	sessions map[uint32]*Session
}

var notifCall atomic.Uint32

func readSession(r *nex.Reader) *Session {
	s := &Session{}
	_, g := r.Struct()
	s.ID, s.Owner, s.Host = g.U32(), g.PID(), g.PID()
	s.MinP, s.MaxP = g.U16(), g.U16()
	s.Policy, s.PolicyArg, s.Flags, s.State = g.U32(), g.U32(), g.U32(), g.U32()
	s.Description = g.String()
	_, m := r.Struct()
	s.GameMode = m.U32()
	s.Attribs = m.ListU32()
	s.Open = m.Bool()
	s.SystemType = m.U32()
	s.AppBuffer = append([]byte(nil), m.Buffer()...)
	m.U32() // participation count
	s.ProgressScore = m.U8()
	m.Buffer() // session key
	s.Option0 = m.U32()
	s.ParamVer, s.Param = m.RawStruct()
	s.Param = append([]byte(nil), s.Param...)
	s.Started = m.U64()
	s.UserPassword = m.String()
	s.ReferGID = m.U32()
	s.UserPwEnabled, s.SystemPwEnabled = m.Bool(), m.Bool()
	s.Codeword = m.String()
	return s
}

func writeSession(w *nex.Writer, s *Session) {
	w.Struct(0, func(g *nex.Writer) {
		g.U32(s.ID)
		g.PID(s.Owner)
		g.PID(s.Host)
		g.U16(s.MinP)
		g.U16(s.MaxP)
		g.U32(s.Policy)
		g.U32(s.PolicyArg)
		g.U32(s.Flags)
		g.U32(s.State)
		g.String(s.Description)
	})
	w.Struct(0, func(m *nex.Writer) {
		m.U32(s.GameMode)
		m.ListU32(s.Attribs)
		m.Bool(s.Open)
		m.U32(s.SystemType)
		m.Buffer(s.AppBuffer)
		m.U32(uint32(len(s.Participants)))
		m.U8(s.ProgressScore)
		m.Buffer(s.SessionKey)
		m.U32(s.Option0)
		if s.Param == nil {
			m.RawStruct(0, []byte{0, 0, 0, 0})
		} else {
			m.RawStruct(s.ParamVer, s.Param)
		}
		m.U64(s.Started)
		m.String(s.UserPassword)
		m.U32(s.ReferGID)
		m.Bool(s.UserPwEnabled)
		m.Bool(s.SystemPwEnabled)
		m.String(s.Codeword)
	})
}

type criteria struct {
	Attribs                                      []string
	GameMode, MinP, MaxP, SystemType             string
	VacantOnly, ExcludeLocked, ExcludeNonHostPID bool
	Selection                                    uint32
	VacantParticipants                           uint16
	ExcludeUserPw, ExcludeSystemPw               bool
	ReferGID                                     uint32
	Codeword                                     string
}

func readCriteria(r *nex.Reader) criteria {
	_, s := r.Struct()
	c := criteria{Attribs: s.ListString(), GameMode: s.String(), MinP: s.String(), MaxP: s.String(), SystemType: s.String()}
	c.VacantOnly, c.ExcludeLocked, c.ExcludeNonHostPID = s.Bool(), s.Bool(), s.Bool()
	c.Selection, c.VacantParticipants = s.U32(), s.U16()
	s.RawStruct() // MatchmakeParam
	c.ExcludeUserPw, c.ExcludeSystemPw = s.Bool(), s.Bool()
	c.ReferGID = s.U32()
	c.Codeword = s.String()
	s.RawStruct() // ResultRange
	return c
}

// A Splatfest versus session has its team's camp in attribute 3. Normal battles (game mode 13, teams gathered in mode 3):
// 2 / 3 = first / second team of the festival, players who queued alone; 4 / 5 = the same, a group of friends. Challenge
// battles (game mode 12, teams in mode 2): 0 / 1. A team searches the other camp's value of its own kind. After 20 s without opponents (Festival.byaml FesSameTeamMatchWaitTime) the host writes the OTHER camp's value,
// so that teams of its own camp find it: from then on the real opponents would not any more. With few players both must:
// the camp at the creation keeps counting, and groups and single players meet when there is nobody of their kind.
const (
	festChallenge = 12
	festVersus    = 13
	campAttrib    = 3
)

func (s *Session) festVersus() bool { return s.GameMode == festVersus || s.GameMode == festChallenge }

func (s *Session) campMatches(spec string) bool {
	v, err := strconv.ParseUint(strings.TrimSpace(spec), 10, 32)
	return err == nil && s.festVersus() && len(s.Attribs) > campAttrib &&
		(uint32(v)&1 == s.Camp&1 || uint32(v)&1 == s.Attribs[campAttrib]&1)
}

// "" = any, "v" = exact, "a,b" = range
func matchValue(spec string, v uint32) bool {
	spec = strings.TrimSpace(spec)
	if spec == "" {
		return true
	}
	if a, b, ok := strings.Cut(spec, ","); ok {
		lo, e1 := strconv.ParseUint(strings.TrimSpace(a), 10, 32)
		hi, e2 := strconv.ParseUint(strings.TrimSpace(b), 10, 32)
		return e1 == nil && e2 == nil && uint64(v) >= lo && uint64(v) <= hi
	}
	x, err := strconv.ParseUint(spec, 10, 32)
	return err == nil && uint64(v) == x
}

func (c criteria) matches(s *Session, count uint16) bool {
	// (INKSPLASH_TEST_MAX_PLAYERS: the sessions' maximum is the test cap, not the searched one)
	if !matchValue(c.GameMode, s.GameMode) || !matchValue(c.MinP, uint32(s.MinP)) || (testMaxPlayers() == 0 && !matchValue(c.MaxP, uint32(s.MaxP))) ||
		!matchValue(c.SystemType, s.SystemType) {
		return false
	}
	for i, a := range c.Attribs {
		if i == campAttrib && s.festVersus() && matchValue(a, s.Camp) {
			continue
		}
		if i >= len(s.Attribs) || !matchValue(a, s.Attribs[i]) {
			if i < len(s.Attribs) || strings.TrimSpace(a) != "" {
				return false
			}
		}
	}
	need := max(count, c.VacantParticipants)
	if c.VacantOnly && len(s.Participants)+int(need) > int(s.MaxP) {
		return false
	}
	if c.ExcludeLocked && !s.Open {
		return false
	}
	if c.ExcludeUserPw && s.UserPwEnabled || c.ExcludeSystemPw && s.SystemPwEnabled {
		return false
	}
	if c.Codeword != s.Codeword {
		return false
	}
	return true
}

// matchesLoose: c.matches with the attribute criteria replaced by "the same first 5 attributes as the seeker's session";
// an attribute the search asks for is kept as asked (Splatfest: the other camp, not the seeker's own).
func (c criteria) matchesLoose(s, src *Session, count uint16) bool {
	if s.GameMode != src.GameMode || s.SystemType != src.SystemType {
		return false
	}
	if s.GameMode == coopMode && testMaxPlayers() == 0 && s.MaxP != src.MaxP { // (a crew of four and a Great War are two games)
		return false
	}
	for i := 0; i < 5; i++ {
		var a, b uint32
		if i < len(s.Attribs) {
			a = s.Attribs[i]
		}
		if i < len(src.Attribs) {
			b = src.Attribs[i]
		}
		if i < len(c.Attribs) && strings.TrimSpace(c.Attribs[i]) != "" {
			if !matchValue(c.Attribs[i], a) && !(i == campAttrib && s.campMatches(c.Attribs[i])) {
				return false
			}
		} else if a != b {
			return false
		}
	}
	c.Attribs, c.GameMode = nil, ""
	return c.matches(s, count)
}

func (a *App) conn(pid uint64) *prudp.Conn {
	a.online.mu.Lock()
	defer a.online.mu.Unlock()
	return a.online.conns[pid]
}

func (a *App) notify(to uint64, source uint64, typ uint32, p1, p2 uint64, str string, p3 uint64) {
	c := a.conn(to)
	if c == nil {
		return
	}
	var w nex.Writer
	w.Struct(0, func(s *nex.Writer) {
		s.PID(source)
		s.U32(typ)
		s.U64(p1)
		s.U64(p2)
		s.String(str)
		s.U64(p3)
	})
	log.Printf("[match] notify pid %d: type %d (source %d, %d, %d)", to, typ, source, p1, p2)
	c.Send(nex.NewRequest(protoNotification, notifCall.Add(1), 1, w.B))
}

// join adds pid to s (lock held) and tells the owner.
func (a *App) joinLocked(s *Session, pid uint64, msg string, count uint16) {
	old := slices.Clone(s.Participants)
	if !slices.Contains(s.Participants, pid) {
		s.Participants = append(s.Participants, pid)
	}
	// the owner hears about every participation, its own included (the console client waits for it); with
	// VerboseParticipants(Ex) every participant does
	targets := []uint64{s.Owner}
	if s.Flags&(gatherVerbose|gatherVerboseEx) != 0 {
		targets = slices.Clone(s.Participants)
	}
	for _, t := range targets {
		go a.notify(t, pid, notifParticipant, uint64(s.ID), pid, msg, uint64(count))
	}
	// The joiner also hears about everyone already there, shortly after its RMC response: Pia's participant table
	// (main 0x1573acc) must hold the host before it sends its connection request, or JoinMesh fails at once with
	// 2618-0502 (0xc23 -> 0x6439). Splatoon 2 sessions are 0xa10 (VerboseParticipantsEx). (The 2618-0007 once blamed on
	// this notification was the three-URL GetSessionURLs answer.)
	if s.Flags&(gatherVerbose|gatherVerboseEx) != 0 && pid != s.Owner && len(old) > 0 {
		gid := uint64(s.ID)
		others := slices.DeleteFunc(old, func(p uint64) bool { return p == pid })
		time.AfterFunc(150*time.Millisecond, func() {
			for _, p := range others {
				a.notify(pid, p, notifParticipant, gid, p, "", 1)
			}
		})
	}
	log.Printf("[match] pid %d joined session %d (%d/%d players, mode %d, attribs %v, flags %#x)", pid, s.ID, len(s.Participants), s.MaxP, s.GameMode, s.Attribs, s.Flags)
}

func (a *App) createLocked(src *Session, owner uint64) *Session {
	a.mm.next++
	s := *src
	s.ID = a.mm.next
	s.Owner, s.Host = owner, owner
	s.SessionKey = nex.RandomBytes(32)
	s.Participants = nil
	s.Created = time.Now()
	if len(s.Attribs) > campAttrib {
		s.Camp = s.Attribs[campAttrib]
	}
	s.Started = nex.DateTime(s.Created) // (the console servers stamp the creation time)
	a.mm.sessions[s.ID] = &s
	log.Printf("[match] pid %d created session %d", owner, s.ID)
	return &s
}

// A host creates its Splatfest versus session closed and opens it when its team is connected in it: 1-2 s later for one
// player, 9-10 s for two (live, 2026-12-25). Another team that searches in between would not see it, make its own session,
// and both would wait alone until the end, then start again together with the same delay. awaitOpening: the search waits
// for such a new session to open. The game accepts the wait: its call has no time limit (CallContext deadline 0), nor have
// the teammates waiting for the host's result (NexMatchJointSessionJob::WaitNextSessionId). dispatch runs these searches
// beside the connection, which goes on answering meanwhile.
var (
	openingWait     = 4 * time.Second
	teamOpeningWait = 20 * time.Second // Splatfest versus sessions
)

// Attribute 3 of an ordinary battle's session: 0 = it takes players, 1 = its battle is on; searches ask for 0. The host sends
// the start time (UpdateMatchmakeSessionPart, partStarted) when the battle ends, then writes 0 when the players are back in the
// lobby, 30-80 s later (live, 2026-12-28). A search in between waits for that instead of making a session nobody else is in.
const reopeningWait = 110 * time.Second

func (s *Session) ordinary() bool {
	return !s.festVersus() && s.GameMode != coopMode && len(s.Attribs) > campAttrib
}
func (s *Session) inBattle() bool { return s.ordinary() && s.Attribs[campAttrib] == 1 }
func (s *Session) reopening() bool {
	return s.inBattle() && s.Open && !s.Over.IsZero() && time.Since(s.Over) < reopeningWait
}

// free: the session as it will be once its battle is over
func (s *Session) free() *Session {
	cp := *s
	cp.Attribs = slices.Clone(s.Attribs)
	cp.Attribs[campAttrib] = 0
	return &cp
}

// othersFor: players in the other sessions pid's search could have led to: waiting for players, or in a battle after which it
// will. (The game asks when nobody has joined it, to know whether searching again is worth it.)
func (a *App) othersFor(pid uint64) int {
	a.mm.mu.Lock()
	defer a.mm.mu.Unlock()
	var mine *Session
	for _, s := range a.mm.sessions {
		if s.ordinary() && s.Auto && slices.Contains(s.Participants, pid) {
			mine = s
		}
	}
	if mine == nil {
		return 0
	}
	n := 0
	for _, s := range a.mm.sessions {
		if s == mine || !s.ordinary() || !s.Auto || !s.Open || len(s.Participants) >= int(s.MaxP) || !a.controlsAllow(s, pid) {
			continue
		}
		if (criteria{}).matchesLoose(s.free(), mine.free(), 1) {
			n += len(s.Participants)
		}
	}
	return n
}

func (w *Web) matchOthers(rw http.ResponseWriter, r *http.Request) {
	me := w.gameAccount(rw, r)
	if me == nil {
		return
	}
	n := 0
	if w.app != nil {
		n = w.app.othersFor(me.PID)
	}
	log.Printf("[match] pid %d is alone at the end of the countdown: %d other player(s) in this mode", me.PID, n)
	io.WriteString(rw, strconv.Itoa(n)+"\n")
}

func (s *Session) openingWait() time.Duration {
	if s.festVersus() {
		return teamOpeningWait
	}
	return openingWait
}

func (a *App) awaitOpeningLocked(src *Session, crit []criteria, count uint16, pids []uint64) {
	fits := func(s *Session, opened bool) bool {
		if !a.controlsAllow(s, pids...) {
			return false
		}
		cp := *s
		cp.Open = cp.Open || opened
		return slices.ContainsFunc(crit, func(cr criteria) bool { return cr.matches(&cp, count) || cr.matchesLoose(&cp, src, count) })
	}
	start, told := time.Now(), false
	for {
		var soon *Session
		for _, s := range a.mm.sessions {
			if fits(s, false) {
				return // an open one is there
			}
			if !s.Open && !s.Opened && time.Since(s.Created) < s.openingWait() && time.Since(start) < src.openingWait() && fits(s, true) {
				soon = s
			}
			if s.reopening() && fits(s.free(), false) {
				soon = s
				if !told {
					told = true
					log.Printf("[match] pid %d waits for session %d, back from its battle soon", pids[0], s.ID)
				}
			}
		}
		if soon == nil {
			return
		}
		a.mm.mu.Unlock()
		time.Sleep(50 * time.Millisecond)
		a.mm.mu.Lock()
	}
}

// removeLocked takes pid out of session s, with the owner rules, and returns notifications to send.
func (a *App) removeLocked(s *Session, pid uint64, reason uint32, msg string) {
	i := slices.Index(s.Participants, pid)
	if i < 0 {
		return
	}
	s.Participants = slices.Delete(s.Participants, i, i+1)
	log.Printf("[match] pid %d left session %d (%d left)", pid, s.ID, len(s.Participants))
	if len(s.Participants) == 0 {
		delete(a.mm.sessions, s.ID)
		log.Printf("[match] session %d closed", s.ID)
		return
	}
	if s.Owner == pid {
		if s.Flags&0x10 == 0 {
			for _, p := range s.Participants {
				go a.notify(p, pid, notifUnregistered, uint64(s.ID), 0, "", 0)
			}
			delete(a.mm.sessions, s.ID)
			log.Printf("[match] session %d deleted (owner left)", s.ID)
			return
		}
		s.Owner = s.Participants[0]
		for _, p := range s.Participants {
			go a.notify(p, pid, notifOwnerChanged, uint64(s.ID), s.Owner, "", 0)
		}
	} else if s.Flags&(gatherVerbose|gatherVerboseEx) != 0 {
		for _, p := range s.Participants {
			go a.notify(p, pid, reason, uint64(s.ID), pid, msg, 0)
		}
	} else {
		go a.notify(s.Owner, pid, reason, uint64(s.ID), pid, msg, 0)
	}
	if s.Host == pid {
		s.Host = s.Owner
	}
}

func (a *App) leaveAllLocked(pid uint64, reason uint32) {
	for _, s := range a.mm.sessions {
		a.removeLocked(s, pid, reason, "")
	}
}

// autoMatchmake: mates are the players the caller brings along (AutoMatchmakeParam: additional participants), team the
// gathering they are all in. Splatoon 2 uses them for a Splatfest: a team is gathered first (game mode 3, up to 4 players
// of one camp), then its host looks for the other camp's team for everyone (game mode 13, up to 8 players, criterion on
// attribute 3 = the other camp). nil: the player left while the search waited (awaitOpening).
func (a *App) autoMatchmake(c *prudp.Conn, src *Session, crit []criteria, msg string, count uint16, mates []uint64, team uint32) *Session {
	a.mm.mu.Lock()
	defer a.mm.mu.Unlock()
	mates = slices.DeleteFunc(slices.Clone(mates), func(p uint64) bool { return p == c.PID })
	inTeam := func() bool { t := a.mm.sessions[team]; return t != nil && slices.Contains(t.Participants, c.PID) }
	had := inTeam()
	a.awaitOpeningLocked(src, crit, max(count, uint16(1+len(mates))), append([]uint64{c.PID}, mates...))
	if c.Closed() || had && !inTeam() {
		log.Printf("[match] pid %d left during its search", c.PID)
		return nil
	}
	if t := a.mm.sessions[team]; t != nil { // only players of that team, as the console servers check
		mates = slices.DeleteFunc(mates, func(p uint64) bool { return !slices.Contains(t.Participants, p) })
	} else {
		mates = nil
	}
	// a player is in one matchmake session at a time, except a team looking for its opponents: its own session stays, even
	// with one player. The game goes back to it when the battle ends: its host updates that session and, if it is gone,
	// drops the connection before sending its festival score (seen 2026-12-25).
	for _, s := range a.mm.sessions {
		if s.ID != team {
			a.removeLocked(s, c.PID, notifEnded, "")
			for _, p := range mates {
				a.removeLocked(s, p, notifEnded, "")
			}
		}
	}
	count = max(count, uint16(1+len(mates)))
	for i, cr := range crit {
		log.Printf("[match] pid %d search %d/%d: mode %q players %q..%q type %q attribs %q vacant %v locked-out %v codeword %q",
			c.PID, i+1, len(crit), cr.GameMode, cr.MinP, cr.MaxP, cr.SystemType, cr.Attribs, cr.VacantOnly, cr.ExcludeLocked, cr.Codeword)
	}
	pids := append([]uint64{c.PID}, mates...)
	told := map[uint32]bool{}
	pick := func(ok func(cr criteria, s *Session) bool) *Session {
		var best *Session
		for _, s := range a.mm.sessions {
			for _, cr := range crit {
				if !ok(cr, s) {
					continue
				}
				if !a.controlsAllow(s, pids...) {
					if !told[s.ID] {
						log.Printf("[match] pid %d: session %d left out, other controls (keyboard / mouse against pad) and no cross-device on both sides", c.PID, s.ID)
					}
					told[s.ID] = true
					break
				}
				if best == nil || len(s.Participants) > len(best.Participants) {
					best = s
				}
			}
		}
		return best
	}
	best := pick(func(cr criteria, s *Session) bool { return cr.matches(s, count) })
	if best == nil {
		// Few players: the console servers' attribute ranges (attribute 5 differs between two players searching the same
		// Turf War at the same second, 2026-11-28: 20 vs 0) would leave everyone alone in their own session. Second pass:
		// same session type (attributes 0-4: rules / version) and the usual vacancy / lock / codeword rules.
		best = pick(func(cr criteria, s *Session) bool { return cr.matchesLoose(s, src, count) })
		if best != nil {
			log.Printf("[match] pid %d: no exact match, loose match with session %d (attribs %v, ours %v)", c.PID, best.ID, best.Attribs, src.Attribs)
		}
	}
	if best == nil {
		if n := testMaxPlayers(); n > 0 && uint16(n) < src.MaxP {
			cp := *src
			cp.MaxP = uint16(n)
			if cp.MinP > cp.MaxP {
				cp.MinP = cp.MaxP
			}
			src = &cp
		}
		best = a.createLocked(src, c.PID)
		best.Auto = true
	}
	a.joinLocked(best, c.PID, msg, count)
	for _, p := range mates {
		a.joinLocked(best, p, msg, count)
	}
	return best
}

func (a *App) session(gid uint32) *Session {
	a.mm.mu.Lock()
	defer a.mm.mu.Unlock()
	return a.mm.sessions[gid]
}

func (a *App) registerMatchmaking() {
	a.mm.sessions = map[uint32]*Session{}
	ok := nex.ResultSuccess
	sessionNotFound := uint32(0x8006000E) // (RendezVous / MatchmakeSession: gathering not found)

	a.handle(protoMatchmakeExtension, 40, "MatchmakeExtension.AutoMatchmakeWithParam_Postpone", func(c *prudp.Conn, r *nex.Reader, w *nex.Writer) uint32 {
		_, p := r.Struct()
		src := readSession(p)
		mates := p.ListPID() // additional participants
		team := p.U32()      // gid for participation check
		p.U32()              // option
		msg := p.String()
		count := p.U16()
		n := int(p.U32())
		var crit []criteria
		for i := 0; i < n && p.Err() == nil; i++ {
			crit = append(crit, readCriteria(p))
		}
		if p.Err() != nil {
			log.Printf("[match] bad AutoMatchmakeParam: %v", p.Err())
			return nex.CoreInvalidArgument
		}
		if team != 0 || len(mates) != 0 {
			log.Printf("[match] pid %d looks for opponents: team session %d, mates %v, %d slots", c.PID, team, mates, count)
		}
		s := a.autoMatchmake(c, src, crit, msg, count, mates, team)
		if s == nil {
			return nex.CoreOperationAborted
		}
		a.mm.mu.Lock()
		writeSession(w, s)
		a.mm.mu.Unlock()
		return ok
	})
	a.handle(protoMatchmakeExtension, 15, "MatchmakeExtension.AutoMatchmakeWithSearchCriteria_Postpone", func(c *prudp.Conn, r *nex.Reader, w *nex.Writer) uint32 {
		n := int(r.U32())
		var crit []criteria
		for i := 0; i < n && r.Err() == nil; i++ {
			crit = append(crit, readCriteria(r))
		}
		name, body := r.AnyData()
		if name != "MatchmakeSession" {
			return nex.CoreInvalidArgument
		}
		src := readSession(body)
		msg := r.String()
		s := a.autoMatchmake(c, src, crit, msg, 1, nil, 0)
		if s == nil {
			return nex.CoreOperationAborted
		}
		a.mm.mu.Lock()
		w.AnyData("MatchmakeSession", func(b *nex.Writer) { writeSession(b, s) })
		a.mm.mu.Unlock()
		return ok
	})
	a.beside(protoMatchmakeExtension, 40, 15)
	a.handle(protoMatchmakeExtension, 38, "MatchmakeExtension.CreateMatchmakeSessionWithParam", func(c *prudp.Conn, r *nex.Reader, w *nex.Writer) uint32 {
		_, p := r.Struct()
		src := readSession(p)
		p.ListPID()
		p.U32()
		p.U32()
		msg := p.String()
		count := p.U16()
		a.mm.mu.Lock()
		defer a.mm.mu.Unlock()
		a.leaveAllLocked(c.PID, notifEnded)
		s := a.createLocked(src, c.PID)
		a.joinLocked(s, c.PID, msg, count)
		writeSession(w, s)
		return ok
	})
	a.handle(protoMatchmakeExtension, 6, "MatchmakeExtension.CreateMatchmakeSession", func(c *prudp.Conn, r *nex.Reader, w *nex.Writer) uint32 {
		name, body := r.AnyData()
		if name != "MatchmakeSession" {
			return nex.CoreInvalidArgument
		}
		src := readSession(body)
		msg := r.String()
		count := r.U16()
		a.mm.mu.Lock()
		defer a.mm.mu.Unlock()
		s := a.createLocked(src, c.PID)
		a.joinLocked(s, c.PID, msg, count)
		w.U32(s.ID)
		w.Buffer(s.SessionKey)
		return ok
	})
	join := func(c *prudp.Conn, gid uint32, msg string, count uint16) (*Session, uint32) {
		a.mm.mu.Lock()
		defer a.mm.mu.Unlock()
		s := a.mm.sessions[gid]
		if s == nil {
			return nil, sessionNotFound
		}
		if len(s.Participants)+int(max(count, 1)) > int(s.MaxP) && !slices.Contains(s.Participants, c.PID) {
			return nil, 0x8006000C // (session full)
		}
		if !a.mayJoin(s, c.PID) {
			log.Printf("[match] pid %d may not join session %d: other controls and no cross-device on both sides", c.PID, gid)
			return nil, 0x8006000C
		}
		a.joinLocked(s, c.PID, msg, count)
		return s, ok
	}
	a.handle(protoMatchmakeExtension, 39, "MatchmakeExtension.JoinMatchmakeSessionWithParam", func(c *prudp.Conn, r *nex.Reader, w *nex.Writer) uint32 {
		_, p := r.Struct()
		gid := p.U32()
		p.ListPID()
		p.U32()
		p.U32()
		p.U8()
		_ = p.String()
		_ = p.String()
		msg := p.String()
		count := p.U16()
		s, res := join(c, gid, msg, count)
		if s != nil {
			a.mm.mu.Lock()
			writeSession(w, s)
			a.mm.mu.Unlock()
		}
		return res
	})
	a.handle(protoMatchmakeExtension, 7, "MatchmakeExtension.JoinMatchmakeSession", func(c *prudp.Conn, r *nex.Reader, w *nex.Writer) uint32 {
		gid := r.U32()
		msg := r.String()
		s, res := join(c, gid, msg, 1)
		if s != nil {
			w.Buffer(s.SessionKey)
		}
		return res
	})
	a.handle(protoMatchmakeExtension, 30, "MatchmakeExtension.JoinMatchmakeSessionEx", func(c *prudp.Conn, r *nex.Reader, w *nex.Writer) uint32 {
		gid := r.U32()
		msg := r.String()
		r.Bool()
		count := r.U16()
		s, res := join(c, gid, msg, count)
		if s != nil {
			w.Buffer(s.SessionKey)
		}
		return res
	})
	setOpen := func(open bool) func(c *prudp.Conn, r *nex.Reader, w *nex.Writer) uint32 {
		return func(c *prudp.Conn, r *nex.Reader, w *nex.Writer) uint32 {
			gid := r.U32()
			a.mm.mu.Lock()
			defer a.mm.mu.Unlock()
			if s := a.mm.sessions[gid]; s != nil {
				s.Open = open
				s.Opened = s.Opened || open
				log.Printf("[match] session %d participation open=%v", gid, open)
				return ok
			}
			return sessionNotFound
		}
	}
	a.handle(protoMatchmakeExtension, 1, "MatchmakeExtension.CloseParticipation", setOpen(false))
	a.handle(protoMatchmakeExtension, 2, "MatchmakeExtension.OpenParticipation", setOpen(true))
	a.handle(protoMatchmakeExtension, 44, "MatchmakeExtension.UpdateMatchmakeSessionPart", func(c *prudp.Conn, r *nex.Reader, w *nex.Writer) uint32 {
		u := readSessionPart(r)
		a.mm.mu.Lock()
		defer a.mm.mu.Unlock()
		s := a.mm.sessions[u.GID]
		if s == nil {
			return sessionNotFound
		}
		u.apply(s)
		log.Printf("[match] pid %d updates session %d (flags 0x%x): attribs %v, open %v, mode %d, players %d-%d, system %d",
			c.PID, s.ID, u.Flags, s.Attribs, s.Open, s.GameMode, s.MinP, s.MaxP, s.SystemType)
		return ok
	})
	a.handle(protoMatchmakeExtension, 12, "MatchmakeExtension.UpdateMatchmakeSessionAttribute", func(c *prudp.Conn, r *nex.Reader, w *nex.Writer) uint32 {
		gid := r.U32()
		attr := r.ListU32()
		a.mm.mu.Lock()
		defer a.mm.mu.Unlock()
		if s := a.mm.sessions[gid]; s != nil {
			s.Attribs = attr
			return ok
		}
		return sessionNotFound
	})
	a.handle(protoMatchmakeExtension, 8, "MatchmakeExtension.ModifyCurrentGameAttribute", func(c *prudp.Conn, r *nex.Reader, w *nex.Writer) uint32 {
		gid, idx, v := r.U32(), r.U32(), r.U32()
		a.mm.mu.Lock()
		defer a.mm.mu.Unlock()
		if s := a.mm.sessions[gid]; s != nil {
			// numbered from 1: the game changes its attribute 3 (the camp, 0x373f7c) and sends 4. Taken as 0-based until
			// 2026-12-25: the version was overwritten instead, and nobody found the session any more.
			if i := int(idx) - 1; i >= 0 && i < len(s.Attribs) {
				log.Printf("[match] session %d: attribute %d: %d -> %d", gid, i, s.Attribs[i], v)
				s.Attribs[i] = v
				if i == campAttrib {
					s.Over = time.Time{}
				}
			}
			return ok
		}
		return sessionNotFound
	})
	a.handle(protoMatchmakeExtension, 11, "MatchmakeExtension.UpdateApplicationBuffer", func(c *prudp.Conn, r *nex.Reader, w *nex.Writer) uint32 {
		gid := r.U32()
		b := r.Buffer()
		a.mm.mu.Lock()
		defer a.mm.mu.Unlock()
		if s := a.mm.sessions[gid]; s != nil {
			s.AppBuffer = append([]byte(nil), b...)
			return ok
		}
		return sessionNotFound
	})
	a.handle(protoMatchmakeExtension, 34, "MatchmakeExtension.UpdateProgressScore", func(c *prudp.Conn, r *nex.Reader, w *nex.Writer) uint32 {
		gid, score := r.U32(), r.U8()
		a.mm.mu.Lock()
		defer a.mm.mu.Unlock()
		if s := a.mm.sessions[gid]; s != nil {
			s.ProgressScore = score
			return ok
		}
		return sessionNotFound
	})
	a.handle(protoMatchmakeExtension, 41, "MatchmakeExtension.FindMatchmakeSessionByGatheringIdDetail", func(c *prudp.Conn, r *nex.Reader, w *nex.Writer) uint32 {
		gid := r.U32()
		a.mm.mu.Lock()
		defer a.mm.mu.Unlock()
		s := a.mm.sessions[gid]
		if s == nil {
			return sessionNotFound
		}
		writeSession(w, s)
		return ok
	})
	a.handle(protoMatchmakeExtension, 48, "MatchmakeExtension.FindMatchmakeSessionByGatheringId", func(c *prudp.Conn, r *nex.Reader, w *nex.Writer) uint32 {
		ids := r.ListU32()
		a.mm.mu.Lock()
		defer a.mm.mu.Unlock()
		var list []*Session
		for _, id := range ids {
			if s := a.mm.sessions[id]; s != nil {
				list = append(list, s)
			}
		}
		w.U32(uint32(len(list)))
		for _, s := range list {
			writeSession(w, s)
		}
		return ok
	})
	a.handle(protoMatchmakeExtension, 49, "MatchmakeExtension.FindMatchmakeSessionBySingleGatheringId", func(c *prudp.Conn, r *nex.Reader, w *nex.Writer) uint32 {
		gid := r.U32()
		a.mm.mu.Lock()
		defer a.mm.mu.Unlock()
		s := a.mm.sessions[gid]
		if s == nil {
			return sessionNotFound
		}
		writeSession(w, s)
		return ok
	})
	a.handle(protoMatchmakeExtension, 24, "MatchmakeExtension.GetMyBlockList", func(c *prudp.Conn, r *nex.Reader, w *nex.Writer) uint32 {
		w.U32(0)
		return ok
	})
	a.handle(protoMatchmakeExtension, 36, "MatchmakeExtension.GenerateMatchmakeSessionSystemPassword", func(c *prudp.Conn, r *nex.Reader, w *nex.Writer) uint32 {
		gid := r.U32()
		a.mm.mu.Lock()
		defer a.mm.mu.Unlock()
		s := a.mm.sessions[gid]
		if s == nil {
			return sessionNotFound
		}
		s.SystemPassword = strconv.FormatUint(uint64(s.ID)*7919+uint64(time.Now().UnixNano()%100000), 36)
		s.SystemPwEnabled = true
		w.String(s.SystemPassword)
		return ok
	})
	a.handle(protoMatchmakeExtension, 37, "MatchmakeExtension.ClearMatchmakeSessionSystemPassword", func(c *prudp.Conn, r *nex.Reader, w *nex.Writer) uint32 {
		gid := r.U32()
		a.mm.mu.Lock()
		defer a.mm.mu.Unlock()
		if s := a.mm.sessions[gid]; s != nil {
			s.SystemPassword, s.SystemPwEnabled = "", false
		}
		return ok
	})
	a.handle(protoMatchmakeExtension, 31, "MatchmakeExtension.GetSimplePlayingSession", func(c *prudp.Conn, r *nex.Reader, w *nex.Writer) uint32 {
		pids := r.ListPID()
		r.Bool()
		a.mm.mu.Lock()
		defer a.mm.mu.Unlock()
		var out nex.Writer
		n := 0
		for _, pid := range pids {
			var s *Session // the latest one: during a Splatfest battle a player is in the battle's and in its team's
			for _, t := range a.mm.sessions {
				if slices.Contains(t.Participants, pid) && (s == nil || t.ID > s.ID) {
					s = t
				}
			}
			if s == nil {
				continue
			}
			out.Struct(0, func(x *nex.Writer) {
				x.PID(pid)
				x.U32(s.ID)
				x.U32(s.GameMode)
				at := uint32(0)
				if len(s.Attribs) > 0 {
					at = s.Attribs[0]
				}
				x.U32(at)
			})
			n++
		}
		w.U32(uint32(n))
		w.Bytes(out.B)
		return ok
	})

	// ---- MatchMaking (21) / MatchMakingExt (50)
	a.handle(protoMatchMaking, 41, "MatchMaking.GetSessionURLs", func(c *prudp.Conn, r *nex.Reader, w *nex.Writer) uint32 {
		gid := r.U32()
		s := a.session(gid)
		if s == nil {
			return sessionNotFound
		}
		a.online.mu.Lock()
		urls := a.hostURLsLocked(s.Host)
		a.online.mu.Unlock()
		log.Printf("[match] session %d host %d urls %v", gid, s.Host, urls)
		w.ListString(urls)
		return ok
	})
	hostUpdate := func(c *prudp.Conn, gid uint32, migrate bool) uint32 {
		a.mm.mu.Lock()
		defer a.mm.mu.Unlock()
		s := a.mm.sessions[gid]
		if s == nil {
			return sessionNotFound
		}
		s.Host = c.PID
		if migrate && s.Owner != c.PID {
			s.Owner = c.PID
			for _, p := range s.Participants {
				go a.notify(p, c.PID, notifOwnerChanged, uint64(gid), c.PID, "", 0)
			}
		}
		for _, p := range s.Participants {
			if p != c.PID {
				go a.notify(p, c.PID, notifHostChanged, uint64(gid), 0, "", 0)
			}
		}
		log.Printf("[match] session %d: new host %d", gid, c.PID)
		return ok
	}
	a.handle(protoMatchMaking, 40, "MatchMaking.UpdateSessionHostV1", func(c *prudp.Conn, r *nex.Reader, w *nex.Writer) uint32 {
		return hostUpdate(c, r.U32(), false)
	})
	a.handle(protoMatchMaking, 42, "MatchMaking.UpdateSessionHost", func(c *prudp.Conn, r *nex.Reader, w *nex.Writer) uint32 {
		gid := r.U32()
		return hostUpdate(c, gid, r.Bool())
	})
	a.handle(protoMatchMaking, 44, "MatchMaking.MigrateGatheringOwnership", func(c *prudp.Conn, r *nex.Reader, w *nex.Writer) uint32 {
		gid := r.U32()
		cands := r.ListPID()
		a.mm.mu.Lock()
		defer a.mm.mu.Unlock()
		s := a.mm.sessions[gid]
		if s == nil {
			return sessionNotFound
		}
		for _, p := range cands {
			if p != s.Owner && slices.Contains(s.Participants, p) {
				s.Owner = p
				for _, q := range s.Participants {
					go a.notify(q, c.PID, notifOwnerChanged, uint64(gid), p, "", 0)
				}
				break
			}
		}
		return ok
	})
	unregister := func(c *prudp.Conn, gid uint32) bool {
		a.mm.mu.Lock()
		defer a.mm.mu.Unlock()
		s := a.mm.sessions[gid]
		if s == nil {
			return false
		}
		if s.Owner != c.PID {
			a.removeLocked(s, c.PID, notifEnded, "")
			return true
		}
		for _, p := range s.Participants {
			if p != c.PID {
				go a.notify(p, c.PID, notifUnregistered, uint64(gid), 0, "", 0)
			}
		}
		delete(a.mm.sessions, gid)
		log.Printf("[match] session %d unregistered by its owner %d", gid, c.PID)
		return true
	}
	a.handle(protoMatchMaking, 2, "MatchMaking.UnregisterGathering", func(c *prudp.Conn, r *nex.Reader, w *nex.Writer) uint32 {
		w.Bool(unregister(c, r.U32()))
		return ok
	})
	a.handle(protoMatchMaking, 3, "MatchMaking.UnregisterGatherings", func(c *prudp.Conn, r *nex.Reader, w *nex.Writer) uint32 {
		res := true
		for _, gid := range r.ListU32() {
			res = unregister(c, gid) && res
		}
		w.Bool(res)
		return ok
	})
	a.handle(protoMatchMaking, 13, "MatchMaking.GetParticipants", func(c *prudp.Conn, r *nex.Reader, w *nex.Writer) uint32 {
		s := a.session(r.U32())
		if s == nil {
			return sessionNotFound
		}
		a.mm.mu.Lock()
		w.ListPID(s.Participants)
		a.mm.mu.Unlock()
		return ok
	})
	a.handle(protoMatchMaking, 29, "MatchMaking.GetState", func(c *prudp.Conn, r *nex.Reader, w *nex.Writer) uint32 {
		s := a.session(r.U32())
		w.Bool(s != nil)
		if s != nil {
			w.U32(s.State)
		} else {
			w.U32(0)
		}
		return ok
	})
	a.handle(protoMatchMaking, 30, "MatchMaking.SetState", func(c *prudp.Conn, r *nex.Reader, w *nex.Writer) uint32 {
		gid, st := r.U32(), r.U32()
		a.mm.mu.Lock()
		defer a.mm.mu.Unlock()
		s := a.mm.sessions[gid]
		w.Bool(s != nil)
		if s != nil {
			s.State = st
		}
		return ok
	})
	a.handle(protoMatchMaking, 39, "MatchMaking.RegisterLocalURLs", func(c *prudp.Conn, r *nex.Reader, w *nex.Writer) uint32 {
		gid := r.U32()
		urls := r.ListString()
		log.Printf("[match] pid %d local urls for session %d: %v", c.PID, gid, urls)
		return ok
	})
	a.handle(protoMatchMakingExt, 1, "MatchMakingExt.EndParticipation", func(c *prudp.Conn, r *nex.Reader, w *nex.Writer) uint32 {
		gid := r.U32()
		msg := r.String()
		a.mm.mu.Lock()
		defer a.mm.mu.Unlock()
		s := a.mm.sessions[gid]
		if s != nil {
			a.removeLocked(s, c.PID, notifEnded, msg)
		}
		w.Bool(s != nil)
		return ok
	})
	a.handle(protoMatchMakingExt, 2, "MatchMakingExt.GetParticipants", func(c *prudp.Conn, r *nex.Reader, w *nex.Writer) uint32 {
		s := a.session(r.U32())
		r.Bool()
		if s == nil {
			return sessionNotFound
		}
		a.mm.mu.Lock()
		w.ListPID(s.Participants)
		a.mm.mu.Unlock()
		return ok
	})
}

// the host's station URLs: the public one first (as seen by the server), then its local ones
func (a *App) hostURLsLocked(pid uint64) []string {
	c := a.online.conns[pid]
	local := a.online.urls[pid]
	var out []string
	if c != nil && len(local) > 0 {
		out = append(out, publicURL(c, local[0]))
	}
	// public + the primary local URL only: Pia takes 1 or 2 station URLs (main 0x15508b4: any other count is
	// 0x10c07 = 2618-0007, the joiner quitting right after GetSessionURLs, 2026-11-28); the other registered URL is the
	// unused second PRUDP port
	if len(local) > 0 {
		out = append(out, local[0])
	}
	// station URLs name their station: PID and RVCID (the registered ones have neither)
	for i, u := range out {
		u = withParam(u, "PID", strconv.FormatUint(pid, 10))
		if c != nil {
			u = withParam(u, "RVCID", strconv.FormatUint(uint64(c.CID), 10))
		}
		out[i] = u
	}
	return out
}

// testMaxPlayers: INKSPLASH_TEST_MAX_PLAYERS=n caps the sessions auto-matchmaking creates (tests with 2 players: the
// session is full, and the match can start, without 8 players). 0 / unset: the client's own maximum.
func testMaxPlayers() int {
	n, _ := strconv.Atoi(os.Getenv("INKSPLASH_TEST_MAX_PLAYERS"))
	return n
}

// UpdateMatchmakeSessionParam (MatchmakeExtension.UpdateMatchmakeSessionPart, NEX 4.0): the host changes some fields of
// its session, the ones set in Flags. Splatoon 2: a Salmon Run private job host starting the shift / looking for more
// players.
type sessionPart struct {
	GID, Flags        uint32
	Attribs           []uint32
	Open              bool
	AppBuffer         []byte
	ProgressScore     uint8
	ParamVer          uint8
	Param             []byte
	Started           uint64
	UserPassword      string
	GameMode          uint32
	Description       string
	MinP, MaxP        uint16
	SystemType        uint32
	Policy, PolicyArg uint32
	Codeword          string
}

// (bits as in nex-protocols-go MatchmakeSessionModificationFlag; the param carries no Option0 / policy fields)
const (
	partAttribs       = 0x1
	partOpen          = 0x2
	partAppBuffer     = 0x4
	partProgressScore = 0x8
	partOption0       = 0x10
	partParam         = 0x20 // replaces the MatchmakeParam
	partParamOverride = 0x40 // merges its keys into the session's
	partStarted       = 0x80
	partUserPassword  = 0x100
	partGameMode      = 0x200
	partDescription   = 0x400
	partMinP          = 0x800
	partMaxP          = 0x1000
	partSystemType    = 0x2000
	partCodeword      = 0x4000
)

func readSessionPart(r *nex.Reader) sessionPart {
	_, p := r.Struct()
	u := sessionPart{GID: p.U32(), Flags: p.U32()}
	u.Attribs = p.ListU32()
	u.Open = p.Bool()
	u.AppBuffer = append([]byte(nil), p.Buffer()...)
	u.ProgressScore = p.U8()
	u.ParamVer, u.Param = p.RawStruct()
	u.Param = append([]byte(nil), u.Param...)
	u.Started = p.U64()
	u.UserPassword = p.String()
	u.GameMode = p.U32()
	u.Description = p.String()
	u.MinP, u.MaxP = p.U16(), p.U16()
	u.SystemType = p.U32()
	u.Policy, u.PolicyArg = p.U32(), p.U32()
	u.Codeword = p.String()
	return u
}

func (u *sessionPart) apply(s *Session) {
	f := u.Flags
	if f&partAttribs != 0 {
		s.Attribs = append([]uint32(nil), u.Attribs...)
	}
	if f&partOpen != 0 {
		s.Open = u.Open
	}
	if f&partAppBuffer != 0 {
		s.AppBuffer = u.AppBuffer
	}
	if f&partProgressScore != 0 {
		s.ProgressScore = u.ProgressScore
	}
	if f&partParam != 0 {
		s.ParamVer, s.Param = u.ParamVer, u.Param
	} else if f&partParamOverride != 0 {
		s.Param = mergeParam(s.Param, u.Param)
	}
	if f&partStarted != 0 {
		s.Started = u.Started
		if s.inBattle() {
			s.Over = time.Now()
		}
	}
	if f&partUserPassword != 0 {
		s.UserPassword = u.UserPassword
		s.UserPwEnabled = u.UserPassword != ""
	}
	if f&partGameMode != 0 {
		s.GameMode = u.GameMode
	}
	if f&partDescription != 0 {
		s.Description = u.Description
	}
	if f&partMinP != 0 {
		s.MinP = u.MinP
	}
	if f&partMaxP != 0 {
		s.MaxP = u.MaxP
	}
	if f&partSystemType != 0 {
		s.SystemType = u.SystemType
	}
	if f&partCodeword != 0 {
		s.Codeword = u.Codeword
	}
}

// MatchmakeParam body: map<String, Variant>. Entries of upd replace those of cur with the same key, the others are
// added. On anything unexpected, upd wins whole.
func mergeParam(cur, upd []byte) []byte {
	type kv struct {
		k string
		v []byte
	}
	parse := func(b []byte) ([]kv, bool) {
		if len(b) == 0 {
			return nil, true
		}
		r := nex.NewReader(b)
		n := int(r.U32())
		var out []kv
		for i := 0; i < n && r.Err() == nil; i++ {
			k := r.String()
			t := r.U8()
			var size int
			switch t {
			case 0:
			case 1, 2, 5, 6:
				size = 8
			case 3:
				size = 1
			case 4:
				size = -1
			default:
				return nil, false
			}
			v := []byte{t}
			if size < 0 {
				var w nex.Writer
				w.String(r.String())
				v = append(v, w.B...)
			} else {
				v = append(v, r.Bytes(size)...)
			}
			out = append(out, kv{k, v})
		}
		return out, r.Err() == nil && r.Remaining() == 0
	}
	a, ok1 := parse(cur)
	b, ok2 := parse(upd)
	if !ok1 || !ok2 {
		return upd
	}
	for _, e := range b {
		i := slices.IndexFunc(a, func(x kv) bool { return x.k == e.k })
		if i >= 0 {
			a[i] = e
		} else {
			a = append(a, e)
		}
	}
	var w nex.Writer
	w.U32(uint32(len(a)))
	for _, e := range a {
		w.String(e.k)
		w.B = append(w.B, e.v...)
	}
	return w.B
}
