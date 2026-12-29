package send

// host.go: the PC's side

import (
	"context"
	"crypto/tls"
	"errors"
	"io"
	"net"
	"net/netip"
	"os/exec"
	"regexp"
	"strconv"
	"strings"
	"sync"
	"sync/atomic"
	"time"
)

const cablePort = 47217 // on the phone, brought to the PC by adb reverse
const codeLife = 25 * time.Minute

// Host sends Files to the one phone that gives the code. Event: "code" CODE, "phone" NAME, "way" cable|direct|relay, "wait" (the connection
// was lost, the phone comes back by itself), "cable" on|off|refused (adb).
type Host struct {
	API
	Name     string
	Files    *Manifest
	ADB      string // the program, "": no cable
	Event    func(kind, value string)
	Progress Progress
	Hold     atomic.Bool // (the PC plays: nothing is sent meanwhile, the connection stays)

	id       *identity
	mu       sync.Mutex
	phone    side
	current  io.Closer
	finished chan error
	cable    string // the phone's address of the cable, while it is there
	behind   string // that phone, for adb
	changed  chan struct{}
}

func (h *Host) phonePub() string { h.mu.Lock(); defer h.mu.Unlock(); return h.phone.Pub }

func (h *Host) Run(ctx context.Context) (err error) {
	ctx, stop := context.WithCancel(ctx)
	defer stop()
	if h.id, err = newIdentity(); err != nil {
		return err
	}
	h.finished, h.changed = make(chan error, 1), make(chan struct{}, 1)
	conf := h.id.tls(h.phonePub)
	socks := openSockets(ctx)
	for _, s := range socks {
		defer s.close()
		l, err := s.tr.Listen(conf, quicConf())
		if err != nil {
			continue
		}
		go func() {
			for {
				c, err := l.Accept(ctx)
				if err != nil {
					return
				}
				go func() {
					x, stop := context.WithTimeout(ctx, 10*time.Second)
					defer stop()
					if st, err := c.AcceptStream(x); err == nil {
						h.serve(ctx, &quicStream{st, c}, "direct")
					} else {
						c.CloseWithError(0, "")
					}
				}()
			}
		}()
	}
	if h.ADB != "" {
		if l, err := net.Listen("tcp4", "127.0.0.1:0"); err == nil {
			defer l.Close()
			go h.listenCable(ctx, l, conf)
			if c, err := net.DialTimeout("tcp4", "127.0.0.1:5037", time.Second); err == nil {
				c.Close() // (adb's own server already runs: someone else's. The phone does not keep our door)
				defer func() {
					h.mu.Lock()
					s := h.behind
					h.mu.Unlock()
					if s != "" {
						h.adb(context.Background(), "-s", s, "reverse", "--remove", "tcp:"+strconv.Itoa(cablePort))
					}
				}()
			} else {
				defer func() { h.adb(context.Background(), "kill-server") }()
			}
			go h.watchCable(ctx, l.Addr().(*net.TCPAddr).Port)
		}
	}
	var open router
	defer open.close()
	go open.find(ctx, socks, h.note)
	for {
		var s struct{ Code, ID string }
		if err := h.call(ctx, "POST", "/api/app/send", map[string]string{"pub": h.id.pub, "name": h.Name}, &s); err != nil {
			var e *StatusError
			if errors.As(err, &e) && e.Code < 500 || ctx.Err() != nil {
				return err
			}
			h.Event("wait", "server")
			if !pause(ctx, 5*time.Second) {
				return ctx.Err()
			}
			continue
		}
		h.Event("code", s.Code)
		if err, again := h.meet(ctx, s.ID, socks, &open); !again {
			del, stop := context.WithTimeout(context.Background(), 3*time.Second)
			h.call(del, "DELETE", "/api/app/send/"+s.ID, nil, nil)
			stop()
			return err
		}
	}
}

func (h *Host) note() {
	select {
	case h.changed <- struct{}{}:
	default:
	}
}

func pause(ctx context.Context, d time.Duration) bool {
	select {
	case <-ctx.Done():
		return false
	case <-time.After(d):
		return true
	}
}

// meet: one code, until the end of the transfer; again: the code has expired
func (h *Host) meet(ctx context.Context, id string, socks []*socket, open *router) (err error, again bool) {
	ctx, stop := context.WithCancel(ctx)
	defer stop()
	born := time.Now()
	me := side{Pub: h.id.pub, Name: h.Name}
	seen, relayTry, punched := 0, -1, 0
	var refreshed time.Time
	type answer struct {
		o   side
		err error
	}
	answers := make(chan answer, 1)
	var asking context.CancelFunc
	ask := func() { // (the server answers when the phone's side changes, or after 25 s)
		if asking != nil {
			asking()
		}
		var x context.Context
		x, asking = context.WithCancel(ctx)
		c := make(chan answer, 1)
		answers = c
		go func(me side, seen int) { o, err := h.exchange(x, id, me, seen); c <- answer{o, err} }(me, seen)
	}
	list := func() {
		me.Addrs = append([]string{}, open.address()...)
		h.mu.Lock()
		if h.cable != "" {
			me.Addrs = append(me.Addrs, h.cable)
		}
		h.mu.Unlock()
		me.Addrs = append(me.Addrs, addresses(ctx, socks, Resolve)...)
		refreshed = time.Now()
	}
	list()
	ask()
	tick := time.NewTicker(5 * time.Second)
	defer tick.Stop()
	for {
		select {
		case <-ctx.Done():
			return ctx.Err(), false
		case err := <-h.finished:
			return err, false
		case <-h.changed:
			list()
			ask()
		case <-tick.C:
			h.mu.Lock()
			busy, alone := h.current != nil, h.phone.Pub == ""
			h.mu.Unlock()
			if alone && time.Since(born) > codeLife {
				return nil, true
			}
			if !busy && time.Since(refreshed) > 20*time.Second { // (routers forget a port that is not used)
				was := strings.Join(me.Addrs, " ")
				list()
				if strings.Join(me.Addrs, " ") != was {
					ask()
				}
			}
		case a := <-answers:
			var e *StatusError
			select { // (over for another reason, at the same moment)
			case err := <-h.finished:
				return err, false
			default:
			}
			if errors.As(a.err, &e) && e.Code == 410 {
				return ErrReplaced, false // (not a new code: the two would take each other's place without end)
			}
			if errors.As(a.err, &e) && e.Code == 404 {
				h.mu.Lock()
				h.phone = side{}
				h.mu.Unlock()
				return nil, true // (the server was restarted: a new code)
			}
			if a.err != nil {
				if errors.As(a.err, &e) && e.Code < 500 {
					return a.err, false
				}
				if !pause(ctx, 2*time.Second) {
					return ctx.Err(), false
				}
				ask()
				continue
			}
			if a.o.N > seen {
				seen = a.o.N
				h.mu.Lock()
				h.phone = a.o
				h.mu.Unlock()
				if a.o.Done {
					return nil, false
				}
				if punched != a.o.Try || a.o.Try == 0 {
					punched = a.o.Try
					go punch(ctx, socks, a.o.Addrs)
				}
				if a.o.Relay && relayTry != a.o.Try {
					relayTry = a.o.Try
					go func() {
						c, err := h.relay(ctx, id, h.id.pub)
						if err != nil {
							return
						}
						h.secure(ctx, c, h.id.tls(h.phonePub), "relay")
					}()
				}
			}
			ask()
		}
	}
}

// punch: packets towards every address of the phone, so that this side's router lets its own in
func punch(ctx context.Context, socks []*socket, to []string) {
	b := []byte("\x01inksplash2") // (not QUIC's: its first byte says so)
	for k := range 60 {
		for _, t := range to {
			kind, a, ok := parseAddr(t)
			if !ok || kind != "u" {
				continue
			}
			for _, s := range socks {
				if a.Addr().Is4() == (s.net == "udp4") {
					s.tr.WriteTo(b, net.UDPAddrFromAddrPort(a))
				}
			}
		}
		d := 100 * time.Millisecond
		if k > 20 {
			d = 400 * time.Millisecond
		}
		if !pause(ctx, d) {
			return
		}
	}
}

func (h *Host) secure(ctx context.Context, c net.Conn, conf *tls.Config, way string) {
	x, stop := context.WithTimeout(ctx, 30*time.Second)
	defer stop()
	t := tls.Server(c, conf)
	if t.HandshakeContext(x) != nil {
		c.Close()
		return
	}
	h.serve(ctx, t, way)
}

func (h *Host) serve(ctx context.Context, c io.ReadWriteCloser, way string) {
	h.mu.Lock()
	if h.current != nil { // (the phone came back before this side saw the first connection end)
		h.current.Close()
	}
	h.current = c
	h.mu.Unlock()
	stop := context.AfterFunc(ctx, func() { c.Close() })
	defer stop()
	err := Serve(c, h.Files, func(name string) { h.Event("phone", name); h.Event("way", way) }, h.Progress, func() {
		for h.Hold.Load() && pause(ctx, 200*time.Millisecond) {
		}
	})
	if err == nil || errors.Is(err, ErrABI) || errors.Is(err, ErrChanged) {
		if err == nil { // (the phone closes once it has the last word)
			go func() { pause(ctx, 3*time.Second); c.Close() }()
			io.Copy(io.Discard, c)
		}
		c.Close()
		pause(ctx, 200*time.Millisecond) // (its last packets, before the socket goes)
		select {
		case h.finished <- err:
		default:
		}
	}
	c.Close()
	h.mu.Lock()
	mine := h.current == c
	if mine {
		h.current = nil
	}
	h.mu.Unlock()
	if mine && err != nil {
		h.Event("wait", "phone")
	}
}

// ---- the cable

func (h *Host) listenCable(ctx context.Context, l net.Listener, conf *tls.Config) {
	conf = conf.Clone()
	for {
		c, err := l.Accept()
		if err != nil {
			return
		}
		go h.secure(ctx, c, conf, "cable")
	}
}

var serial = regexp.MustCompile(`(?m)^(\S+)\s+(device|unauthorized)\b.*$`)

func (h *Host) adb(ctx context.Context, args ...string) string {
	x, stop := context.WithTimeout(ctx, 15*time.Second)
	defer stop()
	c := exec.CommandContext(x, h.ADB, args...)
	hidden(c)
	b, _ := c.Output()
	return string(b)
}

func (h *Host) watchCable(ctx context.Context, port int) {
	was := ""
	for {
		state, phone := "off", ""
		for _, m := range serial.FindAllStringSubmatch(h.adb(ctx, "devices"), -1) {
			if m[2] == "unauthorized" {
				state = "refused"
				continue
			}
			if was != "on" {
				h.adb(ctx, "-s", m[1], "reverse", "tcp:"+strconv.Itoa(cablePort), "tcp:"+strconv.Itoa(port))
			}
			if strings.Contains(h.adb(ctx, "-s", m[1], "reverse", "--list"), "tcp:"+strconv.Itoa(port)) {
				state, phone = "on", m[1]
				break
			}
		}
		if state != was {
			h.Event("cable", state)
			h.mu.Lock()
			if h.cable, h.behind = "", phone; state == "on" {
				h.cable = "t:" + netip.AddrPortFrom(netip.AddrFrom4([4]byte{127, 0, 0, 1}), cablePort).String()
			}
			h.mu.Unlock()
			h.note()
			was = state
		}
		if !pause(ctx, 3*time.Second) {
			return
		}
	}
}
