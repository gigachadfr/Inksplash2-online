package prudp

import (
	"crypto/rand"
	"encoding/binary"
	"log"
	"net/http"
	"strings"
	"sync"
	"time"
)

const fragmentSize = 1300

// Handler implements the services behind one server port (1 = authentication, 2 = secure).
type Handler interface {
	// Connect validates a CONNECT payload and returns the CONNECT acknowledgement payload.
	Connect(c *Conn, payload []byte) ([]byte, error)
	// Message receives one complete reliable message (RMC).
	Message(c *Conn, msg []byte)
	Closed(c *Conn)
}

type Server struct {
	Handlers map[uint8]Handler // by server port
	Verbose  bool
}

// Conn is one PRUDP virtual connection inside a WebSocket.
type Conn struct {
	ws         *wsConn
	srv        *Server
	handler    Handler
	localPort  uint8
	remotePort uint8
	remoteType uint8
	Remote     string // client address

	mu         sync.Mutex
	closed     bool
	outSeq     uint16
	pending    map[uint16]*outPacket
	inNext     uint16
	inBuf      map[uint16]*Packet
	frags      []byte
	support    []byte
	fragNo     uint8
	connectAck *Packet

	// set by the handler
	PID        uint64
	CID        uint32
	SessionKey []byte
	Data       any
}

type outPacket struct {
	raw   []byte
	sent  time.Time
	tries int
}

type session struct {
	ws    *wsConn
	srv   *Server
	addr  string
	mu    sync.Mutex
	conns map[[2]uint8]*Conn // (client port, server port)
}

// TrustProxy: the listener is a loopback behind an HTTPS proxy (Cloudflare tunnel); the client's address is in
// CF-Connecting-IP / X-Forwarded-For (first entry). Otherwise those headers are ignored.
var TrustProxy bool

// ClientAddr: the client's address ("ip" behind a proxy, else "ip:port").
func ClientAddr(r *http.Request) string {
	if TrustProxy {
		if ip := strings.TrimSpace(r.Header.Get("CF-Connecting-IP")); ip != "" {
			return ip
		}
		if f := r.Header.Get("X-Forwarded-For"); f != "" {
			ip, _, _ := strings.Cut(f, ",")
			return strings.TrimSpace(ip)
		}
	}
	return r.RemoteAddr
}

func (s *Server) ServeHTTP(w http.ResponseWriter, r *http.Request) {
	ws, err := upgrade(w, r)
	if err != nil {
		http.Error(w, "websocket only", http.StatusBadRequest)
		return
	}
	addr := ClientAddr(r)
	log.Printf("[prudp] %s: websocket open (host %s)", addr, r.Host)
	ss := &session{ws: ws, srv: s, addr: addr, conns: map[[2]uint8]*Conn{}}
	defer func() {
		ws.close()
		ss.mu.Lock()
		cs := ss.conns
		ss.conns = map[[2]uint8]*Conn{}
		ss.mu.Unlock()
		for _, c := range cs {
			c.shutdown()
		}
		log.Printf("[prudp] %s: websocket closed", addr)
	}()
	for {
		msg, err := ws.read()
		if err != nil {
			return
		}
		pkts, err := decode(msg)
		if err != nil {
			log.Printf("[prudp] %s: %v", addr, err)
		}
		for _, p := range pkts {
			ss.handle(p)
		}
	}
}

func (ss *session) send(p *Packet) { ss.ws.write(p.encode()) }

func reply(p *Packet, typ uint8, flags uint16) *Packet {
	return &Packet{SrcType: p.DstType, DstType: p.SrcType, SrcPort: p.DstPort, DstPort: p.SrcPort, Type: typ, Flags: flags,
		Seq: p.Seq, Fragment: p.Fragment}
}

func (ss *session) handle(p *Packet) {
	if ss.srv.Verbose {
		log.Printf("[prudp] %s <- %s", ss.addr, p)
	}
	key := [2]uint8{p.SrcPort, p.DstPort}
	h := ss.srv.Handlers[p.DstPort]
	if h == nil {
		log.Printf("[prudp] %s: packet for unknown server port %d", ss.addr, p.DstPort)
		return
	}
	switch {
	case p.Type == TypeSyn && p.Flags&FlagAck == 0:
		sig := make([]byte, 16)
		rand.Read(sig)
		a := reply(p, TypeSyn, FlagAck)
		a.Seq, a.Fragment = 0, 0
		a.Options = []Option{{OptSupport, supportOf(p)}, {OptConnSig, sig}}
		ss.send(a)
		return
	case p.Type == TypeConnect && p.Flags&FlagAck == 0:
		ss.mu.Lock()
		c := ss.conns[key]
		ss.mu.Unlock()
		if c == nil {
			c = &Conn{ws: ss.ws, srv: ss.srv, handler: h, localPort: p.DstPort, remotePort: p.SrcPort, remoteType: p.SrcType,
				Remote: ss.addr, outSeq: 1, pending: map[uint16]*outPacket{}, inNext: p.Seq + 1, inBuf: map[uint16]*Packet{},
				support: supportOf(p)}
			resp, err := h.Connect(c, p.Payload)
			if err != nil {
				log.Printf("[prudp] %s: connection to port %d refused: %v", ss.addr, p.DstPort, err)
				return
			}
			ss.mu.Lock()
			ss.conns[key] = c
			ss.mu.Unlock()
			go c.resender()
			a := reply(p, TypeConnect, FlagAck|FlagHasSize)
			a.Options = []Option{{OptSupport, c.support}}
			a.Payload = resp
			c.connectAck = a
		}
		if c.connectAck != nil {
			ss.send(c.connectAck)
		}
		return
	}
	ss.mu.Lock()
	c := ss.conns[key]
	ss.mu.Unlock()
	if c == nil {
		if p.Type == TypeDisconnect {
			ss.send(reply(p, TypeDisconnect, FlagAck))
		}
		return
	}
	c.handle(p)
	if c.isClosed() {
		ss.mu.Lock()
		delete(ss.conns, key)
		ss.mu.Unlock()
	}
}

func supportOf(p *Packet) []byte {
	if v := p.Opt(OptSupport); len(v) == 4 {
		return v
	}
	return []byte{6, 0, 0, 0}
}

func (c *Conn) isClosed() bool { c.mu.Lock(); defer c.mu.Unlock(); return c.closed }

// Closed: the client is gone.
func (c *Conn) Closed() bool { return c.isClosed() }

func (c *Conn) handle(p *Packet) {
	if p.Flags&FlagMultiAck != 0 {
		c.aggregateAck(p.Payload)
		return
	}
	if p.Flags&FlagAck != 0 {
		c.mu.Lock()
		if p.Type == TypeData || p.Type == TypePing || p.Type == TypeDisconnect {
			delete(c.pending, p.Seq)
		}
		c.mu.Unlock()
		return
	}
	if p.Flags&FlagNeedAck != 0 {
		a := reply(p, p.Type, FlagAck)
		c.ws.write(a.encode())
		if p.Type == TypeDisconnect {
			c.ws.write(a.encode())
			c.ws.write(a.encode())
		}
	}
	if p.Type == TypeDisconnect {
		log.Printf("[prudp] %s: port %d disconnected (pid %d)", c.Remote, c.localPort, c.PID)
		c.shutdown()
		return
	}
	if p.Flags&FlagReliable == 0 {
		if p.Type == TypeData && len(p.Payload) > 0 {
			c.handler.Message(c, p.Payload)
		}
		return
	}
	// reliable: in order, reassembled
	var ready [][]byte
	c.mu.Lock()
	if int16(p.Seq-c.inNext) >= 0 {
		c.inBuf[p.Seq] = p
	}
	for {
		q := c.inBuf[c.inNext]
		if q == nil {
			break
		}
		delete(c.inBuf, c.inNext)
		c.inNext++
		if q.Type != TypeData {
			continue
		}
		c.frags = append(c.frags, q.Payload...)
		if q.Fragment == 0 {
			ready = append(ready, c.frags)
			c.frags = nil
		}
	}
	c.mu.Unlock()
	for _, m := range ready {
		c.handler.Message(c, m)
	}
}

func (c *Conn) aggregateAck(b []byte) {
	if len(b) < 4 {
		return
	}
	n := int(b[1])
	base := binary.LittleEndian.Uint16(b[2:])
	c.mu.Lock()
	defer c.mu.Unlock()
	for s := range c.pending {
		if int16(s-base) <= 0 {
			delete(c.pending, s)
		}
	}
	for i := 0; i < n && 4+2*i+2 <= len(b); i++ {
		delete(c.pending, binary.LittleEndian.Uint16(b[4+2*i:]))
	}
}

// Send sends one reliable message (fragmented as needed).
func (c *Conn) Send(msg []byte) {
	c.mu.Lock()
	defer c.mu.Unlock()
	if c.closed {
		return
	}
	for first := true; first || len(msg) > 0; first = false {
		n := min(len(msg), fragmentSize)
		chunk := msg[:n]
		msg = msg[n:]
		frag := uint8(0)
		if len(msg) > 0 {
			c.fragNo++
			frag = c.fragNo
		} else {
			if c.fragNo > 0 {
				c.fragNo = 0
			}
		}
		p := &Packet{SrcType: StreamSecure, DstType: c.remoteType, SrcPort: c.localPort, DstPort: c.remotePort, Type: TypeData,
			Flags: FlagReliable | FlagNeedAck | FlagHasSize, Seq: c.outSeq, Fragment: frag, Payload: chunk}
		c.outSeq++
		raw := p.encode()
		c.pending[p.Seq] = &outPacket{raw: raw, sent: time.Now()}
		c.ws.write(raw)
		if c.srv.Verbose {
			log.Printf("[prudp] %s -> %s", c.Remote, p)
		}
	}
}

func (c *Conn) resender() {
	t := time.NewTicker(500 * time.Millisecond)
	defer t.Stop()
	for range t.C {
		c.mu.Lock()
		if c.closed {
			c.mu.Unlock()
			return
		}
		dead := false
		for _, o := range c.pending {
			if time.Since(o.sent) > 1500*time.Millisecond {
				o.tries++
				o.sent = time.Now()
				if o.tries > 20 {
					dead = true
					break
				}
				c.ws.write(o.raw)
			}
		}
		c.mu.Unlock()
		if dead {
			log.Printf("[prudp] %s: port %d: no acknowledgement, dropping connection", c.Remote, c.localPort)
			c.shutdown()
			return
		}
	}
}

func (c *Conn) shutdown() {
	c.mu.Lock()
	if c.closed {
		c.mu.Unlock()
		return
	}
	c.closed = true
	c.pending = map[uint16]*outPacket{}
	c.mu.Unlock()
	c.handler.Closed(c)
}
