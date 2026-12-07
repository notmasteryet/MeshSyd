package com.meshsyd.app;

import android.Manifest;
import android.annotation.SuppressLint;
import android.app.AlertDialog;
import android.bluetooth.BluetoothAdapter;
import android.bluetooth.BluetoothDevice;
import android.bluetooth.BluetoothManager;
import android.bluetooth.le.BluetoothLeScanner;
import android.bluetooth.le.ScanCallback;
import android.bluetooth.le.ScanFilter;
import android.bluetooth.le.ScanResult;
import android.bluetooth.le.ScanSettings;
import android.content.Context;
import android.content.Intent;
import android.graphics.Rect;
import android.view.View;
import android.content.SharedPreferences;
import android.content.pm.PackageManager;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.ParcelUuid;
import android.text.InputType;
import android.widget.ArrayAdapter;
import android.widget.EditText;
import java.util.ArrayList;
import java.util.Collections;
import java.util.List;
import org.libsdl.app.SDLActivity;

/**
 * SDL hosts the native MeshSyd UI (host/app/main_sdl.cpp), which waits for a connection ("link").
 * - a USB serial adapter plugged in: USB (UsbLink), no questions;
 * - "--es target host:port" on the intent: TCP (e.g. adb reverse + host/tools/fake_node.py --tcp 5000);
 * - otherwise a dialog: MeshCore nodes over Bluetooth (scanned + paired, last used first) or Network.
 */
@SuppressLint("MissingPermission")
public class MeshSydActivity extends SDLActivity {
    private static final int REQ_BT = 4711;
    private SharedPreferences prefs;
    private AlertDialog dialog;
    private final List<BluetoothDevice> devices = new ArrayList<>();
    private final List<String> labels = new ArrayList<>();
    private ArrayAdapter<String> adapter;
    private BluetoothLeScanner scanner;
    private boolean decided;

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);   // loads libSDL2.so / libmain.so
        NodeLink.nativeInit();
        watchImeInset();
        prefs = getSharedPreferences("meshsyd", MODE_PRIVATE);
        Intent in = getIntent();
        String given = in != null ? in.getStringExtra("target") : null;
        if (given != null && !given.isEmpty()) { useTcp(given); return; }
        if (UsbLink.hasDevice(this)) { decided = true; UsbLink.start(this); return; }
        if (needBtPermissions()) requestBtPermissions(); else showChooser();
    }

    /** The fullscreen window doesn't resize for the system keyboard: report how much of it the keyboard
     *  covers (visible frame vs. the whole window), and the native UI shrinks above it. */
    private void watchImeInset() {
        final View root = getWindow().getDecorView();
        root.getViewTreeObserver().addOnGlobalLayoutListener(() -> {
            Rect r = new Rect();
            root.getWindowVisibleDisplayFrame(r);
            int covered = root.getHeight() - r.bottom;
            // nav bar / cutouts are a few dozen px; the keyboard is much more
            NodeLink.nativeSetImeInset(covered > root.getHeight() / 6 ? covered : 0);
        });
    }

    @Override protected String[] getLibraries() { return new String[] { "c++_shared", "SDL2", "main" }; }
    @Override protected String[] getArguments() { return new String[] { "link" }; }

    // ---- permissions ----
    private String[] btPermissions() {
        if (Build.VERSION.SDK_INT >= 31) return new String[] { Manifest.permission.BLUETOOTH_SCAN, Manifest.permission.BLUETOOTH_CONNECT };
        return new String[] { Manifest.permission.ACCESS_FINE_LOCATION };   // BLE scanning before Android 12
    }
    private boolean needBtPermissions() {
        if (Build.VERSION.SDK_INT < 23) return false;
        for (String p : btPermissions()) if (checkSelfPermission(p) != PackageManager.PERMISSION_GRANTED) return true;
        return false;
    }
    private void requestBtPermissions() { requestPermissions(btPermissions(), REQ_BT); }

    @Override
    public void onRequestPermissionsResult(int code, String[] perms, int[] results) {
        if (code != REQ_BT) { super.onRequestPermissionsResult(code, perms, results); return; }
        showChooser();   // without them: paired list (API < 31) and Network still work
    }

    // ---- connect dialog ----
    private void showChooser() {
        BluetoothManager bm = (BluetoothManager) getSystemService(Context.BLUETOOTH_SERVICE);
        BluetoothAdapter ba = bm != null ? bm.getAdapter() : null;
        String last = prefs.getString("last", "");
        adapter = new ArrayAdapter<>(this, android.R.layout.simple_list_item_1, labels);

        if (ba != null && ba.isEnabled()) {
            try {   // paired devices first (no scan needed); the node shows up as "MeshCore-<name>"
                List<BluetoothDevice> bonded = new ArrayList<>(ba.getBondedDevices());
                for (BluetoothDevice d : bonded) {
                    if (d.getType() == BluetoothDevice.DEVICE_TYPE_CLASSIC) continue;
                    add(d, "paired", last);
                }
            } catch (SecurityException ignored) { }
            if (!needBtPermissions()) startScan(ba, last);
        }

        AlertDialog.Builder b = new AlertDialog.Builder(this, android.R.style.Theme_DeviceDefault_Dialog_Alert);
        String title = ba == null ? "Connect (no Bluetooth)" : !ba.isEnabled() ? "Connect (Bluetooth is off)" : "Connect to a MeshCore node";
        b.setTitle(title);
        b.setAdapter(adapter, (d, which) -> pickBle(devices.get(which)));
        b.setNeutralButton("Network…", (d, w) -> askTcp());
        b.setNegativeButton("Quit", (d, w) -> quit());
        b.setCancelable(false);
        dialog = b.create();
        dialog.show();
        if (ba != null && ba.isEnabled() && Build.VERSION.SDK_INT < 31)
            new Handler().postDelayed(() -> {   // Android < 12 scans only with Location on
                if (!decided && labels.isEmpty() && dialog != null && dialog.isShowing())
                    dialog.setTitle("No nodes yet: Location must be on to scan");
            }, 6000);
    }

    private void add(BluetoothDevice d, String tag, String last) {
        for (BluetoothDevice x : devices) if (x.getAddress().equals(d.getAddress())) return;
        String name;
        try { name = d.getName(); } catch (SecurityException e) { name = null; }
        if (name == null || name.isEmpty()) name = d.getAddress();
        String label = name + (tag.isEmpty() ? "" : "  (" + tag + ")");
        if (("ble:" + d.getAddress()).equals(last)) { devices.add(0, d); labels.add(0, label + "  · last used"); }
        else { devices.add(d); labels.add(label); }
        if (adapter != null) adapter.notifyDataSetChanged();
    }

    private void startScan(BluetoothAdapter ba, String last) {
        scanner = ba.getBluetoothLeScanner();
        if (scanner == null) return;
        ScanFilter f = new ScanFilter.Builder().setServiceUuid(new ParcelUuid(BleLink.NUS)).build();
        ScanSettings s = new ScanSettings.Builder().setScanMode(ScanSettings.SCAN_MODE_LOW_LATENCY).build();
        try { scanner.startScan(Collections.singletonList(f), s, scanCb); } catch (Exception ignored) { scanner = null; }
    }
    private final ScanCallback scanCb = new ScanCallback() {
        @Override public void onScanResult(int type, ScanResult r) {
            runOnUiThread(() -> add(r.getDevice(), "", prefs.getString("last", "")));
        }
    };
    private void stopScan() {
        if (scanner != null) { try { scanner.stopScan(scanCb); } catch (Exception ignored) { } scanner = null; }
    }

    private void pickBle(BluetoothDevice d) {
        decided = true;
        stopScan();
        prefs.edit().putString("last", "ble:" + d.getAddress()).apply();
        BleLink.start(this, d);
    }

    private void askTcp() {
        final EditText e = new EditText(this);
        e.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_VARIATION_URI);
        e.setText(prefs.getString("tcp", "192.168.1.50:5000"));
        new AlertDialog.Builder(this, android.R.style.Theme_DeviceDefault_Dialog_Alert)
            .setTitle("Node address (WiFi companion, host:port)")
            .setView(e)
            .setPositiveButton("Connect", (d, w) -> useTcp(e.getText().toString().trim()))
            .setNegativeButton("Back", (d, w) -> { if (dialog != null) dialog.show(); })
            .setCancelable(false)
            .show();
    }

    private void useTcp(String t) {
        decided = true;
        stopScan();
        prefs.edit().putString("tcp", t).putString("last", "tcp:" + t).apply();
        NodeLink.nativeSetTcpTarget(t);
    }

    private void quit() {
        decided = true;
        stopScan();
        NodeLink.nativeOnState(-2);
    }

    @Override
    protected void onDestroy() {
        stopScan();
        UsbLink.stop(this);
        BleLink.stop(this);
        super.onDestroy();
    }
}
