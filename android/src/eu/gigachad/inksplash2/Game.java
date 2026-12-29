package eu.gigachad.inksplash2;

import android.app.ActivityManager;
import android.app.ApplicationExitInfo;
import android.content.Context;
import android.os.Build;
import android.util.Log;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.RandomAccessFile;
import java.util.List;

/**
 * The game's files on this phone. The app only has the runtime (libinksplash2.so): the PC launcher makes the game's code, libgame.so, from
 * the player's own copy and sends it here with that copy's data (Receive), in the app's folder of the shared storage
 * (Android/data/.../files/game).
 */
final class Game {
    static final String LIB = "libgame.so";

    static File dir(Context c) {
        File own = new File(c.getFilesDir(), "game");   // (inside the app: where a test build is put with adb)
        if (Cfg.DEBUG && new File(own, "data/img/main.bin").exists()) return own;
        return new File(c.getExternalFilesDir(null), "game");
    }
    static File state(Context c) { File f = new File(c.getFilesDir(), "state"); f.mkdirs(); return f; }
    static File log(Context c) { return new File(state(c), "splat2.log"); }

    /** The runtime, in the app: only for the processors the game is made for. */
    static File runtime(Context c) { return new File(c.getApplicationInfo().nativeLibraryDir, "libinksplash2.so"); }

    /** Is a whole game here, one this app can use? (an app that changed too much asks for its code again: game/game_abi.h) */
    static boolean here(Context c) {
        File d = dir(c);
        return !App.kept().getBoolean("get_part", false) && App.kept().getInt("game_abi", Cfg.GAME_ABI) == Cfg.GAME_ABI && new File(d, LIB).exists() && new File(d, "data/img/main.bin").exists() && new File(d, "data/romfs").isDirectory();
    }

    /** The folder the PC sends the game to: made by the app, or Android would not let it read what is put there. */
    static void folder(Context c) { File d = c.getExternalFilesDir("game"); if (d != null) d.mkdirs(); }

    /** Everything has come: what the first version kept elsewhere goes. */
    static void received(Context c) {
        new File(dir(c), "libinksplash2.so").delete();
        new File(c.getDir("game", Context.MODE_PRIVATE), "libinksplash2.so").delete();
    }

    /** Shaders already made for this phone, sent with the game (cache/): taken once, never over newer ones. */
    static void seed(Context c) {
        File from = new File(dir(c), "cache"), to = new File(state(c), "cache");
        File[] l = from.listFiles();
        if (l == null) return;
        boolean first = !new File(to, "code.pack").exists();
        to.mkdirs();
        for (File f : l) {
            if (first && f.isFile()) try { copy(f, new File(to, f.getName())); } catch (IOException e) { Log.w("inksplash", "cache: " + e); }
            f.delete();
        }
        from.delete();
    }
    private static void copy(File from, File to) throws IOException {
        File part = new File(to.getPath() + ".part");
        try (FileInputStream i = new FileInputStream(from); FileOutputStream o = new FileOutputStream(part)) {
            for (long at = 0, n = from.length(); at < n; ) {
                long k = i.getChannel().transferTo(at, n - at, o.getChannel());
                if (k <= 0) throw new IOException("short copy");
                at += k;
            }
        }
        to.delete();
        if (!part.renameTo(to)) throw new IOException("rename");
    }

    /** Is the game open, in front or behind? */
    static boolean running(Context c) {
        List<ActivityManager.RunningAppProcessInfo> l = c.getSystemService(ActivityManager.class).getRunningAppProcesses();   // (our own only)
        if (l != null) for (ActivityManager.RunningAppProcessInfo p : l) if (p.processName.endsWith(":game")) return true;
        return false;
    }

    /** Did the game started at `since` (milliseconds) stop with an error? Android remembers it (since version 11). */
    static boolean crashed(Context c, long since) {
        if (Build.VERSION.SDK_INT < 30) return false;
        for (ApplicationExitInfo e : c.getSystemService(ActivityManager.class).getHistoricalProcessExitReasons(null, 0, 16)) {
            if (!e.getProcessName().endsWith(":game") || e.getTimestamp() < since) continue;
            int r = e.getReason();   // (the newest first)
            Log.i("inksplash", "game: end " + r + ", " + e.getStatus() + " " + e.getDescription());
            return r == ApplicationExitInfo.REASON_CRASH_NATIVE || r == ApplicationExitInfo.REASON_CRASH || r == ApplicationExitInfo.REASON_ANR
                || r == ApplicationExitInfo.REASON_LOW_MEMORY && e.getImportance() <= ActivityManager.RunningAppProcessInfo.IMPORTANCE_VISIBLE
                || r == ApplicationExitInfo.REASON_EXIT_SELF && e.getStatus() != 0;
        }
        return false;
    }

    /** The end of the last game's log, to the server, like the PC launcher's report. */
    static boolean report(Context c) {
        try (RandomAccessFile f = new RandomAccessFile(log(c), "r")) {
            int max = (8 << 20) - 256;
            byte[] b = new byte[(int) Math.min(max, f.length())];
            f.seek(f.length() - b.length);
            f.readFully(b);
            return b.length > 0 && Net.ask("POST", "/api/crash", Account.credential(), b, "Content-Type", "text/plain; charset=utf-8", "X-Inksplash-File", "android-splat2.log").code == 200;
        } catch (IOException e) { return false; }
    }

    /** Android only runs code from the app's own storage: the library is copied there when it changed. */
    static File library(Context c) throws IOException {
        File from = new File(dir(c), LIB), to = new File(c.getDir("game", Context.MODE_PRIVATE), LIB);
        if (to.length() == from.length() && to.lastModified() == from.lastModified()) return to;
        copy(from, to);
        to.setLastModified(from.lastModified());
        to.setReadOnly();
        return to;
    }
}
