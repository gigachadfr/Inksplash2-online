package eu.gigachad.inksplash2;

import android.app.Activity;
import android.app.Application;
import android.content.Context;
import android.content.SharedPreferences;
import android.os.Bundle;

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
        Update.begin(this);
        registerActivityLifecycleCallbacks(new ActivityLifecycleCallbacks() {   // (is the app looked at? Update)
            @Override public void onActivityStarted(Activity a) { Update.visible++; }
            @Override public void onActivityResumed(Activity a) { Update.top = a; }
            @Override public void onActivityPaused(Activity a) { if (Update.top == a) Update.top = null; }
            @Override public void onActivityStopped(Activity a) { Update.visible--; }
            @Override public void onActivityCreated(Activity a, Bundle b) { }
            @Override public void onActivitySaveInstanceState(Activity a, Bundle b) { }
            @Override public void onActivityDestroyed(Activity a) { }
        });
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
