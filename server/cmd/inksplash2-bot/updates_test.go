package main

import (
	"strings"
	"testing"
)

func TestNewsText(t *testing.T) {
	title, text := newsText("", "# Update **2.0**\n\n> The new [launcher](https://example.org/x) is here, <@&123456789012345678> <:squid:123456789012345678>!\n\n- `Play` while it compiles\n"+strings.Repeat("long line ", 60))
	if title != "Update 2.0" {
		t.Errorf("title %q", title)
	}
	if want := "The new launcher is here,  !\n- Play while it compiles"; text != want {
		t.Errorf("text %q, want %q", text, want)
	}
	if _, text = newsText("T", strings.Repeat("é", 1000)); len([]rune(text)) != 260 || !strings.HasSuffix(text, "é…") {
		t.Errorf("a long line is cut: %d", len([]rune(text)))
	}
}
