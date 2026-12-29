package eu.gigachad.inksplash2;

import android.webkit.JavascriptInterface;

/** window.Inksplash: what our pages may ask of the app (appmode.js). Only our own server's pages are ever shown (MainActivity). */
final class Bridge {
    private final MainActivity a;
    Bridge(MainActivity a) { this.a = a; }

    @JavascriptInterface public String ui() { return a.edges; }
    @JavascriptInterface public void menu(boolean open) { a.runOnUiThread(() -> a.menu(open)); }
    @JavascriptInterface public void tick() { a.runOnUiThread(a::tick); }
    @JavascriptInterface public String get(String key) { return App.get(key); }
    @JavascriptInterface public void set(String key, String value) {
        App.set(key, value);
        if (key.equals("turn")) a.runOnUiThread(a::turn);
    }
    @JavascriptInterface public String device() { return Device.json(a); }
    @JavascriptInterface public boolean notesAllowed() { return Notes.allowed(a); }
    @JavascriptInterface public void askNotes() { a.runOnUiThread(() -> a.askNotes(true)); }
    @JavascriptInterface public void copy(String text) { a.runOnUiThread(() -> a.copy(text)); }
    @JavascriptInterface public void share(String url, String title) { a.runOnUiThread(() -> a.share(url, title)); }
    @JavascriptInterface public void signOut() { Account.forget(); }
    /** Are the game's files on this phone? (what the Play button says) */
    @JavascriptInterface public boolean game() { return Game.here(a); }
    /** Starts the game, or what brings it here. */
    @JavascriptInterface public String play() {
        a.runOnUiThread(Game.here(a) ? a::play : a::install);
        return "started";
    }
    /** The game from the PC, again: only what changed is sent. */
    @JavascriptInterface public void install() { a.runOnUiThread(a::install); }
    /** The app's own version: {"version", "text": where the next one stands, "button"}. */
    @JavascriptInterface public String version() { return Update.json(a); }
    @JavascriptInterface public void update() { a.runOnUiThread(() -> Update.button(a)); }
}
