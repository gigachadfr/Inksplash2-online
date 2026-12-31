package main

// Splatfests made on the website (admin only: INKSPLASH_ADMINS, Discord user ids, comma-separated).
//
// Each festival is a folder <data>/festivals/<slug>/:
//   fest.json      tools/fest.py's description (dates, teams, colours, Pearl / Marina dialogue) + the editor's own
//                  fields (title, enabled)
//   team*.png ...  the two team pictures (uploaded)
//   fesdata/       the BCAT folder built by fest.py (and fesdata/preview/: the textures as PNG, news.json)
//   built.json     what that build was made from (sha of fest.json + pictures, id, announce time)
//   build.log      fest.py's output of the last build
// The build runs "python3 -I fest.py build fest.json fesdata.new --base $INKSPLASH_BCAT_DIR/fesdata" (fest.py:
// INKSPLASH_FEST_TOOL, default <binary>/../tools/fest.py) and swaps the folders when it succeeds.
//
// Served to the players (BCAT fesdata/, /api/bcat): the enabled, built festival with the latest announce time that
// has passed; none: the BCAT folder's own fesdata/. The game shows each step (announce, start, end, results) itself
// from the dates in Festival.byaml; the launcher downloads the files when the game starts.

import (
	"archive/zip"
	"context"
	"crypto/sha256"
	"encoding/hex"
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"log"
	"net/http"
	"os"
	"os/exec"
	"path/filepath"
	"regexp"
	"sort"
	"strconv"
	"strings"
	"sync"
	"time"
	"unicode"
)

// ---- the description (fest.py's FEST.json)

type festTeam struct {
	Name  map[string]string `json:"name"`  // (language code -> text: festLangs)
	Short map[string]string `json:"short"` // (in the game's titles: "<short name> <its own rank word>")
	Color string            `json:"color"`
	Art   string            `json:"art"`
}

// festLine: ["Left" | "Right", emotion, text]
type festLine struct {
	Speaker, Emotion, Text string
}

func (l festLine) MarshalJSON() ([]byte, error) {
	return json.Marshal([]any{l.Speaker, l.Emotion, l.Text})
}

func (l *festLine) UnmarshalJSON(b []byte) error {
	var a []string
	if err := json.Unmarshal(b, &a); err != nil || len(a) != 3 {
		return fmt.Errorf("script line: [speaker, emotion, text]")
	}
	l.Speaker, l.Emotion, l.Text = a[0], a[1], a[2]
	return nil
}

type festSpec struct {
	Title    string      `json:"title"`
	Enabled  bool        `json:"enabled"`
	ID       int         `json:"id"`
	Special  string      `json:"special,omitempty"`
	Announce string      `json:"announce"`
	Start    string      `json:"start"`
	End      string      `json:"end"`
	Result   string      `json:"result"`
	TeeTint  float64     `json:"tee_tint"`
	Teams    [2]festTeam `json:"teams"`
	// one script per language (any number of replies): language code -> news kind -> replies. A language without
	// one (or without that news): English, else French (fest.py script()).
	Script map[string]map[string][]festLine `json:"script"`
	News   json.RawMessage                  `json:"news,omitempty"` // (older: one script, {fr, en} per reply: migrated on load)
}

// the languages of the game's texts (EU and US share ours); fr and en must be complete, en is the fallback
var festLangs = []struct{ Code, Label string }{
	{"fr", "Français"}, {"en", "English"}, {"de", "Deutsch"}, {"es", "Español"},
	{"it", "Italiano"}, {"nl", "Nederlands"}, {"ru", "Русский"}, {"ja", "日本語"},
}

func isFestLang(c string) bool {
	for _, l := range festLangs {
		if l.Code == c {
			return true
		}
	}
	return false
}

var festKinds = []struct{ Key, Label, Help string }{
	{"Announce", "Annonce", "Dans les infos du jeu dès l'annonce, jusqu'au début."},
	{"Start", "Début", "Au lancement du festival."},
	{"ResultB", "Victoire de l'équipe 1", "Résultats quand la 1re équipe gagne."},
	{"ResultA", "Victoire de l'équipe 2", "Résultats quand la 2e équipe gagne."},
}

// the game's special festival kinds (main: SpecialType), as seen in game (fest.py)
var festSpecials = []struct{ Key, Label string }{
	{"SEL", "Normal (Square habituel)"},
	{"OME", "Noël (sapin, guirlandes, neige)"},
	{"KAB", "Halloween (pleine lune, slime vert, logo Splatoween)"},
	{"HAR", "Fête (grands disques à motifs, chapeaux de fête)"},
	{"SAI", "Final Fest (barbelés, drapeaux Ordre / Chaos)"},
}

// migrate: no nil map (a new festival, or "name": null in its file), and the older one-script format ("news": {kind: [[speaker, emotion, {fr, en}]]}) -> Script fr / en
func (s *festSpec) migrate() {
	if s.Script == nil {
		s.Script = map[string]map[string][]festLine{}
	}
	for i := range s.Teams {
		if s.Teams[i].Name == nil {
			s.Teams[i].Name = map[string]string{}
		}
		if s.Teams[i].Short == nil {
			s.Teams[i].Short = map[string]string{}
		}
	}
	if len(s.News) == 0 {
		return
	}
	var old map[string][][3]json.RawMessage
	if json.Unmarshal(s.News, &old) == nil && len(s.Script) == 0 {
		for kind, lines := range old {
			for _, l := range lines {
				var sp, emo string
				var text map[string]string
				json.Unmarshal(l[0], &sp)
				json.Unmarshal(l[1], &emo)
				json.Unmarshal(l[2], &text)
				for code, t := range text {
					if isFestLang(code) {
						if s.Script[code] == nil {
							s.Script[code] = map[string][]festLine{}
						}
						s.Script[code][kind] = append(s.Script[code][kind], festLine{sp, emo, t})
					}
				}
			}
		}
	}
	s.News = nil
}

func (s *festSpec) times() (a, st, e, r time.Time, err error) {
	p := func(v, what string) time.Time {
		t, e2 := time.Parse(time.RFC3339, v)
		if e2 != nil && err == nil {
			err = fmt.Errorf("date « %s » manquante", what)
		}
		return t
	}
	return p(s.Announce, "annonce"), p(s.Start, "début"), p(s.End, "fin"), p(s.Result, "résultats"), err
}

// langState: "complete", "partial" (some of it: English for the rest) or "" (nothing: English)
func (s *festSpec) langState(code string) string {
	n, of := 0, 4+len(festKinds)
	for _, t := range s.Teams {
		if strings.TrimSpace(t.Name[code]) != "" {
			n++
		}
		if strings.TrimSpace(t.Short[code]) != "" {
			n++
		}
	}
	for _, k := range festKinds {
		if len(s.Script[code][k.Key]) > 0 {
			n++
		}
	}
	switch {
	case n == 0:
		return ""
	case n == of:
		return "complete"
	}
	return "partial"
}

// problems: what stops a build (French, shown in the editor)
func (s *festSpec) problems(others map[string]int) []string {
	var out []string
	a, st, e, r, err := s.times()
	if err != nil {
		out = append(out, err.Error())
	} else if !(a.Before(st) && st.Before(e) && !r.Before(e)) {
		out = append(out, "Les dates doivent se suivre : annonce < début < fin ≤ résultats.")
	}
	if s.ID <= 0 {
		out = append(out, "Numéro du festival manquant.")
	}
	for slug, id := range others {
		if id == s.ID {
			out = append(out, fmt.Sprintf("Le numéro %d est déjà pris par « %s ».", s.ID, slug))
		}
	}
	for i, t := range s.Teams {
		n := i + 1
		for _, code := range []string{"fr", "en"} {
			if strings.TrimSpace(t.Name[code]) == "" {
				out = append(out, fmt.Sprintf("Équipe %d : nom (%s).", n, code))
			}
		}
		if !regexp.MustCompile(`^#[0-9a-fA-F]{6}$`).MatchString(t.Color) {
			out = append(out, fmt.Sprintf("Équipe %d : couleur.", n))
		}
		if t.Art == "" {
			out = append(out, fmt.Sprintf("Équipe %d : image.", n))
		}
	}
	for _, l := range festLangs {
		for _, k := range festKinds {
			lines := s.Script[l.Code][k.Key]
			if len(lines) == 0 && (l.Code == "fr" || l.Code == "en") {
				out = append(out, fmt.Sprintf("Dialogue « %s » vide (%s).", k.Label, l.Code))
			}
			for i, ln := range lines {
				if strings.TrimSpace(ln.Text) == "" {
					out = append(out, fmt.Sprintf("Dialogue « %s » (%s), réplique %d : texte vide.", k.Label, l.Code, i+1))
				}
			}
		}
	}
	return out
}

// ---- the store

type builtInfo struct {
	SHA      string    `json:"sha"`
	ID       int       `json:"id"`
	Announce time.Time `json:"announce"`
	At       time.Time `json:"at"`
}

// lock returns the unlock, to be deferred too: net/http catches a handler's panic, and a lock it kept would hold up every later save
func (fs *festStore) lock() func() {
	fs.mu.Lock()
	return sync.OnceFunc(fs.mu.Unlock)
}

type festStore struct {
	dir, bcat, tool, python string
	mu                      sync.Mutex // (one change or build at a time)
}

func newFestStore(dataDir, bcatDir string) *festStore {
	tool := os.Getenv("INKSPLASH_FEST_TOOL")
	if tool == "" {
		if exe, err := os.Executable(); err == nil {
			tool = filepath.Join(filepath.Dir(exe), "..", "tools", "fest.py")
		}
	}
	py := os.Getenv("INKSPLASH_PYTHON")
	if py == "" {
		py = "python3"
	}
	fs := &festStore{dir: filepath.Join(dataDir, "festivals"), bcat: bcatDir, tool: tool, python: py}
	os.MkdirAll(fs.dir, 0o700)
	return fs
}

var slugRe = regexp.MustCompile(`^[a-z0-9][a-z0-9-]{0,47}$`)

func (fs *festStore) path(slug string, parts ...string) string {
	return filepath.Join(append([]string{fs.dir, slug}, parts...)...)
}

func (fs *festStore) slugs() []string {
	ents, _ := os.ReadDir(fs.dir)
	var out []string
	for _, e := range ents {
		if e.IsDir() && slugRe.MatchString(e.Name()) {
			if _, err := os.Stat(fs.path(e.Name(), "fest.json")); err == nil {
				out = append(out, e.Name())
			}
		}
	}
	return out
}

func (fs *festStore) load(slug string) (*festSpec, error) {
	if !slugRe.MatchString(slug) {
		return nil, os.ErrNotExist
	}
	b, err := os.ReadFile(fs.path(slug, "fest.json"))
	if err != nil {
		return nil, err
	}
	s := &festSpec{TeeTint: 0.45}
	if err := json.Unmarshal(b, s); err != nil {
		return nil, err
	}
	s.migrate()
	return s, nil
}

func (fs *festStore) save(slug string, s *festSpec) error {
	b, err := json.MarshalIndent(s, "", " ")
	if err != nil {
		return err
	}
	p := fs.path(slug, "fest.json")
	if err := os.WriteFile(p+".tmp", append(b, '\n'), 0o600); err != nil {
		return err
	}
	return os.Rename(p+".tmp", p)
}

func (fs *festStore) built(slug string) *builtInfo {
	b, err := os.ReadFile(fs.path(slug, "built.json"))
	if err != nil {
		return nil
	}
	var bi builtInfo
	if json.Unmarshal(b, &bi) != nil {
		return nil
	}
	if _, err := os.Stat(fs.path(slug, "fesdata", "Festival.byaml")); err != nil {
		return nil
	}
	return &bi
}

// specSHA: fest.json and the pictures it names (a build is stale when this changed)
func (fs *festStore) specSHA(slug string, s *festSpec) string {
	h := sha256.New()
	b, _ := os.ReadFile(fs.path(slug, "fest.json"))
	h.Write(b)
	for _, t := range s.Teams {
		if t.Art != "" {
			a, _ := os.ReadFile(fs.path(slug, t.Art))
			fmt.Fprintf(h, "%s:%d:", t.Art, len(a))
			h.Write(a)
		}
	}
	return hex.EncodeToString(h.Sum(nil))
}

// ids: every festival's id (problems: two festivals with one id)
func (fs *festStore) ids(except string) map[string]int {
	out := map[string]int{}
	for _, sl := range fs.slugs() {
		if sl == except {
			continue
		}
		if s, err := fs.load(sl); err == nil {
			out[sl] = s.ID
		}
	}
	return out
}

func (fs *festStore) nextID() int {
	id := 5000
	for _, v := range fs.ids("") {
		if v > id {
			id = v
		}
	}
	return id + 1
}

// active: the festival served to the players now ("" : the BCAT folder's own fesdata)
func (fs *festStore) active(now time.Time) (slug string, bi *builtInfo) {
	for _, sl := range fs.slugs() {
		s, err := fs.load(sl)
		if err != nil || !s.Enabled {
			continue
		}
		b := fs.built(sl)
		if b == nil || b.Announce.After(now) {
			continue
		}
		if bi == nil || b.Announce.After(bi.Announce) {
			slug, bi = sl, b
		}
	}
	return
}

// published: the enabled, built festivals (internal API: the bot makes a Discord event for each)
type festPublic struct {
	Slug       string    `json:"slug"`
	ID         int       `json:"id"`
	Title      string    `json:"title"`
	Special    string    `json:"special"`
	Teams      []string  `json:"teams"`
	Colors     []string  `json:"colors"`
	AnnounceAt time.Time `json:"announce"`
	StartAt    time.Time `json:"start"`
	EndAt      time.Time `json:"end"`
	ResultAt   time.Time `json:"result"`
}

func (fs *festStore) published() []festPublic {
	out := []festPublic{}
	for _, sl := range fs.slugs() {
		s, err := fs.load(sl)
		if err != nil || !s.Enabled || fs.built(sl) == nil {
			continue
		}
		a, st, e, r, err := s.times()
		if err != nil {
			continue
		}
		out = append(out, festPublic{Slug: sl, ID: s.ID, Title: s.Title, Special: s.Special,
			Teams: []string{enName(s.Teams[0].Name), enName(s.Teams[1].Name)}, Colors: []string{s.Teams[0].Color, s.Teams[1].Color},
			AnnounceAt: a, StartAt: st, EndAt: e, ResultAt: r})
	}
	sort.Slice(out, func(i, j int) bool { return out[i].StartAt.Before(out[j].StartAt) })
	return out
}

// enName: a team's English name (the bot is in English), else its French one
func enName(m map[string]string) string {
	if n := strings.TrimSpace(m["en"]); n != "" {
		return n
	}
	return m["fr"]
}

func (fs *festStore) baseDir() string { return filepath.Join(fs.bcat, "fesdata") }

func (fs *festStore) build(slug string) error {
	fs.mu.Lock()
	defer fs.mu.Unlock()
	s, err := fs.load(slug)
	if err != nil {
		return err
	}
	if p := s.problems(fs.ids(slug)); len(p) > 0 {
		return errors.New(strings.Join(p, " "))
	}
	if fs.bcat == "" {
		return errors.New("INKSPLASH_BCAT_DIR n'est pas réglé sur le serveur")
	}
	if _, err := os.Stat(filepath.Join(fs.baseDir(), "Festival.byaml")); err != nil {
		return fmt.Errorf("pas de festival de base dans %s", fs.baseDir())
	}
	tmp, cur, old := fs.path(slug, "fesdata.new"), fs.path(slug, "fesdata"), fs.path(slug, "fesdata.old")
	os.RemoveAll(tmp)
	ctx, cancel := context.WithTimeout(context.Background(), 80*time.Second)
	defer cancel()
	cmd := exec.CommandContext(ctx, fs.python, "-I", fs.tool, "build", fs.path(slug, "fest.json"), tmp, "--base", fs.baseDir())
	out, err := cmd.CombinedOutput()
	os.WriteFile(fs.path(slug, "build.log"), out, 0o600)
	if err != nil {
		os.RemoveAll(tmp)
		log.Printf("[fest] build %s: %v", slug, err)
		return fmt.Errorf("la génération a échoué (%v) : voir le journal", err)
	}
	os.RemoveAll(old)
	os.Rename(cur, old)
	if err := os.Rename(tmp, cur); err != nil {
		os.Rename(old, cur)
		return err
	}
	os.RemoveAll(old)
	a, _ := time.Parse(time.RFC3339, s.Announce)
	bi := builtInfo{SHA: fs.specSHA(slug, s), ID: s.ID, Announce: a, At: time.Now().UTC()}
	b, _ := json.Marshal(bi)
	log.Printf("[fest] built %s (festival %d)", slug, s.ID)
	return os.WriteFile(fs.path(slug, "built.json"), b, 0o600)
}

var accents = strings.NewReplacer("à", "a", "â", "a", "ä", "a", "ç", "c", "é", "e", "è", "e", "ê", "e", "ë", "e", "î", "i", "ï", "i",
	"ô", "o", "ö", "o", "ù", "u", "û", "u", "ü", "u", "ÿ", "y", "œ", "oe", "æ", "ae", "ñ", "n")

func slugify(title string) string {
	var b strings.Builder
	dash := false
	for _, r := range accents.Replace(strings.ToLower(title)) {
		switch {
		case r < 128 && (unicode.IsLetter(r) || unicode.IsDigit(r)):
			b.WriteRune(r)
			dash = false
		default:
			if !dash && b.Len() > 0 {
				b.WriteByte('-')
				dash = true
			}
		}
	}
	s := strings.Trim(b.String(), "-")
	if len(s) > 40 {
		s = strings.Trim(s[:40], "-")
	}
	if s == "" {
		s = "festival"
	}
	return s
}

// ---- BCAT: the served fesdata

// bcatSub: the folder served as BCAT folder "sub" (fesdata: the active festival's build when there is one)
func (w *Web) bcatSub(sub string) string {
	if sub == "fesdata" && w.fests != nil {
		if slug, _ := w.fests.active(time.Now()); slug != "" {
			return w.fests.path(slug, "fesdata")
		}
	}
	return filepath.Join(w.bcatDir, sub)
}

// ---- admin

func (w *Web) isAdmin(a *Account) bool {
	if a == nil || a.DiscordID == "" {
		return false
	}
	for _, id := range strings.Split(os.Getenv("INKSPLASH_ADMINS"), ",") {
		id = strings.TrimSpace(id)
		if id != "" && (a.DiscordID == id || a.DiscordID == "discord:"+id) {
			return true
		}
	}
	return false
}

// admin: the page needs an admin account (others: not found, the pages are not advertised)
func (w *Web) admin(rw http.ResponseWriter, r *http.Request) *Account {
	a := w.signedIn(rw, r)
	if a == nil {
		return nil
	}
	if !w.isAdmin(a) {
		http.NotFound(rw, r)
		return nil
	}
	return a
}

var paris = func() *time.Location {
	if l, err := time.LoadLocation("Europe/Paris"); err == nil {
		return l
	}
	return time.UTC
}()

func toLocalInput(v string) string { // RFC3339 -> datetime-local value, Paris time
	t, err := time.Parse(time.RFC3339, v)
	if err != nil {
		return ""
	}
	return t.In(paris).Format("2006-01-02T15:04")
}

func fromLocalInput(v string) string {
	t, err := time.ParseInLocation("2006-01-02T15:04", strings.TrimSpace(v), paris)
	if err != nil {
		return ""
	}
	return t.UTC().Format(time.RFC3339)
}

type festRow struct {
	Slug, Title, Special string
	ID                   int
	Enabled, Active      bool
	Built                *builtInfo
	Stale                bool
	Start, End           time.Time
	Problems             int
}

func (w *Web) pageAdminFests(rw http.ResponseWriter, r *http.Request) {
	if w.admin(rw, r) == nil {
		return
	}
	active, _ := w.fests.active(time.Now())
	var rows []festRow
	for _, sl := range w.fests.slugs() {
		s, err := w.fests.load(sl)
		if err != nil {
			continue
		}
		row := festRow{Slug: sl, Title: s.Title, ID: s.ID, Enabled: s.Enabled, Active: sl == active, Built: w.fests.built(sl),
			Problems: len(s.problems(w.fests.ids(sl)))}
		_, row.Start, row.End, _, _ = s.times()
		row.Special = s.Special
		for _, sp := range festSpecials {
			if sp.Key == s.Special {
				row.Special = sp.Label
			}
		}
		row.Stale = row.Built != nil && row.Built.SHA != w.fests.specSHA(sl, s)
		rows = append(rows, row)
	}
	sort.Slice(rows, func(i, j int) bool { return rows[i].Start.Before(rows[j].Start) })
	w.render(rw, r, "admin-fests", "Festivals", "admin", map[string]any{"Rows": rows, "Base": w.fests.bcat != ""})
}

func (w *Web) postAdminFests(rw http.ResponseWriter, r *http.Request) {
	a := w.checkForm(rw, r)
	if a == nil {
		return
	}
	if !w.isAdmin(a) {
		http.NotFound(rw, r)
		return
	}
	switch r.PostFormValue("op") {
	case "new", "copy":
		title := strings.TrimSpace(r.PostFormValue("title"))
		var s *festSpec
		if r.PostFormValue("op") == "copy" {
			src := r.PostFormValue("slug")
			var err error
			if s, err = w.fests.load(src); err != nil {
				http.NotFound(rw, r)
				return
			}
			title = s.Title + " (copie)"
			s.Enabled = false
			for i := range s.Teams { // (the pictures are copied below, under the new folder)
				s.Teams[i].Art = filepath.Base(s.Teams[i].Art)
			}
			unlock := w.fests.lock()
			defer unlock()
			slug := w.newSlug(title)
			os.MkdirAll(w.fests.path(slug), 0o700)
			for _, t := range s.Teams {
				if b, err := os.ReadFile(w.fests.path(src, t.Art)); err == nil && t.Art != "" {
					os.WriteFile(w.fests.path(slug, t.Art), b, 0o600)
				}
			}
			s.Title, s.ID = title, w.fests.nextID()
			err = w.fests.save(slug, s)
			unlock()
			if err != nil {
				http.Error(rw, err.Error(), 500)
				return
			}
			http.Redirect(rw, r, "/admin/festivals/"+slug, http.StatusSeeOther)
			return
		}
		if title == "" {
			title = "Nouveau festival"
		}
		s = &festSpec{Title: title, Special: "SEL", TeeTint: 0.45}
		s.migrate()
		s.Teams[0].Color, s.Teams[1].Color = "#ff4fa3", "#c6f432"
		unlock := w.fests.lock()
		defer unlock()
		slug := w.newSlug(title)
		os.MkdirAll(w.fests.path(slug), 0o700)
		s.ID = w.fests.nextID()
		err := w.fests.save(slug, s)
		unlock()
		if err != nil {
			http.Error(rw, err.Error(), 500)
			return
		}
		http.Redirect(rw, r, "/admin/festivals/"+slug, http.StatusSeeOther)
	case "delete":
		slug := r.PostFormValue("slug")
		if !slugRe.MatchString(slug) || r.PostFormValue("confirm") != slug {
			w.flash(rw, "Pour supprimer, recopie le nom du dossier.")
			http.Redirect(rw, r, "/admin/festivals/"+slug, http.StatusSeeOther)
			return
		}
		unlock := w.fests.lock()
		defer unlock()
		err := os.RemoveAll(w.fests.path(slug))
		unlock()
		if err != nil {
			http.Error(rw, err.Error(), 500)
			return
		}
		log.Printf("[fest] %s deleted by %s", slug, a.Name)
		w.flash(rw, "Festival supprimé.")
		http.Redirect(rw, r, "/admin/festivals", http.StatusSeeOther)
	default:
		http.Error(rw, "op", 400)
	}
}

func (w *Web) newSlug(title string) string { // (fests.mu held)
	base := slugify(title)
	slug := base
	for i := 2; ; i++ {
		if _, err := os.Stat(w.fests.path(slug)); errors.Is(err, os.ErrNotExist) {
			return slug
		}
		slug = fmt.Sprintf("%s-%d", base, i)
	}
}

type festKindView struct {
	Key, Label, Help string
	Lines            []festLine
	Preview          [][2]string // ([speaker, bubble text], from the last build)
}

type festLangView struct {
	Code, Label, State string
	Names, Shorts      [2]string
	Kinds              []festKindView
}

func (w *Web) pageAdminFest(rw http.ResponseWriter, r *http.Request) {
	if w.admin(rw, r) == nil {
		return
	}
	slug := r.PathValue("slug")
	s, err := w.fests.load(slug)
	if err != nil {
		http.NotFound(rw, r)
		return
	}
	bi := w.fests.built(slug)
	var preview map[string]map[string][][2]string // (kind -> language -> bubbles)
	if bi != nil {
		if b, err := os.ReadFile(w.fests.path(slug, "fesdata", "preview", "news.json")); err == nil {
			json.Unmarshal(b, &preview)
		}
	}
	var langs []festLangView
	for _, l := range festLangs {
		lv := festLangView{Code: l.Code, Label: l.Label, State: s.langState(l.Code)}
		for i, t := range s.Teams {
			lv.Names[i], lv.Shorts[i] = t.Name[l.Code], t.Short[l.Code]
		}
		for _, k := range festKinds {
			lines := s.Script[l.Code][k.Key]
			if len(lines) == 0 && (l.Code == "fr" || l.Code == "en") {
				lines = []festLine{{Speaker: "Left", Emotion: "Happy"}}
			}
			kv := festKindView{Key: k.Key, Label: k.Label, Help: k.Help, Lines: lines}
			if len(s.Script[l.Code][k.Key]) > 0 {
				kv.Preview = preview[k.Key][l.Code]
			}
			lv.Kinds = append(lv.Kinds, kv)
		}
		langs = append(langs, lv)
	}
	logb, _ := os.ReadFile(w.fests.path(slug, "build.log"))
	active, _ := w.fests.active(time.Now())
	var textures []string
	if bi != nil {
		for _, n := range []string{"Panel_%d", "Icon_%d_TeamA", "Icon_%d_TeamB", "M_body_%d_TeamA_Alb", "M_body_%d_TeamB_Alb"} {
			textures = append(textures, fmt.Sprintf(n, bi.ID))
		}
	}
	tint := strconv.FormatFloat(s.TeeTint, 'f', 2, 64)
	w.render(rw, r, "admin-fest", s.Title, "admin", map[string]any{
		"Slug": slug, "S": s, "Langs": langs, "Specials": festSpecials,
		"Dates":    map[string]string{"announce": toLocalInput(s.Announce), "start": toLocalInput(s.Start), "end": toLocalInput(s.End), "result": toLocalInput(s.Result)},
		"Problems": s.problems(w.fests.ids(slug)), "Built": bi, "Stale": bi != nil && bi.SHA != w.fests.specSHA(slug, s),
		"Active": active == slug, "Log": string(logb), "Textures": textures, "Tint": tint,
		"Stamp": time.Now().Unix(),
	})
}

var artExt = map[string]string{"image/png": ".png", "image/jpeg": ".jpg", "image/webp": ".webp"}

func (w *Web) postAdminFest(rw http.ResponseWriter, r *http.Request) {
	r.Body = http.MaxBytesReader(rw, r.Body, 40<<20)
	if err := r.ParseMultipartForm(8 << 20); err != nil { // (before checkForm: its ParseForm skips multipart bodies)
		http.Error(rw, "Formulaire trop gros ou invalide (images : 20 Mo max).", http.StatusBadRequest)
		return
	}
	a := w.checkForm(rw, r)
	if a == nil {
		return
	}
	if !w.isAdmin(a) {
		http.NotFound(rw, r)
		return
	}
	slug := r.PathValue("slug")
	unlock := w.fests.lock()
	defer unlock()
	s, err := w.fests.load(slug)
	if err != nil {
		unlock()
		http.NotFound(rw, r)
		return
	}
	f := r.PostFormValue
	s.Title = strings.TrimSpace(f("title"))
	if s.Title == "" {
		s.Title = slug
	}
	s.Enabled = f("enabled") == "1"
	if id, err := strconv.Atoi(strings.TrimSpace(f("id"))); err == nil {
		s.ID = id
	}
	for _, sp := range festSpecials {
		if f("special") == sp.Key {
			s.Special = sp.Key
		}
	}
	s.Announce, s.Start, s.End, s.Result = fromLocalInput(f("announce")), fromLocalInput(f("start")), fromLocalInput(f("end")), fromLocalInput(f("result"))
	if t, err := strconv.ParseFloat(f("tint"), 64); err == nil && t >= 0 && t <= 1 {
		s.TeeTint = t
	}
	var msgs []string
	for i := range s.Teams {
		p := fmt.Sprintf("t%d_", i)
		t := &s.Teams[i]
		t.Color = strings.ToLower(f(p + "color"))
		file, hdr, err := r.FormFile(p + "art")
		if err != nil {
			continue
		}
		b, err := io.ReadAll(io.LimitReader(file, 20<<20))
		file.Close()
		ext := artExt[http.DetectContentType(b)]
		if err != nil || ext == "" {
			msgs = append(msgs, fmt.Sprintf("Image de l'équipe %d refusée (%s) : PNG, JPEG ou WebP.", i+1, hdr.Filename))
			continue
		}
		name := fmt.Sprintf("team%c%s", 'A'+i, ext)
		if err := os.WriteFile(w.fests.path(slug, name+".tmp"), b, 0o600); err == nil {
			os.Rename(w.fests.path(slug, name+".tmp"), w.fests.path(slug, name))
			if old := t.Art; old != "" && old != name && old != s.Teams[1-i].Art {
				os.Remove(w.fests.path(slug, filepath.Base(old)))
			}
			t.Art = name
		}
	}
	for _, l := range festLangs {
		for i := range s.Teams {
			s.Teams[i].Name[l.Code] = strings.TrimSpace(f(fmt.Sprintf("%s_t%d_name", l.Code, i)))
			s.Teams[i].Short[l.Code] = strings.TrimSpace(f(fmt.Sprintf("%s_t%d_short", l.Code, i)))
			if s.Teams[i].Short[l.Code] == "" {
				s.Teams[i].Short[l.Code] = s.Teams[i].Name[l.Code]
			}
			if s.Teams[i].Name[l.Code] == "" {
				delete(s.Teams[i].Name, l.Code)
				delete(s.Teams[i].Short, l.Code)
			}
		}
		sc := map[string][]festLine{}
		for _, k := range festKinds {
			p := l.Code + "_" + k.Key + "_"
			sp, em, tx := r.PostForm[p+"speaker"], r.PostForm[p+"emotion"], r.PostForm[p+"text"]
			for i := range tx {
				if i >= len(sp) || i >= len(em) {
					break
				}
				ln := festLine{Speaker: "Left", Emotion: "Talk", Text: strings.TrimSpace(tx[i])}
				if sp[i] == "Right" {
					ln.Speaker = "Right"
				}
				if em[i] == "Happy" {
					ln.Emotion = "Happy"
				}
				if ln.Text != "" {
					sc[k.Key] = append(sc[k.Key], ln)
				}
			}
		}
		if len(sc) > 0 {
			s.Script[l.Code] = sc
		} else {
			delete(s.Script, l.Code)
		}
	}
	// texts imported from .txt files (one per language, festtext.go): they replace that language's texts
	if r.MultipartForm != nil {
		for _, fh := range r.MultipartForm.File["texts"] {
			file, err := fh.Open()
			if err != nil {
				continue
			}
			b, _ := io.ReadAll(io.LimitReader(file, 1<<20))
			file.Close()
			lt, err := parseFestText(fh.Filename, b)
			if err != nil {
				msgs = append(msgs, fmt.Sprintf("%s pas importé : %v.", fh.Filename, err))
				continue
			}
			lt.apply(s)
			msgs = append(msgs, fmt.Sprintf("%s importé (%s).", fh.Filename, lt.Code))
		}
	}
	err = w.fests.save(slug, s)
	unlock()
	if err != nil {
		http.Error(rw, err.Error(), 500)
		return
	}
	log.Printf("[fest] %s saved by %s", slug, a.Name)
	msgs = append([]string{"Enregistré."}, msgs...)
	if f("op") == "build" {
		if err := w.fests.build(slug); err != nil {
			msgs = append(msgs, "Pas généré : "+err.Error())
		} else {
			msgs = append(msgs, "Généré : les joueurs l'auront au prochain lancement du jeu (s'il est publié et annoncé).")
		}
	}
	w.flash(rw, strings.Join(msgs, " "))
	http.Redirect(rw, r, "/admin/festivals/"+slug, http.StatusSeeOther)
}

// adminFestFile: a team picture, a preview texture (PNG) or the built folder as a zip (local test: INKSPLASH_FES_TEST)
func (w *Web) adminFestFile(rw http.ResponseWriter, r *http.Request) {
	if w.admin(rw, r) == nil {
		return
	}
	slug, name := r.PathValue("slug"), r.PathValue("name")
	s, err := w.fests.load(slug)
	if err != nil || strings.ContainsAny(name, `/\`) || strings.HasPrefix(name, ".") {
		http.NotFound(rw, r)
		return
	}
	rw.Header().Set("Cache-Control", "no-store")
	switch {
	case name == s.Teams[0].Art || name == s.Teams[1].Art:
		http.ServeFile(rw, r, w.fests.path(slug, name))
	case strings.HasSuffix(name, ".png"):
		http.ServeFile(rw, r, w.fests.path(slug, "fesdata", "preview", name))
	case strings.HasSuffix(name, ".txt") && isFestLang(strings.TrimSuffix(name, ".txt")):
		code := strings.TrimSuffix(name, ".txt")
		rw.Header().Set("Content-Type", "text/plain; charset=utf-8")
		rw.Header().Set("Content-Disposition", fmt.Sprintf(`attachment; filename="%s-%s.txt"`, slug, code))
		io.WriteString(rw, festTextFile(s, code))
	case name == "fesdata.zip":
		dir := w.fests.path(slug, "fesdata")
		ents, err := os.ReadDir(dir)
		if err != nil {
			http.NotFound(rw, r)
			return
		}
		rw.Header().Set("Content-Type", "application/zip")
		rw.Header().Set("Content-Disposition", fmt.Sprintf(`attachment; filename="fes-%s.zip"`, slug))
		z := zip.NewWriter(rw)
		for _, e := range ents {
			if !e.Type().IsRegular() {
				continue
			}
			b, err := os.ReadFile(filepath.Join(dir, e.Name()))
			if err != nil {
				continue
			}
			zw, _ := z.Create("fes-" + slug + "/" + e.Name())
			zw.Write(b)
		}
		z.Close()
	default:
		http.NotFound(rw, r)
	}
}
