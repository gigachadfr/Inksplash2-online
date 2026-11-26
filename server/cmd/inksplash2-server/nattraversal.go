package main

import (
	"log"
	"strconv"
	"strings"

	"inksplash2/server/nex"
	"inksplash2/server/prudp"
)

const protoNATTraversal = 3

// station URL parameter
func urlParam(u, key string) string {
	if i := strings.Index(u, ":/"); i >= 0 {
		u = u[i+2:]
	}
	for _, kv := range strings.Split(u, ";") {
		if k, v, ok := strings.Cut(kv, "="); ok && k == key {
			return v
		}
	}
	return ""
}

func (a *App) connByURL(u string) *prudp.Conn {
	if pid, err := strconv.ParseUint(urlParam(u, "PID"), 10, 64); err == nil && pid != 0 {
		return a.conn(pid)
	}
	if cid, err := strconv.ParseUint(urlParam(u, "RVCID"), 10, 32); err == nil && cid != 0 {
		a.online.mu.Lock()
		defer a.online.mu.Unlock()
		for _, c := range a.online.conns {
			if c.CID == uint32(cid) {
				return c
			}
		}
	}
	return nil
}

func (a *App) registerNATTraversal() {
	initiate := func(from *prudp.Conn, targets []string, probe string) {
		for _, t := range targets {
			c := a.connByURL(t)
			if c == nil {
				log.Printf("[natt] pid %d: probe target %s not online", from.PID, t)
				continue
			}
			var w nex.Writer
			w.String(probe)
			log.Printf("[natt] pid %d asks pid %d to probe %s", from.PID, c.PID, probe)
			c.Send(nex.NewRequest(protoNATTraversal, notifCall.Add(1), 2, w.B))
		}
	}
	a.handle(protoNATTraversal, 1, "NATTraversal.RequestProbeInitiation", func(c *prudp.Conn, r *nex.Reader, w *nex.Writer) uint32 {
		targets := r.ListString()
		initiate(c, targets, a.selfURL(c))
		return nex.ResultSuccess
	})
	a.handle(protoNATTraversal, 3, "NATTraversal.RequestProbeInitiationExt", func(c *prudp.Conn, r *nex.Reader, w *nex.Writer) uint32 {
		targets := r.ListString()
		probe := r.String()
		initiate(c, targets, probe)
		return nex.ResultSuccess
	})
	a.handle(protoNATTraversal, 4, "NATTraversal.ReportNATTraversalResult", func(c *prudp.Conn, r *nex.Reader, w *nex.Writer) uint32 {
		cid, ok, rtt := r.U32(), r.Bool(), r.U32()
		log.Printf("[natt] pid %d: traversal to cid %d: ok=%v rtt %d", c.PID, cid, ok, rtt)
		return nex.ResultSuccess
	})
	a.handle(protoNATTraversal, 7, "NATTraversal.ReportNATTraversalResultDetail", func(c *prudp.Conn, r *nex.Reader, w *nex.Writer) uint32 {
		cid, ok, detail, rtt := r.U32(), r.Bool(), r.S32(), r.U32()
		log.Printf("[natt] pid %d: traversal to cid %d: ok=%v detail %d rtt %d", c.PID, cid, ok, detail, rtt)
		return nex.ResultSuccess
	})
	a.handle(protoNATTraversal, 5, "NATTraversal.ReportNATProperties", func(c *prudp.Conn, r *nex.Reader, w *nex.Writer) uint32 {
		m, f, rtt := r.U32(), r.U32(), r.U32()
		log.Printf("[natt] pid %d: NAT mapping %d, filtering %d, rtt %d", c.PID, m, f, rtt)
		return nex.ResultSuccess
	})
	a.handle(protoNATTraversal, 6, "NATTraversal.GetRelaySignatureKey", func(c *prudp.Conn, r *nex.Reader, w *nex.Writer) uint32 {
		w.S32(0) // relay disabled (for now)
		w.DateTime(timeNow())
		w.String("")
		w.U16(0)
		w.S32(0)
		w.U32(0)
		return nex.ResultSuccess
	})
}

// the client's own public station URL
func (a *App) selfURL(c *prudp.Conn) string {
	a.online.mu.Lock()
	defer a.online.mu.Unlock()
	if u := a.hostURLsLocked(c.PID); len(u) > 0 {
		return u[0]
	}
	return ""
}
