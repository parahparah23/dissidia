package org.psprecomp.game;

import android.app.Activity;
import android.content.Context;
import android.content.Intent;
import android.os.Bundle;
import android.os.Process;

import org.libsdl.app.SDLActivity;

/** Starts the game again (runtime/src/psp_android.cpp calls now() through JNI). Android has no exec for apps: this window without a
 * picture runs in a process of its own (AndroidManifest.xml), ends the game's and opens the game. */
public class Restart extends Activity {
    /** "ok" (the game is about to be ended) or an error text. */
    public static String now() {
        final Context c = SDLActivity.getContext();
        if (c == null) return "no activity";
        try {
            c.startActivity(new Intent(c, Restart.class).putExtra("pid", Process.myPid()).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_NO_ANIMATION));
            return "ok";
        } catch (Exception e) {
            return "cannot restart: " + e.getMessage();
        }
    }

    @Override protected void onCreate(Bundle state) {
        super.onCreate(state);
        final int pid = getIntent().getIntExtra("pid", 0);
        if (pid > 0 && pid != Process.myPid()) Process.killProcess(pid);
        final Intent game = getPackageManager().getLaunchIntentForPackage(getPackageName());
        if (game != null) startActivity(game.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_CLEAR_TASK));
        finish();
    }
}
