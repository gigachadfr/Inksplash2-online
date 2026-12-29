// inksplash2-get: the phone's side of "Play on a phone": receives the player's own game from their PC (server/send). In the Android app as
// lib/<abi>/libinkget.so (android/build.sh), started by Receive.java.
//
//	inksplash2-get -server URL -dir <game folder> -state <the app's own folder> -name PHONE -abi N
//
// The first line of the standard input: {"cred":the player's credential,"code":"ABC234" or "" to go on with the last one,
// "hosts":{"name":["address",...]}} (a program alone cannot ask Android for names). Its end stops the transfer. Answers, a line each:
//
//	@@try, @@pc NAME, @@way cable|direct|relay, @@check DONE TOTAL, @@progress HAVE TOTAL, @@busy
//	@@done, or @@error code|gone|abi|space BYTES|account|TEXT
package main

import (
	"bufio"
	"context"
	"crypto/tls"
	"encoding/json"
	"errors"
	"flag"
	"fmt"
	"io"
	"net"
	"net/http"
	"net/netip"
	"os"
	"strings"
	"time"

	"inksplash2/server/send"
)

func main() {
	server := flag.String("server", "", "server URL")
	dir := flag.String("dir", "", "the game's folder")
	state := flag.String("state", "", "folder for the transfer's own files")
	name := flag.String("name", "phone", "this phone, for the PC")
	abi := flag.Int("abi", 0, "which libgame.so the app can use")
	insecure := flag.Bool("insecure", false, "accept a self-signed server certificate (local tests)")
	flag.Parse()
	var q struct {
		Cred, Code string
		Hosts      map[string][]string
	}
	in := bufio.NewReader(os.Stdin)
	line, _ := in.ReadBytes('\n')
	if json.Unmarshal(line, &q) != nil || *server == "" || *dir == "" || *state == "" {
		flag.Usage()
		os.Exit(2)
	}
	ctx, stop := context.WithCancel(context.Background())
	go func() { io.Copy(io.Discard, in); stop() }()
	resolve := func(host string) (l []netip.Addr) {
		for _, s := range q.Hosts[host] {
			if a, err := netip.ParseAddr(s); err == nil {
				l = append(l, a.Unmap())
			}
		}
		if l == nil {
			l = send.Resolve(host)
		}
		return
	}
	dial := func(ctx context.Context, network, addr string) (c net.Conn, err error) {
		host, port, _ := net.SplitHostPort(addr)
		d := net.Dialer{Timeout: 10 * time.Second}
		if _, e := netip.ParseAddr(host); e == nil {
			return d.DialContext(ctx, network, addr)
		}
		err = errors.New("no address for " + host)
		for _, a := range resolve(host) {
			if c, err = d.DialContext(ctx, network, net.JoinHostPort(a.String(), port)); err == nil {
				return
			}
		}
		return
	}
	conf := &tls.Config{InsecureSkipVerify: *insecure}
	g := &send.Get{API: send.API{Base: strings.TrimRight(*server, "/"), Cred: func() string { return q.Cred }, TLS: conf, Dial: dial,
		HTTP: &http.Client{Transport: &http.Transport{DialContext: dial, TLSClientConfig: conf, IdleConnTimeout: 60 * time.Second}}},
		Phone:    &send.Phone{Dir: *dir, State: *state, Name: *name, ABI: *abi, Space: free},
		Resolve:  resolve,
		Event:    func(k, v string) { fmt.Printf("@@%s %s\n", k, v) },
		Checking: func(a, b int64) { fmt.Printf("@@check %d %d\n", a, b) },
		Progress: func(a, b int64) { fmt.Printf("@@progress %d %d\n", a, b) }}
	err := g.Run(ctx, q.Code)
	var e *send.StatusError
	switch {
	case err == nil:
		fmt.Println("@@done")
		return
	case ctx.Err() != nil:
		return
	case errors.Is(err, send.ErrCode):
		fmt.Println("@@error code")
	case errors.Is(err, send.ErrGone):
		fmt.Println("@@error gone")
	case errors.Is(err, send.ErrABI):
		fmt.Println("@@error abi")
	case errors.Is(err, send.ErrSpace):
		fmt.Println("@@error space" + err.Error()[strings.LastIndex(err.Error(), " "):])
	case errors.As(err, &e) && e.Code == 401:
		fmt.Println("@@error account")
	case errors.As(err, &e) && e.Code == 429:
		fmt.Println("@@error tries")
	default:
		fmt.Println("@@error", err)
	}
	os.Exit(1)
}
