package main

// -send: the player's game to their phone (server/send), for the launcher. One line per event on the standard output:
//
//	@@scan DONE TOTAL      reading the files (only what changed since the last time)
//	@@code ABC234          to give on the phone; another one follows when it expires
//	@@phone NAME, @@way cable|direct|relay, @@progress HAVE TOTAL, @@wait phone|server, @@cable on|off|refused
//	@@done, or @@error abi|changed|account|TEXT
//
// The end of the standard input stops it.

import (
	"context"
	"errors"
	"flag"
	"fmt"
	"io"
	"net/http"
	"os"

	"inksplash2/server/send"
)

var (
	sendGame   = flag.String("send", "", "send the game of this folder (its data/) to the player's phone")
	sendLib    = flag.String("lib", "", "-send: libgame.so, made by tools/install/android.py")
	sendABI    = flag.Int("abi", 0, "-send: which app it fits (android/game/game_abi.h)")
	sendName   = flag.String("name", "PC", "-send: this PC's name, for the phone")
	sendHashes = flag.String("hashes", "", "-send: file for what is known of the game's files")
	sendADB    = flag.String("adb", "", "-send: adb, to use the USB cable too")
)

func runSend() {
	ctx, stop := context.WithCancel(context.Background())
	go func() { io.Copy(io.Discard, os.Stdin); stop() }()
	m, err := send.Scan(*sendGame, *sendLib, *sendHashes, *sendABI, func(a, b int64) { fmt.Printf("@@scan %d %d\n", a, b) })
	if err == nil {
		t := client.Transport.(*http.Transport)
		h := &send.Host{API: send.API{Base: *server, Cred: agentCredential, HTTP: &http.Client{Transport: t}, TLS: t.TLSClientConfig, Dial: t.DialContext},
			Name: *sendName, Files: m, ADB: *sendADB,
			Event:    func(k, v string) { fmt.Printf("@@%s %s\n", k, v) },
			Progress: func(a, b int64) { fmt.Printf("@@progress %d %d\n", a, b) }}
		err = h.Run(ctx)
	}
	var e *send.StatusError
	switch {
	case err == nil:
		fmt.Println("@@done")
		return
	case ctx.Err() != nil:
		return
	case errors.Is(err, send.ErrABI):
		fmt.Println("@@error abi")
	case errors.Is(err, send.ErrChanged):
		fmt.Println("@@error changed")
	case errors.As(err, &e) && e.Code == 401:
		fmt.Println("@@error account")
	default:
		fmt.Println("@@error", err)
	}
	os.Exit(1)
}
