package eu.gigachad.inksplash2;

import android.content.Context;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;

/**
 * The game's files on this phone. None of them comes with the app: the PC launcher builds libinksplash2.so from the player's own copy
 * of the game and sends it here with that copy's data, in the app's folder of the shared storage (Android/data/.../files/game).
 */
final class Game {
    static final String LIB = "libinksplash2.so";

    static File dir(Context c) {
        File own = new File(c.getFilesDir(), "game");   // (inside the app: where a test build is put with adb)
        if (Cfg.DEBUG && new File(own, "data/img/main.bin").exists()) return own;
        return new File(c.getExternalFilesDir(null), "game");
    }
    static File state(Context c) { File f = new File(c.getFilesDir(), "state"); f.mkdirs(); return f; }
    static File log(Context c) { return new File(state(c), "splat2.log"); }

    static boolean here(Context c) {
        File d = dir(c);
        return new File(d, LIB).exists() && new File(d, "data/img/main.bin").exists() && new File(d, "data/romfs").isDirectory();
    }

    /** Android only runs code from the app's own storage: the library is copied there when it changed. */
    static File library(Context c) throws IOException {
        File from = new File(dir(c), LIB), to = new File(c.getDir("game", Context.MODE_PRIVATE), LIB);
        if (to.length() == from.length() && to.lastModified() == from.lastModified()) return to;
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
        to.setLastModified(from.lastModified());
        to.setReadOnly();
        return to;
    }
}
