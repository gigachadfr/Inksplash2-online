package eu.gigachad.inksplash2;

import android.content.SharedPreferences;
import android.net.Uri;
import android.security.keystore.KeyGenParameterSpec;
import android.security.keystore.KeyProperties;
import android.util.Base64;
import android.util.Log;
import android.webkit.CookieManager;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.security.KeyStore;
import javax.crypto.Cipher;
import javax.crypto.KeyGenerator;
import javax.crypto.SecretKey;
import javax.crypto.spec.GCMParameterSpec;

/**
 * The player's account. The app signs in like the launcher: a code of the server's, the sign-in with Discord in the browser, and a
 * credential in return. The credential stays in the phone, ciphered with a key the phone never gives out (Android Keystore); the
 * pages get the website's own session from it (POST /api/app/session). Never call these on the main thread, except the short ones.
 */
final class Account {
    private static final String KEY = "account";

    private static SecretKey key() throws Exception {
        KeyStore s = KeyStore.getInstance("AndroidKeyStore");
        s.load(null);
        SecretKey k = (SecretKey) s.getKey(KEY, null);
        if (k != null) return k;
        KeyGenerator g = KeyGenerator.getInstance(KeyProperties.KEY_ALGORITHM_AES, "AndroidKeyStore");
        g.init(new KeyGenParameterSpec.Builder(KEY, KeyProperties.PURPOSE_ENCRYPT | KeyProperties.PURPOSE_DECRYPT)
                .setBlockModes(KeyProperties.BLOCK_MODE_GCM).setEncryptionPaddings(KeyProperties.ENCRYPTION_PADDING_NONE).setKeySize(256).build());
        return g.generateKey();
    }

    static synchronized String credential() {
        String v = App.kept().getString("account", "");
        if (v.isEmpty()) return "";
        try {
            byte[] b = Base64.decode(v, Base64.NO_WRAP);
            Cipher c = Cipher.getInstance("AES/GCM/NoPadding");
            c.init(Cipher.DECRYPT_MODE, key(), new GCMParameterSpec(128, b, 0, 12));
            return new String(c.doFinal(b, 12, b.length - 12), StandardCharsets.UTF_8);
        } catch (Exception e) {   // (the phone lost its key: signed out)
            Log.w("inksplash", "account: " + e.getClass().getSimpleName());
            App.kept().edit().remove("account").apply();
            return "";
        }
    }

    private static synchronized void keep(String credential) throws Exception {
        Cipher c = Cipher.getInstance("AES/GCM/NoPadding");
        c.init(Cipher.ENCRYPT_MODE, key());
        byte[] iv = c.getIV(), x = c.doFinal(credential.getBytes(StandardCharsets.UTF_8)), b = new byte[iv.length + x.length];
        if (iv.length != 12) throw new IllegalStateException("iv");
        System.arraycopy(iv, 0, b, 0, 12);
        System.arraycopy(x, 0, b, 12, x.length);
        App.kept().edit().putString("account", Base64.encodeToString(b, Base64.NO_WRAP)).apply();
    }

    static synchronized void forget() {
        App.kept().edit().remove("account").remove("seen").remove("device").apply();
    }

    // ---- the pages' session

    /** The session the pages have: when it ends (Unix seconds), 0 without one. */
    private static long sessionEnds() {
        String all = CookieManager.getInstance().getCookie(Cfg.BASE);
        if (all == null) return 0;
        for (String c : all.split(";")) {
            c = c.trim();
            if (!c.startsWith("isw=")) continue;
            String[] p = c.substring(4).split("\\.");
            try { return p.length == 3 ? Long.parseLong(p[1]) : 0; } catch (NumberFormatException e) { return 0; }
        }
        return 0;
    }

    static boolean needsSession() { return !App.kept().getString("account", "").isEmpty() && sessionEnds() < System.currentTimeMillis() / 1000 + 10 * 86400; }

    /** Gives the pages a session. False: the account has to sign in again. */
    static boolean session() throws IOException {
        String cr = credential();
        if (cr.isEmpty()) return false;
        Net.Answer a = Net.ask("POST", "/api/app/session", cr);
        if (a.code == 401) {
            forget();
            return false;
        }
        if (a.code != 200 || a.cookie.isEmpty()) throw new IOException("session " + a.code);
        CookieManager.getInstance().setCookie(Cfg.BASE, a.cookie);
        CookieManager.getInstance().flush();
        return true;
    }

    // ---- signing in

    /** Asks for a sign-in: the address to open in the browser. What to show afterwards is kept: Android may close the app meanwhile. */
    static String begin(String next) throws IOException {
        Net.Answer a = Net.ask("POST", "/api/device", null);
        String code = a.json.optString("code"), url = a.json.optString("start_url", a.json.optString("login_url"));
        if (a.code != 200 || code.isEmpty()) throw new IOException("device " + a.code);
        String path = Uri.parse(url).getEncodedPath() + "?" + Uri.parse(url).getEncodedQuery();
        App.kept().edit().putString("device", code).putLong("device_at", System.currentTimeMillis()).putString("next", next).apply();
        return Cfg.BASE + path;   // (our server, whatever name it gives itself)
    }

    static boolean waiting() {
        SharedPreferences k = App.kept();
        return !k.getString("device", "").isEmpty() && System.currentTimeMillis() - k.getLong("device_at", 0) < 14 * 60000;
    }
    static void stopWaiting() { App.kept().edit().remove("device").apply(); }

    /** Has the player finished in the browser? True once, with the account kept and the pages' session ready. */
    static boolean finished() throws Exception {
        String code = App.kept().getString("device", "");
        if (code.isEmpty()) return false;
        Net.Answer a = Net.ask("GET", "/api/device/" + Uri.encode(code), null);
        if (a.code == 404) {
            stopWaiting();
            return false;
        }
        String cr = a.json.optString("credential");
        if (a.code != 200 || cr.isEmpty()) return false;
        keep(cr);
        App.kept().edit().remove("device").remove("seen").apply();
        session();
        return true;
    }
}
