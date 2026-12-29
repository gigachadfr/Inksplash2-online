package send

// link.go: how the two devices of one player find each other. The server makes them meet (server/cmd/inksplash2-server/send.go): the PC
// gets a code, the phone gives it, both signed in to the same account; each learns the other's addresses and the fingerprint of its
// certificate, made for this one time. Then, best first: the USB cable (adb), a direct connection (QUIC on UDP, whose first packets open
// the way through both routers; IPv6, IPv4, or the same network), and only when none works the server's relay, which is slow and sees
// nothing but encrypted bytes. Every way ends in TLS 1.3 where each side accepts the other's certificate and no other.

import (
	"bytes"
	"context"
	"crypto/ed25519"
	"crypto/rand"
	"crypto/sha256"
	"crypto/tls"
	"crypto/x509"
	"crypto/x509/pkix"
	"encoding/binary"
	"encoding/hex"
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"math/big"
	"net"
	"net/http"
	"net/netip"
	"strings"
	"sync"
	"time"

	"github.com/gorilla/websocket"
	"github.com/quic-go/quic-go"
)

// ---- who

type identity struct {
	cert tls.Certificate
	pub  string // SHA-256 of the certificate
}

func newIdentity() (*identity, error) {
	pub, key, err := ed25519.GenerateKey(rand.Reader)
	if err != nil {
		return nil, err
	}
	n, _ := rand.Int(rand.Reader, big.NewInt(1<<62))
	t := &x509.Certificate{SerialNumber: n, Subject: pkix.Name{CommonName: "inksplash2"}, NotBefore: time.Now().Add(-48 * time.Hour), NotAfter: time.Now().Add(20 * 24 * time.Hour)}
	der, err := x509.CreateCertificate(rand.Reader, t, t, pub, key)
	if err != nil {
		return nil, err
	}
	h := sha256.Sum256(der)
	return &identity{tls.Certificate{Certificate: [][]byte{der}, PrivateKey: key}, hex.EncodeToString(h[:])}, nil
}

// tls: this side's certificate, and only the one of the other side (its fingerprint, asked when it comes)
func (i *identity) tls(other func() string) *tls.Config {
	return &tls.Config{MinVersion: tls.VersionTLS13, Certificates: []tls.Certificate{i.cert}, NextProtos: []string{"inkget"}, ServerName: "inksplash2",
		InsecureSkipVerify: true, ClientAuth: tls.RequireAnyClientCert, SessionTicketsDisabled: true, // (checked below, on every connection)
		VerifyConnection: func(cs tls.ConnectionState) error {
			if len(cs.PeerCertificates) == 0 {
				return errors.New("no certificate")
			}
			h := sha256.Sum256(cs.PeerCertificates[0].Raw)
			if want := other(); want == "" || hex.EncodeToString(h[:]) != want {
				return errors.New("another device")
			}
			return nil
		}}
}

// ---- the server

// API: the server, for a signed-in player
type API struct {
	Base string
	Cred func() string
	HTTP *http.Client // (its Transport also opens the relay)
	TLS  *tls.Config
	Dial func(ctx context.Context, network, addr string) (net.Conn, error)
}

type StatusError struct {
	Code int
	Text string
}

func (e *StatusError) Error() string { return fmt.Sprintf("server: %d %s", e.Code, e.Text) }

func (a *API) call(ctx context.Context, method, path string, in, out any) error {
	b, err := json.Marshal(in)
	if err != nil {
		return err
	}
	req, err := http.NewRequestWithContext(ctx, method, a.Base+path, bytes.NewReader(b))
	if err != nil {
		return err
	}
	req.Header.Set("X-Inksplash-Credential", a.Cred())
	req.Header.Set("Content-Type", "application/json")
	req.Header.Set("User-Agent", "Inksplash2-Send")
	resp, err := a.HTTP.Do(req)
	if err != nil {
		return err
	}
	defer resp.Body.Close()
	r := io.LimitReader(resp.Body, 1<<20)
	if resp.StatusCode != 200 {
		var e struct{ Error string }
		json.NewDecoder(r).Decode(&e)
		return &StatusError{resp.StatusCode, e.Error}
	}
	if out == nil {
		return nil
	}
	return json.NewDecoder(r).Decode(out)
}

// side: what one device says of itself
type side struct {
	Pub   string   `json:"pub"`
	Name  string   `json:"name"`
	Addrs []string `json:"addrs"` // "u:ip:port" UDP, "t:ip:port" TCP
	Relay bool     `json:"relay"` // asks to meet on the relay
	Try   int      `json:"try"`
	Done  bool     `json:"done"` // the phone has everything
	N     int      `json:"n"`    // (the server's count of the changes)
}

func (a *API) exchange(ctx context.Context, id string, me side, seen int) (o side, err error) {
	ctx, stop := context.WithTimeout(ctx, 40*time.Second)
	defer stop()
	err = a.call(ctx, "POST", "/api/app/send/"+id, struct {
		side
		Seen int `json:"seen"`
	}{me, seen}, &o)
	return
}

func (a *API) relay(ctx context.Context, id, pub string) (net.Conn, error) {
	d := websocket.Dialer{HandshakeTimeout: 45 * time.Second, NetDialContext: a.Dial, TLSClientConfig: a.TLS, ReadBufferSize: 1 << 16, WriteBufferSize: 1 << 16}
	c, resp, err := d.DialContext(ctx, "ws"+strings.TrimPrefix(a.Base, "http")+"/api/app/send/"+id+"/relay?pub="+pub,
		http.Header{"X-Inksplash-Credential": {a.Cred()}, "User-Agent": {"Inksplash2-Send"}})
	if err != nil {
		if resp != nil {
			return nil, &StatusError{resp.StatusCode, "relay"}
		}
		return nil, err
	}
	return newWSConn(c), nil
}

// wsConn: a WebSocket as a plain connection
type wsConn struct {
	*websocket.Conn
	r    io.Reader
	mu   sync.Mutex
	stop chan struct{}
	once sync.Once
}

func newWSConn(c *websocket.Conn) *wsConn {
	w := &wsConn{Conn: c, stop: make(chan struct{})}
	alive := func() { c.SetReadDeadline(time.Now().Add(40 * time.Second)) }
	alive()
	c.SetPongHandler(func(string) error { alive(); return nil })
	go func() {
		t := time.NewTicker(12 * time.Second)
		defer t.Stop()
		for {
			select {
			case <-w.stop:
				return
			case <-t.C:
				if c.WriteControl(websocket.PingMessage, nil, time.Now().Add(20*time.Second)) != nil {
					return
				}
			}
		}
	}()
	return w
}
func (w *wsConn) Read(b []byte) (int, error) {
	for {
		if w.r == nil {
			k, r, err := w.Conn.NextReader()
			if err != nil {
				return 0, err
			}
			if k != websocket.BinaryMessage {
				continue
			}
			w.r = r
		}
		n, err := w.r.Read(b)
		if err == io.EOF {
			w.r, err = nil, nil
		}
		if n > 0 {
			w.Conn.SetReadDeadline(time.Now().Add(40 * time.Second))
		}
		if n > 0 || err != nil {
			return n, err
		}
	}
}
func (w *wsConn) Write(b []byte) (int, error) {
	w.mu.Lock()
	defer w.mu.Unlock()
	n := 0
	for len(b) > 0 {
		k := min(len(b), 1<<15)
		if err := w.Conn.WriteMessage(websocket.BinaryMessage, b[:k]); err != nil {
			return n, err
		}
		n, b = n+k, b[k:]
	}
	return n, nil
}
func (w *wsConn) SetDeadline(t time.Time) error    { return nil } // (its own, above)
func (w *wsConn) SetReadDeadline(time.Time) error  { return nil }
func (w *wsConn) SetWriteDeadline(time.Time) error { return nil }
func (w *wsConn) Close() error {
	w.once.Do(func() { close(w.stop) })
	return w.Conn.Close()
}

// ---- UDP

var stunServers = []string{"stun.l.google.com:19302", "stun.cloudflare.com:3478"}

// socket: one UDP port, for the connection itself and for what opens its way
type socket struct {
	net  string // udp4, udp6
	pc   *net.UDPConn
	tr   *quic.Transport
	mu   sync.Mutex
	wait map[string]chan netip.AddrPort // STUN questions
}

func quicConf() *quic.Config {
	return &quic.Config{HandshakeIdleTimeout: 5 * time.Second, MaxIdleTimeout: 20 * time.Second, KeepAlivePeriod: 5 * time.Second, MaxIncomingStreams: 4,
		InitialStreamReceiveWindow: 4 << 20, MaxStreamReceiveWindow: 32 << 20, InitialConnectionReceiveWindow: 6 << 20, MaxConnectionReceiveWindow: 48 << 20}
}

func openSockets(ctx context.Context) (list []*socket) {
	for _, n := range []string{"udp4", "udp6"} {
		pc, err := net.ListenUDP(n, nil)
		if err != nil {
			continue
		}
		s := &socket{net: n, pc: pc, tr: &quic.Transport{Conn: pc}, wait: map[string]chan netip.AddrPort{}}
		go s.listen(ctx)
		list = append(list, s)
	}
	return
}

func (s *socket) close() { s.tr.Close(); s.pc.Close() }

func (s *socket) listen(ctx context.Context) {
	b := make([]byte, 1500)
	for {
		n, _, err := s.tr.ReadNonQUICPacket(ctx, b)
		if err != nil {
			return
		}
		if id, a, ok := stunAnswer(b[:n]); ok {
			s.mu.Lock()
			if c := s.wait[id]; c != nil {
				select {
				case c <- a:
				default:
				}
			}
			s.mu.Unlock()
		}
	}
}

func (s *socket) port() int { return s.pc.LocalAddr().(*net.UDPAddr).Port }

// outside: this socket as the Internet sees it
func (s *socket) outside(ctx context.Context, resolve func(string) []netip.Addr) (netip.AddrPort, bool) {
	ctx, stop := context.WithTimeout(ctx, 1800*time.Millisecond)
	defer stop()
	id := make([]byte, 12)
	rand.Read(id)
	c := make(chan netip.AddrPort, 1)
	s.mu.Lock()
	s.wait[string(id)] = c
	s.mu.Unlock()
	defer func() { s.mu.Lock(); delete(s.wait, string(id)); s.mu.Unlock() }()
	q := append([]byte{0, 1, 0, 0, 0x21, 0x12, 0xa4, 0x42}, id...)
	var to []*net.UDPAddr
	for _, h := range stunServers {
		host, port, _ := net.SplitHostPort(h)
		for _, ip := range resolve(host) {
			if ip.Is4() == (s.net == "udp4") {
				p, _ := net.LookupPort("udp", port)
				to = append(to, net.UDPAddrFromAddrPort(netip.AddrPortFrom(ip, uint16(p))))
				break
			}
		}
	}
	for len(to) > 0 {
		for _, a := range to {
			s.tr.WriteTo(q, a)
		}
		select {
		case a := <-c:
			return a, true
		case <-ctx.Done():
			return netip.AddrPort{}, false
		case <-time.After(400 * time.Millisecond):
		}
	}
	return netip.AddrPort{}, false
}

func stunAnswer(b []byte) (id string, a netip.AddrPort, ok bool) {
	if len(b) < 20 || b[0] != 1 || b[1] != 1 || binary.BigEndian.Uint32(b[4:]) != 0x2112a442 {
		return
	}
	id = string(b[8:20])
	for r := b[20:]; len(r) >= 4; {
		t, n := binary.BigEndian.Uint16(r), int(binary.BigEndian.Uint16(r[2:]))
		if len(r) < 4+n {
			return
		}
		v := r[4 : 4+n]
		if t == 0x20 && (n == 8 || n == 20) {
			ip := bytes.Clone(v[4:])
			for k := range ip {
				ip[k] ^= b[4+k]
			}
			x, _ := netip.AddrFromSlice(ip)
			return id, netip.AddrPortFrom(x, binary.BigEndian.Uint16(v[2:])^0x2112), true
		}
		r = r[min(len(r), 4+(n+3)&^3):]
	}
	return
}

// inside: this machine's own addresses. A phone's system does not list them: the one it would use is asked for instead.
func inside() (list []netip.Addr) {
	add := func(ip netip.Addr) {
		ip = ip.Unmap().WithZone("")
		if !ip.IsGlobalUnicast() || len(list) >= 12 {
			return
		}
		for _, o := range list {
			if o == ip {
				return
			}
		}
		list = append(list, ip)
	}
	for _, t := range []string{"1.1.1.1:53", "[2606:4700:4700::1111]:53"} { // (nothing is sent: the system only chooses the way)
		if c, err := net.Dial("udp", t); err == nil {
			if a, ok := netip.AddrFromSlice(c.LocalAddr().(*net.UDPAddr).IP); ok {
				add(a)
			}
			c.Close()
		}
	}
	ifs, _ := net.Interfaces()
	for _, i := range ifs {
		if i.Flags&net.FlagUp == 0 || i.Flags&net.FlagLoopback != 0 || strings.HasPrefix(i.Name, "docker") || strings.HasPrefix(i.Name, "br-") || strings.HasPrefix(i.Name, "veth") {
			continue
		}
		as, _ := i.Addrs()
		for _, a := range as {
			if n, ok := a.(*net.IPNet); ok {
				if ip, ok := netip.AddrFromSlice(n.IP); ok {
					add(ip)
				}
			}
		}
	}
	return
}

// addresses: where the other device can try to reach these sockets
func addresses(ctx context.Context, socks []*socket, resolve func(string) []netip.Addr) (list []string) {
	ips := inside()
	found := make([]string, len(socks))
	var wg sync.WaitGroup
	for k, s := range socks {
		for _, ip := range ips {
			if ip.Is4() == (s.net == "udp4") {
				list = append(list, "u:"+netip.AddrPortFrom(ip, uint16(s.port())).String())
			}
		}
		wg.Go(func() {
			if a, ok := s.outside(ctx, resolve); ok {
				found[k] = "u:" + a.String()
			}
		})
	}
	wg.Wait()
	for _, f := range found {
		if f != "" && !strings.Contains("\n"+strings.Join(list, "\n")+"\n", "\n"+f+"\n") {
			list = append(list, f)
		}
	}
	return
}

func parseAddr(s string) (kind string, a netip.AddrPort, ok bool) {
	kind, r, _ := strings.Cut(s, ":")
	a, err := netip.ParseAddrPort(r)
	return kind, a, err == nil && a.Port() != 0 && !a.Addr().IsMulticast() && !a.Addr().IsUnspecified()
}

// quicStream: one QUIC connection with its only stream
type quicStream struct {
	*quic.Stream
	c *quic.Conn
}

func (q *quicStream) Close() error { q.Stream.Close(); return q.c.CloseWithError(0, "") }

// Resolve: the system's names
func Resolve(host string) (list []netip.Addr) {
	ctx, stop := context.WithTimeout(context.Background(), 3*time.Second)
	defer stop()
	l, _ := net.DefaultResolver.LookupNetIP(ctx, "ip", host)
	for _, a := range l {
		list = append(list, a.Unmap())
	}
	return
}

// ---- the phone's identity, kept between two runs of the app

func (s *session) keep(i *identity) {
	s.DER = i.cert.Certificate[0]
	s.Key = i.cert.PrivateKey.(ed25519.PrivateKey).Seed()
}

func (s *session) identity() (*identity, error) {
	if len(s.Key) != ed25519.SeedSize || len(s.DER) == 0 {
		return nil, errors.New("no key")
	}
	h := sha256.Sum256(s.DER)
	return &identity{tls.Certificate{Certificate: [][]byte{s.DER}, PrivateKey: ed25519.NewKeyFromSeed(s.Key)}, hex.EncodeToString(h[:])}, nil
}

// ForTests: nothing is asked outside this program, and the progress is told at every step
func ForTests() { forTests.Do(func() { stunServers, tick, noRouter = nil, 0, true }) }

var forTests sync.Once
