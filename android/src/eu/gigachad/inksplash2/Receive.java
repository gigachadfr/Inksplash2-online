package eu.gigachad.inksplash2;

import android.app.Notification;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.app.Service;
import android.content.Context;
import android.content.Intent;
import android.content.pm.ServiceInfo;
import android.net.ConnectivityManager;
import android.net.Network;
import android.net.NetworkCapabilities;
import android.net.wifi.WifiManager;
import android.os.Build;
import android.os.Handler;
import android.os.IBinder;
import android.os.Looper;
import android.os.PowerManager;
import android.util.Log;
import java.io.BufferedReader;
import java.io.File;
import java.io.IOException;
import java.io.InputStreamReader;
import java.io.OutputStream;
import java.net.InetAddress;
import java.net.URI;
import java.net.UnknownHostException;
import java.nio.charset.StandardCharsets;
import java.util.Arrays;
import java.util.List;
import java.util.Locale;
import org.json.JSONArray;
import org.json.JSONException;
import org.json.JSONObject;

/**
 * Brings the player's own game from their PC to this phone, whether the app is in front or not. The work is done by libinkget.so
 * (server/cmd/inksplash2-get), which talks to the PC; here: its life, what it says, and never the player's mobile data unasked.
 */
public class Receive extends Service {
    static final int IDLE = 0, LOOKING = 1, CHECKING = 2, RECEIVING = 3, DATA = 4, FAILED = 5, DONE = 6;   // (DATA: stopped, asks about the mobile data)

    // what the screen shows (Install.java); only touched on the main thread
    static int is = IDLE;
    static long have, total, speed;   // (speed: bytes a second)
    static String way = "", why = "", detail = "";
    static boolean busy;
    static Runnable seen;   // (the screen, when there is one)

    private static final Handler main = new Handler(Looper.getMainLooper());
    private static final int NOTE = 7;
    private Process get;
    private int run;   // (which start this is: what an older one still says is not heard)
    private PowerManager.WakeLock awake;
    private WifiManager.WifiLock wifi;
    private ConnectivityManager.NetworkCallback net;
    private long[] at = new long[12], got = new long[12];
    private int n;
    private long noted;

    static void start(Context c, String code) {
        is = LOOKING; way = why = detail = ""; busy = false; have = total = speed = 0;
        c.startForegroundService(new Intent(c, Receive.class).putExtra("code", code));
    }
    static void stop(Context c) { c.stopService(new Intent(c, Receive.class)); }
    static boolean active() { return is >= LOOKING && is <= RECEIVING; }

    /** Is there one to go on with? (its own files: server/send/get.go) */
    static boolean unfinished(Context c) { return new File(state(c), "session.json").exists(); }
    private static File state(Context c) { File f = new File(c.getFilesDir(), "receive"); f.mkdirs(); return f; }

    /** The mobile data may be used, until this game is here (the player said so). */
    static void allowData() { App.kept().edit().putBoolean("get_data", true).apply(); }

    @Override public IBinder onBind(Intent i) { return null; }

    @Override public int onStartCommand(Intent i, int flags, int id) {
        String code = i == null ? "" : i.getStringExtra("code");   // (null: Android closed the app and starts this again)
        try {
            if (Build.VERSION.SDK_INT >= 29) startForeground(NOTE, note(), ServiceInfo.FOREGROUND_SERVICE_TYPE_DATA_SYNC);
        } catch (RuntimeException e) {   // (Android refuses it now: the player starts it again from the app)
            Log.w("inksplash", "receive: " + e);
            is = IDLE;
            stopSelf();
            return START_NOT_STICKY;
        }
        if (awake == null) {
            awake = getSystemService(PowerManager.class).newWakeLock(PowerManager.PARTIAL_WAKE_LOCK, "inksplash:receive");
            awake.acquire(8 * 3600000L);
            wifi = getSystemService(WifiManager.class).createWifiLock(WifiManager.WIFI_MODE_FULL_HIGH_PERF, "receive");
            wifi.acquire();
            net = new ConnectivityManager.NetworkCallback() {
                @Override public void onCapabilitiesChanged(Network w, NetworkCapabilities c) { main.post(Receive.this::watchData); }
            };
            getSystemService(ConnectivityManager.class).registerDefaultNetworkCallback(net);
        }
        if (!code.isEmpty()) App.kept().edit().remove("get_data").apply();
        end();
        int me = ++run;
        is = LOOKING;
        n = 0;
        tell();
        new Thread(() -> work(me, code), "receive").start();
        return START_STICKY;
    }

    @Override public void onDestroy() {
        run++;
        end();
        if (awake != null) {
            if (awake.isHeld()) awake.release();
            if (wifi.isHeld()) wifi.release();
            getSystemService(ConnectivityManager.class).unregisterNetworkCallback(net);
        }
        if (active()) { is = IDLE; tell(); }
        super.onDestroy();
    }
    /** Android gives this kind of work six hours a day (since version 15): the rest another time, from where it is. */
    @Override public void onTimeout(int id, int type) { finish(IDLE, "", ""); }

    private void end() {
        Process p = get;
        get = null;
        if (p == null) return;
        new Thread(() -> {   // (the end of its input is how it is told to stop)
            try { p.getOutputStream().close(); } catch (IOException e) { /* (already gone) */ }
            try { if (!p.waitFor(2, java.util.concurrent.TimeUnit.SECONDS)) p.destroyForcibly(); } catch (InterruptedException e) { p.destroyForcibly(); }
        }, "receive-end").start();
    }

    private static JSONArray addresses(String host) {
        JSONArray l = new JSONArray();
        try { for (InetAddress a : InetAddress.getAllByName(host)) l.put(a.getHostAddress()); } catch (UnknownHostException e) { /* (without it, then) */ }
        return l;
    }

    private void work(int me, String code) {
        String last = "";
        try {
            JSONObject hosts = new JSONObject();
            for (String h : new String[] {URI.create(Cfg.BASE).getHost(), "stun.l.google.com", "stun.cloudflare.com"}) hosts.put(h, addresses(h));
            String first = new JSONObject().put("cred", Account.credential()).put("code", code).put("hosts", hosts) + "\n";
            File dir = Game.dir(this);
            dir.mkdirs();
            String maker = Build.MANUFACTURER.isEmpty() ? "" : Build.MANUFACTURER.substring(0, 1).toUpperCase(Locale.ROOT) + Build.MANUFACTURER.substring(1) + " ";
            List<String> what = Arrays.asList(getApplicationInfo().nativeLibraryDir + "/libinkget.so", "-server", Cfg.BASE, "-dir", dir.getPath(), "-state", state(this).getPath(),
                    "-name", maker + Build.MODEL, "-abi", String.valueOf(Cfg.GAME_ABI));
            Process p = new ProcessBuilder(what).redirectErrorStream(true).start();
            OutputStream o = p.getOutputStream();
            o.write(first.getBytes(StandardCharsets.UTF_8));
            o.flush();
            main.post(() -> { if (me == run) get = p; else p.destroy(); });
            BufferedReader r = new BufferedReader(new InputStreamReader(p.getInputStream(), StandardCharsets.UTF_8));
            for (String l; (l = r.readLine()) != null; ) {
                String s = last = l;
                if (l.startsWith("@@")) main.post(() -> { if (me == run) said(s); });
                else Log.i("inksplash", "receive: " + l);   // (its own notes: addresses tried, why it tries again)
            }
            p.waitFor();
        } catch (IOException | JSONException | InterruptedException e) { last = "@@error " + e.getMessage(); }
        String end = last;
        main.post(() -> { if (me == run && active()) said(end.startsWith("@@error") ? end : "@@error " + end); });   // (gone without a word)
    }

    private void said(String l) {
        String[] f = l.substring(2).split(" ", 2);
        String v = f.length > 1 ? f[1].trim() : "";
        switch (f[0]) {
        case "try": is = LOOKING; way = ""; speed = 0; n = 0; break;
        case "busy": busy = true; break;
        case "way":
            way = v;
            busy = false;
            is = CHECKING;
            watchData();
            break;
        case "check": case "progress": {
            String[] k = v.split(" ");
            long a = Long.parseLong(k[0]), b = Long.parseLong(k[1]);
            have = a;
            total = b;
            if (f[0].equals("progress") && is != RECEIVING) {
                if (a < b) App.kept().edit().putBoolean("get_part", true).apply();   // (not a whole game from now on: Game.here)
                is = RECEIVING;
                watchData();
                if (is != RECEIVING) return;
            }
            rate(a);
            break;
        }
        case "done":
            App.kept().edit().remove("get_part").remove("get_data").putInt("game_abi", Cfg.GAME_ABI).apply();
            Game.received(this);
            finish(DONE, "", "");
            return;
        case "error": {
            String[] k = v.split(" ", 2);
            boolean known = Arrays.asList("code", "gone", "abi", "space", "account", "tries").contains(k[0]);
            finish(FAILED, known ? k[0] : "other", known ? k.length > 1 ? k[1] : "" : v);
            return;
        }
        default: return;
        }
        tell();
    }
    /** Nothing came for a while (the player is in a game on the PC, the connection is gone): no speed, no time left. */
    private final Runnable still = () -> {
        if (is != RECEIVING) return;
        speed = 0;
        n = 0;
        tell();
    };
    /** The speed over the last seconds. */
    private void rate(long a) {
        main.removeCallbacks(still);
        main.postDelayed(still, 3000);
        long t = System.currentTimeMillis();
        if (n > 0 && t - at[(n - 1) % at.length] < 500) return;
        at[n % at.length] = t;
        got[n % at.length] = a;
        n++;
        int old = n > at.length ? n % at.length : 0;
        speed = n > 1 && t > at[old] ? Math.max(0, (a - got[old]) * 1000 / (t - at[old])) : 0;
    }

    /** Gigabytes on the player's mobile data only if they said yes; the cable costs nothing. */
    private void watchData() {
        if (is != RECEIVING && is != CHECKING || way.isEmpty() || way.equals("cable") || total > 0 && total - have < 200 << 20 && is == RECEIVING) return;
        if (App.kept().getBoolean("get_data", false) || !getSystemService(ConnectivityManager.class).isActiveNetworkMetered()) return;
        if (is == RECEIVING) finish(DATA, "", "");   // (not before: how much is left is only known then)
    }

    private void finish(int how, String w, String d) {
        is = how;
        why = w;
        detail = d;
        run++;
        end();
        NotificationManager m = getSystemService(NotificationManager.class);
        stopForeground(STOP_FOREGROUND_REMOVE);
        tell();
        if (seen == null) m.notify(NOTE + 1, note());   // (nobody looks: how it ended stays in the notifications)
        stopSelf();
    }

    private void tell() {
        if (seen != null) seen.run();
        long t = System.currentTimeMillis();
        if (!active() || t - noted < 1000) return;
        noted = t;
        getSystemService(NotificationManager.class).notify(NOTE, note());
    }
    private Notification note() {
        Context t = Notes.spoken(this);
        PendingIntent open = PendingIntent.getActivity(this, 0, new Intent(this, Install.class).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_SINGLE_TOP), PendingIntent.FLAG_IMMUTABLE | PendingIntent.FLAG_UPDATE_CURRENT);
        Notification.Builder b = new Notification.Builder(this, "receive").setSmallIcon(R.drawable.note).setColor(getColor(R.color.ink)).setContentIntent(open).setShowWhen(false);
        if (active()) {
            boolean some = is == RECEIVING && total > 0;
            b.setOngoing(true).setOnlyAlertOnce(true).setContentTitle(t.getString(is == LOOKING ? R.string.get_looking : is == CHECKING ? R.string.get_checking : R.string.get_receiving))
                    .setProgress(1000, total > 0 ? (int) (have * 1000 / total) : 0, is == LOOKING || total <= 0);
            if (some) b.setContentText(Install.amount(t));
            if (Build.VERSION.SDK_INT >= 31) b.setForegroundServiceBehavior(Notification.FOREGROUND_SERVICE_IMMEDIATE);
        } else {
            String[] s = Install.end(t);
            b.setAutoCancel(true).setContentTitle(s[0]).setContentText(s[1]).setStyle(new Notification.BigTextStyle().bigText(s[1]));
        }
        return b.build();
    }
}
