package eu.gigachad.inksplash2;

import android.net.wifi.WifiManager;
import android.os.Build;
import android.os.Bundle;
import android.system.ErrnoException;
import android.system.Os;
import android.system.OsConstants;
import android.util.Log;
import android.view.InputDevice;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewGroup;
import android.view.WindowManager;
import android.window.OnBackInvokedDispatcher;
import java.io.BufferedReader;
import java.io.File;
import java.io.FileDescriptor;
import java.io.FileReader;
import java.io.IOException;
import java.util.Locale;
import org.libsdl.app.SDL;
import org.libsdl.app.SDLActivity;

/** The game's screen: SDL's activity around the runtime, which opens the code made from the player's files (Game), in a process of its own. */
public final class GameActivity extends SDLActivity {
    private File lib;
    private TouchPad pad;
    private android.app.Dialog asked;
    private WifiManager.WifiLock wifi;

    /** What the PC launcher gives the game, with a phone's picture size: 720p, the console's own in the hand. env.txt and the menu win. */
    private static final String[] DEFAULTS = {
        "INKSPLASH_LIFT_ALL=1", "INKSPLASH_NVN_INT=0=53", "INKSPLASH_FPS=0", "INKSPLASH_AUX=bypass", "INKSPLASH_SHADOW_SCALE=1",
        "INKSPLASH_RES_SCALE=0.67", "LARECOMP_SYNC_SHADERS=persistent", "LARECOMP_OCCLUSION=real", "INKSPLASH_RPC=0",
    };

    @SuppressWarnings("deprecation")
    @Override protected void onCreate(Bundle state) {
        try {
            File d = Game.dir(this), on = Online.dir(this);
            String given = getIntent().getStringExtra("user");   // (MainActivity.play: the account's saves)
            File user = given != null ? new File(given) : new File(getFilesDir(), "userdata");
            user.mkdirs();
            Os.setenv("INKSPLASH_DIR", d.getPath(), true);
            Os.setenv("INKSPLASH_USERDATA", user.getPath(), true);
            Os.setenv("HOME", getFilesDir().getPath(), true);
            Os.setenv("XDG_DATA_HOME", getFilesDir().getPath(), true);
            Os.setenv("XDG_CACHE_HOME", getCacheDir().getPath(), true);
            Os.setenv("TMPDIR", getCacheDir().getPath(), true);
            for (String l : DEFAULTS) set(l);
            String lang = getIntent().getStringExtra("lang"), mine = Locale.getDefault().getLanguage();   // (the launcher's, in the game's own codes)
            Os.setenv("INKSPLASH_LANG", lang != null ? lang : " fr de it es nl ru ja ".contains(" " + mine + " ") ? mine : "en-US", true);
            if (getIntent().getBooleanExtra("online", false)) {
                env(new File(on, "online.env"));
                Os.setenv("INKSPLASH_ACCOUNT_FILE", new File(on, "account.txt").getPath(), true);
                Os.setenv("INKSPLASH_BCAT_DIR", new File(on, "bcat").getPath(), true);
            }
            env(new File(d, "env.txt"));
            Os.setenv("INKSPLASH_CWD", Game.state(this).getPath(), true);   // (its cache/ goes there)
            File log = Game.log(this);
            log.renameTo(new File(log.getPath().replace(".log", ".prev.log")));
            FileDescriptor f = Os.open(log.getPath(), OsConstants.O_WRONLY | OsConstants.O_CREAT | OsConstants.O_TRUNC, 0600);
            Os.dup2(f, 1);
            Os.dup2(f, 2);
            Os.setenv("INKSPLASH_GAME_LIB", Game.library(this).getPath(), true);
            lib = Game.runtime(this);
        } catch (ErrnoException | IOException e) {
            Log.e("Inksplash2", "game: " + e);
            super.onCreate(null);
            finish();
            return;
        }
        super.onCreate(state);
        if (mLayout == null) return;   // (SDL shows its own error)
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        bars();
        pad = new TouchPad(this);
        mLayout.addView(pad, new ViewGroup.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));
        pad.show(true);
        wifi = getSystemService(WifiManager.class).createWifiLock(Build.VERSION.SDK_INT >= 34 ? WifiManager.WIFI_MODE_FULL_LOW_LATENCY : WifiManager.WIFI_MODE_FULL_HIGH_PERF, "game");
        wifi.setReferenceCounted(false);
        if (Build.VERSION.SDK_INT >= 33) getOnBackInvokedDispatcher().registerOnBackInvokedCallback(OnBackInvokedDispatcher.PRIORITY_DEFAULT, this::pause);
    }

    /** The whole screen for the game; Android's bars come with a slide from the edge. */
    @SuppressWarnings("deprecation")
    private void bars() {
        getWindow().getDecorView().setSystemUiVisibility(View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY | View.SYSTEM_UI_FLAG_FULLSCREEN | View.SYSTEM_UI_FLAG_HIDE_NAVIGATION
            | View.SYSTEM_UI_FLAG_LAYOUT_STABLE | View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN | View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION);
    }
    @Override public void onWindowFocusChanged(boolean f) { super.onWindowFocusChanged(f); if (f) bars(); }
    // (the Wi-Fi's sleep between two packets is a tenth of a second the other players see: none while playing)
    @Override protected void onPause() { if (pad != null) { pad.active(false); wifi.release(); } super.onPause(); }
    @Override protected void onResume() { super.onResume(); if (pad != null) { pad.active(true); wifi.acquire(); } }

    /** Back: go on, the game's settings, or the end of it. */
    private void pause() {
        if (asked != null && asked.isShowing()) return;
        if (pad != null && TouchPad.chat(2)) return;   // (back: out of the chat first)
        asked = Ask.show(this, null, null, new String[] {getString(R.string.game_go_on), getString(R.string.game_settings), getString(R.string.game_quit)}, 0, i -> {
            if (i == 1) { TouchPad.menu(); pad.invalidate(); }
            if (i == 2) nativeSendQuit();   // (saves the shader cache and ends the process: device.c quick_exit_handler)
            bars();
        }, this::bars);
    }
    @SuppressWarnings("deprecation")
    @Override public void onBackPressed() { pause(); }

    // ---- a real controller: its first button or stick takes the drawn ones off, a finger brings them back
    private static boolean real(android.view.InputEvent e) {
        return e.isFromSource(InputDevice.SOURCE_GAMEPAD) || e.isFromSource(InputDevice.SOURCE_JOYSTICK);
    }
    @Override public boolean dispatchKeyEvent(KeyEvent e) {
        if (pad != null && real(e) && KeyEvent.isGamepadButton(e.getKeyCode())) pad.show(false);
        return super.dispatchKeyEvent(e);
    }
    @Override public boolean dispatchGenericMotionEvent(MotionEvent e) {
        if (pad != null && pad.shown() && real(e) && Math.abs(e.getAxisValue(MotionEvent.AXIS_X)) + Math.abs(e.getAxisValue(MotionEvent.AXIS_Y)) > 0.4f) pad.show(false);
        return super.dispatchGenericMotionEvent(e);
    }
    @Override public boolean dispatchTouchEvent(MotionEvent e) {
        if (pad != null && !pad.shown() && e.getToolType(0) == MotionEvent.TOOL_TYPE_FINGER) { pad.show(true); return true; }
        return super.dispatchTouchEvent(e);
    }

    private static void set(String l) throws ErrnoException { int k = l.indexOf('='); Os.setenv(l.substring(0, k), l.substring(k + 1), true); }
    /** NAME=value lines: settings for the game (the PC launcher's file of the same kind). */
    private static void env(File f) throws ErrnoException {
        if (!f.exists()) return;
        try (BufferedReader r = new BufferedReader(new FileReader(f))) {
            for (String l; (l = r.readLine()) != null; ) {
                if (l.matches("(INKSPLASH|LARECOMP)_\\w*=.*")) set(l);
            }
        } catch (IOException e) { Log.w("Inksplash2", "env.txt: " + e); }
    }

    @Override public void loadLibraries() {
        SDL.loadLibrary("SDL3", this);
        if (lib == null || !lib.exists()) throw new UnsatisfiedLinkError("no game");
        System.load(lib.getPath());
    }
    @Override protected String getMainSharedObject() { return lib.getPath(); }
    @Override protected String getMainFunction() { return "main"; }
    @Override protected String[] getArguments() { return new String[0]; }
    /** Always sideways, whichever side is up: SDL would ask for what the window's flags say. */
    @Override public void setOrientationBis(int w, int h, boolean resizable, String hint) { }
}
