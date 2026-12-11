package com.meshsyd.app;

import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.os.Build;
import android.util.Log;

/**
 * Mesh event notifications: one per conversation when a message arrives and MeshSyd isn't on screen.
 * Tap opens the app (which clears them); Dismiss removes that one. The native loop keeps running in the
 * background (SDL_HINT_ANDROID_BLOCK_ON_PAUSE=0) for as long as Android keeps the process.
 */
public final class Notifier {
    static final String CH_MSG = "messages", TAG = "msg";
    static volatile boolean foreground;   // MeshSydActivity resumed: no notifications

    private static void channel(Context c) {
        if (Build.VERSION.SDK_INT < 26) return;
        NotificationChannel ch = new NotificationChannel(CH_MSG, "Messages", NotificationManager.IMPORTANCE_HIGH);
        ((NotificationManager) c.getSystemService(Context.NOTIFICATION_SERVICE)).createNotificationChannel(ch);
    }

    private static int flags() {
        return PendingIntent.FLAG_UPDATE_CURRENT | (Build.VERSION.SDK_INT >= 23 ? PendingIntent.FLAG_IMMUTABLE : 0);
    }

    @SuppressWarnings("deprecation")
    static void message(Context c, String conv, String text) {
        Log.i("MeshSyd", "notify '" + conv + "' foreground=" + foreground);
        if (foreground || c == null) return;
        channel(c);
        int id = conv.hashCode();
        PendingIntent open = PendingIntent.getActivity(c, 0,
                new Intent(c, MeshSydActivity.class).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK), flags());
        PendingIntent dismiss = PendingIntent.getBroadcast(c, id,
                new Intent(c, Dismiss.class).putExtra("id", id), flags());
        Notification.Builder b = Build.VERSION.SDK_INT >= 26 ? new Notification.Builder(c, CH_MSG) : new Notification.Builder(c);
        b.setSmallIcon(R.drawable.ic_stat_meshsyd)
                .setContentTitle(conv)
                .setContentText(text)
                .setStyle(new Notification.BigTextStyle().bigText(text))
                .setContentIntent(open)
                .setAutoCancel(true)
                .setDefaults(Notification.DEFAULT_ALL);
        if (Build.VERSION.SDK_INT >= 21) b.setCategory(Notification.CATEGORY_MESSAGE);
        if (Build.VERSION.SDK_INT >= 23) b.addAction(new Notification.Action.Builder(null, "Dismiss", dismiss).build());
        else b.addAction(0, "Dismiss", dismiss);   // KitKat
        try {
            ((NotificationManager) c.getSystemService(Context.NOTIFICATION_SERVICE)).notify(TAG, id, b.build());
        } catch (RuntimeException e) { Log.w("MeshSyd", "notify failed: " + e); }
    }

    static void cancelAll(Context c) {
        NotificationManager nm = ((NotificationManager) c.getSystemService(Context.NOTIFICATION_SERVICE));
        if (Build.VERSION.SDK_INT >= 23) {
            for (android.service.notification.StatusBarNotification s : nm.getActiveNotifications())
                if (TAG.equals(s.getTag())) nm.cancel(TAG, s.getId());
        } else nm.cancelAll();
    }

    /** The Dismiss button. */
    public static class Dismiss extends BroadcastReceiver {
        @Override public void onReceive(Context c, Intent i) {
            ((NotificationManager) c.getSystemService(Context.NOTIFICATION_SERVICE)).cancel(TAG, i.getIntExtra("id", 0));
        }
    }

    private Notifier() { }
}
