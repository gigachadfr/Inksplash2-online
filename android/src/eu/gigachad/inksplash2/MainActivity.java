package eu.gigachad.inksplash2;

import android.Manifest;
import android.app.Activity;
import android.app.AlertDialog;
import android.content.ActivityNotFoundException;
import android.content.ClipData;
import android.content.ClipboardManager;
import android.content.Intent;
import android.content.pm.ActivityInfo;
import android.content.pm.PackageManager;
import android.content.res.Configuration;
import android.graphics.Bitmap;
import android.graphics.Color;
import android.graphics.Insets;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.net.ConnectivityManager;
import android.net.Network;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.provider.Settings;
import android.view.Gravity;
import android.view.HapticFeedbackConstants;
import android.view.View;
import android.view.ViewGroup;
import android.view.WindowInsets;
import android.view.WindowInsetsController;
import android.webkit.CookieManager;
import android.webkit.JsResult;
import android.webkit.RenderProcessGoneDetail;
import android.webkit.ValueCallback;
import android.webkit.WebChromeClient;
import android.webkit.WebResourceError;
import android.webkit.WebResourceRequest;
import android.webkit.WebResourceResponse;
import android.webkit.WebSettings;
import android.webkit.WebView;
import android.webkit.WebViewClient;
import android.widget.FrameLayout;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.ProgressBar;
import android.widget.TextView;
import android.window.OnBackInvokedCallback;
import android.window.OnBackInvokedDispatcher;
import java.util.Locale;

/**
 * The app's one screen: our server's pages, in their app layout (server: appmode.go, app.css, appmode.js), and over them, when there is
 * nothing to show, a cover of our own (no network, a sign-in going on in the browser). Upright: the site as on a phone; sideways: the
 * launcher's layout, the system bars hidden.
 */
public class MainActivity extends Activity {
    private static final int FILES = 1, NOTES = 2;

    volatile String edges = "{\"t\":0,\"r\":0,\"b\":0,\"l\":0,\"w\":360,\"land\":false}";   // (Bridge.ui)
    private final Handler later = new Handler(Looper.getMainLooper());
    private FrameLayout root;
    private WebView web;
    private LinearLayout cover;
    private ImageView squid;
    private TextView coverTitle, coverText, coverButton;
    private ProgressBar coverTurns;
    private Runnable coverDoes;
    private boolean failed, drawn, menuOpen, asking, going, front, thenNotes;
    private String wanted = "/";   // (the page to show once it can be)
    private OnBackInvokedCallback back;
    private ValueCallback<Uri[]> files;
    private ConnectivityManager.NetworkCallback network;

    // ---------------------------------------------------------------- life
    @Override protected void onCreate(Bundle kept) {
        super.onCreate(kept);
        getWindow().setNavigationBarContrastEnforced(false);
        if (Build.VERSION.SDK_INT >= 30) getWindow().setDecorFitsSystemWindows(false);
        else getWindow().getDecorView().setSystemUiVisibility(View.SYSTEM_UI_FLAG_LAYOUT_STABLE | View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN | View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION);
        root = new FrameLayout(this);
        root.setBackgroundColor(getColor(R.color.dark));
        setContentView(root);
        makeCover();
        makeWeb();
        root.setOnApplyWindowInsetsListener((v, i) -> { measure(i); return i; });
        root.addOnLayoutChangeListener((v, l, t, r, b, ol, ot, or, ob) -> { if (r - l != or - ol || b - t != ob - ot) later.post(() -> measure(root.getRootWindowInsets())); });
        // the splash screen stays until there is something to see (three seconds at most)
        long from = System.currentTimeMillis();
        root.getViewTreeObserver().addOnPreDrawListener(new android.view.ViewTreeObserver.OnPreDrawListener() {
            @Override public boolean onPreDraw() {
                if (!drawn && cover.getVisibility() != View.VISIBLE && System.currentTimeMillis() - from < 3000) return false;
                root.getViewTreeObserver().removeOnPreDrawListener(this);
                return true;
            }
        });
        if (Build.VERSION.SDK_INT >= 33) back = this::back;
        turn();
        bars();
        String page = kept != null ? kept.getString("page", "/") : pageOf(getIntent());
        wanted = page == null ? "/" : page;
        start();
        network = new ConnectivityManager.NetworkCallback() {
            @Override public void onAvailable(Network n) { runOnUiThread(() -> { if (failed) start(); }); }   // (the network is back)
        };
        getSystemService(ConnectivityManager.class).registerDefaultNetworkCallback(network);
    }

    @Override protected void onNewIntent(Intent i) {
        super.onNewIntent(i);
        String page = pageOf(i);
        if (page != null) show(page);
        if (i.getBooleanExtra("play", false) && Game.here(this)) play();   // (Install: the game has come)
    }
    /** The page an intent asks for: a notification's, or a link of the site; null: none (the app is only brought in front). */
    private static String pageOf(Intent i) {
        String p = i.getStringExtra("page");
        if (p == null && Intent.ACTION_VIEW.equals(i.getAction()) && i.getData() != null && "https".equals(i.getData().getScheme())) p = i.getData().getEncodedPath();
        return p != null && p.startsWith("/") && !p.startsWith("//") ? p : null;
    }

    @Override protected void onResume() {
        super.onResume();
        front = true;
        web.onResume();
        settings();   // (the notifications may have been allowed in Android's settings)
        if (Account.waiting()) wait(0);
        else played();
        firstNotes();
        Update.seen = this::settings;
        Update.opened(this);
        new Thread(() -> {
            try { Notes.check(this); } catch (Exception e) { /* (the next time) */ }
            Update.check(getApplicationContext(), false);
        }).start();
    }
    /** Nothing going on that a question would disturb (Update). */
    boolean free() { return front && !asking && !going && !menuOpen && !Ask.open(); }
    private void settings() { web.evaluateJavascript("window.inkApp&&inkApp.settings()", null); }
    @Override protected void onPause() {
        front = false;
        Update.seen = null;
        CookieManager.getInstance().flush();
        web.onPause();
        super.onPause();
    }
    @Override protected void onSaveInstanceState(Bundle b) {
        super.onSaveInstanceState(b);
        b.putString("page", here());
    }
    @Override protected void onDestroy() {
        later.removeCallbacksAndMessages(null);
        getSystemService(ConnectivityManager.class).unregisterNetworkCallback(network);
        root.removeView(web);
        web.destroy();
        super.onDestroy();
    }

    // ---------------------------------------------------------------- the screen: its edges, its direction
    @Override public void onConfigurationChanged(Configuration c) {
        super.onConfigurationChanged(c);
        bars();
        coverSize();
        measure(root.getRootWindowInsets());
    }
    private boolean land() { return getResources().getConfiguration().orientation == Configuration.ORIENTATION_LANDSCAPE; }

    /** Sideways the screen is low: the system's bars leave it (a swipe from the edge shows them). */
    private void bars() {
        if (Build.VERSION.SDK_INT >= 30) {
            WindowInsetsController c = getWindow().getInsetsController();
            if (c == null) return;
            c.setSystemBarsBehavior(WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE);
            if (land()) c.hide(WindowInsets.Type.systemBars()); else c.show(WindowInsets.Type.systemBars());
        } else {
            int f = View.SYSTEM_UI_FLAG_LAYOUT_STABLE | View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN | View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION;
            getWindow().getDecorView().setSystemUiVisibility(land() ? f | View.SYSTEM_UI_FLAG_FULLSCREEN | View.SYSTEM_UI_FLAG_HIDE_NAVIGATION | View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY : f);
        }
    }
    private void measure(WindowInsets i) {
        if (i == null) return;
        int t, r, b, l, keys;
        if (Build.VERSION.SDK_INT >= 30) {
            Insets s = i.getInsets(WindowInsets.Type.systemBars() | WindowInsets.Type.displayCutout());
            t = s.top; r = s.right; b = s.bottom; l = s.left;
            keys = i.getInsets(WindowInsets.Type.ime()).bottom;
        } else {
            t = i.getSystemWindowInsetTop(); r = i.getSystemWindowInsetRight(); b = i.getStableInsetBottom(); l = i.getSystemWindowInsetLeft();
            keys = i.getSystemWindowInsetBottom() > b + 100 ? i.getSystemWindowInsetBottom() : 0;
        }
        root.setPadding(0, 0, 0, keys);   // (the keyboard: the page ends above it)
        cover.setPadding(l, t, r, b);
        if (keys > 0) b = 0;
        float d = getResources().getDisplayMetrics().density;
        float w = root.getWidth() > 0 ? root.getWidth() / d : getResources().getConfiguration().screenWidthDp;
        String e = String.format(Locale.ROOT, "{\"t\":%.1f,\"r\":%.1f,\"b\":%.1f,\"l\":%.1f,\"w\":%.0f,\"land\":%b,\"keys\":%b}", t / d, r / d, b / d, l / d, Math.floor(w), land(), keys > 0);
        if (e.equals(edges)) return;
        edges = e;
        web.evaluateJavascript("window.inkApp&&inkApp.ui()", null);
    }
    void turn() {
        String t = App.get("turn");
        setRequestedOrientation(t.equals("up") ? ActivityInfo.SCREEN_ORIENTATION_USER_PORTRAIT : t.equals("side") ? ActivityInfo.SCREEN_ORIENTATION_USER_LANDSCAPE : ActivityInfo.SCREEN_ORIENTATION_UNSPECIFIED);
    }

    // ---------------------------------------------------------------- the pages
    private void makeWeb() {
        WebView.setWebContentsDebuggingEnabled(Cfg.DEBUG);
        web = new WebView(this);
        web.setBackgroundColor(getColor(R.color.dark));
        web.setOverScrollMode(View.OVER_SCROLL_NEVER);
        web.setVerticalScrollBarEnabled(false);
        web.setHorizontalScrollBarEnabled(false);
        WebSettings s = web.getSettings();
        s.setJavaScriptEnabled(true);
        s.setDomStorageEnabled(true);
        s.setUserAgentString(Cfg.AGENT_OF(s.getUserAgentString()));
        s.setUseWideViewPort(true);        // (sideways, the pages choose their width: appmode.js)
        s.setLoadWithOverviewMode(true);
        s.setSupportZoom(false);
        s.setAllowFileAccess(false);
        s.setAllowContentAccess(false);
        s.setMixedContentMode(WebSettings.MIXED_CONTENT_NEVER_ALLOW);
        s.setTextZoom(Math.max(85, Math.min(115, s.getTextZoom())));   // (the phone's text size, as far as the pages can take it)
        CookieManager.getInstance().setAcceptThirdPartyCookies(web, false);
        web.addJavascriptInterface(new Bridge(this), "Inksplash");
        web.setWebViewClient(new Pages());
        web.setWebChromeClient(new WebChromeClient() {
            @Override public boolean onJsConfirm(WebView v, String url, String text, JsResult r) {
                android.content.Context t = Notes.spoken(MainActivity.this);
                Ask.show(MainActivity.this, null, text, new String[] {t.getString(android.R.string.ok), t.getString(android.R.string.cancel)}, 0, i -> { if (i == 0) r.confirm(); else r.cancel(); }, r::cancel);
                return true;
            }
            @Override public boolean onShowFileChooser(WebView v, ValueCallback<Uri[]> back, FileChooserParams p) {
                if (files != null) files.onReceiveValue(null);
                files = back;
                try { startActivityForResult(p.createIntent(), FILES); } catch (ActivityNotFoundException e) { files = null; return false; }
                return true;
            }
        });
        root.addView(web, 0, new FrameLayout.LayoutParams(-1, -1));
    }

    private String here() {
        String u = web.getUrl();
        if (!Net.ours(u)) return wanted;
        String p = u.substring(Cfg.BASE.length());
        return p.isEmpty() ? "/" : p;
    }
    /** The first page, with the account's session when the pages have none. */
    private void start() {
        failed = false;
        if (!Account.needsSession()) { show(wanted); return; }
        new Thread(() -> {
            try { Account.session(); } catch (Exception e) { /* (the page itself will say that there is no network) */ }
            runOnUiThread(() -> { if (!isDestroyed()) show(wanted); });
        }).start();
    }
    private void show(String page) {
        wanted = page;
        failed = false;
        web.loadUrl(Cfg.BASE + page);
    }

    private final class Pages extends WebViewClient {
        @Override public boolean shouldOverrideUrlLoading(WebView v, WebResourceRequest q) {
            Uri u = q.getUrl();
            if (!Net.ours(u.toString())) {   // (elsewhere: the browser's business)
                if (q.hasGesture() || !q.isRedirect()) open(u, false);
                return true;
            }
            if ("/connexion".equals(u.getPath())) {
                String next = u.getQueryParameter("next");
                signIn(next != null && next.startsWith("/") && !next.startsWith("//") ? next : here());
                return true;
            }
            return false;
        }
        @Override public void onPageStarted(WebView v, String url, Bitmap icon) { failed = false; menu(false); }
        @Override public void onPageCommitVisible(WebView v, String url) {
            drawn = true;
            if (!failed && !asking && !going) cover.setVisibility(View.GONE);
        }
        @Override public void onPageFinished(WebView v, String url) {
            if (!failed && Net.ours(url)) wanted = here();
            CookieManager.getInstance().flush();   // (a sign-out stays one, even if the app is killed right after)
        }
        @Override public void doUpdateVisitedHistory(WebView v, String url, boolean again) { backKey(); }
        @Override public void onReceivedError(WebView v, WebResourceRequest q, WebResourceError e) { if (q.isForMainFrame()) noServer(q.getUrl().toString()); }
        @Override public void onReceivedHttpError(WebView v, WebResourceRequest q, WebResourceResponse r) {
            if (q.isForMainFrame() && r.getStatusCode() >= 502 && r.getStatusCode() <= 504) noServer(q.getUrl().toString());   // (the server restarts)
        }
        @Override public boolean onRenderProcessGone(WebView v, RenderProcessGoneDetail d) {   // (Android took the page's memory back)
            root.removeView(v);
            v.destroy();
            makeWeb();
            show(wanted);
            return true;
        }
    }
    private void noServer(String url) {
        failed = true;
        if (Net.ours(url)) wanted = url.length() > Cfg.BASE.length() ? url.substring(Cfg.BASE.length()) : "/";
        cover(R.string.offline, R.string.offline_text, false, R.string.retry, () -> { cover(R.string.offline, R.string.offline_text, true, 0, null); start(); });
        later.postDelayed(() -> { if (failed && front) start(); }, 15000);
    }

    // ---------------------------------------------------------------- back
    /** Android's own back (the app goes away, its animation) on the home page; ours everywhere else. */
    private void backKey() {
        if (Build.VERSION.SDK_INT < 33) return;
        String p = here();
        boolean ours = menuOpen || asking || going || !(p.equals("/") || p.startsWith("/?") || p.startsWith("/#"));
        getOnBackInvokedDispatcher().unregisterOnBackInvokedCallback(back);
        if (ours) getOnBackInvokedDispatcher().registerOnBackInvokedCallback(OnBackInvokedDispatcher.PRIORITY_DEFAULT, back);
    }
    void menu(boolean open) { menuOpen = open; backKey(); }
    private void back() {
        if (asking) { stopAsking(); return; }
        if (going) { stopGoing(); return; }
        if (cover.getVisibility() == View.VISIBLE) { moveTaskToBack(true); return; }
        web.evaluateJavascript("window.inkApp?inkApp.back():0", r -> { if (!"1".equals(r)) moveTaskToBack(true); });
    }
    @Override public void onBackPressed() { back(); }   // (before Android 13)

    // ---------------------------------------------------------------- signing in
    private void signIn(String next) {
        asking = true;
        backKey();
        cover(R.string.sign_in, R.string.waiting, true, android.R.string.cancel, this::stopAsking);
        new Thread(() -> {
            String url = null;
            try { url = Account.begin(next); } catch (Exception e) { /* (below) */ }
            String to = url;
            runOnUiThread(() -> {
                if (!asking || isDestroyed()) return;
                if (to == null) { asking = false; noServer(Cfg.BASE + here()); return; }
                open(Uri.parse(to), true);
                wait(1500);
            });
        }).start();
    }
    private void stopAsking() {
        App.kept().edit().remove("then_install").apply();
        asking = false;
        Account.stopWaiting();
        cover.setVisibility(View.GONE);
        if (!drawn) show(wanted);
        backKey();
    }
    private final Runnable look = this::look;
    private void wait(int ms) { later.removeCallbacks(look); later.postDelayed(look, ms); }
    private void look() {
        if (!Account.waiting()) { if (asking) stopAsking(); return; }
        asking = true;   // (also when Android had closed the app meanwhile)
        backKey();
        cover(R.string.sign_in, R.string.waiting, true, android.R.string.cancel, this::stopAsking);
        new Thread(() -> {
            boolean ok = false;
            try { ok = Account.finished(); } catch (Exception e) { /* (asked again) */ }
            boolean done = ok;
            runOnUiThread(() -> {
                if (isDestroyed() || !asking) return;
                if (!done) { wait(2000); return; }
                asking = false;
                String next = App.kept().getString("next", "/");
                if (!front) startActivity(new Intent(this, MainActivity.class).addFlags(Intent.FLAG_ACTIVITY_REORDER_TO_FRONT | Intent.FLAG_ACTIVITY_SINGLE_TOP));   // (over the browser)
                show(next);
                thenNotes = true;
                boolean install = App.kept().getBoolean("then_install", false);
                App.kept().edit().remove("then_install").apply();
                if (install) startActivity(new Intent(this, Install.class));
                else if (front) firstNotes();
            });
        }).start();
    }

    // ---------------------------------------------------------------- the game
    /** The screen that receives the game from the PC; the two find each other by the account. */
    void install() {
        android.content.Context t = Notes.spoken(this);
        if (!Game.runtime(this).exists()) { Ask.show(this, t.getString(R.string.get_title), t.getString(R.string.get_cant), new String[] {t.getString(android.R.string.ok)}, 0, i -> { }, null); return; }
        if (!Account.credential().isEmpty()) { startActivity(new Intent(this, Install.class)); return; }
        Ask.show(this, t.getString(R.string.get_title), t.getString(R.string.get_same), new String[] {t.getString(R.string.sign_in_go), t.getString(android.R.string.cancel)}, 0, i -> {
            if (i != 0) return;
            App.kept().edit().putBoolean("then_install", true).apply();
            signIn(here());
        }, null);
    }
    /** Play: the save, the server, the game; what the PC launcher does (launcher/game.cpp game_start). */
    void play() {
        if (Game.running(this)) { startActivity(new Intent(this, GameActivity.class)); return; }   // (still open: back in front)
        if (going) return;
        going = true;
        backKey();
        go(0);
    }
    private void stopGoing() {
        going = false;
        cover.setVisibility(View.GONE);
        if (!drawn) show(wanted);
        backKey();
    }
    private void go(int choice) {
        cover(R.string.game_cloud, 0, true, android.R.string.cancel, this::stopGoing);
        new Thread(() -> {
            boolean net = getSystemService(ConnectivityManager.class).getActiveNetwork() != null, in = !Account.credential().isEmpty();
            Save.State s = net && in && choice != 3 ? Save.sync(this, choice) : new Save.State(Save.WAIT);   // (3: play first, choose later)
            runOnUiThread(() -> {
                if (isDestroyed() || !going) return;
                if (s.is == Save.TWO) twoSaves(s);
                else if (net && (!in || s.is == Save.OUT)) askAccount();
                else ready(net && in);
            });
        }, "save").start();
    }
    /** Without an account, or with one the server no longer takes: sign in, or play alone. */
    private void askAccount() {
        cover.setVisibility(View.GONE);
        android.content.Context t = Notes.spoken(this);
        Ask.show(this, t.getString(R.string.play_who), null, new String[] {t.getString(R.string.sign_in_go), t.getString(R.string.play_alone)}, 0, i -> {
            if (i == 1) { ready(false); return; }
            going = false;
            signIn("/");
        }, this::stopGoing);
    }
    private void twoSaves(Save.State s) {
        cover.setVisibility(View.GONE);
        android.content.Context t = Notes.spoken(this);
        java.text.DateFormat when = java.text.DateFormat.getDateTimeInstance(java.text.DateFormat.MEDIUM, java.text.DateFormat.SHORT, Locale.forLanguageTag(Notes.lang()));
        String[] what = {
            t.getString(R.string.save_here) + "\n" + when.format(new java.util.Date(s.here)) + (s.here >= s.there ? " · " + t.getString(R.string.cloud_newest) : ""),
            t.getString(R.string.cloud_other, s.device) + "\n" + when.format(new java.util.Date(s.there)) + (s.there > s.here ? " · " + t.getString(R.string.cloud_newest) : ""),
            t.getString(R.string.save_later)};
        Ask.show(this, t.getString(R.string.cloud_two), t.getString(R.string.save_two), what, s.here >= s.there ? 0 : 1, i -> go(i + 1), this::stopGoing);
    }
    private void ready(boolean online) {
        cover(online ? R.string.game_connecting : R.string.game_preparing, 0, true, android.R.string.cancel, this::stopGoing);
        new Thread(() -> {
            int on = online ? Online.prepare(this) : 0;
            String why = null;
            try { Game.library(this); Game.seed(this); } catch (java.io.IOException e) { why = e.getMessage(); }
            java.io.File user = Save.dir(this);
            String bad = why;
            android.content.Context t = Notes.spoken(this);
            runOnUiThread(() -> {
                if (isDestroyed() || !going) return;
                if (bad != null) { stopGoing(); Ask.show(this, null, bad, new String[] {t.getString(android.R.string.ok)}, 0, i -> { }, null); return; }
                if (on < 0) { askAccount(); return; }
                if (online && on == 0) android.widget.Toast.makeText(this, Notes.spoken(this).getString(R.string.game_offline), android.widget.Toast.LENGTH_LONG).show();
                App.kept().edit().putLong("played", System.currentTimeMillis()).apply();
                startActivity(new Intent(this, GameActivity.class).putExtra("user", user.getPath()).putExtra("online", on > 0).putExtra("lang", Notes.lang()));
                overridePendingTransition(android.R.anim.fade_in, android.R.anim.fade_out);
                later.postDelayed(this::stopGoing, 1500);   // (under the game by then)
            });
        }, "play").start();
    }
    /** Back from a game: its save goes to the server; and if it stopped with an error, its log, when the player wants. */
    private void played() {
        long at = App.kept().getLong("played", 0);
        if (at == 0 || going || Game.running(this)) return;
        boolean crash = App.kept().getLong("told", 0) != at && Game.crashed(this, at);
        App.kept().edit().putLong("told", at).apply();
        new Thread(() -> {
            Save.State s = Save.sync(this);
            if (s.is <= Save.OUT || s.is == Save.TWO) App.kept().edit().remove("played").apply();   // (else: again the next time, or by Watch)
        }, "save").start();
        if (!crash || Account.credential().isEmpty()) return;
        if (App.on("report")) { report(); return; }
        android.content.Context t = Notes.spoken(this);
        Ask.show(this, t.getString(R.string.crash_head), t.getString(R.string.crash_text), new String[] {t.getString(R.string.crash_send), t.getString(R.string.crash_always), t.getString(R.string.crash_no)}, 0, i -> {
            if (i == 1) App.set("report", "1");
            if (i < 2) report();
        }, null);
    }
    private void report() {
        new Thread(() -> {
            boolean ok = Game.report(this);
            runOnUiThread(() -> android.widget.Toast.makeText(this, Notes.spoken(this).getString(ok ? R.string.game_report_ok : R.string.game_report_fail), android.widget.Toast.LENGTH_LONG).show());
        }, "report").start();
    }

    // ---------------------------------------------------------------- what the pages ask (Bridge)
    void tick() {
        if (App.on("buzz")) web.performHapticFeedback(Build.VERSION.SDK_INT >= 34 ? HapticFeedbackConstants.SEGMENT_TICK : HapticFeedbackConstants.CLOCK_TICK);
    }
    void copy(String text) { getSystemService(ClipboardManager.class).setPrimaryClip(ClipData.newPlainText("Inksplash2", text)); }
    void share(String url, String title) {
        if (!Net.ours(url)) return;
        startActivity(Intent.createChooser(new Intent(Intent.ACTION_SEND).setType("text/plain").putExtra(Intent.EXTRA_TEXT, url).putExtra(Intent.EXTRA_TITLE, title), null));
    }
    /** Once signed in, and in front of the browser again (Android refuses the question before). */
    private void firstNotes() {
        if (!thenNotes) return;
        thenNotes = false;
        if (!Notes.allowed(this)) askNotes(false);
    }
    /** Asks Android for the notifications; from the settings page, when Android no longer asks, its own page for them. */
    void askNotes(boolean here) {
        boolean asked = App.kept().getBoolean("asked", false);
        if (Build.VERSION.SDK_INT >= 33 && checkSelfPermission(Manifest.permission.POST_NOTIFICATIONS) != PackageManager.PERMISSION_GRANTED
                && (!asked || shouldShowRequestPermissionRationale(Manifest.permission.POST_NOTIFICATIONS))) {
            App.kept().edit().putBoolean("asked", true).apply();
            requestPermissions(new String[] {Manifest.permission.POST_NOTIFICATIONS}, NOTES);
        } else if (here)
            startActivity(new Intent(Settings.ACTION_APP_NOTIFICATION_SETTINGS).putExtra(Settings.EXTRA_APP_PACKAGE, getPackageName()));
    }
    @Override public void onRequestPermissionsResult(int code, String[] p, int[] r) { settings(); }
    @Override protected void onActivityResult(int code, int result, Intent data) {
        if (code != FILES || files == null) return;
        files.onReceiveValue(WebChromeClient.FileChooserParams.parseResult(result, data));
        files = null;
    }

    /** Another site. `inTab`: the browser's page over the app, in its colours, without a second browser window to find again. */
    private void open(Uri u, boolean inTab) {
        String s = u.getScheme();
        if (!"https".equals(s) && !(Cfg.DEBUG && "http".equals(s))) return;
        Intent i = new Intent(Intent.ACTION_VIEW, u).addCategory(Intent.CATEGORY_BROWSABLE);
        if (inTab) {   // (a Custom Tab: these two are all the browsers need)
            Bundle b = new Bundle();
            b.putBinder("android.support.customtabs.extra.SESSION", null);
            i.putExtras(b).putExtra("android.support.customtabs.extra.TOOLBAR_COLOR", getColor(R.color.dark));
        }
        try { startActivity(i); } catch (ActivityNotFoundException e) {
            new AlertDialog.Builder(this).setMessage(u.toString()).setPositiveButton(android.R.string.ok, null).show();
        }
    }

    // ---------------------------------------------------------------- the cover
    private int dp(float v) { return Math.round(v * getResources().getDisplayMetrics().density); }
    private void makeCover() {
        cover = new LinearLayout(this);
        cover.setOrientation(LinearLayout.VERTICAL);
        cover.setGravity(Gravity.CENTER);
        cover.setBackgroundColor(getColor(R.color.dark));
        cover.setClickable(true);
        cover.setVisibility(View.GONE);
        squid = new ImageView(this);
        squid.setImageResource(R.drawable.splash);
        cover.addView(squid);
        squid.setScaleType(ImageView.ScaleType.CENTER_CROP);
        coverTitle = text(24, Typeface.BOLD, Color.WHITE);
        coverText = text(16, Typeface.NORMAL, 0xffb3a8c9);
        coverTurns = new ProgressBar(this);
        LinearLayout.LayoutParams p = new LinearLayout.LayoutParams(dp(40), dp(40));
        p.topMargin = dp(18);
        cover.addView(coverTurns, p);
        coverButton = text(17, Typeface.BOLD, getColor(R.color.dark));
        GradientDrawable g = new GradientDrawable(GradientDrawable.Orientation.LEFT_RIGHT, new int[] {0xffc6f432, 0xff45ed8c});
        g.setCornerRadius(dp(16));
        coverButton.setBackground(g);
        coverButton.setPadding(dp(28), dp(13), dp(28), dp(13));
        ((LinearLayout.LayoutParams) coverButton.getLayoutParams()).topMargin = dp(22);
        coverButton.setOnClickListener(v -> { if (coverDoes != null) coverDoes.run(); });
        root.addView(cover, new FrameLayout.LayoutParams(-1, -1));
    }
    private void coverSize() {   // (sideways: the squid leaves room for the button)
        boolean low = getResources().getConfiguration().screenHeightDp < 440;
        squid.setLayoutParams(new LinearLayout.LayoutParams(dp(low ? 120 : 220), dp(low ? 96 : 180)));
        ((LinearLayout.LayoutParams) coverButton.getLayoutParams()).topMargin = dp(low ? 12 : 22);
    }
    private TextView text(float size, int style, int colour) {
        TextView t = new TextView(this);
        t.setTextSize(size);
        t.setTypeface(Typeface.create("sans-serif", style));
        t.setTextColor(colour);
        t.setGravity(Gravity.CENTER);
        t.setMaxWidth(dp(420));
        LinearLayout.LayoutParams p = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        p.setMargins(dp(24), dp(6), dp(24), 0);
        cover.addView(t, p);
        return t;
    }
    private void cover(int title, int text, boolean turns, int button, Runnable does) {
        android.content.Context t = Notes.spoken(this);
        coverTitle.setText(t.getString(title));
        coverText.setText(text == 0 ? "" : t.getString(text));
        coverTurns.setVisibility(turns ? View.VISIBLE : View.GONE);
        coverButton.setVisibility(button == 0 ? View.INVISIBLE : View.VISIBLE);
        if (button != 0) coverButton.setText(t.getString(button));
        coverDoes = does;
        coverSize();
        cover.setVisibility(View.VISIBLE);
        cover.bringToFront();
    }
}
