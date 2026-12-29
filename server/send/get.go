package send

// get.go: the phone's side

import (
	"context"
	"crypto/tls"
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"net"
	"net/netip"
	"os"
	"path/filepath"
	"sync"
	"time"
)

// Get receives the game from the PC that shows the code. Event: "pc" NAME, "way" cable|direct|relay, "try" (connecting), "busy" (others use
// the relay: tried again later).
type Get struct {
	API
	Phone    *Phone
	Resolve  func(string) []netip.Addr
	Event    func(kind, value string)
	Checking func(done, total int64)
	Progress Progress
	NoDirect bool // (tests)

	id *identity
	pc side
}

// session: kept in the app's own folder, so that it goes on by itself after the app was closed
type session struct {
	ID  string `json:"id"`
	PC  string `json:"pc"`
	Pub string `json:"pub"`
	Key []byte `json:"key"`
	DER []byte `json:"der"`
}

var ErrCode = errors.New("unknown code")
var ErrGone = errors.New("the PC no longer waits")

func (g *Get) file() string { return filepath.Join(g.Phone.State, "session.json") }

// Run: code "" goes on with the last one.
func (g *Get) Run(ctx context.Context, code string) (err error) {
	os.MkdirAll(g.Phone.State, 0o700)
	var s session
	if code == "" {
		b, err := os.ReadFile(g.file())
		if err != nil || json.Unmarshal(b, &s) != nil {
			return ErrGone
		}
		if g.id, err = s.identity(); err != nil {
			return ErrGone
		}
	} else {
		if g.id, err = newIdentity(); err != nil {
			return err
		}
		var o struct{ ID, Pub, Name string }
		if err := g.call(ctx, "POST", "/api/app/send/join", map[string]string{"code": code, "pub": g.id.pub, "name": g.Phone.Name}, &o); err != nil {
			var e *StatusError
			if errors.As(err, &e) && e.Code == 404 {
				return ErrCode
			}
			return err
		}
		s = session{ID: o.ID, PC: o.Name, Pub: o.Pub}
		s.keep(g.id)
		b, _ := json.Marshal(s)
		writeAtomic(g.file(), b)
	}
	g.pc = side{Pub: s.Pub, Name: s.PC}
	g.Event("pc", s.PC)
	conf := g.id.tls(func() string { return s.Pub })
	fails := 0
	for try := int(time.Now().UnixMilli()); ; try++ {
		g.Event("try", "")
		c, way, err := g.connect(ctx, s.ID, conf, try)
		if err == nil {
			fails = 0
			g.Event("way", way)
			stop := context.AfterFunc(ctx, func() { c.Close() })
			err = g.Phone.Fetch(c, g.Checking, g.Progress)
			stop()
			c.Close()
			if err == nil {
				os.Remove(g.file())
				// (also said to the server: the last word may be lost with the connection)
				x, stop := context.WithTimeout(context.WithoutCancel(ctx), 5*time.Second)
				g.exchange(x, s.ID, side{Pub: g.id.pub, Name: g.Phone.Name, Try: try, Done: true}, 0)
				stop()
				return nil
			}
		}
		var e *StatusError
		switch {
		case ctx.Err() != nil:
			return ctx.Err()
		case errors.Is(err, ErrABI), errors.Is(err, ErrSpace):
			return err
		case errors.As(err, &e) && (e.Code == 404 || e.Code == 410):
			os.Remove(g.file())
			return ErrGone
		case errors.As(err, &e) && e.Code == 401:
			return err
		case errors.As(err, &e) && e.Code == 503:
			g.Event("busy", "")
			fails += 4
		}
		fmt.Fprintln(os.Stderr, "again:", err)
		if fails++; !pause(ctx, min(time.Duration(fails)*2*time.Second, 20*time.Second)) {
			return ctx.Err()
		}
	}
}

// connect: the first way that works
func (g *Get) connect(ctx context.Context, id string, conf *tls.Config, try int) (io.ReadWriteCloser, string, error) {
	socks := openSockets(ctx)
	me := side{Pub: g.id.pub, Name: g.Phone.Name, Try: try}
	if !g.NoDirect {
		me.Addrs = addresses(ctx, socks, g.Resolve)
	}
	pc, err := g.exchange(ctx, id, me, 0)
	if err != nil {
		closeAll(socks)
		return nil, "", err
	}
	for _, a := range pc.Addrs { // the cable first: nothing is faster
		if kind, to, ok := parseAddr(a); ok && kind == "t" && !g.NoDirect {
			x, stop := context.WithTimeout(ctx, 4*time.Second)
			c, err := (&tls.Dialer{Config: conf}).DialContext(x, "tcp", to.String())
			stop()
			if err == nil {
				closeAll(socks)
				return c, "cable", nil
			}
		}
	}
	if c, s := g.direct(ctx, socks, pc.Addrs, conf); c != nil {
		for _, o := range socks {
			if o != s {
				o.close()
			}
		}
		return &withSocket{c, s}, "direct", nil
	}
	closeAll(socks)
	me.Relay = true
	if _, err := g.exchange(ctx, id, me, 0); err != nil {
		return nil, "", err
	}
	c, err := g.relay(ctx, id, g.id.pub)
	if err != nil {
		return nil, "", err
	}
	x, stop := context.WithTimeout(ctx, 45*time.Second)
	defer stop()
	t := tls.Client(c, conf)
	if err := t.HandshakeContext(x); err != nil {
		c.Close()
		return nil, "", err
	}
	return t, "relay", nil
}

type withSocket struct {
	io.ReadWriteCloser
	s *socket
}

func (w *withSocket) Close() error {
	err := w.ReadWriteCloser.Close()
	time.AfterFunc(time.Second, w.s.close) // (its last packets first)
	return err
}

func closeAll(l []*socket) {
	for _, s := range l {
		s.close()
	}
}

// direct: every address at once, again and again for a while: the PC's packets need a moment to open its router
func (g *Get) direct(ctx context.Context, socks []*socket, to []string, conf *tls.Config) (io.ReadWriteCloser, *socket) {
	ctx, stop := context.WithTimeout(ctx, 14*time.Second)
	defer stop()
	type found struct {
		c *quicStream
		s *socket
	}
	one := make(chan found)
	var wg sync.WaitGroup
	for _, t := range to {
		kind, a, ok := parseAddr(t)
		if !ok || kind != "u" || g.NoDirect {
			continue
		}
		for _, s := range socks {
			if a.Addr().Is4() != (s.net == "udp4") {
				continue
			}
			wg.Go(func() {
				for ctx.Err() == nil {
					c, err := s.tr.Dial(ctx, net.UDPAddrFromAddrPort(a), conf, quicConf())
					if err != nil {
						pause(ctx, 300*time.Millisecond)
						continue
					}
					st, err := c.OpenStreamSync(ctx)
					if err != nil {
						c.CloseWithError(0, "")
						continue
					}
					select {
					case one <- found{&quicStream{st, c}, s}:
					case <-ctx.Done():
						c.CloseWithError(0, "")
					}
					return
				}
			})
		}
	}
	none := make(chan struct{})
	go func() { wg.Wait(); close(none) }()
	select {
	case f := <-one:
		return f.c, f.s
	case <-none:
	case <-ctx.Done():
	}
	return nil, nil
}
