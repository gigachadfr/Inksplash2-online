package main

import (
	"encoding/binary"
	"log"
	"net"
	"strconv"
)

// NAT check (nncs1 / nncs2): 16-byte big-endian UDP messages {type, external port, external ip, extra}. The server
// fills in what it sees; depending on the type it answers from the same socket, another port, or another address,
// which lets the client classify its NAT (mapping / filtering) before peer-to-peer play.
type natCheck struct {
	primary, alt net.IP
	socks        map[string]*net.UDPConn // "ip:port"
}

var natPorts = []int{10025, 10125, 33334, 33335}

// address written in the replies' last field (the server's own address); the public one behind a cloud NAT
var natReportIP net.IP

func altPort(p int) int {
	switch p {
	case 10025:
		return 10125
	case 10125:
		return 10025
	case 33334:
		return 33335
	case 33335:
		return 33334
	}
	return p
}

func startNATCheck(primary, alt string, verbose bool) {
	n := &natCheck{primary: net.ParseIP(primary), socks: map[string]*net.UDPConn{}}
	if alt != "" {
		n.alt = net.ParseIP(alt)
	}
	ips := []net.IP{n.primary}
	if n.alt != nil {
		ips = append(ips, n.alt)
	}
	for _, ip := range ips {
		for _, p := range natPorts {
			c, err := net.ListenUDP("udp4", &net.UDPAddr{IP: ip, Port: p})
			if err != nil {
				log.Printf("[nat] cannot listen on %s:%d: %v", ip, p, err)
				continue
			}
			n.socks[ip.String()+":"+strconv.Itoa(p)] = c
		}
	}
	for key, c := range n.socks {
		go n.serve(key, c, verbose)
	}
	log.Printf("[nat] NAT check on %s (alternate address %v), ports %v", primary, alt, natPorts)
}

func (n *natCheck) sock(ip net.IP, port int) *net.UDPConn {
	return n.socks[ip.String()+":"+strconv.Itoa(port)]
}

func (n *natCheck) serve(key string, c *net.UDPConn, verbose bool) {
	la := c.LocalAddr().(*net.UDPAddr)
	buf := make([]byte, 1500)
	for {
		sz, from, err := c.ReadFromUDP(buf)
		if err != nil {
			return
		}
		// 33334 / 33335 only receive: the client checks it can reach them, a reply confuses its peer-to-peer socket
		if la.Port == 33334 || la.Port == 33335 {
			if verbose {
				log.Printf("[nat] %s: %d bytes from %s (no reply)", key, sz, from)
			}
			continue
		}
		if sz != 16 {
			log.Printf("[nat] %s: %d-byte message from %s: %x", key, sz, from, buf[:sz])
			continue
		}
		typ := binary.BigEndian.Uint32(buf)
		out := make([]byte, 16)
		binary.BigEndian.PutUint32(out, typ)
		binary.BigEndian.PutUint32(out[4:], uint32(from.Port))
		copy(out[8:12], from.IP.To4())
		if natReportIP != nil {
			copy(out[12:16], natReportIP.To4())
		} else {
			copy(out[12:16], n.primary.To4())
		}
		reply := c
		switch typ {
		case 2: // other address and port
			if n.alt != nil {
				if ip := la.IP; ip.Equal(n.alt) {
					reply = n.sock(n.primary, altPort(la.Port))
				} else {
					reply = n.sock(n.alt, altPort(la.Port))
				}
			} else {
				reply = n.sock(la.IP, altPort(la.Port))
			}
		case 3, 102: // same address, other port
			reply = n.sock(la.IP, altPort(la.Port))
		}
		if reply == nil {
			reply = c
		}
		if verbose {
			log.Printf("[nat] %s: type %d from %s (%x), reply from %s", key, typ, from, buf[:16], reply.LocalAddr())
		}
		reply.WriteToUDP(out, from)
	}
}
