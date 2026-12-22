package org.psprecomp.game;

import android.app.Activity;
import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.app.job.JobInfo;
import android.app.job.JobParameters;
import android.app.job.JobScheduler;
import android.app.job.JobService;
import android.content.ComponentName;
import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;
import android.content.pm.PackageManager;
import android.os.Build;
import android.os.PersistableBundle;

import org.json.JSONObject;
import org.libsdl.app.SDLActivity;

import java.io.BufferedReader;
import java.io.File;
import java.io.FileInputStream;
import java.io.InputStream;
import java.io.InputStreamReader;
import java.io.OutputStream;
import java.net.HttpURLConnection;
import java.net.URL;

/** Rank-change notifications while the game is closed (issue #179, tools/spectate_server/PROTOCOL_V2.md D.6). Only
 * our server is contacted; the token is never logged. runtime/src/psp_rank_notify.cpp calls the static methods
 * through JNI. A JobScheduler periodic job polls GET <base>/api/my/rank with the token from <game dir>/spectate.key
 * and posts a notification for the changes the server says to (summary.notify). Test aid: <game dir>/rank_fake.json is
 * used as the server's answer and removed. */
public class RankJob extends JobService {
    private static final int JOB_PERIODIC = 0x5A01, JOB_NOW = 0x5A02;
    private static final String CHANNEL = "ranking", PREFS = "rank_job";
    private volatile Thread worker;

    /** "ok", or a short reason. Asks for POST_NOTIFICATIONS once (Android 13+). */
    public static String requestPermission(String a, String b, boolean c) {
        try {
            final Activity act = (Activity) SDLActivity.getContext();
            if (act == null || Build.VERSION.SDK_INT < 33) return "ok";
            if (act.checkSelfPermission("android.permission.POST_NOTIFICATIONS") == PackageManager.PERMISSION_GRANTED) return "ok";
            // ask every time the setting is switched on (never remembered as "asked": a dialog that was lost, or dismissed once, used to block the request for good); once Android
            // has recorded a permanent denial it shows nothing and the answer below tells where to allow it
            SharedPreferences sp = act.getSharedPreferences(PREFS, MODE_PRIVATE);
            final boolean denied = sp.getBoolean("denied_once", false) && !act.shouldShowRequestPermissionRationale("android.permission.POST_NOTIFICATIONS");
            sp.edit().putBoolean("denied_once", true).apply();
            act.runOnUiThread(new Runnable() { @Override public void run() { act.requestPermissions(new String[]{"android.permission.POST_NOTIFICATIONS"}, 0x5A03); } });
            if (denied) return "notifications are blocked: allow them in the Android app settings";
            return "ok";
        } catch (Throwable t) { return "permission request failed"; }
    }

    /** Schedules (on) or cancels (off) the periodic job; on = also one check soon. Returns "ok" or a reason. */
    public static String setEnabled(String base, String dir, boolean on) {
        try {
            Context ctx = SDLActivity.getContext();
            JobScheduler js = (JobScheduler) ctx.getSystemService(Context.JOB_SCHEDULER_SERVICE);
            if (js == null) return "no job scheduler";
            if (!on) { js.cancel(JOB_PERIODIC); js.cancel(JOB_NOW); return "ok"; }
            PersistableBundle ex = new PersistableBundle();
            ex.putString("base", base); ex.putString("dir", dir);
            ComponentName cn = new ComponentName(ctx, RankJob.class);
            JobInfo.Builder p = new JobInfo.Builder(JOB_PERIODIC, cn).setExtras(ex).setPersisted(true)
                .setRequiredNetworkType(JobInfo.NETWORK_TYPE_ANY).setRequiresDeviceIdle(false).setRequiresCharging(false);
            if (Build.VERSION.SDK_INT >= 24) p.setPeriodic(20L * 60000L, 10L * 60000L); else p.setPeriodic(20L * 60000L);   // every ~20 min (15 to 30 with the flex window)
            if (js.schedule(p.build()) != JobScheduler.RESULT_SUCCESS) return "could not schedule the rank job";
            js.schedule(new JobInfo.Builder(JOB_NOW, cn).setExtras(ex).setMinimumLatency(1000).setOverrideDeadline(60000).setRequiredNetworkType(JobInfo.NETWORK_TYPE_ANY).build());
            return "ok";
        } catch (Throwable t) { return "rank job: " + t.getClass().getSimpleName(); }
    }

    @Override public boolean onStartJob(final JobParameters params) {
        final PersistableBundle ex = params.getExtras();
        worker = new Thread(new Runnable() {
            @Override public void run() {
                try { poll(RankJob.this, ex.getString("base", ""), ex.getString("dir", "")); } catch (Throwable t) { android.util.Log.w("psprecomp", "rank job: " + t.getClass().getSimpleName()); }
                jobFinished(params, false);
            }
        });
        worker.start();
        return true;
    }

    @Override public boolean onStopJob(JobParameters params) { return true; }   // retried by the scheduler

    // ------------------------------------------------------------------------------------------------------------------------------------------
    static void poll(Context ctx, String base, String dir) throws Exception {
        File fake = new File(dir, "rank_fake.json");
        String body; String id = "", tok = "";
        if (fake.exists()) {
            body = readAll(new FileInputStream(fake)); fake.delete();
        } else {
            File alive = new File(dir, "rank_game_alive");   // the game itself is running: it shows the news in the game
            if (alive.exists() && System.currentTimeMillis() - alive.lastModified() < 90000) return;
            String key = readAll(new FileInputStream(new File(dir, "spectate.key")));
            JSONObject k = new JSONObject(key); id = k.getString("id"); tok = k.getString("token");
            if (base.isEmpty()) return;
            HttpURLConnection c = open(base + "/api/my/rank", "GET", id, tok);
            if (c.getResponseCode() != 200) { android.util.Log.w("psprecomp", "rank job: HTTP " + c.getResponseCode()); return; }
            body = readAll(c.getInputStream());
        }
        JSONObject j = new JSONObject(body);
        JSONObject sm = j.optJSONObject("summary");
        if (sm == null) return;
        if (sm.optBoolean("notify", false)) {
            if (!post(ctx, sm)) return;                                  // not allowed to post (permission): keep the event for a later try
        }
        if (!id.isEmpty()) {                                              // told or filtered: acknowledge
            HttpURLConnection a = open(base + "/api/my/rank/ack", "POST", id, tok);
            a.setDoOutput(true); a.setRequestProperty("Content-Type", "application/json");
            OutputStream os = a.getOutputStream(); os.write(("{\"upto\":" + j.optInt("seq", 0) + "}").getBytes("UTF-8")); os.close();
            a.getResponseCode();
        }
    }

    static HttpURLConnection open(String url, String method, String id, String tok) throws Exception {
        HttpURLConnection c = (HttpURLConnection) new URL(url).openConnection();
        c.setRequestMethod(method); c.setConnectTimeout(10000); c.setReadTimeout(10000);
        c.setRequestProperty("X-Spectate-Publisher", id); c.setRequestProperty("X-Spectate-Token", tok);
        return c;
    }

    static String readAll(InputStream in) throws Exception {
        BufferedReader r = new BufferedReader(new InputStreamReader(in, "UTF-8")); StringBuilder sb = new StringBuilder(); String l;
        while ((l = r.readLine()) != null) sb.append(l).append('\n');
        r.close(); return sb.toString();
    }

    static boolean post(Context ctx, JSONObject sm) {
        if (Build.VERSION.SDK_INT >= 33 && ctx.checkSelfPermission("android.permission.POST_NOTIFICATIONS") != PackageManager.PERMISSION_GRANTED) return false;
        String kind = sm.optString("kind", ""); int oldR = sm.optInt("old", 0), newR = sm.optInt("new", 0); boolean top3 = sm.optBoolean("top3", false);
        String title = top3 ? "Dissidia 012: Top 3!" : kind.equals("down") ? "Dissidia 012: rank down" : "Dissidia 012: rank up!";
        String was = oldR > 0 ? " (was " + oldR + ")" : "";
        String text = top3 ? "You reached place " + newR + was : "You are now rank " + newR + was;
        NotificationManager nm = (NotificationManager) ctx.getSystemService(Context.NOTIFICATION_SERVICE);
        if (Build.VERSION.SDK_INT >= 26) nm.createNotificationChannel(new NotificationChannel(CHANNEL, "Ranking", NotificationManager.IMPORTANCE_DEFAULT));
        Intent open = ctx.getPackageManager().getLaunchIntentForPackage(ctx.getPackageName());
        PendingIntent pi = open == null ? null : PendingIntent.getActivity(ctx, 0, open, PendingIntent.FLAG_UPDATE_CURRENT | (Build.VERSION.SDK_INT >= 23 ? PendingIntent.FLAG_IMMUTABLE : 0));
        Notification.Builder b = Build.VERSION.SDK_INT >= 26 ? new Notification.Builder(ctx, CHANNEL) : new Notification.Builder(ctx);
        b.setSmallIcon(ctx.getApplicationInfo().icon).setContentTitle(title).setContentText(text).setAutoCancel(true);
        if (pi != null) b.setContentIntent(pi);
        nm.notify(0x5A10, b.build());
        return true;
    }
}
