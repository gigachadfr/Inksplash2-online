package eu.gigachad.inksplash2;

import android.annotation.SuppressLint;
import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.Typeface;
import android.hardware.Sensor;
import android.hardware.SensorEvent;
import android.hardware.SensorEventListener;
import android.hardware.SensorManager;
import android.view.DisplayCutout;
import android.view.HapticFeedbackConstants;
import android.view.MotionEvent;
import android.view.Surface;
import android.view.View;
import android.view.WindowInsets;

/**
 * The controls over the game (native side: runtime/hle_touch.inc). Left thumb: a stick that starts where the finger lands. Right thumb:
 * it aims by sliding, on the picture or while it holds ZR, ZL, B, R or the special. The phone's gyroscope aims too, like the pad's.
 * They leave the screen while a real controller is in use.
 */
final class TouchPad extends View implements SensorEventListener {
    // the console's buttons, by bit
    static final int A = 0, B = 1, X = 2, Y = 3, RS = 5, L = 6, R = 7, ZL = 8, ZR = 9, PLUS = 10, MINUS = 11, LEFT = 12, UP = 13, RIGHT = 14, DOWN = 15, GEAR = 16, CHAT = 17;

    static native void mode(boolean on);
    static native void state(int buttons, int lx, int ly);
    static native void drag(float yaw, float pitch, float dx, float dy);
    static native void tilt(float yaw, float pitch);
    static native void menu();
    static native boolean menuTouch(int what, float x, float y);
    /** The text chat. 0: is there one to open, 1: open it, 2: close it (was it open?) */
    static native boolean chat(int what);
    static native void safe(int right);

    /** x, y, r in dp; x from the right edge when negative, y from the bottom edge when negative. aims: sliding on it turns the view. */
    private record Key(int bit, String text, float x, float y, float r, boolean aims) { }
    private static final Key[] KEYS = {
        new Key(ZR, "ZR", -78, -82, 42, true), new Key(ZL, "ZL", -174, -52, 35, true), new Key(R, "R", -164, -136, 28, true),
        new Key(B, "B", -76, -170, 30, true), new Key(RS, null, -244, -40, 26, true), new Key(A, "A", -52, -238, 25, false),
        new Key(X, "X", -112, -262, 22, false), new Key(Y, "Y", -138, -202, 22, false), new Key(PLUS, "+", -46, 34, 19, false),
        new Key(MINUS, "\u2212", 46, 34, 19, false), new Key(L, "L", 104, 38, 21, false), new Key(GEAR, null, 160, 30, 16, false), new Key(CHAT, null, 208, 30, 16, false),
    };
    private static final float DPAD_X = 66, DPAD_Y = 118, DPAD_R = 46, STICK = 54, STICK_X = 122, STICK_Y = -98;
    private static final float DEG_PER_DP = 0.27f;   // of the pad; the game turns the view about two and a half times that

    private static final int NONE = -1, F_STICK = 100, F_AIM = 101, F_DPAD = 102, F_MENU = 103;   // what a finger does (or a KEYS index)
    private final int[] role = new int[12];
    private final float[] px = new float[12], py = new float[12];
    private final Paint fill = new Paint(Paint.ANTI_ALIAS_FLAG), line = new Paint(Paint.ANTI_ALIAS_FLAG), text = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Path star = new Path();
    private final android.graphics.Rect box = new android.graphics.Rect();
    private final float dp;
    private final SensorManager sensors;
    private float left, right, stickX, stickY, knobX, knobY;   // (left, right: what the camera's hole takes)
    private int down, arrows;       // buttons held; the cross's own
    private long zlTap;
    private boolean zlLock, stick, on;
    private final float[] up = {0, 1, 0};
    private long gyroAt;

    TouchPad(Context c) {
        super(c);
        dp = getResources().getDisplayMetrics().density;
        sensors = c.getSystemService(SensorManager.class);
        line.setStyle(Paint.Style.STROKE);
        line.setStrokeWidth(1.6f * dp);
        text.setTypeface(Typeface.create("sans-serif-black", Typeface.NORMAL));
        text.setTextAlign(Paint.Align.CENTER);
        java.util.Arrays.fill(role, NONE);
        for (int i = 0; i < 10; i++) {
            double a = Math.PI * (i / 5.0 - 0.5), r = i % 2 == 0 ? 1 : 0.46;
            if (i == 0) star.moveTo((float) (r * Math.cos(a)), (float) (r * Math.sin(a))); else star.lineTo((float) (r * Math.cos(a)), (float) (r * Math.sin(a)));
        }
        star.close();
        setFocusable(false);
        setSoundEffectsEnabled(false);
    }

    // ---- shown and hidden
    void show(boolean s) {
        if (on == s) return;
        on = s;
        release();
        mode(s);
        setVisibility(s ? VISIBLE : INVISIBLE);
        listen(s);
    }
    boolean shown() { return on; }
    /** The game leaves the screen or comes back to it. */
    void active(boolean a) { release(); listen(a && on); }
    private void listen(boolean l) {
        sensors.unregisterListener(this);
        gyroAt = 0;
        if (!l) return;
        Sensor g = sensors.getDefaultSensor(Sensor.TYPE_GYROSCOPE), v = sensors.getDefaultSensor(Sensor.TYPE_GRAVITY);
        if (v == null) v = sensors.getDefaultSensor(Sensor.TYPE_ACCELEROMETER);
        if (g != null) sensors.registerListener(this, g, 5000);
        if (v != null) sensors.registerListener(this, v, 20000);
    }
    private void release() {
        java.util.Arrays.fill(role, NONE);
        down = arrows = 0;
        zlLock = stick = false;
        knobX = knobY = 0;
        if (on) state(0, 0, 0);
        invalidate();
    }

    @Override public WindowInsets onApplyWindowInsets(WindowInsets w) {
        DisplayCutout c = w.getDisplayCutout();
        left = c == null ? 0 : c.getSafeInsetLeft();
        right = c == null ? 0 : c.getSafeInsetRight();
        safe((int) right);
        invalidate();
        return w;
    }
    private float ax(float x) { return x < 0 ? getWidth() - right + x * dp : left + x * dp; }
    private float ay(float y) { return y < 0 ? getHeight() + y * dp : y * dp; }

    // ---- the phone's motion
    @Override public void onAccuracyChanged(Sensor s, int a) { }
    @Override public void onSensorChanged(SensorEvent e) {
        float x = e.values[0], y = e.values[1], z = e.values[2], sx, sy;   // the phone's axes -> the picture's: right, up, towards the player
        switch (getDisplay() == null ? Surface.ROTATION_90 : getDisplay().getRotation()) {
            case Surface.ROTATION_90: sx = -y; sy = x; break;
            case Surface.ROTATION_270: sx = y; sy = -x; break;
            case Surface.ROTATION_180: sx = -x; sy = -y; break;
            default: sx = x; sy = y;
        }
        if (e.sensor.getType() != Sensor.TYPE_GYROSCOPE) {
            float n = (float) Math.sqrt(sx * sx + sy * sy + z * z);
            if (n > 1) { up[0] = sx / n; up[1] = sy / n; up[2] = z / n; }
            return;
        }
        long was = gyroAt;
        gyroAt = e.timestamp;
        float dt = (e.timestamp - was) * 1e-9f;
        if (was == 0 || dt <= 0 || dt > 0.1f) return;
        // turning about the vertical looks left and right however the phone is held; raising its top edge looks up
        float yaw = sx * up[0] + sy * up[1] + z * up[2], k = dt * 57.29578f;
        tilt(yaw * k, sx * k);
    }

    // ---- fingers
    @SuppressLint("ClickableViewAccessibility")
    @Override public boolean onTouchEvent(MotionEvent e) {
        int a = e.getActionMasked(), i = e.getActionIndex();
        switch (a) {
            case MotionEvent.ACTION_DOWN: case MotionEvent.ACTION_POINTER_DOWN: land(e.getPointerId(i), e.getX(i), e.getY(i)); break;
            case MotionEvent.ACTION_MOVE:
                for (int k = 0; k < e.getPointerCount(); k++) move(e.getPointerId(k), e.getX(k), e.getY(k));
                break;
            case MotionEvent.ACTION_UP: case MotionEvent.ACTION_POINTER_UP: lift(e.getPointerId(i), e.getX(i), e.getY(i)); break;
            case MotionEvent.ACTION_CANCEL: release(); return true;
            default: return true;
        }
        send();
        return true;
    }
    private void send() {
        int b = arrows;
        for (int r : role) if (r >= 0 && r < KEYS.length && KEYS[r].bit < 16) b |= 1 << KEYS[r].bit;
        if (zlLock) b |= 1 << ZL;
        if ((b & ~down) != 0) performHapticFeedback(HapticFeedbackConstants.VIRTUAL_KEY);
        if (b != down || stick) invalidate();
        down = b;
        float n = (float) Math.hypot(knobX, knobY), k = !stick || n < 0.1f ? 0 : 32767 / Math.max(1, n);
        state(b, Math.round(knobX * k), Math.round(-knobY * k));
    }
    private void land(int id, float x, float y) {
        if (id >= role.length) return;
        px[id] = x; py[id] = y;
        if (menuTouch(1, x, y)) { role[id] = F_MENU; invalidate(); return; }
        int best = NONE;
        float bestD = 1;
        for (int k = 0; k < KEYS.length; k++) {
            if (KEYS[k].bit == CHAT && !chat(0)) continue;
            // (a finger is wide: a button counts a little beyond its edge, the nearest wins)
            float d = (float) Math.hypot(x - ax(KEYS[k].x), y - ay(KEYS[k].y)) / ((KEYS[k].r + 9) * dp);
            if (d < bestD) { bestD = d; best = k; }
        }
        if (best >= 0) {
            role[id] = best;
            if (KEYS[best].bit == GEAR) { release(); menu(); return; }
            if (KEYS[best].bit == CHAT) { release(); chat(1); return; }
            if (KEYS[best].bit == ZL) {   // twice quickly: stays held (to swim with the thumb free), until the next touch
                long t = android.os.SystemClock.uptimeMillis();
                zlLock = !zlLock && t - zlTap < 300;
                zlTap = t;
            }
            return;
        }
        if (Math.hypot(x - ax(DPAD_X), y - ay(DPAD_Y)) < (DPAD_R + 8) * dp) { role[id] = F_DPAD; cross(x, y); return; }
        if (x < getWidth() * 0.44f && !stick) {
            role[id] = F_STICK;
            stick = true;
            float m = (STICK + 6) * dp;
            stickX = Math.max(left + m, x); stickY = Math.min(getHeight() - m, Math.max(m, y));
            knobX = (x - stickX) / (STICK * dp); knobY = (y - stickY) / (STICK * dp);
            return;
        }
        role[id] = F_AIM;
    }
    private void cross(float x, float y) {
        float dx = x - ax(DPAD_X), dy = y - ay(DPAD_Y);
        arrows = Math.hypot(dx, dy) < 8 * dp ? 0 : 1 << (Math.abs(dx) > Math.abs(dy) ? (dx > 0 ? RIGHT : LEFT) : (dy > 0 ? DOWN : UP));
    }
    private void move(int id, float x, float y) {
        if (id >= role.length || role[id] == NONE) return;
        float dx = x - px[id], dy = y - py[id];
        if (dx == 0 && dy == 0) return;
        px[id] = x; py[id] = y;
        int r = role[id];
        if (r == F_MENU) menuTouch(0, x, y);
        else if (r == F_DPAD) cross(x, y);
        else if (r == F_STICK) {
            float s = STICK * dp;
            knobX = (x - stickX) / s; knobY = (y - stickY) / s;
            float n = (float) Math.hypot(knobX, knobY);
            if (n > 1.35f) {   // the ring follows a finger that goes far, so that coming back answers at once
                stickX += (knobX - knobX * 1.35f / n) * s; stickY += (knobY - knobY * 1.35f / n) * s;
                knobX = (x - stickX) / s; knobY = (y - stickY) / s;
            }
        } else if (r == F_AIM || KEYS[r].aims) {
            dx /= dp; dy /= dp;
            drag(-dx * DEG_PER_DP, -dy * DEG_PER_DP * 0.8f, dx, dy);
        }
    }
    private void lift(int id, float x, float y) {
        if (id >= role.length) return;
        int r = role[id];
        role[id] = NONE;
        if (r == F_MENU) menuTouch(2, x, y);
        else if (r == F_DPAD) arrows = 0;
        else if (r == F_STICK) { stick = false; knobX = knobY = 0; invalidate(); }
    }

    // ---- the look: glass over the game, ink where a finger is
    private void disc(Canvas c, float x, float y, float r, boolean held) {
        fill.setColor(held ? 0xb0c6f432 : 0x4a120e1e);
        line.setColor(held ? 0xffc6f432 : 0x8cffffff);
        c.drawCircle(x, y, r, fill);
        c.drawCircle(x, y, r, line);
    }
    @Override protected void onDraw(Canvas c) {
        if (menuTouch(-1, 0, 0)) { postInvalidateDelayed(120); return; }   // (the settings are open: their panel is touched, nothing over it)
        for (Key k : KEYS) {
            if (k.bit == CHAT && !chat(0)) continue;
            float x = ax(k.x), y = ay(k.y), r = k.r * dp;
            boolean held = k.bit < 16 && (down >> k.bit & 1) != 0;
            disc(c, x, y, r, held);
            int ink = held ? 0xff120e1e : 0xd8ffffff;
            if (k.text != null) {
                text.setColor(ink);
                text.setTextSize(r * (k.text.length() > 1 ? 0.72f : 0.95f));
                text.getTextBounds(k.text, 0, k.text.length(), box);
                c.drawText(k.text, x, y - box.exactCenterY(), text);
            } else if (k.bit == RS) {
                fill.setColor(ink);
                c.save(); c.translate(x, y + r * 0.04f); c.scale(r * 0.56f, r * 0.56f); c.drawPath(star, fill); c.restore();
            } else if (k.bit == CHAT) {   // a speech bubble, three points
                fill.setColor(ink);
                float w = r * 0.56f, h = r * 0.4f, o = y - r * 0.08f;
                c.drawRoundRect(x - w, o - h, x + w, o + h, r * 0.22f, r * 0.22f, fill);
                Path p = new Path();
                p.moveTo(x - w * 0.6f, o + h * 0.7f); p.lineTo(x - w * 0.55f, o + h * 1.9f); p.lineTo(x + w * 0.15f, o + h * 0.8f); p.close();
                c.drawPath(p, fill);
                fill.setColor(0xff120e1e);
                for (int i = -1; i <= 1; i++) c.drawCircle(x + i * w * 0.48f, o, r * 0.085f, fill);
            } else {   // the settings: three sliders
                line.setColor(ink); fill.setColor(ink);
                for (int i = -1; i <= 1; i++) {
                    float w = r * 0.5f, ly = y + i * r * 0.36f;
                    c.drawLine(x - w, ly, x + w, ly, line);
                    c.drawCircle(x + (i == 0 ? -0.2f : 0.22f) * r, ly, r * 0.13f, fill);
                }
            }
            if (k.bit == ZL && zlLock) { line.setColor(0xffc6f432); c.drawCircle(x, y, r + 5 * dp, line); }
        }
        float x = ax(DPAD_X), y = ay(DPAD_Y), r = DPAD_R * dp;
        disc(c, x, y, r, false);
        for (int i = 0; i < 4; i++) {   // up, right, down, left
            boolean held = (arrows >> (i == 0 ? UP : i == 1 ? RIGHT : i == 2 ? DOWN : LEFT) & 1) != 0;
            fill.setColor(held ? 0xffc6f432 : 0xd8ffffff);
            c.save(); c.translate(x, y); c.rotate(i * 90);
            Path p = new Path();
            p.moveTo(0, -r * 0.78f); p.lineTo(r * 0.24f, -r * 0.42f); p.lineTo(-r * 0.24f, -r * 0.42f); p.close();
            c.drawPath(p, fill);
            c.restore();
        }
        float s = STICK * dp, bx = stick ? stickX : ax(STICK_X), by = stick ? stickY : ay(STICK_Y);
        fill.setColor(stick ? 0x50120e1e : 0x30120e1e);
        line.setColor(stick ? 0xb0ffffff : 0x50ffffff);
        c.drawCircle(bx, by, s, fill);
        c.drawCircle(bx, by, s, line);
        float n = Math.max(1, (float) Math.hypot(knobX, knobY));
        fill.setColor(stick ? 0xc0c6f432 : 0x60ffffff);
        c.drawCircle(bx + knobX / n * s, by + knobY / n * s, s * 0.42f, fill);
    }
}
