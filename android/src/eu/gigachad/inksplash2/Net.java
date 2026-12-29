package eu.gigachad.inksplash2;

import java.io.ByteArrayOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.net.HttpURLConnection;
import java.net.URL;
import java.nio.charset.StandardCharsets;
import java.util.List;
import java.util.Map;
import org.json.JSONException;
import org.json.JSONObject;

/** Requests to the server, outside the pages. */
final class Net {
    static final class Answer {
        int code;
        JSONObject json = new JSONObject();
        String cookie = "";   // (the website's session, POST /api/app/session)
        byte[] body = new byte[0];
    }

    /** One of our own pages (the only ones the app shows itself). */
    static boolean ours(String url) { return url != null && (url.equals(Cfg.BASE) || url.startsWith(Cfg.BASE + "/")); }

    static Answer ask(String method, String path, String credential) throws IOException { return ask(method, path, credential, null); }
    /** `send`: the body; `heads`: name, value, name, value... */
    static Answer ask(String method, String path, String credential, byte[] send, String... heads) throws IOException {
        HttpURLConnection c = (HttpURLConnection) new URL(Cfg.BASE + path).openConnection();
        try {
            c.setRequestMethod(method);
            c.setInstanceFollowRedirects(false);   // (the credential goes to our server and nowhere else)
            c.setConnectTimeout(10000);
            c.setReadTimeout(20000);
            c.setRequestProperty("User-Agent", Cfg.AGENT);
            if (credential != null && !credential.isEmpty()) c.setRequestProperty("X-Inksplash-Credential", credential);
            for (int i = 0; i + 1 < heads.length; i += 2) c.setRequestProperty(heads[i], heads[i + 1]);
            if (method.equals("POST") || method.equals("PUT")) {
                c.setDoOutput(true);
                c.setFixedLengthStreamingMode(send == null ? 0 : send.length);
                try (OutputStream o = c.getOutputStream()) { if (send != null) o.write(send); }
            }
            Answer a = new Answer();
            a.code = c.getResponseCode();
            for (Map.Entry<String, List<String>> h : c.getHeaderFields().entrySet())
                if ("Set-Cookie".equalsIgnoreCase(h.getKey()))
                    for (String v : h.getValue())
                        if (v.startsWith("isw=")) a.cookie = v;
            InputStream in = a.code < 400 ? c.getInputStream() : c.getErrorStream();
            if (in == null) return a;
            ByteArrayOutputStream o = new ByteArrayOutputStream();
            byte[] b = new byte[16384];
            for (int n; (n = in.read(b)) > 0; ) {
                if (o.size() > 64 << 20) throw new IOException("too long");
                o.write(b, 0, n);
            }
            in.close();
            a.body = o.toByteArray();
            String type = c.getContentType();
            if (type != null && type.contains("json"))
                try { a.json = new JSONObject(new String(a.body, StandardCharsets.UTF_8)); } catch (JSONException e) { /* (not an object) */ }
            return a;
        } finally {
            c.disconnect();
        }
    }
}
