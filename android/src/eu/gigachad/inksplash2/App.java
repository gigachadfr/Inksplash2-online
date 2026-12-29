package eu.gigachad.inksplash2;

import android.app.Application;
import android.content.Context;
import android.content.SharedPreferences;

/** What the whole app shares: its settings (the "set" preferences), kept while it is closed. */
public class App extends Application {
    static App me;

    @Override public void onCreate() {
        super.onCreate();
        me = this;
        if (getProcessName().endsWith(":game")) return;   // (the game's own process: nothing of the launcher's)
        Notes.channels(this);
        Watch.plan(this);
        Game.folder(this);
    }

    static SharedPreferences kept() { return me.getSharedPreferences("app", Context.MODE_PRIVATE); }

    /** The choices of the settings page (/app, appmode.js), with their first values. */
    static String get(String key) {
        String first = key.equals("turn") ? "auto" : key.equals("note_online") || key.equals("report") ? "0" : "1";   // (report: sent without asking)
        return kept().getString("set_" + key, first);
    }
    static boolean on(String key) { return "1".equals(get(key)); }
    static void set(String key, String value) { kept().edit().putString("set_" + key, value).apply(); }
}
