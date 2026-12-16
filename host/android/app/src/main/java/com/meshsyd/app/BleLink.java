package com.meshsyd.app;

import android.annotation.SuppressLint;
import android.bluetooth.BluetoothDevice;
import android.bluetooth.BluetoothGatt;
import android.bluetooth.BluetoothGattCallback;
import android.bluetooth.BluetoothGattCharacteristic;
import android.bluetooth.BluetoothGattDescriptor;
import android.bluetooth.BluetoothGattService;
import android.bluetooth.BluetoothProfile;
import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.os.Build;
import android.os.Handler;
import android.os.Looper;
import android.util.Log;
import java.io.ByteArrayOutputStream;
import java.util.ArrayDeque;
import java.util.Arrays;
import java.util.UUID;

/**
 * Bluetooth LE link to a MeshCore companion (Nordic UART service, as the phone app uses): one frame per
 * write / notification. Converts to and from the serial stream framing native code speaks.
 * The node bonds with a PIN (SC + MITM): if not bonded yet we bond first, so Android shows the PIN
 * prompt before any GATT traffic.
 * Android 4.4 can't raise the MTU (20-byte notifications): it asks the node for MeshSyd's stream mode first
 * (write [0xC2, 0x01], answer [0xC2, 0x01]); then both ways carry the serial stream itself, 20 bytes a piece.
 */
@SuppressLint("MissingPermission")   // MeshSydActivity asks for the Bluetooth permissions first
public final class BleLink {
    private static final String TAG = "MeshSyd";
    static final UUID NUS = UUID.fromString("6E400001-B5A3-F393-E0A9-E50E24DCCA9E");
    private static final UUID RX = UUID.fromString("6E400002-B5A3-F393-E0A9-E50E24DCCA9E");   // app -> node (write)
    private static final UUID TX = UUID.fromString("6E400003-B5A3-F393-E0A9-E50E24DCCA9E");   // node -> app (notify)
    private static final UUID CCCD = UUID.fromString("00002902-0000-1000-8000-00805f9b34fb");

    private static BluetoothGatt gatt;
    private static BluetoothGattCharacteristic rx;
    private static final ArrayDeque<byte[]> outq = new ArrayDeque<>();
    private static boolean writing, open;
    private static final boolean SMALL_MTU = Build.VERSION.SDK_INT < 21;   // no requestMtu: 23
    private static final byte[] STREAM_REQ = { (byte) 0xC2, 0x01 };
    private static boolean stream, asking;    // stream mode on / being asked for
    static String note;                       // why the last attempt failed, if we know better than "failed"
    private static final ByteArrayOutputStream inStream = new ByteArrayOutputStream();   // native '<' stream
    private static BroadcastReceiver bondReceiver;
    private static Context ctx;               // for a reconnect
    private static BluetoothDevice device;
    private static int connectTries, writeTries;
    private static final Handler main = new Handler(Looper.getMainLooper());

    static void start(final Context c, final BluetoothDevice dev) {
        Log.i(TAG, "BLE connect " + dev.getAddress() + " bond=" + dev.getBondState());
        ctx = c.getApplicationContext(); device = dev; connectTries = 0; note = null;
        if (dev.getBondState() == BluetoothDevice.BOND_BONDED) { connect(c, dev); return; }
        bondReceiver = new BroadcastReceiver() {
            @Override public void onReceive(Context ctx, Intent i) {
                BluetoothDevice d = i.getParcelableExtra(BluetoothDevice.EXTRA_DEVICE);
                if (d == null || !d.getAddress().equals(dev.getAddress())) return;
                int st = i.getIntExtra(BluetoothDevice.EXTRA_BOND_STATE, BluetoothDevice.ERROR);
                // just paired: give the stack a moment before GATT (connecting at once often drops)
                if (st == BluetoothDevice.BOND_BONDED) { unregisterBond(ctx); main.postDelayed(() -> connect(ctx, dev), 600); }
                else if (st == BluetoothDevice.BOND_NONE) { Log.w(TAG, "BLE pairing failed / cancelled"); unregisterBond(ctx); NodeLink.nativeOnState(-1); }
            }
        };
        c.registerReceiver(bondReceiver, new IntentFilter(BluetoothDevice.ACTION_BOND_STATE_CHANGED));
        if (!dev.createBond()) { unregisterBond(c); connect(c, dev); }   // let the GATT layer try
    }

    private static void unregisterBond(Context c) {
        if (bondReceiver != null) { try { c.unregisterReceiver(bondReceiver); } catch (Exception ignored) { } bondReceiver = null; }
    }

    private static void connect(Context c, BluetoothDevice dev) {
        connectTries++;
        gatt = Build.VERSION.SDK_INT >= 23 ? dev.connectGatt(c, false, cb, BluetoothDevice.TRANSPORT_LE) : dev.connectGatt(c, false, cb);
    }

    private static void fail(String why) {
        Log.w(TAG, "BLE: " + why);
        boolean was = open;
        open = false;
        close();
        NodeLink.nativeOnState(-1);
        if (!was) Log.w(TAG, "BLE never opened");
    }

    private static final BluetoothGattCallback cb = new BluetoothGattCallback() {
        @Override public void onConnectionStateChange(BluetoothGatt g, int status, int state) {
            if (state == BluetoothProfile.STATE_CONNECTED) {
                Log.i(TAG, "BLE connected, requesting MTU");
                // node allows ~176 (MAX_FRAME_SIZE); KitKat can't ask (stays at 23: long frames won't fit)
                if (Build.VERSION.SDK_INT < 21 || !g.requestMtu(185)) g.discoverServices();
            } else if (state == BluetoothProfile.STATE_DISCONNECTED) {
                if (!open && connectTries < 2 && device != null) {   // dropped while setting up (often right after
                    Log.w(TAG, "BLE dropped before open (status " + status + "), reconnecting");   // pairing): once more
                    close();
                    main.postDelayed(() -> { if (device != null) connect(ctx, device); }, 800);
                    return;
                }
                fail("disconnected (status " + status + ")");
            }
        }
        @Override public void onMtuChanged(BluetoothGatt g, int mtu, int status) {
            Log.i(TAG, "BLE mtu " + mtu);
            g.discoverServices();
        }
        @Override public void onServicesDiscovered(BluetoothGatt g, int status) {
            BluetoothGattService s = g.getService(NUS);
            if (s == null) { fail("not a MeshCore companion (no UART service)"); return; }
            rx = s.getCharacteristic(RX);
            BluetoothGattCharacteristic tx = s.getCharacteristic(TX);
            if (rx == null || tx == null) { fail("UART characteristics missing"); return; }
            g.setCharacteristicNotification(tx, true);
            BluetoothGattDescriptor d = tx.getDescriptor(CCCD);
            if (d == null) { ready(); return; }
            d.setValue(BluetoothGattDescriptor.ENABLE_NOTIFICATION_VALUE);
            if (!g.writeDescriptor(d)) fail("could not enable notifications");
        }
        @Override public void onDescriptorWrite(BluetoothGatt g, BluetoothGattDescriptor d, int status) {
            if (status != BluetoothGatt.GATT_SUCCESS) { fail("enable notifications: status " + status); return; }
            ready();
        }
        @Override public void onCharacteristicChanged(BluetoothGatt g, BluetoothGattCharacteristic c) {
            byte[] v = c.getValue();
            if (v == null || v.length == 0) return;
            if (asking) {   // the answer to the stream-mode request (pushes before it are 1 byte: ignore those)
                if (v.length >= 2 && (v[0] & 0xFF) == 0xC2) { asking = false; stream = true; main.removeCallbacks(noAnswer); main.post(BleLink::opened); }
                else if (v.length >= 2 && v[0] == 0x01) { asking = false; main.removeCallbacks(noAnswer); main.post(() -> { note = smallMtuNote(); fail("stream mode refused"); }); }
                return;
            }
            if (stream) { NodeLink.nativeOnData(v.clone()); return; }   // already the serial stream
            byte[] f = new byte[v.length + 3];   // to the serial framing: '>' len16 payload
            f[0] = '>'; f[1] = (byte) v.length; f[2] = (byte) (v.length >> 8);
            System.arraycopy(v, 0, f, 3, v.length);
            NodeLink.nativeOnData(f);
        }
        @Override public void onCharacteristicWrite(BluetoothGatt g, BluetoothGattCharacteristic c, int status) {
            // 5 / 15 / 137: the link isn't authenticated / encrypted yet (just paired): send the same frame again
            if ((status == 5 || status == 15 || status == 137) && writeTries < (SMALL_MTU ? 20 : 5)) {   // 4.4: slower
                Log.w(TAG, "BLE write status " + status + " (not encrypted yet), resending");
                byte[] v = c.getValue();
                writeTries++;
                synchronized (outq) { if (v != null) outq.addFirst(v); writing = false; }
                main.postDelayed(BleLink::writeNext, 400);
                return;
            }
            if (status != BluetoothGatt.GATT_SUCCESS) Log.w(TAG, "BLE write status " + status);
            else {
                writeTries = 0;
                if (asking) { main.removeCallbacks(noAnswer); main.postDelayed(noAnswer, 15000); }
            }
            synchronized (outq) { writing = false; }
            writeNext();
        }
    };

    /** Notifications on: open, or (Android 4.4) ask for stream mode first. */
    private static void ready() {
        stream = false;
        if (!SMALL_MTU) { opened(); return; }
        Log.i(TAG, "BLE: MTU 23, asking for stream mode");
        asking = true;
        synchronized (outq) { outq.add(STREAM_REQ.clone()); }
        main.post(BleLink::writeNext);
        // the answer's clock starts once the request is through (onCharacteristicWrite): the first write often
        // triggers encryption / pairing first (status 5), which takes Android 4.4 a few seconds
        main.postDelayed(noAnswer, 40000);   // (never through at all: give up)
    }
    private static final Runnable noAnswer = () -> { if (asking) { asking = false; note = smallMtuNote(); fail("no answer to stream mode"); } };

    /** Why a node didn't connect on Android 4.4, for the connection screen. */
    static String smallMtuNote() {
        return "This node can't do Bluetooth with Android 4.4: it needs MeshSyd firmware with stream mode (the pocket), or use Wi-Fi.";
    }

    private static void opened() {
        open = true;
        writeTries = 0;
        Log.i(TAG, "BLE link open");
        NodeLink.writer = BleLink::write;
        NodeLink.nativeOnState(1);
    }

    /** Native stream ('<' len16 payload ...) → one GATT write per frame, sent one at a time
     *  (stream mode: the stream itself, 20 bytes per write). */
    private static boolean write(byte[] data) {
        if (!open) return false;
        if (stream) {
            synchronized (outq) {
                for (int i = 0; i < data.length; i += 20) outq.add(Arrays.copyOfRange(data, i, Math.min(data.length, i + 20)));
            }
            main.post(BleLink::writeNext);
            return true;
        }
        synchronized (outq) {
            inStream.write(data, 0, data.length);
            byte[] b = inStream.toByteArray();
            int i = 0;
            while (b.length - i >= 3) {
                if (b[i] != '<') { i++; continue; }
                int n = (b[i + 1] & 0xFF) | ((b[i + 2] & 0xFF) << 8);
                if (b.length - i - 3 < n) break;
                outq.add(Arrays.copyOfRange(b, i + 3, i + 3 + n));
                i += 3 + n;
            }
            inStream.reset();
            inStream.write(b, i, b.length - i);
        }
        main.post(BleLink::writeNext);
        return true;
    }

    private static void writeNext() {
        byte[] p;
        synchronized (outq) {
            if (writing || outq.isEmpty() || gatt == null || rx == null) return;
            p = outq.poll();
            writing = true;
        }
        rx.setWriteType(BluetoothGattCharacteristic.WRITE_TYPE_DEFAULT);
        rx.setValue(p);
        if (!gatt.writeCharacteristic(rx)) {
            Log.w(TAG, "BLE writeCharacteristic refused, retrying");
            synchronized (outq) { outq.addFirst(p); writing = false; }
            main.postDelayed(BleLink::writeNext, 20);
        }
    }

    static void close() {
        NodeLink.writer = null;
        stream = asking = false;
        main.removeCallbacks(noAnswer);
        if (gatt != null) { try { gatt.disconnect(); gatt.close(); } catch (Exception ignored) { } gatt = null; }
        rx = null;
        synchronized (outq) { outq.clear(); writing = false; }
    }

    static void stop(Context c) {
        device = null;
        unregisterBond(c);
        open = false;
        close();
    }
}
