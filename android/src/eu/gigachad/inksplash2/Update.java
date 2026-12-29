package eu.gigachad.inksplash2;

import android.app.Activity;
import android.app.PendingIntent;
import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;
import android.content.pm.PackageInfo;
import android.content.pm.PackageInstaller;
import android.net.ConnectivityManager;
import android.net.NetworkCapabilities;
import android.net.Uri;
import android.os.Build;
import android.os.Handler;
import android.os.Looper;
import android.os.PowerManager;
import android.provider.Settings;
import android.text.format.Formatter;
import android.util.Log;
import android.widget.Toast;
import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.net.HttpURLConnection;
import java.net.URL;
import java.nio.charset.StandardCharsets;
import java.security.MessageDigest;
import java.security.NoSuchAlgorithmException;
import org.json.JSONException;
import org.json.JSONObject;

/**
 * The app's own updates. The release says what its newest version is (/android/version: the file build.sh makes beside the APK); the app
 * fetches it, checks it, and has Android install it. Android closes an app it replaces, and Play Protect may ask about a file Google has
 * never seen, over whatever is on the screen: so it waits until the phone sleeps, and never happens during a game, a reception or a
 * sign-in. Android wants the player's leave once ("install unknown apps"); before version 12, a yes each time. It takes nothing that is
 * not signed with the app's own key.
 */
final class Update {
    static final int NOW = 0, CHECKING = 1, GETTING = 2, THERE = 3, READY = 4, FAILED = 5;   // (THERE: known, not here yet)
    private static final long HOUR = 3600000L;

    static volatile int is = NOW, percent;
    static Activity top;            // (our activity in front, App)
    static volatile int visible;    // (how many of them can be seen)
    static Runnable seen;           // (the settings page)
    private static volatile JSONObject next;   // {"code", "name", "size", "sha256", "abi", "min"}; null: we have the newest
    private static volatile String why = "";
    private static volatile boolean wish;      // (the player asked for it: as soon as it can be)
    private static boolean busy, sent;         // (sent: to Android's page for its leave)
    private static final Handler main = new Handler(Looper.getMainLooper());

    private static SharedPreferences kept() { return App.kept(); }
    private static File folder(Context c) { File f = new File(c.getFilesDir(), "update"); f.mkdirs(); return f; }
    private static File file(Context c) { return new File(folder(c), next.optInt("code") + ".apk"); }
    private static String version(String name, int code) { return name + " (" + code + ")"; }

    /** At the app's start: what was found before, unless this is it. */
    static void begin(Context c) {
        try { take(c, new JSONObject(kept().getString("up_next", "{}"))); } catch (JSONException e) { /* (asked again) */ }
        is = rest(c);
    }
    private static int rest(Context c) { return next == null ? NOW : file(c).exists() ? READY : THERE; }
    /** `n`: the release's newest version. Only one is kept here, and none that is not newer than this one. */
    private static void take(Context c, JSONObject n) {
        boolean newer = n.optInt("code") > Cfg.CODE && n.optInt("min") <= Build.VERSION.SDK_INT && n.optString("sha256").length() == 64 && n.optLong("size") > 0;
        if (newer && next != null && next.optInt("code") != n.optInt("code")) kept().edit().remove("up_tries").apply();
        next = newer ? n : null;
        File[] l = folder(c).listFiles();
        if (l != null) for (File f : l) if (!newer || !f.getName().startsWith(n.optInt("code") + ".")) f.delete();
        if (newer) kept().edit().putString("up_next", n.toString()).apply();
        else kept().edit().remove("up_next").remove("up_tries").remove("up_ask").remove("up_later").apply();
    }

    private static void say(int s) {
        is = s;
        main.post(() -> { if (seen != null) seen.run(); });
    }

    // ---------------------------------------------------------------- finding it, fetching it
    /** Is there a newer version? Then it is fetched, if the player lets it be. `user`: they asked: now, not once an hour. Not on the main thread. */
    static void check(Context c, boolean user) {
        synchronized (Update.class) {
            if (busy) return;
            busy = true;
        }
        try { look(c, user); } catch (IOException | JSONException e) {
            Log.i("inksplash", "update: " + e);
            why = "";
            say(user || wish ? FAILED : rest(c));
            if (wish) tellState();
            wish = false;
        } finally {
            synchronized (Update.class) { busy = false; }
        }
        if (wish && is == THERE) { check(c, false); return; }   // (asked for while this one was ending)
        main.post(() -> { if (top != null) opened(top); });
    }
    private static void look(Context c, boolean user) throws IOException, JSONException {
        long ago = System.currentTimeMillis() - kept().getLong("up_at", 0);
        if (user || ago < 0 || ago > (visible > 0 ? 1 : 6) * HOUR) {
            if (user) say(CHECKING);
            HttpURLConnection h = open(Cfg.BASE + "/android/version", 0);
            try {
                if (h.getResponseCode() != 200) throw new IOException("version: " + h.getResponseCode());
                ByteArrayOutputStream o = new ByteArrayOutputStream();
                byte[] b = new byte[4096];
                try (InputStream i = h.getInputStream()) { for (int n; (n = i.read(b)) > 0 && o.size() < 65536; ) o.write(b, 0, n); }
                take(c, new JSONObject(new String(o.toByteArray(), StandardCharsets.UTF_8)));
            } finally { h.disconnect(); }
            kept().edit().putLong("up_at", System.currentTimeMillis()).apply();
        }
        if (next == null) {
            say(NOW);
            if (wish) tellState();
            wish = false;
            return;
        }
        if (!file(c).exists()) {
            if (!wish && !(App.on("auto") && may(c))) { say(THERE); return; }
            fetch(c);
        }
        say(READY);
    }
    /** Fetched without a word: on Wi-Fi at any time; on mobile data while the app is open, not abroad, and not when the phone saves its data. */
    private static boolean may(Context c) {
        ConnectivityManager m = c.getSystemService(ConnectivityManager.class);
        NetworkCapabilities n = m.getNetworkCapabilities(m.getActiveNetwork());
        if (n == null) return false;
        return !m.isActiveNetworkMetered() || visible > 0 && n.hasCapability(NetworkCapabilities.NET_CAPABILITY_NOT_ROAMING)
                && m.getRestrictBackgroundStatus() != ConnectivityManager.RESTRICT_BACKGROUND_STATUS_ENABLED;
    }
    /** (The server sends on to the release's files: no credential here, unlike Net.) */
    private static HttpURLConnection open(String url, long from) throws IOException {
        HttpURLConnection h = (HttpURLConnection) new URL(url).openConnection();
        h.setConnectTimeout(10000);
        h.setReadTimeout(20000);
        h.setRequestProperty("User-Agent", Cfg.AGENT);
        h.setRequestProperty("Accept-Encoding", "identity");
        if (from > 0) h.setRequestProperty("Range", "bytes=" + from + "-");
        return h;
    }
    private static void fetch(Context c) throws IOException {
        File to = file(c), part = new File(to.getPath() + ".part");
        long size = next.optLong("size"), have = part.length();
        percent = (int) (100 * Math.min(have, size) / size);
        say(GETTING);
        if (have < size) {
            HttpURLConnection h = open(Cfg.BASE + "/android", have);
            try {
                int code = h.getResponseCode();
                if (code != 200 && code != 206) { part.delete(); throw new IOException("app: " + code); }
                if (code == 200) have = 0;
                try (InputStream i = h.getInputStream(); FileOutputStream o = new FileOutputStream(part, code == 206)) {
                    byte[] b = new byte[65536];
                    for (int n; have <= size && (n = i.read(b)) > 0; ) {
                        o.write(b, 0, n);
                        have += n;
                        int p = (int) (100 * have / size);
                        if (p != percent) { percent = p; say(GETTING); }
                    }
                }
            } finally { h.disconnect(); }
            if (have < size) throw new IOException("cut at " + have + " of " + size);   // (goes on from there the next time)
        }
        PackageInfo p = have == size && sha256(part).equals(next.optString("sha256")) ? c.getPackageManager().getPackageArchiveInfo(part.getPath(), 0) : null;
        if (p == null || !p.packageName.equals(c.getPackageName()) || p.getLongVersionCode() != next.optInt("code")) {
            part.delete();
            take(c, new JSONObject());   // (the release may be changing: asked again later, not at once)
            throw new IOException("not the announced file");
        }
        if (!part.renameTo(to)) throw new IOException("rename");
    }
    private static String sha256(File f) throws IOException {
        try (FileInputStream i = new FileInputStream(f)) {
            MessageDigest d = MessageDigest.getInstance("SHA-256");
            byte[] b = new byte[65536];
            for (int n; (n = i.read(b)) > 0; ) d.update(b, 0, n);
            StringBuilder s = new StringBuilder();
            for (byte x : d.digest()) s.append(String.format("%02x", x));
            return s.toString();
        } catch (NoSuchAlgorithmException e) { throw new IOException(e); }
    }

    // ---------------------------------------------------------------- installing it
    /** Would the new version still take the game that is here? (else the PC has to send its code again: game/game_abi.h) */
    private static boolean sameGame(Context c) { return next.optInt("abi") == Cfg.GAME_ABI || !Game.here(c); }
    private static boolean allowed(Context c) { return c.getPackageManager().canRequestPackageInstalls(); }
    /** Can it be installed without a question? */
    private static boolean alone(Context c) {
        return Build.VERSION.SDK_INT >= 31 && App.on("auto") && allowed(c) && sameGame(c) && kept().getInt("up_ask", 0) != next.optInt("code");
    }
    /** The phone sleeps, and being closed would cut nothing. */
    private static boolean idle(Context c) {
        return !c.getSystemService(PowerManager.class).isInteractive() && visible == 0 && !Game.running(c) && !Receive.active() && !Account.waiting();
    }
    /** Installs it if nobody would notice (Watch). Not on the main thread. */
    static void quiet(Context c) {
        if (is != READY || next == null || !alone(c) || !idle(c)) return;
        int code = next.optInt("code"), tries = kept().getInt("up_tries", 0) + 1;
        SharedPreferences.Editor e = kept().edit().putInt("up_tries", tries);
        if (tries >= 2) e.putInt("up_ask", code);   // (it does not work like this: the player is asked)
        e.commit();
        synchronized (Save.class) { install(c, false); }   // (not in the middle of a save on its way)
    }

    private static void install(Context c, boolean user) {
        File f = file(c);
        PackageInstaller p = c.getPackageManager().getPackageInstaller();
        try {
            for (PackageInstaller.SessionInfo s : p.getMySessions()) try { p.abandonSession(s.getSessionId()); } catch (RuntimeException e) { /* (already gone) */ }
            PackageInstaller.SessionParams q = new PackageInstaller.SessionParams(PackageInstaller.SessionParams.MODE_FULL_INSTALL);
            q.setAppPackageName(c.getPackageName());
            q.setSize(f.length());
            if (Build.VERSION.SDK_INT >= 31) q.setRequireUserAction(PackageInstaller.SessionParams.USER_ACTION_NOT_REQUIRED);
            int id = p.createSession(q);
            try (PackageInstaller.Session s = p.openSession(id)) {
                try (InputStream i = new FileInputStream(f); OutputStream o = s.openWrite("app", 0, f.length())) {
                    byte[] b = new byte[65536];
                    for (int n; (n = i.read(b)) > 0; ) o.write(b, 0, n);
                    s.fsync(o);
                }
                if (!user && !idle(c)) { s.abandon(); return; }   // (picked up meanwhile)
                kept().edit().putBoolean("up_user", user).commit();
                Intent r = new Intent(c, Result.class).putExtra("user", user);
                s.commit(PendingIntent.getBroadcast(c, id, r, PendingIntent.FLAG_UPDATE_CURRENT | (Build.VERSION.SDK_INT >= 31 ? PendingIntent.FLAG_MUTABLE : 0)).getIntentSender());
            }
        } catch (IOException | RuntimeException e) { refused(user, e.getMessage()); }
    }
    private static void refused(boolean user, String text) {
        Log.w("inksplash", "update: " + text);
        if (!user) return;
        why = text == null ? "" : text;
        say(FAILED);
        tellState();
    }
    /** What came of what the player asked for, when they are not on the settings page. */
    private static void tellState() {
        main.post(() -> { if (top != null) { Context t = Notes.spoken(top); Ask.show(top, null, state(t), new String[] {t.getString(android.R.string.ok)}, 0, i -> { }, null); } });
    }

    /** What Android answers, and the first moments of the new version. */
    public static final class Result extends BroadcastReceiver {
        @Override public void onReceive(Context c, Intent i) {
            if (Intent.ACTION_MY_PACKAGE_REPLACED.equals(i.getAction())) {
                Log.i("inksplash", "update: now " + version(Cfg.VERSION, Cfg.CODE));
                if (kept().getBoolean("up_user", false)) {   // (closed under the player's eyes; Android lets nothing open by itself)
                    Context t = Notes.spoken(c);
                    Notes.tell(c, "update", "update", t.getString(R.string.up_done), t.getString(R.string.up_done_h), "/");
                }
                kept().edit().remove("up_user").apply();
                return;
            }
            int s = i.getIntExtra(PackageInstaller.EXTRA_STATUS, PackageInstaller.STATUS_FAILURE);
            boolean user = i.getBooleanExtra("user", false);
            Log.i("inksplash", "update: answer " + s + " " + i.getStringExtra(PackageInstaller.EXTRA_STATUS_MESSAGE));
            if (s == PackageInstaller.STATUS_SUCCESS || next == null) return;
            if (s == PackageInstaller.STATUS_PENDING_USER_ACTION) {
                Intent ask = i.getParcelableExtra(Intent.EXTRA_INTENT);
                if (user && top != null && ask != null) { top.startActivity(ask); return; }
                try { c.getPackageManager().getPackageInstaller().abandonSession(i.getIntExtra(PackageInstaller.EXTRA_SESSION_ID, 0)); } catch (RuntimeException e) { /* (gone) */ }
                kept().edit().putInt("up_ask", next.optInt("code")).apply();
                Context t = Notes.spoken(c);
                Notes.tell(c, "update", "update", t.getString(R.string.up_title), t.getString(R.string.up_yes), "/");
            } else if (s == PackageInstaller.STATUS_FAILURE_ABORTED) {   // (the player said no, to Android or to Play Protect: not again behind their back)
                kept().edit().putInt("up_ask", next.optInt("code")).apply();
                if (user) no();
                say(READY);
            } else refused(user, i.getStringExtra(PackageInstaller.EXTRA_STATUS_MESSAGE));
        }
    }

    // ---------------------------------------------------------------- with the player
    /** The settings page's button: what json() writes on it. On the main thread. */
    static void button(Activity a) {
        if (next != null && !sameGame(a)) ask(a);   // (it says what else has to be done)
        else if (next != null) want(a);
        else new Thread(() -> check(a.getApplicationContext(), true), "update").start();
    }
    /** The player wants it now (the settings page, the question; Install, when the PC has another version). On the main thread. */
    static void want(Activity a) {
        if (Game.running(a) || Receive.active()) {   // (Android would close them)
            Context t = Notes.spoken(a);
            Ask.show(a, null, t.getString(R.string.up_busy), new String[] {t.getString(android.R.string.ok)}, 0, i -> { }, null);
            return;
        }
        wish = true;
        sent = false;
        if (next != null && file(a).exists()) { is = READY; step(a); return; }
        Toast.makeText(a, Notes.spoken(a).getString(R.string.up_wait), Toast.LENGTH_SHORT).show();
        new Thread(() -> check(a.getApplicationContext(), true), "update").start();
    }
    /** An activity of ours is in front, or the new version has just come: what was asked for goes on; else the question, when there must be one. */
    static void opened(Activity a) {
        if (next == null || is != READY && !(is == THERE && !App.on("auto"))) return;
        if (wish) { if (is == READY) step(a); return; }
        long later = System.currentTimeMillis() - kept().getLong("up_later", 0);
        if (is == READY && alone(a) || later >= 0 && later < 72 * HOUR || !(a instanceof MainActivity) || !((MainActivity) a).free()) return;
        ask(a);
    }
    private static void ask(Activity a) {
        Context t = Notes.spoken(a);
        String text = is == THERE ? t.getString(R.string.up_there, size(t)) : t.getString(Build.VERSION.SDK_INT < 31 || allowed(a) ? R.string.up_yes : R.string.up_once);
        if (!sameGame(a)) text += "\n\n" + t.getString(R.string.up_abi);
        Ask.show(a, t.getString(R.string.up_title), text, new String[] {t.getString(R.string.up_go), t.getString(R.string.up_later)}, 0, i -> {
            if (i == 0) want(a); else no();
        }, Update::no);
    }
    /** Not now: the question comes back in three days; the settings page's button stays. */
    private static void no() { kept().edit().putLong("up_later", System.currentTimeMillis()).apply(); }
    /** Android's leave (its own page), then the installation. */
    private static void step(Activity a) {
        if (!allowed(a)) {
            Context t = Notes.spoken(a);
            if (sent) { sent = wish = false; no(); return; }   // (back from Android's page without it)
            sent = true;
            Toast.makeText(a, t.getString(R.string.up_switch), Toast.LENGTH_LONG).show();
            a.startActivity(new Intent(Settings.ACTION_MANAGE_UNKNOWN_APP_SOURCES, Uri.parse("package:" + a.getPackageName())));
            return;
        }
        sent = wish = false;
        kept().edit().remove("up_later").apply();
        Toast.makeText(a, Notes.spoken(a).getString(R.string.up_closes), Toast.LENGTH_LONG).show();
        Context c = a.getApplicationContext();
        new Thread(() -> install(c, true), "update").start();
    }

    private static String size(Context t) { return Formatter.formatShortFileSize(t, next.optLong("size")).replace('\u00a0', ' '); }
    /** Where it stands, in a sentence. `t`: a context in the pages' language. */
    private static String state(Context t) {
        switch (next == null && is != CHECKING && is != FAILED ? NOW : is) {
        case CHECKING: return t.getString(R.string.up_checking);
        case GETTING: return t.getString(R.string.up_getting, percent + " %");
        case THERE: return t.getString(R.string.up_there, size(t));
        case READY: return t.getString(alone(App.me) ? R.string.up_waits : R.string.up_ready);
        case FAILED: return why.isEmpty() ? t.getString(R.string.up_e_net) : t.getString(R.string.up_e_install, why);
        default: return kept().getLong("up_at", 0) == 0 ? "" : t.getString(R.string.up_now);
        }
    }
    /** For the settings page: this version, where the next one stands, and what its button says ("": none). */
    static String json(Context c) {
        Context t = Notes.spoken(c);
        try {
            return new JSONObject().put("version", version(Cfg.VERSION, Cfg.CODE)).put("text", state(t))
                    .put("button", is == CHECKING || is == GETTING ? "" : t.getString(is == FAILED ? R.string.retry : is == READY || is == THERE ? R.string.up_go : R.string.up_check)).toString();
        } catch (JSONException e) { return "{}"; }
    }
}
