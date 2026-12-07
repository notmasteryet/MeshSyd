package com.meshsyd.app;

import android.app.Activity;
import android.content.Intent;
import android.os.Bundle;
import android.os.Process;

/**
 * Restarts MeshSyd in a fresh process (the native UI — LVGL, the node state — exists once per process).
 * Runs in its own process (":restart", see the manifest): it kills the old main process, starts the
 * activity again with the given intent, and exits. Same idea as Jake Wharton's ProcessPhoenix.
 */
public class RestartActivity extends Activity {
    static final String EXTRA_PID = "pid", EXTRA_NEXT = "next";

    static void restart(Activity from, Intent next) {
        Intent i = new Intent(from, RestartActivity.class);
        i.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
        i.putExtra(EXTRA_PID, Process.myPid());
        i.putExtra(EXTRA_NEXT, next);
        from.startActivity(i);
        from.finish();
        Runtime.getRuntime().exit(0);
    }

    @Override
    protected void onCreate(Bundle b) {
        super.onCreate(b);
        int pid = getIntent().getIntExtra(EXTRA_PID, 0);
        if (pid > 0 && pid != Process.myPid()) Process.killProcess(pid);   // in case it's still going
        Intent next = getIntent().getParcelableExtra(EXTRA_NEXT);
        if (next != null) {
            next.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_CLEAR_TASK);
            startActivity(next);
        }
        finish();
        Runtime.getRuntime().exit(0);
    }
}
