package main

import (
	"encoding/binary"
	"encoding/hex"
	"errors"
	"fmt"
	"log"
	"runtime/debug"
	"slices"
	"sync/atomic"
	"time"

	"inksplash2/server/nex"
	"inksplash2/server/prudp"
)

const (
	protoTicketGranting = 10
	protoSecure         = 11
	securePID           = 2
)

type App struct {
	store      *Store
	publicAddr string // address the clients use for the secure server (station URL)
	publicPort int
	secureKey  []byte
	verbose    bool
	nextCID    uint32
	rmc        map[uint16]map[uint32]rmcMethod
	online     presence
	mm         matchmaker
	cids       atomic.Uint32
	resultsDir string                 // (datastore.go: match results kept raw)
	league     *leagueStore           // (rankings.go: League points, Ranking protocol)
	orders     *orderStore            // (orders.go: SplatNet gear orders, picked up from Murch)
	friends    func(a, b uint64) bool // (crossinput.go: joining a friend's session)
	fest       *festScores            // (festonline.go: contributions to the Splatfests, from the battle results)
}

func timeNow() time.Time { return time.Now() }

type rmcMethod struct {
	name string
	fn   func(c *prudp.Conn, r *nex.Reader, w *nex.Writer) uint32 // returns a NEX result (success or error code)
	side bool                                                     // may wait: runs beside the connection's other messages
}

func (a *App) handle(proto uint16, method uint32, name string, fn func(c *prudp.Conn, r *nex.Reader, w *nex.Writer) uint32) {
	if a.rmc[proto] == nil {
		a.rmc[proto] = map[uint32]rmcMethod{}
	}
	a.rmc[proto][method] = rmcMethod{name: name, fn: fn}
}

// beside marks methods that may wait: a connection's messages are handled one by one, so a method that waits in there also
// holds back the acknowledgements of the client's pings and calls.
func (a *App) beside(proto uint16, methods ...uint32) {
	for _, n := range methods {
		m := a.rmc[proto][n]
		m.side = true
		a.rmc[proto][n] = m
	}
}

// dispatch runs one RMC request and sends the response.
func (a *App) dispatch(c *prudp.Conn, msg []byte) {
	req, err := nex.ParseRequest(msg)
	if err != nil {
		log.Printf("[rmc] %s: %v (%x)", c.Remote, err, msg)
		return
	}
	m, ok := a.rmc[req.Protocol][req.Method]
	if !ok {
		log.Printf("[rmc] pid %d: UNHANDLED protocol %d method %d, params %x", c.PID, req.Protocol, req.Method, req.Params)
		c.Send(nex.Error(req.Protocol, req.CallID, nex.CoreNotImplemented))
		return
	}
	if m.side {
		req.Params = slices.Clone(req.Params)
		go func() {
			defer func() { // (the connection's own goroutine has net/http's)
				if e := recover(); e != nil {
					log.Printf("[rmc] pid %d: %s: panic: %v\n%s", c.PID, m.name, e, debug.Stack())
					c.Send(nex.Error(req.Protocol, req.CallID, nex.CoreException))
				}
			}()
			a.answer(c, req, m)
		}()
		return
	}
	a.answer(c, req, m)
}

func (a *App) answer(c *prudp.Conn, req nex.Request, m rmcMethod) {
	var w nex.Writer
	res := m.fn(c, nex.NewReader(req.Params), &w)
	if a.verbose || res&0x80000000 != 0 {
		log.Printf("[rmc] pid %d: %s -> %#x (params %x)", c.PID, m.name, res, req.Params)
	} else {
		log.Printf("[rmc] pid %d: %s", c.PID, m.name)
	}
	if res&0x80000000 != 0 {
		c.Send(nex.Error(req.Protocol, req.CallID, res))
		return
	}
	c.Send(nex.Success(req.Protocol, req.CallID, req.Method, w.B))
}

func (a *App) stationURL(cid uint32) string {
	return fmt.Sprintf("prudps:/address=%s;port=%d;CID=%d;PID=%d;sid=2;stream=10;type=2", a.publicAddr, a.publicPort, cid, securePID)
}

// ticket for the secure server
func (a *App) ticketFor(acc *Account) (ticket []byte, sourceKey string) {
	session := nex.RandomBytes(nex.SessionKeySize)
	internal := nex.SealServerTicket(a.secureKey, nex.ServerTicket{Issued: time.Now(), SourcePID: acc.PID, SessionKey: session})
	key := a.store.SourceKey(acc.PID)
	return nex.SealClientTicket(key, session, securePID, internal), hex.EncodeToString(key)
}

// readAuthInfo decodes AnyData "AuthenticationInfo" (Data, AuthenticationInfo) and returns the token.
func readAuthInfo(r *nex.Reader) (string, error) {
	name, body := r.AnyData()
	if name != "AuthenticationInfo" {
		return "", fmt.Errorf("unexpected login data %q", name)
	}
	body.Struct() // nn::nex::Data (empty)
	_, info := body.Struct()
	tok := info.String()
	ngs, typ, sv := info.U32(), info.U8(), info.U32()
	if a := body.Err(); a != nil {
		return "", a
	}
	log.Printf("[auth] login: ngs version %d, token type %d, server version %d", ngs, typ, sv)
	return tok, nil
}

type authHandler struct{ app *App }

func (h *authHandler) Connect(c *prudp.Conn, payload []byte) ([]byte, error) {
	log.Printf("[auth] %s: connected", c.Remote)
	return nil, nil
}
func (h *authHandler) Message(c *prudp.Conn, msg []byte) { h.app.dispatch(c, msg) }
func (h *authHandler) Closed(c *prudp.Conn)              {}

type secureHandler struct{ app *App }

func (h *secureHandler) Connect(c *prudp.Conn, payload []byte) ([]byte, error) {
	r := nex.NewReader(payload)
	tk, enc := r.Buffer(), r.Buffer()
	if r.Err() != nil {
		return nil, errors.New("bad connection request")
	}
	t, err := nex.OpenServerTicket(h.app.secureKey, tk)
	if err != nil {
		return nil, err
	}
	if time.Since(t.Issued) > 5*time.Minute {
		return nil, errors.New("ticket expired")
	}
	dec, err := nex.KerberosDecrypt(t.SessionKey, enc)
	if err != nil {
		return nil, err
	}
	q := nex.NewReader(dec)
	pid, cid, check := q.PID(), q.U32(), q.U32()
	if q.Err() != nil || pid != t.SourcePID {
		return nil, errors.New("bad connection request data")
	}
	_ = cid
	c.PID, c.CID, c.SessionKey = pid, h.app.cids.Add(1), t.SessionKey
	acc := h.app.store.ByPID(pid)
	name := "?"
	if acc != nil {
		name = acc.Name
	}
	log.Printf("[secure] %s: pid %d (%s) connected, connection id %d", c.Remote, pid, name, c.CID)
	out := make([]byte, 8)
	binary.LittleEndian.PutUint32(out, 4)
	binary.LittleEndian.PutUint32(out[4:], check+1)
	return out, nil
}
func (h *secureHandler) Message(c *prudp.Conn, msg []byte) { h.app.dispatch(c, msg) }
func (h *secureHandler) Closed(c *prudp.Conn) {
	log.Printf("[secure] pid %d: disconnected", c.PID)
	h.app.onDisconnect(c)
}

func (a *App) registerAuth() {
	// ValidateAndRequestTicketWithParam (NEX 4.4+)
	a.handle(protoTicketGranting, 6, "TicketGranting.ValidateAndRequestTicketWithParam", func(c *prudp.Conn, r *nex.Reader, w *nex.Writer) uint32 {
		_, p := r.Struct()
		platform, user := p.U32(), p.String()
		tok, err := readAuthInfo(p)
		skip, apiGen, apiCustom := p.Bool(), p.U32(), p.U32()
		log.Printf("[auth] login request: platform %d, user %q, nex %d, client %d, skip check %v", platform, user, apiGen, apiCustom, skip)
		if err != nil {
			log.Printf("[auth] %v", err)
			return nex.CoreInvalidArgument
		}
		acc, err := a.store.CheckToken(tok)
		if err != nil {
			log.Printf("[auth] login refused: %v", err)
			return nex.RendezVousInvalidUsername
		}
		ticket, key := a.ticketFor(acc)
		w.Struct(0, func(s *nex.Writer) {
			s.PID(acc.PID)
			s.Buffer(ticket)
			s.String(a.stationURL(1))
			s.DateTime(time.Now())
			s.String("Inksplash2")
			s.String(key)
		})
		log.Printf("[auth] %s logged in (pid %d)", acc.Name, acc.PID)
		return nex.ResultSuccess
	})
	// ValidateAndRequestTicketWithCustomData (NEX 4.0 - 4.3)
	a.handle(protoTicketGranting, 2, "TicketGranting.ValidateAndRequestTicketWithCustomData", func(c *prudp.Conn, r *nex.Reader, w *nex.Writer) uint32 {
		user := r.String()
		tok, err := readAuthInfo(r)
		log.Printf("[auth] login request (custom data): user %q", user)
		if err != nil {
			log.Printf("[auth] %v", err)
			return nex.CoreInvalidArgument
		}
		acc, err := a.store.CheckToken(tok)
		if err != nil {
			log.Printf("[auth] login refused: %v", err)
			return nex.RendezVousInvalidUsername
		}
		ticket, key := a.ticketFor(acc)
		w.Result(nex.ResultSuccess)
		w.PID(acc.PID)
		w.Buffer(ticket)
		w.Struct(1, func(s *nex.Writer) { // RVConnectionData
			s.String(a.stationURL(1))
			s.U32(0) // special protocols
			s.String("prudp:/")
			s.DateTime(time.Now())
		})
		w.String("Inksplash2")
		w.String(key)
		log.Printf("[auth] %s logged in (pid %d)", acc.Name, acc.PID)
		return nex.ResultSuccess
	})
	a.handle(protoTicketGranting, 3, "TicketGranting.RequestTicket", func(c *prudp.Conn, r *nex.Reader, w *nex.Writer) uint32 {
		src, dst := r.PID(), r.PID()
		acc := a.store.ByPID(src)
		if acc == nil || dst != securePID {
			w.Result(nex.CoreAccessDenied)
			w.Buffer(nil)
			w.String("")
			return nex.ResultSuccess
		}
		ticket, key := a.ticketFor(acc)
		w.Result(nex.ResultSuccess)
		w.Buffer(ticket)
		w.String(key)
		return nex.ResultSuccess
	})
}
