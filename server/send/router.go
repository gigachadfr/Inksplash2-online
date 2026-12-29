package send

// router.go: asks the home router (UPnP) to let the phone's packets in, for the time of the transfer. For phones whose network gives
// each destination another port, which the first packets of both sides cannot open. Not every router answers; nothing depends on it.

import (
	"bufio"
	"bytes"
	"context"
	"encoding/xml"
	"fmt"
	"io"
	"net"
	"net/http"
	"net/netip"
	"net/url"
	"regexp"
	"strings"
	"sync"
	"time"
)

var noRouter bool

type router struct {
	mu            sync.Mutex
	addr          string
	control, kind string
	port          int
	gone          bool
}

func (r *router) address() []string {
	r.mu.Lock()
	defer r.mu.Unlock()
	if r.addr == "" {
		return nil
	}
	return []string{r.addr}
}

func (r *router) find(ctx context.Context, socks []*socket, note func()) {
	var s *socket
	for _, o := range socks {
		if o.net == "udp4" {
			s = o
		}
	}
	if s == nil || noRouter {
		return
	}
	for _, ip := range inside() {
		if ip.Is4() && ip.IsPrivate() && r.open(ctx, ip, s.port()) {
			note()
			return
		}
	}
}

func (r *router) open(ctx context.Context, me netip.Addr, port int) bool {
	c, err := net.ListenUDP("udp4", &net.UDPAddr{IP: me.AsSlice()})
	if err != nil {
		return false
	}
	defer c.Close()
	for _, t := range []string{"urn:schemas-upnp-org:service:WANIPConnection:1", "urn:schemas-upnp-org:service:WANPPPConnection:1", "urn:schemas-upnp-org:device:InternetGatewayDevice:1"} {
		fmt.Fprintf(writerTo{c}, "M-SEARCH * HTTP/1.1\r\nHOST: 239.255.255.250:1900\r\nMAN: \"ssdp:discover\"\r\nMX: 2\r\nST: %s\r\n\r\n", t)
	}
	c.SetReadDeadline(time.Now().Add(3 * time.Second))
	b, tried := make([]byte, 2048), map[string]bool{}
	for {
		n, from, err := c.ReadFromUDPAddrPort(b)
		if err != nil {
			return false
		}
		resp, err := http.ReadResponse(bufio.NewReader(bytes.NewReader(b[:n])), nil)
		if err != nil {
			continue
		}
		u, err := url.Parse(resp.Header.Get("Location"))
		if err != nil || u.Hostname() != from.Addr().Unmap().String() || tried[u.String()] || !from.Addr().Unmap().IsPrivate() {
			continue
		}
		tried[u.String()] = true
		if r.ask(ctx, u, me, port) {
			return true
		}
	}
}

type writerTo struct{ c *net.UDPConn }

func (w writerTo) Write(b []byte) (int, error) {
	return w.c.WriteToUDP(b, &net.UDPAddr{IP: net.IPv4(239, 255, 255, 250), Port: 1900})
}

type upnpDevice struct {
	Services []struct {
		Type    string `xml:"serviceType"`
		Control string `xml:"controlURL"`
	} `xml:"serviceList>service"`
	Devices []upnpDevice `xml:"deviceList>device"`
}

func (d *upnpDevice) wan() (kind, control string) {
	for _, s := range d.Services {
		if strings.Contains(s.Type, ":WANIPConnection:") || strings.Contains(s.Type, ":WANPPPConnection:") {
			return s.Type, s.Control
		}
	}
	for k := range d.Devices {
		if t, c := d.Devices[k].wan(); c != "" {
			return t, c
		}
	}
	return
}

var upnpHTTP = &http.Client{Timeout: 4 * time.Second, CheckRedirect: func(*http.Request, []*http.Request) error { return http.ErrUseLastResponse }}

func (r *router) ask(ctx context.Context, u *url.URL, me netip.Addr, port int) bool {
	req, _ := http.NewRequestWithContext(ctx, "GET", u.String(), nil)
	resp, err := upnpHTTP.Do(req)
	if err != nil {
		return false
	}
	defer resp.Body.Close()
	var root struct {
		Base   string     `xml:"URLBase"`
		Device upnpDevice `xml:"device"`
	}
	if xml.NewDecoder(io.LimitReader(resp.Body, 1<<20)).Decode(&root) != nil {
		return false
	}
	kind, control := root.Device.wan()
	cu, err := u.Parse(control)
	if control == "" || err != nil || cu.Hostname() != u.Hostname() {
		return false
	}
	ip := regexp.MustCompile(`<NewExternalIPAddress>([0-9.]+)<`).FindStringSubmatch(soap(ctx, cu.String(), kind, "GetExternalIPAddress", ""))
	if ip == nil {
		return false
	}
	out, err := netip.ParseAddr(ip[1])
	if err != nil || out.IsPrivate() || !out.IsGlobalUnicast() || netip.MustParsePrefix("100.64.0.0/10").Contains(out) { // (another router behind it)
		return false
	}
	for _, life := range []int{7200, 0} { // (some only know "for ever": taken back at the end)
		if a := soap(ctx, cu.String(), kind, "AddPortMapping", fmt.Sprintf("<NewRemoteHost></NewRemoteHost><NewExternalPort>%d</NewExternalPort><NewProtocol>UDP</NewProtocol>"+
			"<NewInternalPort>%d</NewInternalPort><NewInternalClient>%s</NewInternalClient><NewEnabled>1</NewEnabled><NewPortMappingDescription>Inksplash2</NewPortMappingDescription>"+
			"<NewLeaseDuration>%d</NewLeaseDuration>", port, port, me, life)); strings.Contains(a, "AddPortMappingResponse") {
			r.mu.Lock()
			r.addr, r.control, r.kind, r.port = "u:"+netip.AddrPortFrom(out, uint16(port)).String(), cu.String(), kind, port
			gone := r.gone
			r.mu.Unlock()
			if gone {
				r.close()
			}
			return true
		}
	}
	return false
}

func soap(ctx context.Context, control, kind, action, args string) string {
	body := `<?xml version="1.0"?><s:Envelope xmlns:s="http://schemas.xmlsoap.org/soap/envelope/" s:encodingStyle="http://schemas.xmlsoap.org/soap/encoding/"><s:Body><u:` +
		action + ` xmlns:u="` + kind + `">` + args + `</u:` + action + `></s:Body></s:Envelope>`
	req, err := http.NewRequestWithContext(ctx, "POST", control, strings.NewReader(body))
	if err != nil {
		return ""
	}
	req.Header.Set("Content-Type", `text/xml; charset="utf-8"`)
	req.Header["SOAPAction"] = []string{`"` + kind + "#" + action + `"`}
	resp, err := upnpHTTP.Do(req)
	if err != nil {
		return ""
	}
	defer resp.Body.Close()
	b, _ := io.ReadAll(io.LimitReader(resp.Body, 1<<16))
	if resp.StatusCode != 200 {
		return ""
	}
	return string(b)
}

// close: the port is shut again
func (r *router) close() {
	r.mu.Lock()
	control, kind, port := r.control, r.kind, r.port
	r.addr, r.control, r.gone = "", "", true
	r.mu.Unlock()
	if control != "" {
		ctx, stop := context.WithTimeout(context.Background(), 3*time.Second)
		defer stop()
		soap(ctx, control, kind, "DeletePortMapping", fmt.Sprintf("<NewRemoteHost></NewRemoteHost><NewExternalPort>%d</NewExternalPort><NewProtocol>UDP</NewProtocol>", port))
	}
}
