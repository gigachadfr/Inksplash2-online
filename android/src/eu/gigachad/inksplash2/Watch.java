package eu.gigachad.inksplash2;

import android.app.job.JobInfo;
import android.app.job.JobParameters;
import android.app.job.JobScheduler;
import android.app.job.JobService;
import android.content.ComponentName;
import android.content.Context;

/** Every quarter of an hour (the shortest Android allows; later when the phone saves its battery): is there something to tell? */
public class Watch extends JobService {
    private static final int ID = 1;

    static void plan(Context c) {
        JobScheduler s = c.getSystemService(JobScheduler.class);
        if (s.getPendingJob(ID) != null) return;
        s.schedule(new JobInfo.Builder(ID, new ComponentName(c, Watch.class)).setPeriodic(15 * 60000L)
                .setRequiredNetworkType(JobInfo.NETWORK_TYPE_ANY).setPersisted(true).build());
    }

    @Override public boolean onStartJob(JobParameters p) {
        new Thread(() -> {
            try { Notes.check(this); } catch (Exception e) { /* (no network, or the server restarts: next time) */ }
            if (App.kept().getLong("played", 0) != 0 && !Game.running(this) && Save.sync(this).is <= Save.OUT) App.kept().edit().remove("played").apply();   // (a game nobody came back from)
            Update.check(getApplicationContext(), false);
            Update.quiet(getApplicationContext());
            jobFinished(p, false);
        }, "watch").start();
        return true;
    }
    @Override public boolean onStopJob(JobParameters p) { return false; }
}
