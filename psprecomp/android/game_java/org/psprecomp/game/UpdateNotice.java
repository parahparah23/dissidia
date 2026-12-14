package org.psprecomp.game;

import android.app.Activity;
import android.app.AlertDialog;
import android.app.Application;
import android.content.ContentProvider;
import android.content.ContentValues;
import android.content.Context;
import android.content.Intent;
import android.database.Cursor;
import android.net.Uri;
import android.os.Bundle;

import org.json.JSONObject;

import java.io.BufferedReader;
import java.io.InputStream;
import java.io.InputStreamReader;
import java.net.HttpURLConnection;
import java.net.URL;

/** Runs at the app's start (a provider: no change to SDL's activity or the native code). Once per run, it compares the fingerprint this
 *  APK was built from (assets/build_fingerprint.txt, added by android_build.py) with the latest release's, and if they differ shows a box
 *  that sends the player to the setup app's "Update the game". Offline, or an APK without the asset: nothing. */
public class UpdateNotice extends ContentProvider {
    private static final String MANIFEST = "https://github.com/schindlershadow/dissidia/releases/latest/download/manifest.json";
    private static final String SETUP = "org.psprecomp.setup";
    private static boolean done;

    @Override
    public boolean onCreate() {
        Context c = getContext();
        if (!(c instanceof Application)) c = c == null ? null : c.getApplicationContext();
        if (!(c instanceof Application)) return true;
        ((Application) c).registerActivityLifecycleCallbacks(new Application.ActivityLifecycleCallbacks() {
            public void onActivityResumed(Activity a) {
                if (done) return;
                done = true;
                check(a);
            }
            public void onActivityCreated(Activity a, Bundle b) {}
            public void onActivityStarted(Activity a) {}
            public void onActivityPaused(Activity a) {}
            public void onActivityStopped(Activity a) {}
            public void onActivitySaveInstanceState(Activity a, Bundle b) {}
            public void onActivityDestroyed(Activity a) {}
        });
        return true;
    }

    private static String read(InputStream in) throws Exception {
        BufferedReader r = new BufferedReader(new InputStreamReader(in, "UTF-8"));
        StringBuilder sb = new StringBuilder();
        String l;
        while ((l = r.readLine()) != null && sb.length() < (1 << 20)) sb.append(l).append('\n');
        r.close();
        return sb.toString();
    }

    private static void check(final Activity a) {
        final Context app = a.getApplicationContext();
        new Thread(new Runnable() {
            public void run() {
                try {
                    String mine;
                    try {
                        mine = read(app.getAssets().open("build_fingerprint.txt")).trim();
                    } catch (Exception e) {
                        return;   // built elsewhere (a PC build): nothing to compare
                    }
                    if (mine.isEmpty()) return;
                    HttpURLConnection c = (HttpURLConnection) new URL(MANIFEST).openConnection();
                    c.setConnectTimeout(10000);
                    c.setReadTimeout(15000);
                    c.setInstanceFollowRedirects(true);
                    String body;
                    try {
                        if (c.getResponseCode() != 200) return;
                        body = read(c.getInputStream());
                    } finally {
                        c.disconnect();
                    }
                    JSONObject p = new JSONObject(body).getJSONObject("platforms").optJSONObject("android-aarch64");
                    String latest = p == null ? "" : p.optString("build_fingerprint", "");
                    if (latest.isEmpty() || latest.equals(mine)) return;
                    a.runOnUiThread(new Runnable() {
                        public void run() {
                            show(a);
                        }
                    });
                } catch (Exception e) {
                    // offline or GitHub unreachable: no box
                }
            }
        }).start();
    }

    private static void show(final Activity a) {
        if (a.isFinishing()) return;
        final Intent open = a.getPackageManager().getLaunchIntentForPackage(SETUP);
        AlertDialog.Builder b = new AlertDialog.Builder(a, android.R.style.Theme_DeviceDefault_Dialog_Alert)
                .setTitle("Game update available")
                .setMessage("Open Dissidia Recomp Setup, update it if it asks, then choose Update the game (no disc needed).")
                .setNegativeButton("Later", null);
        if (open != null)
            b.setPositiveButton("Open setup", (d, w) -> {
                try {
                    a.startActivity(open.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK));
                } catch (Exception e) {
                    // the setup app is gone
                }
            });
        try {
            b.show();
        } catch (Exception e) {
            // the activity went away meanwhile
        }
    }

    // a provider only for its start-up hook
    @Override public Cursor query(Uri u, String[] p, String s, String[] a, String o) { return null; }
    @Override public String getType(Uri u) { return null; }
    @Override public Uri insert(Uri u, ContentValues v) { return null; }
    @Override public int delete(Uri u, String s, String[] a) { return 0; }
    @Override public int update(Uri u, ContentValues v, String s, String[] a) { return 0; }
}
