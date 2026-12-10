package com.meshsyd.app;

import android.content.Context;
import android.net.wifi.WifiManager;
import android.os.PowerManager;
import android.util.Log;

/**
 * "Stay awake" (MQTT feed settings): while connected with the feed on, hold a partial wake lock (CPU) and a Wi-Fi
 * lock, so with the screen off the tablet keeps the broker connection and the node link alive. Without them
 * the CPU sleeps after a while, pings stop and the broker drops us (~90 s). The screen still turns off.
 */
final class Awake {
    private static PowerManager.WakeLock cpu;
    private static WifiManager.WifiLock wifi;

    @SuppressWarnings("deprecation")
    static synchronized void set(Context c, boolean on) {
        try {
            if (on) {
                if (cpu == null) {
                    PowerManager pm = (PowerManager) c.getSystemService(Context.POWER_SERVICE);
                    cpu = pm.newWakeLock(PowerManager.PARTIAL_WAKE_LOCK, "MeshSyd:feed");
                    cpu.setReferenceCounted(false);
                }
                if (wifi == null) {
                    WifiManager wm = (WifiManager) c.getApplicationContext().getSystemService(Context.WIFI_SERVICE);
                    if (wm != null) { wifi = wm.createWifiLock(WifiManager.WIFI_MODE_FULL_HIGH_PERF, "MeshSyd:feed"); wifi.setReferenceCounted(false); }
                }
                if (!cpu.isHeld()) cpu.acquire();
                if (wifi != null && !wifi.isHeld()) wifi.acquire();
            } else {
                if (cpu != null && cpu.isHeld()) cpu.release();
                if (wifi != null && wifi.isHeld()) wifi.release();
            }
        } catch (RuntimeException e) { Log.w("MeshSyd", "stay awake: " + e); }
    }

    private Awake() { }
}
