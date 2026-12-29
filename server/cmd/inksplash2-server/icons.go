package main

// The website's icons: site/icons.txt (the launcher's icon set, and ink splats). {{icon "name"}} writes a reference to
// a drawing; render puts the drawings a page uses once at its top ({{icons}} in layout.html). In the page itself and not
// in a file of their own: an icon is there from the first picture, also while one page slides into the next.

import (
	"fmt"
	"html/template"
	"regexp"
	"strings"
)

var siteIcons = func() map[string]string {
	m := map[string]string{}
	b, _ := siteFS.ReadFile("site/icons.txt")
	for _, l := range strings.Split(string(b), "\n") {
		if f := strings.SplitN(l, " ", 6); len(f) == 6 && f[0] != "#" {
			m[f[0]] = fmt.Sprintf(`<symbol id="i-%s" viewBox="%s"><path d="%s"/></symbol>`, f[0], strings.Join(f[1:5], " "), f[5])
		}
	}
	return m
}()

const iconsMark = `<svg class="sprite" aria-hidden="true"></svg>`

var iconUse = regexp.MustCompile(`#i-([a-z0-9-]+)`)

func init() {
	siteFuncs["icons"] = func() template.HTML { return iconsMark }
	siteFuncs["icon"] = func(name string) (template.HTML, error) {
		if siteIcons[name] == "" {
			return "", fmt.Errorf("no icon %q", name)
		}
		return template.HTML(`<svg class="i" aria-hidden="true"><use href="#i-` + name + `"/></svg>`), nil
	}
}

// withIcons: the page with the drawings it refers to
func withIcons(page string) string {
	var b strings.Builder
	seen := map[string]bool{}
	for _, m := range iconUse.FindAllStringSubmatch(page, -1) {
		if !seen[m[1]] {
			seen[m[1]] = true
			b.WriteString(siteIcons[m[1]])
		}
	}
	return strings.Replace(page, iconsMark, strings.Replace(iconsMark, "></svg>", ">"+b.String()+"</svg>", 1), 1)
}
