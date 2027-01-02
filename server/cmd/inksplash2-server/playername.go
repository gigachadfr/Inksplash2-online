package main

// Players' names. They come from Discord and follow it, until the player chooses one (own profile, website or launcher); "Discord's name"
// there makes it follow again. The game takes the name at its next start (account.txt).
//
// The game writes names in its own two fonts: what is not in them would be an empty square. The styled letters of Discord names
// ("fancy fonts": other characters that look like letters) become the plain ones, the rest is left out.
//
//	POST /pseudo         (the website's form) name = the new one, or op = "discord"
//	POST /api/app/name   (the launcher) {"name": "..."} or {"discord": true}

import (
	"log"
	"net/http"
	"strconv"
	"strings"
	"unicode"
	"unicode/utf16"

	"golang.org/x/text/unicode/norm"
)

// The game keeps a name in UTF-16 (nameUnits) and receives it in UTF-8 (nn::account::Nickname: 32 bytes and a zero)
const nameUnits, nameBytes = 16, 32

// What both fonts of the names have (Blitz Main + Kurokane, Blitz Bold + Rowdy), kanji aside
var nameGlyphs = [][2]rune{
	{0x21, 0x7e}, {0xa1, 0xac}, {0xae, 0x107}, {0x10a, 0x10f}, {0x112, 0x113}, {0x116, 0x11b}, {0x11e, 0x123}, {0x126, 0x127}, {0x12a, 0x12b},
	{0x12e, 0x133}, {0x136, 0x137}, {0x139, 0x13e}, {0x141, 0x148}, {0x150, 0x155}, {0x158, 0x15b}, {0x15e, 0x161}, {0x164, 0x165},
	{0x16a, 0x16b}, {0x16e, 0x173}, {0x178, 0x17e}, {0x192, 0x192}, {0x21a, 0x21b}, {0x2d8, 0x2dc}, {0x384, 0x38a}, {0x38c, 0x38c},
	{0x38e, 0x3a1}, {0x3a3, 0x3ce}, {0x401, 0x401}, {0x410, 0x44f}, {0x451, 0x451}, {0x2010, 0x2016}, {0x2018, 0x201e}, {0x2020, 0x2022},
	{0x2025, 0x2026}, {0x2030, 0x2030}, {0x2032, 0x2033}, {0x2039, 0x203b}, {0x20ac, 0x20ac}, {0x2190, 0x2193}, {0x221e, 0x221e},
	{0x2500, 0x2503}, {0x25a0, 0x25a1}, {0x25b2, 0x25b3}, {0x25bc, 0x25bd}, {0x25c6, 0x25c7}, {0x25cb, 0x25cb}, {0x25ce, 0x25cf},
	{0x2600, 0x2603}, {0x2605, 0x2606}, {0x2640, 0x2640}, {0x2642, 0x2642}, {0x2660, 0x2667}, {0x266a, 0x266a}, {0x266d, 0x266d},
	{0x266f, 0x266f}, {0x3001, 0x3015}, {0x301c, 0x301d}, {0x3041, 0x3096}, {0x309b, 0x309e}, {0x30a1, 0x30fe}, {0x4e00, 0x9fff},
}

// Styled letters that Unicode does not take for the plain ones: small capitals, letters in a box or a flag, and look-alikes
var nameLike = func() map[rune]rune {
	m := map[rune]rune{}
	pairs := func(s string) { // (the styled one, then the plain one)
		t := []rune(s)
		for i := 0; i < len(t); i += 2 {
			m[t[i]] = t[i+1]
		}
	}
	pairs("ᴀAʙBᴄCᴅDᴇEꜰFɢGʜHɪIᴊJᴋKʟLᴍMɴNᴏOᴘPꞯQʀRꜱSᴛTᴜUᴠVᴡWʏYᴢZ")
	pairs("ɑaɒaɓbɔoɕcɖdɗdɘeəeɛeɜeɟjɠgɡgɣyɦhɨiɩiɫlɬlɭlɯwɱmɲnɳnɵoɹrɾrʂsʃsʈtʉuʊuʋvʌvʍwʐzʑzʒz")
	pairs("ƀbƁBƃbƇCƈcƉDƊDƋDƌdƎEƏEƐEƑFƓGƖIƗIƘKƙkƚlƝNƞnƟOƠOơoƤPƥpƫtƬTƭtƮTƯUưuƲVƳYƴyƵZƶzǤGǥg")
	pairs("♫♪♬♪♩♪✝†✞†✟†✰☆✯★✮★✩☆✪★✦★✧☆❤♥❥♥ღ♥➳→➜→➤→∙•⋆☆˚°◉●")
	for i := rune(0); i < 26; i++ {
		m['🄰'+i], m['🅐'+i], m['🅰'+i], m['🇦'+i], m['Ⓐ'+i], m['ⓐ'+i], m['⒜'+i] = 'A'+i, 'A'+i, 'A'+i, 'A'+i, 'A'+i, 'a'+i, 'a'+i
	}
	return m
}()

func inGameFont(r rune) bool {
	for _, g := range nameGlyphs {
		if r <= g[1] {
			return r >= g[0]
		}
	}
	return false
}

// writable: s as the game can write it, and how many of its characters had to be left out
func writable(s string) (out []rune, lost int) {
	space := false
	add := func(r rune) {
		if space && len(out) > 0 {
			out = append(out, ' ')
		}
		space, out = false, append(out, r)
	}
	for _, r := range norm.NFC.String(s) {
		if unicode.IsSpace(r) || r == 0x3164 || r == 0xff00 {
			space = true
			continue
		}
		if p, ok := nameLike[r]; ok {
			r = p
		}
		if inGameFont(r) {
			add(r)
			continue
		}
		if unicode.In(r, unicode.Mn, unicode.Me, unicode.Cf, unicode.Cc, unicode.Variation_Selector) { // (marks, joiners: nothing on their own)
			continue
		}
		n := 0
		for _, q := range norm.NFC.String(norm.NFKD.String(string(r))) {
			if inGameFont(q) {
				add(q)
				n++
			}
		}
		if n == 0 {
			lost++
		}
	}
	return out, lost
}

// playerName: the first of these names that stays readable (Discord's shown name, then its plain one), cut to what the game takes; "" if none
func playerName(names ...string) string {
	for _, s := range names {
		out, lost := writable(s)
		units, bytes, n := 0, 0, 0
		for _, r := range out {
			units, bytes = units+utf16.RuneLen(r), bytes+len(string(r))
			if units > nameUnits || bytes > nameBytes {
				break
			}
			n++
		}
		if name := strings.TrimSpace(string(out[:n])); name != "" && lost <= len(out) {
			return name
		}
	}
	return ""
}

func gameName(s ...string) string {
	if n := playerName(s...); n != "" {
		return n
	}
	return "Player"
}

// SetName: the player's own name from now on; "" follows Discord's again. False: not a name, or nothing to follow
func (s *Store) SetName(pid uint64, name string) bool {
	ok := false
	s.Update(pid, func(a *Account) {
		if name != "" {
			a.Name, a.OwnName, ok = name, true, true
		} else if a.DiscordName != "" || !a.OwnName {
			ok, a.OwnName = true, false
			if a.DiscordName != "" {
				a.Name = a.DiscordName
			}
		}
	})
	return ok
}

// SetDiscord records what Discord says of a player now: the avatar, and the name (the one shown unless the player chose theirs)
func (s *Store) SetDiscord(nsa, avatar, name string) error {
	s.mu.Lock()
	defer s.mu.Unlock()
	a := s.byNSA[nsa]
	if a == nil || (a.Avatar == avatar && (name == "" || a.DiscordName == name && (a.OwnName || a.Name == name))) {
		return nil
	}
	if a.Avatar = avatar; name != "" {
		if a.DiscordName = name; !a.OwnName && a.Name != name {
			log.Printf("[name] pid %d: %q on Discord now (was %q)", a.PID, name, a.Name)
			a.Name = name
		}
	}
	return s.saveLocked()
}

// rename: a player's request; the message's key in the catalog
func (w *Web) rename(me *Account, name string, discord bool) (key string, ok bool) {
	n := ""
	if !discord {
		if n = playerName(name); n == "" {
			return "name.bad", false
		}
		if a := w.store.ByPID(me.PID); a != nil && !a.OwnName && a.Name == n {
			return "name.saved", true // (saved without a change: it goes on following Discord)
		}
	}
	if !w.store.SetName(me.PID, n) {
		return "name.bad", false
	}
	log.Printf("[name] pid %d: %q -> %q (own %v)", me.PID, me.Name, w.store.ByPID(me.PID).Name, !discord)
	return "name.saved", true
}

func (w *Web) postName(rw http.ResponseWriter, r *http.Request) {
	me := w.checkForm(rw, r)
	if me == nil {
		return
	}
	key, _ := w.rename(me, r.PostFormValue("name"), r.PostFormValue("op") == "discord")
	w.flash(rw, tr(langOf(r), key, w.store.ByPID(me.PID).Name))
	http.Redirect(rw, r, "/profil/"+strconv.FormatUint(me.PID, 10)+"#compte", http.StatusSeeOther)
}

func (w *Web) appName(r *http.Request, me *Account) (any, error) {
	var q struct {
		Name    string
		Discord bool
	}
	if err := appBody(r, &q); err != nil {
		return nil, err
	}
	key, ok := w.rename(me, q.Name, q.Discord)
	a := w.store.ByPID(me.PID)
	if !ok {
		return nil, appError{409, noEmoji(tr(appLang(r), key, a.Name))}
	}
	return map[string]any{"name": a.Name, "own_name": a.OwnName, "text": noEmoji(tr(appLang(r), key, a.Name))}, nil
}
