package eu.gigachad.inksplash2;

import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.content.Context;
import android.content.Intent;
import android.content.res.Configuration;
import android.webkit.CookieManager;
import java.text.DateFormat;
import java.time.Instant;
import java.util.Date;
import java.util.Locale;
import org.json.JSONArray;
import org.json.JSONException;
import org.json.JSONObject;

/**
 * What the launcher tells on the desktop (launcher/notify.cpp), told by the phone: friend requests, accepted ones, friends online,
 * an order that is ready, a Splatfest, news. The server's feed against what was seen the last time ("seen"); the texts are the
 * launcher's (build.sh takes them from its i18n.txt).
 */
final class Notes {
    static void channels(Context c) {
        c = spoken(c);
        NotificationManager m = c.getSystemService(NotificationManager.class);
        int[] names = {R.string.ntype_request, R.string.ntype_accepted, R.string.ntype_online, R.string.ntype_order, R.string.ntype_fest, R.string.ntype_news, R.string.ntype_update};
        String[] ids = {"request", "accepted", "online", "order", "fest", "news", "update"};
        for (int i = 0; i < ids.length; i++)
            m.createNotificationChannel(new NotificationChannel(ids[i], c.getString(names[i]), NotificationManager.IMPORTANCE_DEFAULT));
        m.createNotificationChannel(new NotificationChannel("receive", c.getString(R.string.get_receiving), NotificationManager.IMPORTANCE_LOW));   // (no sound: Receive)
    }

    static boolean allowed(Context c) { return c.getSystemService(NotificationManager.class).areNotificationsEnabled(); }

    /** The language of the pages: the one chosen in them, else the phone's. */
    static String lang() {
        String all = CookieManager.getInstance().getCookie(Cfg.BASE);
        if (all != null)
            for (String c : all.split(";"))
                if (c.trim().startsWith("lang=")) return c.trim().substring(5);
        Locale l = Locale.getDefault();
        switch (l.getLanguage()) {
        case "fr": return "CA".equals(l.getCountry()) ? "fr-CA" : "fr";
        case "es": return "ES".equals(l.getCountry()) || l.getCountry().isEmpty() ? "es" : "es-419";
        case "de": case "it": case "nl": case "ru": case "ja": return l.getLanguage();
        case "en": return "US".equals(l.getCountry()) || "CA".equals(l.getCountry()) || l.getCountry().isEmpty() ? "en-US" : "en-GB";
        default: return "en-US";
        }
    }
    static Context spoken(Context c) {
        Configuration f = new Configuration(c.getResources().getConfiguration());
        f.setLocale(Locale.forLanguageTag(lang()));
        return c.createConfigurationContext(f);
    }

    static void tell(Context c, String type, String tag, String title, String text, String page) {
        if (!App.on("note_" + type) || !allowed(c)) return;
        Intent open = new Intent(c, MainActivity.class).setAction("page:" + page).putExtra("page", page).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
        PendingIntent p = PendingIntent.getActivity(c, tag.hashCode(), open, PendingIntent.FLAG_IMMUTABLE | PendingIntent.FLAG_UPDATE_CURRENT);
        Notification n = new Notification.Builder(c, type).setSmallIcon(R.drawable.note).setColor(c.getColor(R.color.ink)).setContentTitle(title).setContentText(text)
                .setStyle(new Notification.BigTextStyle().bigText(text)).setContentIntent(p).setAutoCancel(true).setShowWhen(true).build();
        c.getSystemService(NotificationManager.class).notify(tag, 1, n);
    }

    private static Date time(JSONObject o, String k) {
        try { return Date.from(Instant.parse(o.optString(k))); } catch (Exception e) { return new Date(); }
    }

    static synchronized void check(Context c) throws Exception {
        Context t = spoken(c);
        String cr = Account.credential(), lang = lang();
        Net.Answer a = Net.ask("GET", "/api/app/feed?lang=" + lang, cr);
        if (a.code != 200) return;
        JSONObject f = a.json, was;
        try { was = new JSONObject(App.kept().getString("seen", "{}")); } catch (JSONException e) { was = new JSONObject(); }
        JSONObject now = new JSONObject();
        boolean first = !was.has("news");

        JSONObject fr = f.optJSONObject("friends");
        if (fr != null) {
            JSONObject wasIn = map(was, "in"), wasFriends = map(was, "friends"), in = new JSONObject(), friends = new JSONObject();
            boolean known = was.has("friends");
            JSONArray l = fr.optJSONArray("incoming");
            for (int i = 0; l != null && i < l.length(); i++) {
                JSONObject p = l.getJSONObject(i);
                String id = p.optString("pid");
                in.put(id, 1);
                if (!wasIn.has(id)) tell(c, "request", "request-" + id, t.getString(R.string.note_request, p.optString("name")), t.getString(R.string.note_request_h), "/amis");
            }
            l = fr.optJSONArray("friends");
            for (int i = 0; l != null && i < l.length(); i++) {
                JSONObject p = l.getJSONObject(i);
                String id = p.optString("pid");
                int on = p.optString("status", "offline").equals("offline") ? 0 : 1;
                friends.put(id, on);
                if (known && !wasFriends.has(id) && !wasIn.has(id))   // (a request I sent, not one I accepted)
                    tell(c, "accepted", "accepted-" + id, t.getString(R.string.note_accepted, p.optString("name")), t.getString(R.string.note_accepted_h), "/profil/" + id);
                if (on == 1 && wasFriends.has(id) && wasFriends.optInt(id) == 0) tell(c, "online", "online-" + id, t.getString(R.string.note_online, p.optString("name")), t.getString(R.string.app_name), "/profil/" + id);
                if (on == 0) c.getSystemService(NotificationManager.class).cancel("online-" + id, 1);
            }
            for (java.util.Iterator<String> k = wasIn.keys(); k.hasNext(); ) {   // (answered elsewhere)
                String id = k.next();
                if (!in.has(id)) c.getSystemService(NotificationManager.class).cancel("request-" + id, 1);
            }
            now.put("in", in).put("friends", friends);
            JSONObject o = f.optJSONObject("order");
            String order = o == null ? "" : o.optInt("kind") + "/" + o.optLong("id") + "@" + o.optString("at");
            if (known && !order.isEmpty() && !order.equals(was.optString("order"))) {
                String[] tables = {"gear_head", "gear_clothes", "gear_shoes"};
                JSONObject names = Net.ask("GET", "/api/app/names?lang=" + lang, cr).json.optJSONObject("names");
                JSONObject of = names == null ? null : names.optJSONObject(tables[Math.max(0, Math.min(2, o.optInt("kind")))]);
                String gear = of == null ? "" : of.optString(String.valueOf(o.optLong("id")));
                tell(c, "order", "order", t.getString(R.string.ntype_order), gear.isEmpty() ? t.getString(R.string.ntype_order_h) : t.getString(R.string.note_order_h, gear), "/profil");
            }
            now.put("order", order);
        }

        JSONObject x = f.optJSONObject("fest");
        if (x != null) {
            String st = x.optString("state"), k = x.optLong("id") + ":" + st;
            JSONArray teams = x.optJSONArray("teams");
            boolean soon = st.equals("announced"), runs = st.equals("running");
            if (!first && !k.equals(was.optString("fest")) && teams != null && teams.length() >= 2 && (soon || runs || st.equals("results"))) {
                DateFormat d = DateFormat.getDateTimeInstance(DateFormat.MEDIUM, DateFormat.SHORT, t.getResources().getConfiguration().getLocales().get(0));
                String when = soon || runs ? d.format(time(x, "start")) + " – " + d.format(time(x, "end")) : t.getString(R.string.app_name);
                tell(c, "fest", "fest", t.getString(soon ? R.string.note_fest_soon : runs ? R.string.note_fest_on : R.string.note_fest_over, teams.optString(0) + " VS " + teams.optString(1)), when, "/festival");
            }
            now.put("fest", k);
        } else now.put("fest", was.optString("fest"));

        long last = was.optLong("news", 0);
        JSONArray news = f.optJSONArray("news");
        for (int i = 0; news != null && i < news.length(); i++) {
            JSONObject n = news.getJSONObject(i);
            long id = n.optLong("id");
            if (!first && id > was.optLong("news")) tell(c, "news", "news-" + id, n.optString("title"), n.optString("text"), "/");
            last = Math.max(last, id);
        }
        now.put("news", last);
        if (cr.equals(Account.credential())) App.kept().edit().putString("seen", now.toString()).apply();   // (not another account meanwhile)
    }

    private static JSONObject map(JSONObject o, String k) {
        JSONObject m = o.optJSONObject(k);
        return m == null ? new JSONObject() : m;
    }
}
