package eu.gigachad.inksplash2;

import android.content.Context;
import android.os.Build;
import android.util.Log;
import java.io.File;
import java.io.IOException;
import java.nio.file.Files;
import java.nio.file.StandardCopyOption;
import java.text.SimpleDateFormat;
import java.time.Instant;
import java.util.Arrays;
import java.util.Date;
import java.util.Locale;
import java.util.Map;
import org.json.JSONObject;

/**
 * The player's save on this phone, and the one on the server, by the PC launcher's rules (launcher/cloud.cpp): the newest is brought
 * before a game and sent after it. "cloud_<player>": the server's version this phone last matched and the fingerprint of the save then;
 * what moved since says who has the newest. When both did, the player chooses, and the other one is kept. Never while the game runs.
 */
final class Save {
    static final int OK = 0, OFF = 1, OUT = 2, WAIT = 3, TWO = 4, BAD = 5;   // (TWO: the player has to choose)

    static final class State {
        final int is;
        long rev, there, here;   // (TWO: the server's version, and when each save was made, in milliseconds)
        String device = "?";
        State(int is) { this.is = is; }
    }

    /** The folder of the account's saves: each player's own; the one of games played before any sign-in goes to the first who signs in. */
    static File dir(Context c) {
        File all = new File(c.getFilesDir(), "saves"), none = new File(all, "none");
        String who = App.kept().getString("player", "");
        File d = who.isEmpty() ? none : new File(all, who);
        if (!who.isEmpty() && !d.exists() && new File(none, "save/save.dat").exists()) none.renameTo(d);
        d.mkdirs();
        return d;
    }

    static synchronized State sync(Context c) { return sync(c, 0); }

    /** `choice` after TWO: 1 keeps this phone's save, 2 takes the server's; 0: whichever is the newest, when that is clear. */
    static synchronized State sync(Context c, int choice) {
        String cr = Account.credential();
        if (cr.isEmpty()) return new State(OUT);
        try {
            if (!App.on("cloud")) { player(cr); return new State(OFF); }
            Net.Answer a = Net.ask("GET", "/api/app/save", cr);
            if (a.code == 401) return new State(OUT);
            if (a.code != 200) return new State(WAIT);
            String who = String.valueOf(a.json.optLong("pid"));
            App.kept().edit().putString("player", who).apply();
            File user = dir(c);
            byte[] mine = Pack.pack(user);
            String sha = mine == null ? "" : Pack.sha(mine);
            String[] k = App.kept().getString("cloud_" + who, "0 -").split(" ");
            long rev = a.json.optLong("rev"), known = Long.parseLong(k[0]);
            JSONObject v = a.json.optJSONArray("versions") == null ? null : a.json.optJSONArray("versions").optJSONObject(0);
            String there = v == null ? "" : v.optString("sha");
            boolean moved = mine != null && !sha.equals(k[1]), theirs = rev != known && rev > 0;
            if (rev > 0 && mine != null && there.equals(sha)) return known(who, rev, sha);   // (the same on both sides)
            if (mine == null && rev == 0) return new State(OK);
            if (choice == 1 && mine != null) return put(cr, who, rev, mine, sha);
            if (mine == null || theirs && !moved || choice == 2) return take(c, cr, who, rev, there, user);
            if (rev == 0 || moved && !theirs) return put(cr, who, rev, mine, sha);
            if (!moved) return new State(OK);
            State s = new State(TWO);
            s.rev = rev;
            s.device = v == null ? "?" : v.optString("device", "?");
            try { s.there = Instant.parse(v == null ? "" : v.optString("at")).toEpochMilli(); } catch (java.time.DateTimeException e) { /* (no date) */ }
            s.here = new File(user, "save/save.dat").lastModified();
            return s;
        } catch (Pack.Bad e) {
            Log.w("inksplash", "save: " + e.getMessage());
            return new State(BAD);
        } catch (IOException e) {
            Log.w("inksplash", "save: " + e);
            return new State(WAIT);
        }
    }

    private static State known(String who, long rev, String sha) {
        App.kept().edit().putString("cloud_" + who, rev + " " + sha).apply();
        return new State(OK);
    }
    private static State put(String cr, String who, long from, byte[] mine, String sha) throws IOException {
        Net.Answer a = Net.ask("PUT", "/api/app/save", cr, mine, "Content-Type", "application/octet-stream", "If-Match", String.valueOf(from), "X-Inksplash-Device", device());
        if (a.code == 200) return known(who, a.json.optLong("rev"), sha);
        Log.w("inksplash", "save: not taken, " + a.code + " " + a.json.optString("error"));
        return new State(a.code == 409 || a.code >= 500 ? WAIT : BAD);   // (409: another device was faster, the next look sorts it out)
    }
    private static State take(Context c, String cr, String who, long rev, String sha, File user) throws IOException {
        Net.Answer a = Net.ask("GET", "/api/app/save/" + rev, cr);
        if (a.code != 200) return new State(WAIT);
        if (!Pack.sha(a.body).equals(sha)) throw new Pack.Bad("received");
        Map<String, byte[]> files = Pack.unpack(a.body);
        if (Game.running(c)) return new State(WAIT);
        backup(c, user);
        for (Map.Entry<String, byte[]> f : files.entrySet()) {
            File to = new File(user, f.getKey());
            to.getParentFile().mkdirs();
            Online.write(to, f.getValue());
        }
        return known(who, rev, sha);
    }
    /** The number of the account, when the save stays here: each player has a folder of their own. */
    private static void player(String cr) throws IOException {
        if (!App.kept().getString("player", "").isEmpty()) return;
        long pid = Net.ask("GET", "/api/app/save", cr).json.optLong("pid");
        if (pid != 0) App.kept().edit().putString("player", String.valueOf(pid)).apply();
    }

    private static String device() {   // (ASCII, as every header)
        String m = Build.MODEL == null ? "" : Build.MODEL.replaceAll("[^ -~]", "").trim();
        return m.isEmpty() ? "Android" : m;
    }

    /** What is about to be replaced, copied aside; the ten last copies are kept. */
    private static void backup(Context c, File user) throws IOException {
        if (!new File(user, "save/save.dat").exists()) return;
        File all = new File(c.getFilesDir(), "backups"), to = new File(all, user.getName() + "-" + new SimpleDateFormat("yyyyMMdd-HHmmss", Locale.ROOT).format(new Date()));
        for (String d : new String[] {"save", "amiibo"}) {
            File[] l = new File(user, d).listFiles();
            if (l == null) continue;
            new File(to, d).mkdirs();
            for (File f : l) if (f.isFile()) Files.copy(f.toPath(), new File(to, d + "/" + f.getName()).toPath(), StandardCopyOption.REPLACE_EXISTING, StandardCopyOption.COPY_ATTRIBUTES);
        }
        File[] old = all.listFiles((d, n) -> n.startsWith(user.getName() + "-"));
        if (old == null) return;
        Arrays.sort(old);
        for (int i = 0; i + 10 < old.length; i++) {
            for (String d : new String[] {"save", "amiibo"}) {
                File[] l = new File(old[i], d).listFiles();
                if (l != null) for (File f : l) f.delete();
                new File(old[i], d).delete();
            }
            old[i].delete();
        }
    }
}
