package main

import (
	"bytes"
	"image"
	"image/color"
	"image/png"
	"net/http"
	"net/http/httptest"
	"os"
	"strings"
	"testing"
)

// A changed avatar is picked up through the bot, and the kept picture survives Discord failing.
func TestAvatarKept(t *testing.T) {
	down := false
	srv := httptest.NewServer(http.HandlerFunc(func(rw http.ResponseWriter, r *http.Request) {
		switch {
		case down:
			http.Error(rw, "down", 500)
		case r.URL.Path == "/users/42" && r.Header.Get("Authorization") == "Bot tok":
			rw.Write([]byte(`{"id":"42","avatar":"new"}`))
		case strings.HasPrefix(r.URL.Path, "/avatars/42/new.png"):
			m := image.NewRGBA(image.Rect(0, 0, 8, 8))
			for i := 0; i < 64; i++ {
				m.Set(i%8, i/8, color.RGBA{200, 10, 10, 255})
			}
			png.Encode(rw, m)
		default:
			http.NotFound(rw, r)
		}
	}))
	defer srv.Close()
	oa, oc := discordAPI, discordCDN
	discordAPI, discordCDN = srv.URL, srv.URL
	defer func() { discordAPI, discordCDN = oa, oc }()
	t.Setenv("DISCORD_BOT_TOKEN", "tok")
	st, err := OpenStore(t.TempDir())
	if err != nil {
		t.Fatal(err)
	}
	acc, err := st.Ensure("discord:42", "A", "old")
	if err != nil {
		t.Fatal(err)
	}
	w := &Web{store: st}
	got := w.avatarJPEG(acc)
	if bytes.Equal(got, encodeAvatar(nil, acc.NSAID)) {
		t.Fatal("plain colour instead of the current avatar")
	}
	if st.All()[0].Avatar != "new" {
		t.Fatal("new avatar hash not recorded")
	}
	down = true
	w.refreshAvatar(*acc)
	if !bytes.Equal(w.avatarJPEG(acc), got) {
		t.Fatal("kept picture lost when Discord is down")
	}
	if _, err := os.Stat(st.avatarPath(acc.NSAID)); err != nil {
		t.Fatal(err)
	}
}
