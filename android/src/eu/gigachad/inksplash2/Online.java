package eu.gigachad.inksplash2;

import android.content.Context;
import android.util.Log;
import java.io.File;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.util.Iterator;
import org.json.JSONObject;

/**
 * Before an online game, what inksplash2-login does on a PC: a fresh token for the account (account.txt, read by the game), the way to
 * the server (online.env) and the schedules (bcat/). In the app's own storage: the token is the account.
 */
final class Online {
    static File dir(Context c) { File d = new File(c.getFilesDir(), "online"); d.mkdirs(); return d; }

    /** 1: ready; 0: the server cannot be reached; -1: the account has to sign in again. */
    static int prepare(Context c) {
        String cr = Account.credential();
        if (cr.isEmpty()) return -1;
        try {
            JSONObject q = new JSONObject();
            q.put("credential", cr);
            Net.Answer a = Net.ask("POST", "/api/token", null, q.toString().getBytes(StandardCharsets.UTF_8), "Content-Type", "application/json");
            String token = a.json.optString("account_file");
            if (a.code == 401) return -1;
            if (a.code != 200 || token.isEmpty()) throw new IOException("token " + a.code);
            write(new File(dir(c), "account.txt"), token.getBytes(StandardCharsets.UTF_8));

            a = Net.ask("GET", "/api/config", null);
            if (a.code != 200) throw new IOException("config " + a.code);
            String host = new java.net.URL(Cfg.BASE).getHost(), ip = a.json.optString("client_ip");
            StringBuilder e = new StringBuilder("INKSPLASH_SERVER_IP=" + host + "\n");
            if (a.json.optBoolean("proxy")) {   // (the game connects by name, checks the certificate, finds its own public address: hle_net.cpp)
                e.append("INKSPLASH_SERVER_HOST=").append(host).append("\nINKSPLASH_NATCHECK=local\n");
                if (ip.matches("\\d{1,3}(\\.\\d{1,3}){3}")) e.append("INKSPLASH_PUBLIC_IP=").append(ip).append('\n');
            }
            write(new File(dir(c), "online.env"), e.toString().getBytes(StandardCharsets.UTF_8));
        } catch (Exception e) {
            Log.w("inksplash", "online: " + e);
            return 0;
        }
        try { schedules(c); } catch (Exception e) { Log.w("inksplash", "schedules: " + e); }   // (the last ones do)
        return 1;
    }

    private static void schedules(Context c) throws IOException {
        JSONObject files = Net.ask("GET", "/api/bcat", null).json.optJSONObject("files");
        if (files == null) return;
        File root = new File(dir(c), "bcat");
        for (Iterator<String> i = files.keys(); i.hasNext(); ) {
            String f = i.next(), sha = files.optString(f);
            if (!f.matches("[A-Za-z0-9_-][A-Za-z0-9._-]*/[A-Za-z0-9_-][A-Za-z0-9._-]*")) continue;
            File to = new File(root, f);
            if (to.exists() && Pack.sha(Files.readAllBytes(to.toPath())).equals(sha)) continue;
            Net.Answer a = Net.ask("GET", "/bcat/" + f, null);
            if (a.code != 200 || !Pack.sha(a.body).equals(sha)) throw new IOException(f + " " + a.code);
            to.getParentFile().mkdirs();
            write(to, a.body);
        }
    }

    /** All of it or nothing: a file cut by a flat battery would be worse than the old one. */
    static void write(File to, byte[] b) throws IOException {
        File part = new File(to.getPath() + ".part");
        try (java.io.FileOutputStream o = new java.io.FileOutputStream(part)) { o.write(b); o.getFD().sync(); }
        if (!part.renameTo(to)) throw new IOException("rename " + to.getName());
    }
}
