package eu.gigachad.inksplash2;

import android.app.Activity;
import android.app.Dialog;
import android.graphics.Color;
import android.graphics.Typeface;
import android.graphics.drawable.ColorDrawable;
import android.graphics.drawable.Drawable;
import android.graphics.drawable.GradientDrawable;
import android.graphics.drawable.RippleDrawable;
import android.content.res.ColorStateList;
import android.text.SpannableString;
import android.text.style.ForegroundColorSpan;
import android.text.style.RelativeSizeSpan;
import android.text.style.StyleSpan;
import android.view.Gravity;
import android.view.ViewGroup;
import android.view.Window;
import android.view.WindowManager;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;
import java.util.function.IntConsumer;

/** A question in the launcher's look: a title, a text, and one button for each answer (a second line in it is smaller). */
final class Ask {
    private static Dialog now;
    static boolean open() { return now != null && now.isShowing(); }

    /** `main`: the answer in the ink's colours (-1: none). `none`: closed without an answer. */
    static Dialog show(Activity a, String title, String text, String[] answers, int main, IntConsumer pick, Runnable none) {
        float d = a.getResources().getDisplayMetrics().density;
        Dialog w = new Dialog(a);
        w.requestWindowFeature(Window.FEATURE_NO_TITLE);
        LinearLayout l = new LinearLayout(a);
        l.setOrientation(LinearLayout.VERTICAL);
        int p = Math.round(22 * d);
        l.setPadding(p, Math.round(18 * d), p, p);
        if (title != null) l.addView(line(a, title, 21, Typeface.BOLD, Color.WHITE));
        if (text != null) l.addView(line(a, text, 15, Typeface.NORMAL, 0xffb3a8c9));
        for (int i = 0; i < answers.length; i++) {
            int k = i, cut = answers[i].indexOf('\n'), colour = i == main ? 0xff150c26 : Color.WHITE;
            SpannableString s = new SpannableString(answers[i]);
            s.setSpan(new StyleSpan(Typeface.BOLD), 0, cut < 0 ? s.length() : cut, 0);
            if (cut >= 0) {
                s.setSpan(new RelativeSizeSpan(0.82f), cut, s.length(), 0);
                s.setSpan(new ForegroundColorSpan(i == main ? 0xff2d3b1d : 0xffb3a8c9), cut, s.length(), 0);
            }
            TextView b = line(a, s, 16, Typeface.NORMAL, colour);
            b.setPadding(Math.round(18 * d), Math.round(12 * d), Math.round(18 * d), Math.round(12 * d));
            b.setMinHeight(Math.round(48 * d));
            b.setGravity(Gravity.CENTER_VERTICAL);
            Drawable g = shape(i == main ? new int[] {0xffc6f432, 0xff45ed8c} : new int[] {0xff33264f, 0xff33264f}, 15 * d, 0, 0);
            b.setBackground(new RippleDrawable(ColorStateList.valueOf(0x40ffffff), g, null));
            b.setOnClickListener(v -> { w.setOnCancelListener(null); w.dismiss(); pick.accept(k); });
            ((LinearLayout.LayoutParams) b.getLayoutParams()).topMargin = Math.round((i > 0 ? 9 : title != null || text != null ? 14 : 0) * d);
            l.addView(b);
        }
        ScrollView r = new ScrollView(a);   // (sideways, a phone is low)
        r.setVerticalScrollBarEnabled(false);
        r.addView(l);
        r.setBackground(shape(new int[] {0xff251a3d, 0xff1c1330}, 24 * d, Math.round(d), 0x2bffffff));
        w.setContentView(r);
        if (none != null) w.setOnCancelListener(x -> none.run());
        Window v = w.getWindow();
        v.setBackgroundDrawable(new ColorDrawable(Color.TRANSPARENT));
        v.addFlags(WindowManager.LayoutParams.FLAG_DIM_BEHIND);
        v.setDimAmount(0.6f);
        w.show();
        now = w;
        v.setLayout(Math.min(Math.round(420 * d), a.getResources().getDisplayMetrics().widthPixels - Math.round(32 * d)), ViewGroup.LayoutParams.WRAP_CONTENT);
        return w;
    }
    private static TextView line(Activity a, CharSequence s, float size, int style, int colour) {
        TextView t = new TextView(a);
        t.setText(s);
        t.setTextSize(size);
        t.setTypeface(Typeface.create("sans-serif", style));
        t.setTextColor(colour);
        LinearLayout.LayoutParams p = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        p.topMargin = Math.round(4 * a.getResources().getDisplayMetrics().density);
        t.setLayoutParams(p);
        return t;
    }
    private static GradientDrawable shape(int[] colours, float round, int edge, int edgeColour) {
        GradientDrawable g = new GradientDrawable(GradientDrawable.Orientation.LEFT_RIGHT, colours);
        g.setCornerRadius(round);
        if (edge > 0) g.setStroke(edge, edgeColour);
        return g;
    }
}
