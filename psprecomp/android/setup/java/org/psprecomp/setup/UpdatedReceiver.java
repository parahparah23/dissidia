package org.psprecomp.setup;

import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;

/** The setup app was updated: tell the player at once if the built game is now out of date (no need to open the app). */
public class UpdatedReceiver extends BroadcastReceiver {
    @Override
    public void onReceive(Context c, Intent i) {
        if (!Intent.ACTION_MY_PACKAGE_REPLACED.equals(i.getAction())) return;
        final PendingResult pr = goAsync();
        final Context app = c.getApplicationContext();
        new Thread(() -> {
            try {
                UpdateCheckService.checkGame(app);
                UpdateCheckService.schedule(app);
            } finally {
                pr.finish();
            }
        }).start();
    }
}
