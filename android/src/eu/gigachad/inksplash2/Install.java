package eu.gigachad.inksplash2;

import android.Manifest;
import android.app.Activity;
import android.content.Context;
import android.content.Intent;
import android.content.pm.ActivityInfo;
import android.content.res.ColorStateList;
import android.content.res.Configuration;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Insets;
import android.graphics.LinearGradient;
import android.graphics.Paint;
import android.graphics.Shader;
import android.graphics.Typeface;
import android.graphics.drawable.Drawable;
import android.graphics.drawable.GradientDrawable;
import android.graphics.drawable.RippleDrawable;
import android.os.Build;
import android.os.Bundle;
import android.text.Editable;
import android.text.InputFilter;
import android.text.InputType;
import android.text.TextWatcher;
import android.text.format.Formatter;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.view.WindowInsets;
import android.view.WindowInsetsController;
import android.view.WindowManager;
import android.view.inputmethod.EditorInfo;
import android.view.inputmethod.InputMethodManager;
import android.widget.EditText;
import android.widget.FrameLayout;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

/**
 * "Install the game": the code the PC launcher shows, then the player's own game on its way to the phone (Receive does the work, and
 * goes on without this screen). Upright: one column; sideways: the squid on the left.
 */
public final class Install extends Activity {
    private static final int CODE = 6, INK = 0xffc6f432, DARK = 0xff150c26, SOFT = 0xffb3a8c9;

    private Context t;   // (the texts, in the language of the pages)
    private ScrollView scroll;
    private LinearLayout page;
    private TextView amount, what, how;
    private Bar bar;
    private int shown = -1;
    private String typed = "";
    private boolean another;   // (another code than the one of the transfer that waits)

    @Override protected void onCreate(Bundle kept) {
        super.onCreate(kept);
        t = Notes.spoken(this);
        String turn = App.get("turn");
        setRequestedOrientation(turn.equals("up") ? ActivityInfo.SCREEN_ORIENTATION_USER_PORTRAIT : turn.equals("side") ? ActivityInfo.SCREEN_ORIENTATION_USER_LANDSCAPE : ActivityInfo.SCREEN_ORIENTATION_UNSPECIFIED);
        getWindow().setNavigationBarContrastEnforced(false);
        if (Build.VERSION.SDK_INT >= 30) getWindow().setDecorFitsSystemWindows(false);
        else getWindow().getDecorView().setSystemUiVisibility(View.SYSTEM_UI_FLAG_LAYOUT_STABLE | View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN | View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION);
        if (kept != null) typed = kept.getString("typed", "");
        another = kept != null && kept.getBoolean("another");
        draw();
    }
    @Override protected void onSaveInstanceState(Bundle b) { super.onSaveInstanceState(b); b.putString("typed", typed); b.putBoolean("another", another); }
    @Override protected void onResume() {
        super.onResume();
        Receive.seen = this::tell;
        getSystemService(android.app.NotificationManager.class).cancel(8);   // (how it ended: read here)
        tell();
        Update.opened(this);
    }
    @Override protected void onPause() { Receive.seen = null; super.onPause(); }
    @Override public void onConfigurationChanged(Configuration c) { super.onConfigurationChanged(c); t = Notes.spoken(this); draw(); }

    // ---- the texts, also those of the notification
    private static String size(Context t, long b) { return Formatter.formatShortFileSize(t, b).replace('\u00a0', ' '); }
    /** "1.2 GB of 7.7 GB · 34 MB/s · 4 min left" */
    static String amount(Context t) {
        String s = t.getString(R.string.get_amount, size(t, Receive.have), size(t, Receive.total));
        if (Receive.speed < 1000) return s;
        long min = (Receive.total - Receive.have) / Receive.speed / 60 + 1;
        return s + " · " + size(t, Receive.speed) + "/s · " + (min < 100 ? t.getString(R.string.get_min, String.valueOf(min)) : t.getString(R.string.get_hours, String.valueOf((min + 30) / 60)));
    }
    /** How it ended: a title and a text. */
    static String[] end(Context t) {
        if (Receive.is == Receive.DONE) return new String[] {t.getString(R.string.get_done), t.getString(R.string.get_done_h)};
        if (Receive.is == Receive.DATA) return new String[] {t.getString(R.string.get_data), t.getString(R.string.get_data_h, size(t, Receive.total - Receive.have))};
        if (Receive.is != Receive.FAILED) return new String[] {t.getString(R.string.get_paused), t.getString(R.string.get_paused_h)};
        String s;
        switch (Receive.why) {
        case "code": s = t.getString(R.string.get_e_code); break;
        case "gone": s = t.getString(R.string.get_e_gone); break;
        case "abi": s = t.getString(R.string.get_e_abi); break;
        case "account": s = t.getString(R.string.get_same); break;
        case "tries": s = t.getString(R.string.get_e_tries); break;
        case "space": {
            long b = 0;
            try { b = Long.parseLong(Receive.detail); } catch (NumberFormatException e) { /* (without the figure) */ }
            s = t.getString(R.string.get_e_space, size(t, b));
            break;
        }
        default: s = Receive.detail;
        }
        return new String[] {t.getString(R.string.get_failed), s};
    }

    // ---- the page
    private int dp(float v) { return Math.round(v * getResources().getDisplayMetrics().density); }
    private boolean land() { return getResources().getConfiguration().orientation == Configuration.ORIENTATION_LANDSCAPE; }

    /** What the state changes on the page already drawn; another state: another page. */
    private void tell() {
        int s = Receive.active() ? 1 : Receive.is;
        if (s != shown) { draw(); return; }
        if (s != 1) return;
        boolean known = Receive.total > 0 && Receive.is != Receive.LOOKING;
        what.setText(t.getString(Receive.is == Receive.LOOKING ? R.string.get_looking : Receive.is == Receive.CHECKING ? R.string.get_checking : R.string.get_receiving));
        bar.set(known ? (float) ((double) Receive.have / Receive.total) : -1);
        amount.setText(Receive.is == Receive.RECEIVING && known ? amount(t) : Receive.is == Receive.LOOKING ? t.getString(Receive.busy ? R.string.get_busy : R.string.get_looking_h) : "");
        how.setText(Receive.way.equals("cable") ? t.getString(R.string.get_cable) : Receive.way.equals("direct") ? t.getString(R.string.get_direct) : Receive.way.equals("relay") ? t.getString(R.string.get_relay) : "");
    }

    private void draw() {
        shown = Receive.active() ? 1 : Receive.is;
        FrameLayout root = new FrameLayout(this);
        root.setBackgroundColor(getColor(R.color.dark));
        LinearLayout sides = new LinearLayout(this);
        boolean land = land();
        sides.setOrientation(land ? LinearLayout.HORIZONTAL : LinearLayout.VERTICAL);
        root.addView(sides, new FrameLayout.LayoutParams(-1, -1));

        LinearLayout top = new LinearLayout(this);
        top.setOrientation(LinearLayout.VERTICAL);
        top.setGravity(Gravity.CENTER);
        ImageView squid = new ImageView(this);
        squid.setImageResource(R.drawable.splash);
        squid.setScaleType(ImageView.ScaleType.CENTER_CROP);
        top.addView(squid, new LinearLayout.LayoutParams(dp(land ? 190 : 150), dp(land ? 156 : 122)));
        TextView title = text(t.getString(R.string.get_title), 25, Typeface.BOLD, Color.WHITE);
        title.setGravity(Gravity.CENTER);
        top.addView(title);
        sides.addView(top, land ? new LinearLayout.LayoutParams(0, -1, 0.8f) : new LinearLayout.LayoutParams(-1, -2));

        scroll = new ScrollView(this);
        scroll.setVerticalScrollBarEnabled(false);
        scroll.setFillViewport(true);
        FrameLayout middle = new FrameLayout(this);
        page = new LinearLayout(this);
        page.setOrientation(LinearLayout.VERTICAL);
        page.setPadding(dp(22), dp(20), dp(22), dp(22));
        page.setBackground(shape(new int[] {0xff251a3d, 0xff1c1330}, 24, 0x2bffffff));
        FrameLayout.LayoutParams p = new FrameLayout.LayoutParams(-1, -2, land ? Gravity.CENTER_VERTICAL : Gravity.TOP);
        p.setMargins(dp(16), dp(14), dp(16), dp(16));
        int wide = getResources().getDisplayMetrics().widthPixels;
        if (!land && wide > dp(600)) { p.width = dp(560); p.gravity = Gravity.CENTER_HORIZONTAL; }   // (a tablet)
        middle.addView(page, p);
        scroll.addView(middle, new FrameLayout.LayoutParams(-1, -2));
        sides.addView(scroll, land ? new LinearLayout.LayoutParams(0, -1, 1.4f) : new LinearLayout.LayoutParams(-1, 0, 1));
        fill();
        root.setOnApplyWindowInsetsListener((v, i) -> {
            int l, u, r, b;
            if (Build.VERSION.SDK_INT >= 30) {
                Insets s = i.getInsets(WindowInsets.Type.systemBars() | WindowInsets.Type.displayCutout() | WindowInsets.Type.ime());
                l = s.left; u = s.top; r = s.right; b = s.bottom;
                boolean keys = i.isVisible(WindowInsets.Type.ime());
                top.setVisibility(keys ? View.GONE : View.VISIBLE);   // (the keyboard leaves room for the code, not for the squid)
            } else { l = i.getSystemWindowInsetLeft(); u = i.getSystemWindowInsetTop(); r = i.getSystemWindowInsetRight(); b = i.getSystemWindowInsetBottom(); }
            v.setPadding(l, u, r, b);
            return i;
        });
        setContentView(root);
        root.requestApplyInsets();
        if (Build.VERSION.SDK_INT >= 30 && getWindow().getInsetsController() != null) {
            WindowInsetsController c = getWindow().getInsetsController();
            c.setSystemBarsBehavior(WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE);
            if (land) c.hide(WindowInsets.Type.systemBars()); else c.show(WindowInsets.Type.systemBars());
        }
        if (shown == 1) getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON); else getWindow().clearFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        if (shown == 1) tell();
    }

    private void fill() {
        if (shown == 1) {
            what = add(text("", 20, Typeface.BOLD, Color.WHITE), 0);
            bar = new Bar(this);
            LinearLayout.LayoutParams p = new LinearLayout.LayoutParams(-1, dp(14));
            p.topMargin = dp(14);
            page.addView(bar, p);
            amount = add(text("", 15, Typeface.NORMAL, SOFT), 10);
            amount.setMinLines(2);
            how = add(text("", 15, Typeface.BOLD, INK), 4);
            add(text(t.getString(R.string.get_leave), 14, Typeface.NORMAL, SOFT), 10);
            button(t.getString(R.string.get_pause), false, () -> Receive.stop(this));
            return;
        }
        if (shown == Receive.IDLE && (another || !Receive.unfinished(this))) { form(); return; }
        String[] s = end(t);
        add(text(s[0], 20, Typeface.BOLD, Color.WHITE), 0);
        add(text(s[1], 15, Typeface.NORMAL, SOFT), 8);
        switch (shown) {
        case Receive.DONE:
            button(t.getString(R.string.get_play), true, () -> { startActivity(new Intent(this, MainActivity.class).putExtra("play", true).addFlags(Intent.FLAG_ACTIVITY_CLEAR_TOP | Intent.FLAG_ACTIVITY_SINGLE_TOP)); finish(); });
            break;
        case Receive.DATA:
            button(t.getString(R.string.get_data_wait), true, () -> { Receive.is = Receive.IDLE; draw(); });
            button(t.getString(R.string.get_data_go), false, () -> { Receive.allowData(); go(""); });
            break;
        default:
            if (shown == Receive.FAILED && Receive.why.equals("abi")) button(t.getString(R.string.up_go), true, () -> Update.want(this));
            boolean more = Receive.unfinished(this);
            if (more) button(t.getString(R.string.get_resume), true, () -> go(""));
            button(t.getString(R.string.get_other), !more, () -> { another = true; Receive.is = Receive.IDLE; draw(); });
        }
    }

    private void form() {
        step(1, t.getString(R.string.get_step1, t.getString(R.string.get_where)));
        step(2, t.getString(R.string.get_step2));
        step(3, t.getString(R.string.get_step3));
        EditText e = new EditText(this);
        e.setText(typed);
        e.setSelection(typed.length());
        e.setGravity(Gravity.CENTER);
        e.setTextSize(30);
        e.setTypeface(Typeface.MONOSPACE, Typeface.BOLD);
        e.setLetterSpacing(0.35f);
        e.setTextColor(INK);
        e.setHint("······");
        e.setHintTextColor(0x55b3a8c9);
        e.setSingleLine(true);
        e.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_FLAG_CAP_CHARACTERS | InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS | InputType.TYPE_TEXT_VARIATION_VISIBLE_PASSWORD);
        e.setTypeface(Typeface.MONOSPACE, Typeface.BOLD);
        e.setImeOptions(EditorInfo.IME_ACTION_GO | EditorInfo.IME_FLAG_NO_EXTRACT_UI | EditorInfo.IME_FLAG_NO_FULLSCREEN);
        e.setContentDescription(t.getString(R.string.get_step3));
        e.setFilters(new InputFilter[] {(s, from, to, d, x, y) -> {   // (what is typed or pasted: letters and figures, in capitals)
            StringBuilder o = new StringBuilder();
            for (int i = from; i < to; i++) if (Character.isLetterOrDigit(s.charAt(i)) && s.charAt(i) < 128) o.append(Character.toUpperCase(s.charAt(i)));
            return o.toString().contentEquals(s.subSequence(from, to)) ? null : o;
        }, new InputFilter.LengthFilter(CODE)});
        e.setPadding(dp(12), dp(10), dp(12), dp(10));
        e.setBackground(shape(new int[] {0xff120b20, 0xff120b20}, 16, 0x66c6f432));
        LinearLayout.LayoutParams p = new LinearLayout.LayoutParams(-1, -2);
        p.topMargin = dp(16);
        page.addView(e, p);
        TextView b = button(t.getString(R.string.get_go), true, () -> code(e));
        b.setAlpha(typed.length() == CODE ? 1 : 0.45f);
        e.addTextChangedListener(new TextWatcher() {
            @Override public void beforeTextChanged(CharSequence s, int a, int c, int d) { }
            @Override public void onTextChanged(CharSequence s, int a, int c, int d) { }
            @Override public void afterTextChanged(Editable s) { typed = s.toString(); b.setAlpha(typed.length() == CODE ? 1 : 0.45f); }
        });
        e.setOnEditorActionListener((v, a, k) -> { code(e); return true; });
        add(text(t.getString(R.string.get_same) + "\n" + t.getString(R.string.get_size), 14, Typeface.NORMAL, SOFT), 14);
    }
    private void code(EditText e) {
        if (typed.length() != CODE) { e.requestFocus(); getSystemService(InputMethodManager.class).showSoftInput(e, 0); return; }
        getSystemService(InputMethodManager.class).hideSoftInputFromWindow(e.getWindowToken(), 0);
        String c = typed;
        typed = "";
        go(c);
        if (Build.VERSION.SDK_INT >= 33 && !Notes.allowed(this) && !App.kept().getBoolean("asked", false)) {   // (how far it is, outside the app)
            App.kept().edit().putBoolean("asked", true).apply();
            requestPermissions(new String[] {Manifest.permission.POST_NOTIFICATIONS}, 1);
        }
    }
    private void go(String code) {
        another = false;
        try { Receive.start(this, code); } catch (RuntimeException e) { Receive.is = Receive.IDLE; }
        draw();
    }

    private void step(int n, String s) {
        LinearLayout l = new LinearLayout(this);
        l.setBaselineAligned(false);
        TextView k = text(String.valueOf(n), 15, Typeface.BOLD, DARK);
        k.setGravity(Gravity.CENTER);
        k.setBackground(shape(new int[] {INK, 0xff45ed8c}, 14, 0));
        l.addView(k, new LinearLayout.LayoutParams(dp(28), dp(28)));
        TextView v = text(s, 15, Typeface.NORMAL, 0xffe9e4f5);
        LinearLayout.LayoutParams p = new LinearLayout.LayoutParams(0, -2, 1);
        p.leftMargin = dp(12);
        p.topMargin = dp(3);
        l.addView(v, p);
        LinearLayout.LayoutParams q = new LinearLayout.LayoutParams(-1, -2);
        q.topMargin = dp(n == 1 ? 0 : 12);
        page.addView(l, q);
    }
    private TextView text(String s, float size, int style, int colour) {
        TextView v = new TextView(this);
        v.setText(s);
        v.setTextSize(size);
        v.setTypeface(Typeface.create("sans-serif", style));
        v.setTextColor(colour);
        return v;
    }
    private TextView add(TextView v, int above) {
        LinearLayout.LayoutParams p = new LinearLayout.LayoutParams(-1, -2);
        p.topMargin = dp(above);
        page.addView(v, p);
        return v;
    }
    private TextView button(String s, boolean first, Runnable does) {
        TextView b = text(s, 17, Typeface.BOLD, first ? DARK : Color.WHITE);
        b.setGravity(Gravity.CENTER);
        b.setMinHeight(dp(50));
        b.setPadding(dp(18), dp(12), dp(18), dp(12));
        b.setBackground(new RippleDrawable(ColorStateList.valueOf(0x40ffffff), shape(first ? new int[] {INK, 0xff45ed8c} : new int[] {0xff33264f, 0xff33264f}, 16, 0), null));
        b.setOnClickListener(v -> does.run());
        return add(b, 16);
    }
    private Drawable shape(int[] colours, float round, int edge) {
        GradientDrawable g = new GradientDrawable(GradientDrawable.Orientation.LEFT_RIGHT, colours);
        g.setCornerRadius(dp(round));
        if (edge != 0) g.setStroke(dp(1), edge);
        return g;
    }

    /** The progress, in ink; without a figure, a splash that goes to and fro. */
    private static final class Bar extends View {
        private final Paint back = new Paint(Paint.ANTI_ALIAS_FLAG), ink = new Paint(Paint.ANTI_ALIAS_FLAG);
        private float at = -1;
        Bar(Context c) { super(c); back.setColor(0xff120b20); }
        void set(float v) { at = v; invalidate(); }
        @Override protected void onSizeChanged(int w, int h, int ow, int oh) { ink.setShader(new LinearGradient(0, 0, w, 0, INK, 0xff45ed8c, Shader.TileMode.CLAMP)); }
        @Override protected void onDraw(Canvas c) {
            float w = getWidth(), h = getHeight(), r = h / 2;
            c.drawRoundRect(0, 0, w, h, r, r, back);
            if (at >= 0) { c.drawRoundRect(0, 0, Math.max(h, w * Math.min(1, at)), h, r, r, ink); return; }
            float x = (float) (0.5 - 0.5 * Math.cos(android.os.SystemClock.uptimeMillis() / 700.0)) * w * 0.72f;
            c.drawRoundRect(x, 0, x + w * 0.28f, h, r, r, ink);
            postInvalidateOnAnimation();
        }
    }
}
