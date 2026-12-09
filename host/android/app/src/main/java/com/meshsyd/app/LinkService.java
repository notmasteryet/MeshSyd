package com.meshsyd.app;

import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.app.Service;
import android.content.Context;
import android.content.Intent;
import android.content.pm.ServiceInfo;
import android.os.Build;
import android.os.IBinder;
import android.util.Log;

/**
 * A foreground service while MeshSyd is connected (or open offline): a quiet "Connected to <node>" notification.
 * It does nothing itself; it keeps the process "in the foreground" for Android, so with the screen off the app
 * keeps its network (MQTT feed) and Bluetooth link instead of being idled (the feed's connects timed out).
 */
public class LinkService extends Service {
    static final String CH_LINK = "link";

    static void start(Context c, String text) {
        try {
            Intent i = new Intent(c, LinkService.class).putExtra("text", text);
            if (Build.VERSION.SDK_INT >= 26) c.startForegroundService(i); else c.startService(i);
        } catch (RuntimeException e) { Log.w("MeshSyd", "link service: " + e); }
    }

    static void stop(Context c) {
        try { c.stopService(new Intent(c, LinkService.class)); } catch (RuntimeException ignored) { }
    }

    @Override public int onStartCommand(Intent intent, int flags, int startId) {
        String text = intent != null ? intent.getStringExtra("text") : null;
        if (Build.VERSION.SDK_INT >= 26) {
            NotificationChannel ch = new NotificationChannel(CH_LINK, "Connection", NotificationManager.IMPORTANCE_MIN);
            ch.setShowBadge(false);
            getSystemService(NotificationManager.class).createNotificationChannel(ch);
        }
        PendingIntent open = PendingIntent.getActivity(this, 1,
                new Intent(this, MeshSydActivity.class).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK),
                PendingIntent.FLAG_UPDATE_CURRENT | (Build.VERSION.SDK_INT >= 23 ? PendingIntent.FLAG_IMMUTABLE : 0));
        @SuppressWarnings("deprecation")
        Notification.Builder b = Build.VERSION.SDK_INT >= 26 ? new Notification.Builder(this, CH_LINK) : new Notification.Builder(this);
        b.setSmallIcon(R.drawable.ic_stat_meshsyd)
                .setContentTitle("MeshSyd")
                .setContentText(text == null ? "Connected" : text)
                .setContentIntent(open)
                .setOngoing(true)
                .setShowWhen(false);
        try {
            if (Build.VERSION.SDK_INT >= 29) startForeground(1, b.build(), ServiceInfo.FOREGROUND_SERVICE_TYPE_CONNECTED_DEVICE);
            else startForeground(1, b.build());
        } catch (RuntimeException e) { Log.w("MeshSyd", "startForeground: " + e); stopSelf(); }
        return START_NOT_STICKY;   // the process restarting on its own would have no link: don't come back
    }

    @Override public IBinder onBind(Intent intent) { return null; }
}
