package eu.gigachad.inksplash2;

import android.os.Bundle;
import android.system.ErrnoException;
import android.system.Os;
import android.system.OsConstants;
import android.util.Log;
import java.io.BufferedReader;
import java.io.File;
import java.io.FileDescriptor;
import java.io.FileReader;
import java.io.IOException;
import org.libsdl.app.SDL;
import org.libsdl.app.SDLActivity;

/** The game's screen: SDL's activity around the library made from the player's files (Game), in a process of its own. */
public final class GameActivity extends SDLActivity {
    private File lib;

    @Override protected void onCreate(Bundle state) {
        try {
            File d = Game.dir(this), user = new File(getFilesDir(), "userdata");
            user.mkdirs();
            Os.setenv("INKSPLASH_DIR", d.getPath(), true);
            Os.setenv("INKSPLASH_USERDATA", user.getPath(), true);
            Os.setenv("HOME", getFilesDir().getPath(), true);
            Os.setenv("XDG_DATA_HOME", getFilesDir().getPath(), true);
            Os.setenv("XDG_CACHE_HOME", getCacheDir().getPath(), true);
            Os.setenv("TMPDIR", getCacheDir().getPath(), true);
            env(new File(d, "env.txt"));
            Os.setenv("INKSPLASH_CWD", Game.state(this).getPath(), true);   // (its cache/ goes there)
            File log = Game.log(this);
            log.renameTo(new File(log.getPath().replace(".log", ".prev.log")));
            FileDescriptor f = Os.open(log.getPath(), OsConstants.O_WRONLY | OsConstants.O_CREAT | OsConstants.O_TRUNC, 0600);
            Os.dup2(f, 1);
            Os.dup2(f, 2);
            lib = Game.library(this);
        } catch (ErrnoException | IOException e) {
            Log.e("Inksplash2", "game: " + e);
            super.onCreate(null);
            finish();
            return;
        }
        super.onCreate(state);
    }

    /** NAME=value lines: settings for the game (the PC launcher's file of the same kind). */
    private static void env(File f) throws ErrnoException {
        if (!f.exists()) return;
        try (BufferedReader r = new BufferedReader(new FileReader(f))) {
            for (String l; (l = r.readLine()) != null; ) {
                int k = l.indexOf('=');
                if (k > 0 && l.matches("(INKSPLASH|LARECOMP)_.*")) Os.setenv(l.substring(0, k), l.substring(k + 1), true);
            }
        } catch (IOException e) { Log.w("Inksplash2", "env.txt: " + e); }
    }

    @Override public void loadLibraries() {
        SDL.loadLibrary("SDL3", this);
        if (lib == null) throw new UnsatisfiedLinkError("no game");
        System.load(lib.getPath());
    }
    @Override protected String getMainSharedObject() { return lib.getPath(); }
    @Override protected String getMainFunction() { return "main"; }
    @Override protected String[] getArguments() { return new String[0]; }
    /** Always sideways, whichever side is up: SDL would ask for what the window's flags say. */
    @Override public void setOrientationBis(int w, int h, boolean resizable, String hint) { }
}
