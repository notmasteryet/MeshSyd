package com.meshsyd.app;

import android.app.Activity;
import android.app.PendingIntent;
import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.hardware.usb.UsbDevice;
import android.hardware.usb.UsbDeviceConnection;
import android.hardware.usb.UsbManager;
import android.os.Build;
import android.util.Log;
import com.hoho.android.usbserial.driver.CdcAcmSerialDriver;
import com.hoho.android.usbserial.driver.ProbeTable;
import com.hoho.android.usbserial.driver.UsbSerialDriver;
import com.hoho.android.usbserial.driver.UsbSerialPort;
import com.hoho.android.usbserial.driver.UsbSerialProber;
import com.hoho.android.usbserial.util.SerialInputOutputManager;
import java.util.List;

/**
 * USB serial link to the node (Android has no /dev/tty access for apps): permission, open 115200 8N1
 * with DTR/RTS low (high resets a CYD through its auto-reset circuit), a read thread that hands bytes
 * to native code through NodeLink. The serial stream is already in the companion framing.
 */
public final class UsbLink {
    private static final String TAG = "MeshSyd";
    private static final String ACTION_PERMISSION = "com.meshsyd.app.USB_PERMISSION";

    private static UsbSerialPort port;
    private static SerialInputOutputManager io;
    private static BroadcastReceiver receiver;

    private static UsbSerialProber prober() {
        ProbeTable t = UsbSerialProber.getDefaultProbeTable();
        t.addProduct(0x303a, 0x1001, CdcAcmSerialDriver.class);   // Espressif USB Serial/JTAG (C6, S3)
        return new UsbSerialProber(t);
    }

    private static UsbSerialDriver findDriver(Context c) {
        UsbManager um = (UsbManager) c.getSystemService(Context.USB_SERVICE);
        if (um == null) return null;
        List<UsbSerialDriver> d = prober().findAllDrivers(um);
        return d.isEmpty() ? null : d.get(0);
    }

    static boolean hasDevice(Context c) { return findDriver(c) != null; }

    static void start(final Activity a) {
        final UsbManager um = (UsbManager) a.getSystemService(Context.USB_SERVICE);
        final UsbSerialDriver drv = findDriver(a);
        if (um == null || drv == null) { NodeLink.nativeOnState(-1); return; }
        receiver = new BroadcastReceiver() {
            @Override public void onReceive(Context c, Intent i) {
                if (ACTION_PERMISSION.equals(i.getAction())) {
                    if (um.hasPermission(drv.getDevice())) open(um, drv);
                    else { Log.w(TAG, "USB permission denied"); NodeLink.nativeOnState(-1); }
                } else if (UsbManager.ACTION_USB_DEVICE_DETACHED.equals(i.getAction())) {
                    UsbDevice d = i.getParcelableExtra(UsbManager.EXTRA_DEVICE);
                    if (d != null && d.getDeviceId() == drv.getDevice().getDeviceId()) { Log.i(TAG, "node unplugged"); close(); NodeLink.nativeOnState(-1); }
                }
            }
        };
        IntentFilter f = new IntentFilter(ACTION_PERMISSION);
        f.addAction(UsbManager.ACTION_USB_DEVICE_DETACHED);
        if (Build.VERSION.SDK_INT >= 33) a.registerReceiver(receiver, f, Context.RECEIVER_NOT_EXPORTED);
        else a.registerReceiver(receiver, f);

        if (um.hasPermission(drv.getDevice())) { open(um, drv); return; }
        int flags = Build.VERSION.SDK_INT >= 31 ? PendingIntent.FLAG_MUTABLE : 0;   // the system adds EXTRA_PERMISSION_GRANTED
        Intent pi = new Intent(ACTION_PERMISSION).setPackage(a.getPackageName());
        um.requestPermission(drv.getDevice(), PendingIntent.getBroadcast(a, 0, pi, flags));
    }

    private static void open(UsbManager um, UsbSerialDriver drv) {
        try {
            UsbDeviceConnection conn = um.openDevice(drv.getDevice());
            if (conn == null) throw new Exception("openDevice failed");
            port = drv.getPorts().get(0);
            port.open(conn);
            port.setParameters(115200, 8, UsbSerialPort.STOPBITS_1, UsbSerialPort.PARITY_NONE);
            try { port.setDTR(false); port.setRTS(false); } catch (Exception ignored) { }
            io = new SerialInputOutputManager(port, new SerialInputOutputManager.Listener() {
                @Override public void onNewData(byte[] data) { NodeLink.nativeOnData(data); }
                @Override public void onRunError(Exception e) { Log.w(TAG, "USB read: " + e); NodeLink.nativeOnState(-1); }
            });
            io.start();
            NodeLink.writer = UsbLink::write;
            NodeLink.dtr = (on) -> { UsbSerialPort p = port; try { if (p == null) return false; p.setDTR(on); return true; } catch (Exception e) { return false; } };
            Log.i(TAG, "USB open: " + drv.getClass().getSimpleName() + " " + drv.getDevice().getDeviceName());
            NodeLink.nativeOnState(1);
        } catch (Exception e) {
            Log.e(TAG, "USB open failed: " + e);
            close();
            NodeLink.nativeOnState(-1);
        }
    }

    private static boolean write(byte[] data) {
        UsbSerialPort p = port;
        if (p == null) return false;
        try { p.write(data, 1000); return true; }
        catch (Exception e) { Log.w(TAG, "USB write: " + e); return false; }
    }

    private static void close() {
        if (io != null) { io.stop(); io = null; }
        NodeLink.dtr = null;
        if (port != null) { try { port.close(); } catch (Exception ignored) { } port = null; }
    }

    static void stop(Activity a) {
        close();
        if (receiver != null) { try { a.unregisterReceiver(receiver); } catch (Exception ignored) { } receiver = null; }
    }
}
