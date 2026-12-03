package main

import (
	"log"
	"net"
	"strings"
	"sync"
	"time"

	"inksplash2/server/nex"
	"inksplash2/server/prudp"
)

// Online players (secure connections), by PID.
type presence struct {
	mu    sync.Mutex
	conns map[uint64]*prudp.Conn
	urls  map[uint64][]string
}

func (a *App) onDisconnect(c *prudp.Conn) {
	a.online.mu.Lock()
	if a.online.conns[c.PID] == c {
		delete(a.online.conns, c.PID)
		delete(a.online.urls, c.PID)
	}
	a.online.mu.Unlock()
	a.store.Update(c.PID, func(acc *Account) { acc.LastSeen = time.Now().UTC() })
	a.leaveAll(c)
}

// publicURL: the client's station URL as seen from the server (its public address).
func publicURL(c *prudp.Conn, local string) string {
	host, _, err := net.SplitHostPort(c.Remote)
	if err != nil {
		host = c.Remote
	}
	parts := strings.Split(local, ";")
	for i, p := range parts {
		if strings.HasPrefix(p, "prudp:/address=") || strings.HasPrefix(p, "prudps:/address=") || strings.HasPrefix(p, "udp:/address=") {
			scheme := p[:strings.Index(p, "address=")]
			parts[i] = scheme + "address=" + host
		} else if strings.HasPrefix(p, "address=") {
			parts[i] = "address=" + host
		}
	}
	u := strings.Join(parts, ";")
	if !strings.Contains(u, "type=") {
		u += ";type=3"
	} else {
		u = strings.Replace(u, "type=2", "type=3", 1)
	}
	return u
}

// urlKey: scheme + address + port of a station URL (the parameters that identify it).
func urlKey(u string) string {
	scheme, rest, _ := strings.Cut(u, "/")
	var addr, port string
	for _, p := range strings.Split(rest, ";") {
		if v, ok := strings.CutPrefix(p, "address="); ok {
			addr = v
		} else if v, ok := strings.CutPrefix(p, "port="); ok {
			port = v
		}
	}
	return scheme + "/" + addr + ":" + port
}

// withParam adds k=v to a station URL that has no k yet.
func withParam(u, k, v string) string {
	if strings.Contains(u, "/"+k+"=") || strings.Contains(u, ";"+k+"=") {
		return u
	}
	return u + ";" + k + "=" + v
}

func (a *App) register(c *prudp.Conn, urls []string) (uint32, string) {
	a.online.mu.Lock()
	a.online.conns[c.PID] = c
	a.online.urls[c.PID] = urls
	a.online.mu.Unlock()
	pub := ""
	if len(urls) > 0 {
		pub = publicURL(c, urls[0])
	}
	log.Printf("[secure] pid %d registered: %v -> public %s", c.PID, urls, pub)
	return c.CID, pub
}

func (a *App) registerSecure() {
	a.handle(protoSecure, 1, "SecureConnection.Register", func(c *prudp.Conn, r *nex.Reader, w *nex.Writer) uint32 {
		urls := r.ListString()
		cid, pub := a.register(c, urls)
		w.Result(nex.ResultSuccess)
		w.U32(cid)
		w.String(pub)
		return nex.ResultSuccess
	})
	a.handle(protoSecure, 4, "SecureConnection.RegisterEx", func(c *prudp.Conn, r *nex.Reader, w *nex.Writer) uint32 {
		urls := r.ListString()
		name, _ := r.AnyData()
		log.Printf("[secure] RegisterEx login data %q", name)
		cid, pub := a.register(c, urls)
		w.Result(nex.ResultSuccess)
		w.U32(cid)
		w.String(pub)
		return nex.ResultSuccess
	})
	a.handle(protoSecure, 7, "SecureConnection.ReplaceURL", func(c *prudp.Conn, r *nex.Reader, w *nex.Writer) uint32 {
		old, nu := r.String(), r.String()
		log.Printf("[secure] pid %d replace url %s -> %s", c.PID, old, nu)
		// The client's old URL carries PID/RVCID that the registered one lacks: match on scheme, address and port.
		// The replaced URL (Pia's real UDP port after the NAT check) goes first: hostURLsLocked builds the public
		// URL from it (2026-11-28: the joiner got the registered virtual ports 3/4 and left at once).
		a.online.mu.Lock()
		list := a.online.urls[c.PID]
		replaced := false
		for i, u := range list {
			if urlKey(u) == urlKey(old) {
				list = append(append([]string{nu}, list[:i]...), list[i+1:]...)
				replaced = true
				break
			}
		}
		if !replaced {
			list = append([]string{nu}, list...)
			log.Printf("[secure] pid %d replace url: no registered URL matched, added", c.PID)
		}
		a.online.urls[c.PID] = list
		a.online.mu.Unlock()
		return nex.ResultSuccess
	})
	a.handle(protoSecure, 8, "SecureConnection.SendReport", func(c *prudp.Conn, r *nex.Reader, w *nex.Writer) uint32 {
		id := r.U32()
		data := r.QBuffer()
		log.Printf("[secure] pid %d report %#x: %x", c.PID, id, data)
		return nex.ResultSuccess
	})
}

// matchmaking state (filled in by the matchmaking services)
func (a *App) leaveAll(c *prudp.Conn) {
	a.mm.mu.Lock()
	defer a.mm.mu.Unlock()
	a.leaveAllLocked(c.PID, notifDisconnected)
}
