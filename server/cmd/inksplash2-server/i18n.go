package main

// Website languages: the game's own (Message/CommonMsg_<region>), with the same codes as the launcher and the game's
// INKSPLASH_LANG. Texts in site/i18n.txt (one line per key, " | " between the fr en de it es nl ru ja columns; the
// regional languages use their base column). Game names (stages, weapons...) come from names.json's "langs" table.
//
// Choice: the "lang" cookie (set by /langue?l=<code>&r=<path>, the flag menu at the top right), else the browser's
// Accept-Language, else English (French without the header: the server's community language).

import (
	"bufio"
	"fmt"
	"html/template"
	"net/http"
	"sort"
	"strconv"
	"strings"
	"time"
)

type siteLang struct {
	Code, Name, Flag string
	Region           string // (the game's message files: names.json "langs")
	base             string // (the catalog column)
}

var siteLangs = []siteLang{
	{"ja", "日本語", "jp", "JPja", "ja"},
	{"en-US", "English (US)", "us", "USen", "en"},
	{"en-GB", "English (UK)", "gb", "EUen", "en"},
	{"fr", "Français", "fr", "EUfr", "fr"},
	{"fr-CA", "Français (Canada)", "ca", "USfr", "fr"},
	{"de", "Deutsch", "de", "EUde", "de"},
	{"it", "Italiano", "it", "EUit", "it"},
	{"es", "Español (España)", "es", "EUes", "es"},
	{"es-419", "Español (Latinoamérica)", "mx", "USes", "es"},
	{"nl", "Nederlands", "nl", "EUnl", "nl"},
	{"ru", "Русский", "ru", "EUru", "ru"},
}

const defaultLang = "fr"

var catalogCols = []string{"fr", "en", "de", "it", "es", "nl", "ru", "ja"}

// catalog[key][column]
var catalog = func() map[string]map[string]string {
	raw, err := siteFS.ReadFile("site/i18n.txt")
	if err != nil {
		panic(err)
	}
	out := map[string]map[string]string{}
	sc := bufio.NewScanner(strings.NewReader(string(raw)))
	sc.Buffer(make([]byte, 64<<10), 1<<20)
	for n := 1; sc.Scan(); n++ {
		line := strings.TrimSpace(sc.Text())
		if line == "" || strings.HasPrefix(line, "#") {
			continue
		}
		f := strings.Split(line, " | ")
		if len(f) != 1+len(catalogCols) {
			panic(fmt.Sprintf("site/i18n.txt:%d: %d columns, not %d", n, len(f), 1+len(catalogCols)))
		}
		m := map[string]string{}
		for i, c := range catalogCols {
			m[c] = strings.TrimSpace(f[1+i])
		}
		out[strings.TrimSpace(f[0])] = m
	}
	return out
}()

func langInfo(code string) *siteLang {
	for i := range siteLangs {
		if siteLangs[i].Code == code {
			return &siteLangs[i]
		}
	}
	return langInfo(defaultLang)
}

// tr: the text of key in lang (English, then French, then the key when missing); args fill its %s / %d.
func tr(lang, key string, args ...any) string {
	m := catalog[key]
	s := m[langInfo(lang).base]
	if s == "" {
		s = m["en"]
	}
	if s == "" {
		s = m["fr"]
	}
	if s == "" {
		return key
	}
	if len(args) > 0 {
		return fmt.Sprintf(s, args...)
	}
	return s
}

// trSplit: the text before and after its one %s / %d (sentences around a <time>, <b> or <code> element)
func trSplit(lang, key string) (string, string) {
	s := tr(lang, key)
	for _, v := range []string{"%s", "%d"} {
		if a, b, ok := strings.Cut(s, v); ok {
			return a, b
		}
	}
	return s, ""
}

// matchLang: a browser language tag -> one of ours ("" when none)
func matchLang(tag string) string {
	tag = strings.ToLower(strings.TrimSpace(tag))
	base, region, _ := strings.Cut(tag, "-")
	switch base {
	case "en":
		switch region {
		case "", "us", "ca", "ph":
			return "en-US"
		}
		return "en-GB"
	case "fr":
		if region == "ca" {
			return "fr-CA"
		}
		return "fr"
	case "es":
		if region == "" || region == "es" {
			return "es"
		}
		return "es-419"
	case "ja", "de", "it", "nl", "ru":
		return base
	}
	return ""
}

// acceptLang: the best of our languages in an Accept-Language header
func acceptLang(h string) string {
	if strings.TrimSpace(h) == "" {
		return defaultLang
	}
	type cand struct {
		code string
		q    float64
		i    int
	}
	var cs []cand
	for i, part := range strings.Split(h, ",") {
		tag, params, _ := strings.Cut(part, ";")
		q := 1.0
		if v, ok := strings.CutPrefix(strings.TrimSpace(params), "q="); ok {
			if f, err := strconv.ParseFloat(v, 64); err == nil {
				q = f
			}
		}
		if c := matchLang(tag); c != "" && q > 0 {
			cs = append(cs, cand{c, q, i})
		}
	}
	if len(cs) == 0 {
		return "en-US"
	}
	sort.SliceStable(cs, func(a, b int) bool { return cs[a].q > cs[b].q })
	return cs[0].code
}

func langOf(r *http.Request) string {
	if c, err := r.Cookie("lang"); err == nil {
		for _, l := range siteLangs {
			if l.Code == c.Value {
				return l.Code
			}
		}
	}
	return acceptLang(r.Header.Get("Accept-Language"))
}

// setLang: GET /langue?l=<code>&r=<local path>
func (w *Web) setLang(rw http.ResponseWriter, r *http.Request) {
	l := r.URL.Query().Get("l")
	ok := false
	for _, x := range siteLangs {
		ok = ok || x.Code == l
	}
	if ok {
		c := &http.Cookie{Name: "lang", Value: l, Path: "/", Secure: w.secureCookies(), SameSite: http.SameSiteLaxMode,
			Expires: time.Now().AddDate(1, 0, 0)}
		http.SetCookie(rw, c)
	}
	http.Redirect(rw, r, localPath(r.URL.Query().Get("r")), http.StatusSeeOther)
}

// localPath: p when it is a path on this site, else "/"
func localPath(p string) string {
	if !strings.HasPrefix(p, "/") || strings.HasPrefix(p, "//") || strings.HasPrefix(p, "/\\") || strings.ContainsAny(p, "\r\n") {
		return "/"
	}
	return p
}

// ---- flags (inline SVG, 24x16; simplified, no images to load)

func stripes(vertical bool, colors ...string) string {
	var b strings.Builder
	n := float64(len(colors))
	for i, c := range colors {
		if vertical {
			fmt.Fprintf(&b, `<rect x="%.3g" width="%.3g" height="16" fill="%s"/>`, 24*float64(i)/n, 24/n+0.05, c)
		} else {
			fmt.Fprintf(&b, `<rect y="%.3g" width="24" height="%.3g" fill="%s"/>`, 16*float64(i)/n, 16/n+0.05, c)
		}
	}
	return b.String()
}

var flagSVG = map[string]string{
	"jp": `<rect width="24" height="16" fill="#fff"/><circle cx="12" cy="8" r="4.8" fill="#bc002d"/>`,
	"us": func() string {
		var b strings.Builder
		for i := 0; i < 13; i++ {
			c := "#b22234"
			if i%2 == 1 {
				c = "#fff"
			}
			fmt.Fprintf(&b, `<rect y="%.3f" width="24" height="%.3f" fill="%s"/>`, 16*float64(i)/13, 16.0/13+0.05, c)
		}
		b.WriteString(`<rect width="9.6" height="8.62" fill="#3c3b6e"/>`)
		for y := 0; y < 4; y++ {
			for x := 0; x < 5; x++ {
				fmt.Fprintf(&b, `<circle cx="%.2f" cy="%.2f" r=".42" fill="#fff"/>`, 1+float64(x)*1.9, 1.1+float64(y)*2.1)
			}
		}
		return b.String()
	}(),
	"gb": `<rect width="24" height="16" fill="#012169"/><path d="M0 0L24 16M24 0L0 16" stroke="#fff" stroke-width="3.2"/>` +
		`<path d="M0 0L24 16M24 0L0 16" stroke="#c8102e" stroke-width="1.1"/><path d="M12 0V16M0 8H24" stroke="#fff" stroke-width="4.4"/>` +
		`<path d="M12 0V16M0 8H24" stroke="#c8102e" stroke-width="2.4"/>`,
	"fr": stripes(true, "#0055a4", "#fff", "#ef4135"),
	"ca": `<rect width="24" height="16" fill="#fff"/><rect width="6" height="16" fill="#d52b1e"/><rect x="18" width="6" height="16" fill="#d52b1e"/>` +
		`<path d="M12 3.2l1 2.2 1.4-.6-.5 3 1.5-1 .4 1.1 1.4-.2-.6 1.8.6.4-2.8 1.7.3 1.1-2.3-.4V14h-.8v-1.7l-2.3.4.3-1.1-2.8-1.7.6-.4-.6-1.8 1.4.2.4-1.1 1.5 1-.5-3 1.4.6z" fill="#d52b1e"/>`,
	"de": stripes(false, "#000", "#dd0000", "#ffce00"),
	"it": stripes(true, "#009246", "#fff", "#ce2b37"),
	"es": `<rect width="24" height="16" fill="#aa151b"/><rect y="4" width="24" height="8" fill="#f1bf00"/>`,
	"mx": stripes(true, "#006847", "#fff", "#ce1126") + `<circle cx="12" cy="8" r="1.9" fill="#8c5a2b"/>`,
	"nl": stripes(false, "#ae1c28", "#fff", "#21468b"),
	"ru": stripes(false, "#fff", "#0039a6", "#d52b1e"),
}

func flagHTML(code string) template.HTML {
	return template.HTML(`<svg class="flag" viewBox="0 0 24 16" width="24" height="16" preserveAspectRatio="none" aria-hidden="true">` +
		flagSVG[code] + `</svg>`)
}

// ---- per-language template functions

// dayLayout: a date in the language's usual order (the page's script shows it again in the visitor's time zone)
func dayLayout(lang string) string {
	switch lang {
	case "en-US":
		return "01/02/2006"
	case "ja":
		return "2006/01/02"
	case "de", "ru":
		return "02.01.2006"
	case "nl":
		return "02-01-2006"
	}
	return "02/01/2006"
}

// siteNames: the game names in a language (main.go: the scheduler's NamesFor)
var siteNames = func(lang string) nameTable { return nameTable{} }

func langFuncs(lang string) template.FuncMap {
	paris, err := time.LoadLocation("Europe/Paris")
	if err != nil {
		paris = time.UTC
	}
	short := strings.TrimSuffix(dayLayout(lang), "/2006")
	short = strings.TrimSuffix(short, ".2006")
	short = strings.TrimSuffix(short, "-2006")
	if lang == "ja" {
		short = "01/02"
	}
	return template.FuncMap{
		"t": func(key string, args ...any) string { return tr(lang, key, args...) },
		"tpre": func(key string) string {
			a, _ := trSplit(lang, key)
			return a
		},
		"tsuf": func(key string) string {
			_, b := trSplit(lang, key)
			return b
		},
		"when":    func(t time.Time) string { return t.In(paris).Format(short + " 15:04") },
		"day":     func(t time.Time) string { return t.Format(dayLayout(lang)) },
		"flag":    flagHTML,
		"lang":    func() string { return lang },
		"langs":   func() []siteLang { return siteLangs },
		"curLang": func() siteLang { return *langInfo(lang) },
		"status":  func(s string) string { return tr(lang, "status."+s) },
		// a rule's name in the game's words (Turf War...), the catalog's when names.json has none
		"apk": func() string { return appRelease() + "Inksplash2.apk" },
		"rule": func(code, key string) string {
			if n := siteNames(lang).Rules[code]; n != "" {
				return n
			}
			return tr(lang, key)
		},
	}
}
