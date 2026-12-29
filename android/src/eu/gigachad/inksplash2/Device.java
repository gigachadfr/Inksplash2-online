package eu.gigachad.inksplash2;

import android.app.Activity;
import android.app.ActivityManager;
import android.content.pm.FeatureInfo;
import android.content.pm.PackageInfo;
import android.content.pm.PackageManager;
import android.opengl.EGL14;
import android.opengl.EGLConfig;
import android.opengl.EGLContext;
import android.opengl.EGLDisplay;
import android.opengl.EGLSurface;
import android.opengl.GLES20;
import android.os.Build;
import android.os.StatFs;
import android.view.Display;
import android.webkit.WebView;
import java.io.File;
import java.nio.file.Files;
import java.util.List;
import java.util.Locale;
import org.json.JSONException;
import org.json.JSONObject;

/** What the phone is, for the settings page: what matters to the game. Shown, never sent. */
final class Device {
    private static String gpu;

    /** The graphics chip's name: OpenGL says it, once something can be drawn. */
    private static synchronized String gpu() {
        if (gpu != null) return gpu;
        gpu = "";
        EGLDisplay d = EGL14.eglGetDisplay(EGL14.EGL_DEFAULT_DISPLAY);
        int[] v = new int[2], n = new int[1];
        if (d == EGL14.EGL_NO_DISPLAY || !EGL14.eglInitialize(d, v, 0, v, 1)) return gpu;
        EGLConfig[] c = new EGLConfig[1];
        EGL14.eglChooseConfig(d, new int[] {EGL14.EGL_RENDERABLE_TYPE, EGL14.EGL_OPENGL_ES2_BIT, EGL14.EGL_SURFACE_TYPE, EGL14.EGL_PBUFFER_BIT, EGL14.EGL_NONE}, 0, c, 0, 1, n, 0);
        if (n[0] > 0) {
            EGLContext x = EGL14.eglCreateContext(d, c[0], EGL14.EGL_NO_CONTEXT, new int[] {EGL14.EGL_CONTEXT_CLIENT_VERSION, 2, EGL14.EGL_NONE}, 0);
            EGLSurface s = EGL14.eglCreatePbufferSurface(d, c[0], new int[] {EGL14.EGL_WIDTH, 1, EGL14.EGL_HEIGHT, 1, EGL14.EGL_NONE}, 0);
            if (EGL14.eglMakeCurrent(d, s, s, x)) {
                String r = GLES20.glGetString(GLES20.GL_RENDERER);
                gpu = r == null ? "" : r;
                EGL14.eglMakeCurrent(d, EGL14.EGL_NO_SURFACE, EGL14.EGL_NO_SURFACE, EGL14.EGL_NO_CONTEXT);
            }
            EGL14.eglDestroySurface(d, s);
            EGL14.eglDestroyContext(d, x);
        }
        return gpu;   // (the display stays: the pages draw with it)
    }

    private static String vulkan(Activity a) {
        for (FeatureInfo f : a.getPackageManager().getSystemAvailableFeatures())
            if (PackageManager.FEATURE_VULKAN_HARDWARE_VERSION.equals(f.name)) return "Vulkan " + (f.version >> 22) + "." + (f.version >> 12 & 0x3ff) + "." + (f.version & 0xfff);
        return "";
    }

    private static String cpu() {
        String name = Build.VERSION.SDK_INT >= 31 ? (Build.SOC_MANUFACTURER + " " + Build.SOC_MODEL).replace(Build.UNKNOWN, "").trim() : "";
        if (name.isEmpty() && !Build.UNKNOWN.equals(Build.HARDWARE)) name = Build.HARDWARE;
        StringBuilder s = new StringBuilder(name).append(name.isEmpty() ? "" : " · ").append(Runtime.getRuntime().availableProcessors()).append(" × ").append(Build.SUPPORTED_ABIS[0]);
        try {   // the fastest core
            long top = 0;
            for (int i = 0; i < Runtime.getRuntime().availableProcessors(); i++) {
                List<String> l = Files.readAllLines(new File("/sys/devices/system/cpu/cpu" + i + "/cpufreq/cpuinfo_max_freq").toPath());
                top = Math.max(top, Long.parseLong(l.get(0).trim()));
            }
            s.append(String.format(Locale.ROOT, " · %.1f GHz", top / 1e6));
        } catch (Exception e) { /* (hidden on some phones) */ }
        return s.toString();
    }

    private static String joined(String a, String b) { return a.isEmpty() ? b : b.isEmpty() ? a : a + " · " + b; }
    private static String gb(long b) { return String.format(Locale.ROOT, "%.1f GB", b / 1e9); }

    static String json(Activity a) {
        JSONObject o = new JSONObject();
        try {
            String maker = Build.MANUFACTURER.isEmpty() ? "" : Build.MANUFACTURER.substring(0, 1).toUpperCase(Locale.ROOT) + Build.MANUFACTURER.substring(1);
            ActivityManager.MemoryInfo m = new ActivityManager.MemoryInfo();
            a.getSystemService(ActivityManager.class).getMemoryInfo(m);
            StatFs f = new StatFs(a.getFilesDir().getPath());
            Display d = Build.VERSION.SDK_INT >= 30 ? a.getDisplay() : a.getWindowManager().getDefaultDisplay();
            Display.Mode mode = d.getMode();
            float hz = 0;
            for (Display.Mode x : d.getSupportedModes()) hz = Math.max(hz, x.getRefreshRate());
            PackageInfo web = WebView.getCurrentWebViewPackage();
            o.put("model", maker + " " + Build.MODEL).put("system", "Android " + Build.VERSION.RELEASE + " (API " + Build.VERSION.SDK_INT + ")").put("cpu", cpu())
                    .put("gpu", joined(gpu(), vulkan(a))).put("ram", gb(m.totalMem)).put("disk", gb(f.getAvailableBytes()))
                    .put("screen", mode.getPhysicalWidth() + " × " + mode.getPhysicalHeight() + " · " + Math.round(hz) + " Hz")
                    .put("app", Cfg.VERSION + (web == null ? "" : " · WebView " + web.versionName.split("\\.")[0]));
        } catch (JSONException e) { /* (never with these) */ }
        return o.toString();
    }
}
