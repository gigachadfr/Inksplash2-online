package main

// A festival's texts in one language, as a plain .txt file (import / export in the festival editor):
//
//	# lines starting with # are comments
//	langue: fr                      (optional when the file is named fr.txt, de.txt, ...)
//
//	équipe 1: NEIGE
//	court 1: Neige                  (the short name: in the game's titles; default: the name)
//	équipe 2: SOLEIL
//	court 2: Soleil
//
//	[annonce]
//	Perle (joyeuse): Yo yo yo ! Accrochez vos bonnets, c'est le Festival de Noël !
//	Marina: Cette année, une seule question compte...
//
//	[début]
//	[victoire équipe 1]
//	[victoire équipe 2]
//
// One line = one reply (the game cuts long ones into bubbles). Keys are read without case or accents, in French or
// English (team 1, short 1, [announce], [start], [team 1 wins], Pearl, (happy)).

import (
	"errors"
	"fmt"
	"path/filepath"
	"regexp"
	"strings"
)

type festLangText struct {
	Code          string
	Names, Shorts [2]string
	Script        map[string][]festLine
}

func foldKey(s string) string {
	return strings.Join(strings.Fields(accents.Replace(strings.ToLower(strings.TrimSpace(s)))), " ")
}

var festSections = map[string]string{
	"annonce": "Announce", "announce": "Announce", "announcement": "Announce",
	"debut": "Start", "start": "Start",
	"victoire equipe 1": "ResultB", "victoire 1": "ResultB", "team 1 wins": "ResultB", "victory team 1": "ResultB",
	"victoire equipe 2": "ResultA", "victoire 2": "ResultA", "team 2 wins": "ResultA", "victory team 2": "ResultA",
}

var speakerRe = regexp.MustCompile(`^\s*(?i:(perle|pearl|marina))\s*(?:\(([^)]*)\))?\s*:\s*(.*)$`)

var langInName = regexp.MustCompile(`(?:^|[^a-z])([a-z]{2})$`)

func parseFestText(filename string, b []byte) (*festLangText, error) {
	t := &festLangText{Script: map[string][]festLine{}}
	if stem := strings.ToLower(strings.TrimSuffix(filepath.Base(filename), filepath.Ext(filename))); langInName.MatchString(stem) {
		if c := langInName.FindStringSubmatch(stem)[1]; isFestLang(c) {
			t.Code = c
		}
	}
	section := ""
	n := 0
	for i, raw := range strings.Split(strings.TrimPrefix(string(b), "\ufeff"), "\n") {
		line := strings.TrimSpace(strings.TrimSuffix(raw, "\r"))
		at := fmt.Sprintf("ligne %d", i+1)
		if line == "" || strings.HasPrefix(line, "#") {
			continue
		}
		if strings.HasPrefix(line, "[") && strings.HasSuffix(line, "]") {
			k, ok := festSections[foldKey(line[1:len(line)-1])]
			if !ok {
				return nil, fmt.Errorf("%s : section inconnue %s (annonce, début, victoire équipe 1, victoire équipe 2)", at, line)
			}
			section = k
			continue
		}
		if m := speakerRe.FindStringSubmatch(line); m != nil && section != "" {
			ln := festLine{Speaker: "Left", Emotion: "Talk", Text: strings.TrimSpace(m[3])}
			if foldKey(m[1]) == "marina" {
				ln.Speaker = "Right"
			}
			switch foldKey(m[2]) {
			case "", "parle", "talk":
			case "joyeuse", "joyeux", "joie", "happy":
				ln.Emotion = "Happy"
			default:
				return nil, fmt.Errorf("%s : expression inconnue (%s) : (joyeuse) ou rien", at, m[2])
			}
			if ln.Text == "" {
				return nil, fmt.Errorf("%s : réplique vide", at)
			}
			t.Script[section] = append(t.Script[section], ln)
			n++
			continue
		}
		key, val, ok := strings.Cut(line, ":")
		if !ok || section != "" {
			if section != "" {
				return nil, fmt.Errorf("%s : qui parle ? Écris « Perle: … » ou « Marina: … »", at)
			}
			return nil, fmt.Errorf("%s : « clé: valeur » attendu avant la première [section]", at)
		}
		val = strings.TrimSpace(val)
		switch foldKey(key) {
		case "langue", "language", "lang":
			c := strings.ToLower(val)
			if !isFestLang(c) {
				return nil, fmt.Errorf("%s : langue %q inconnue (fr, en, de, es, it, nl, ru, ja)", at, val)
			}
			t.Code = c
		case "equipe 1", "team 1":
			t.Names[0] = val
		case "equipe 2", "team 2":
			t.Names[1] = val
		case "court 1", "short 1", "nom court 1":
			t.Shorts[0] = val
		case "court 2", "short 2", "nom court 2":
			t.Shorts[1] = val
		default:
			return nil, fmt.Errorf("%s : clé inconnue %q", at, key)
		}
	}
	if t.Code == "" {
		return nil, errors.New("langue inconnue : nomme le fichier fr.txt, en.txt… ou écris « langue: fr » en haut")
	}
	if n == 0 && t.Names[0] == "" && t.Names[1] == "" {
		return nil, errors.New("aucun texte trouvé")
	}
	return t, nil
}

// apply: the file's language replaces that language's names (those given) and whole script
func (t *festLangText) apply(s *festSpec) {
	for i := range s.Teams {
		if t.Names[i] != "" {
			s.Teams[i].Name[t.Code] = t.Names[i]
			s.Teams[i].Short[t.Code] = t.Names[i]
		}
		if t.Shorts[i] != "" {
			s.Teams[i].Short[t.Code] = t.Shorts[i]
		}
	}
	if len(t.Script) > 0 {
		s.Script[t.Code] = t.Script
	}
}

var festSectionNames = map[string]string{"Announce": "annonce", "Start": "début", "ResultB": "victoire équipe 1", "ResultA": "victoire équipe 2"}

// festTextFile: a language's texts as a .txt; a language with no texts of its own gets the English ones to translate
func festTextFile(s *festSpec, code string) string {
	src, note := code, ""
	if s.langState(code) == "" && code != "en" {
		src, note = "en", "# Pas encore de textes dans cette langue : voici l'anglais, à traduire.\n"
	}
	var b strings.Builder
	b.WriteString("# Textes du festival « " + s.Title + " ». Une ligne = une réplique (le jeu coupe les longues en bulles).\n")
	b.WriteString("# Qui parle : Perle ou Marina, et « (joyeuse) » pour son expression joyeuse. Lignes en # : commentaires.\n")
	b.WriteString(note)
	b.WriteString("langue: " + code + "\n\n")
	for i, t := range s.Teams {
		fmt.Fprintf(&b, "équipe %d: %s\n", i+1, t.Name[src])
		if sh := t.Short[src]; sh != "" && sh != t.Name[src] {
			fmt.Fprintf(&b, "court %d: %s\n", i+1, sh)
		} else {
			fmt.Fprintf(&b, "court %d: %s\n", i+1, t.Name[src])
		}
	}
	for _, k := range festKinds {
		fmt.Fprintf(&b, "\n[%s]\n", festSectionNames[k.Key])
		for _, l := range s.Script[src][k.Key] {
			who := "Perle"
			if l.Speaker == "Right" {
				who = "Marina"
			}
			if l.Emotion == "Happy" {
				who += " (joyeuse)"
			}
			b.WriteString(who + ": " + strings.ReplaceAll(l.Text, "\n", " ") + "\n")
		}
	}
	return b.String()
}
