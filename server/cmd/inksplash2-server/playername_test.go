package main

import (
	"net/http"
	"net/http/httptest"
	"testing"
	"unicode/utf16"
)

func TestPlayerName(t *testing.T) {
	for in, want := range map[string]string{
		"𝓛𝓾𝓬𝓴𝔂 𝓬𝓱𝓪𝓷": "Lucky chan", "!!! 𝙵𝚊𝚖𝟺𝙻𝚒": "!!! Fam4Li", "Blizard|ᵐᶜ": "Blizard|mc", "༺𝑺𝒖i𝒄✝𝒅𝒆 𝑷": "Suic†de P", "ʟᴜᴄᴋʏ": "LUCKY",
		"Ⓛⓤⓒⓚⓨ": "Lucky", "🅻🆄🅲🅺🆈": "LUCKY", "🄻🅄🄲🄺🅈": "LUCKY", "🇱🇺🇨🇰🇾": "LUCKY", "Ｌｕｃｋｙ": "Lucky", "ŁukaszÉé": "ŁukaszÉé", "Zoe\u0301": "Zoé",
		"  a \u3000 b\u200b\u202e ": "a b", "emporte-pièce🔥": "emporte-pièce", "Слава": "Слава", "イカちゃん": "イカちゃん", "漢字": "漢字", "♫♥": "♪♥",
		"Z̷̢͝a̴͠l̵g̶o": "Zalgo", "": "", "🔥🔥": "", "\x00\n": "", "Pikmin_link_the_third": "Pikmin_link_the_", "m4nou<3#Сл": "m4nou<3#Сл", "ﷺ": "",
		"あいうえおかきくけこさし": "あいうえおかきくけこ"} {
		if got := playerName(in); got != want {
			t.Errorf("%q: %q, not %q", in, got, want)
		}
	}
	if got := gameName("🔥🔥", "fire.fox"); got != "fire.fox" {
		t.Errorf("unreadable name: %q instead of the plain one", got)
	}
	if got := gameName("🔥"); got != "Player" {
		t.Errorf("no name at all: %q", got)
	}
	for r, p := range nameLike {
		if !inGameFont(p) {
			t.Errorf("%c becomes %c, which the game does not have", r, p)
		}
	}
	for i := 1; i < len(nameGlyphs); i++ {
		if nameGlyphs[i][0] <= nameGlyphs[i-1][1] {
			t.Errorf("glyph ranges out of order at %x", nameGlyphs[i][0])
		}
	}
	if n := playerName("ÉÉÉÉÉÉÉÉÉÉÉÉÉÉÉÉÉÉ"); len(n) > nameBytes || len(utf16.Encode([]rune(n))) > nameUnits {
		t.Errorf("%q is too long", n)
	}
}

// The name follows Discord's until the player chooses one
func TestNameFollowsDiscord(t *testing.T) {
	now := "Old name"
	srv := httptest.NewServer(http.HandlerFunc(func(rw http.ResponseWriter, r *http.Request) {
		writeJSON(rw, 200, map[string]string{"id": "42", "username": "plain", "global_name": now})
	}))
	defer srv.Close()
	oa, oc := discordAPI, discordCDN
	discordAPI, discordCDN = srv.URL, srv.URL
	defer func() { discordAPI, discordCDN = oa, oc }()
	t.Setenv("DISCORD_BOT_TOKEN", "tok")
	dir := t.TempDir()
	st, err := OpenStore(dir)
	if err != nil {
		t.Fatal(err)
	}
	a, _ := st.Ensure("discord:42", "Old name", "")
	w := &Web{store: st}
	is := func(want string) {
		t.Helper()
		w.refreshAvatar(*a)
		if n := st.ByPID(a.PID).Name; n != want {
			t.Fatalf("name %q, not %q", n, want)
		}
	}
	now = "𝓝𝓮𝔀 name"
	is("New name")
	if _, ok := w.rename(a, "New name", false); !ok || st.ByPID(a.PID).OwnName {
		t.Fatal("saving the same name stopped following Discord")
	}
	if _, ok := w.rename(a, "🔥", false); ok {
		t.Fatal("a name the game cannot write was taken")
	}
	if _, ok := w.rename(a, "  Mine ", false); !ok {
		t.Fatal("name refused")
	}
	now = "Newer"
	is("Mine")
	if st.Ensure("discord:42", "Newer", ""); st.ByPID(a.PID).Name != "Mine" {
		t.Fatal("a sign-in took the chosen name away")
	}
	if st, err = OpenStore(dir); err != nil || st.ByPID(a.PID).Name != "Mine" || !st.ByPID(a.PID).OwnName {
		t.Fatal("the choice was not kept")
	}
	w.store, a = st, st.ByPID(a.PID)
	if _, ok := w.rename(a, "", true); !ok {
		t.Fatal("back to Discord refused")
	}
	is("Newer")
	now = "Newest"
	is("Newest")
}
