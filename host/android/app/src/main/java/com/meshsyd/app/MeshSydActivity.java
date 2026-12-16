package com.meshsyd.app;

import android.Manifest;
import android.annotation.SuppressLint;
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
import android.content.SharedPreferences;
import android.content.pm.PackageManager;
import android.content.res.Configuration;
import android.graphics.Rect;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.os.Build;
import android.os.Bundle;
import android.hardware.usb.UsbManager;
import android.os.Handler;
import android.os.ParcelUuid;
import android.text.InputType;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.view.inputmethod.EditorInfo;
import android.widget.EditText;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.ProgressBar;
import android.widget.ScrollView;
import android.widget.TextView;
import java.util.ArrayList;
import java.util.Collections;
import java.util.List;
import org.libsdl.app.SDLActivity;

/**
 * SDL hosts the native MeshSyd UI (host/app/main_sdl.cpp), which waits for a connection ("link").
 * Until a node answers, a connection screen (in MeshSyd's colours) covers it:
 * - at launch it connects by itself: a USB node plugged in, else the most recent connection;
 * - otherwise, or when that fails, it lists Recent connections (✕ removes one), nearby Bluetooth
 *   nodes (scanned + paired) and a Network address field;
 * - Home > Disconnect, or a lost link, restarts the app into this screen (RestartActivity).
 * "--es target host:port" on the intent connects to that TCP address (adb reverse + fake_node.py --tcp).
 */
@SuppressLint("MissingPermission")
public class MeshSydActivity extends SDLActivity {
    private static final int REQ_BT = 4711;
    // MeshSyd theme (ui/meshsyd_ui.h)
    private static final int C_BG = 0xFF0D1117, C_CARD = 0xFF161B22, C_CARD2 = 0xFF1F2630, C_BORDER = 0xFF222A33,
            C_TXT = 0xFFE6EDF3, C_TXT2 = 0xFF9DA7B3, C_TXT3 = 0xFF6E7681, C_ACCENT = 0xFF4CC2FF,
            C_ACC_INK = 0xFF04121C, C_ACC_SOFT = 0xFF13344A, C_RED = 0xFFFF8A80, C_RED_BG = 0xFF3A1F1F;

    private SharedPreferences prefs;
    private Recent recent;
    private FrameLayout overlay;
    private LinearLayout column, nearbyBox;
    private enum State { LIST, CONNECTING, CONNECTED }
    private State state = State.LIST;
    private String pending = "";        // target being connected
    private boolean usbShown = false;   // the list shows a plugged-in USB node
    private final Handler usbPoll = new Handler();
    // The list: a node plugged in (or out) meanwhile shows at once (the attach intent isn't always delivered)
    private final Runnable usbCheck = new Runnable() {
        @Override public void run() {
            if (state != State.LIST) return;
            if (UsbLink.hasDevice(MeshSydActivity.this) != usbShown) render();
            usbPoll.postDelayed(this, 1500);
        }
    };
    private String message = "";        // why we're on the list (failed attempt, disconnected)
    private Recent.Entry failedEntry;   // the node that just failed to connect (offers "Open offline")
    private boolean autoAfterPermissions;
    private final List<BluetoothDevice> nearby = new ArrayList<>();
    private Object scanner;    // BluetoothLeScanner (API 21+), or the BluetoothAdapter (KitKat: startLeScan)
    private Object scanCb;     // ScanCallback (API 21+) / LeScanCallback, created on first use (ScanCallback is missing on KitKat)

    @Override
    protected void onActivityResult(int requestCode, int resultCode, Intent data) {
        if (Pictures.onResult(this, requestCode, resultCode, data)) return;   // picture picker, QR scanner
        super.onActivityResult(requestCode, resultCode, data);
    }

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);   // loads libSDL2.so / libmain.so
        NodeLink.nativeInit();
        NodeLink.activity = this;
        watchImeInset();
        prefs = getSharedPreferences("meshsyd", MODE_PRIVATE);
        recent = new Recent(prefs);

        overlay = new FrameLayout(this);
        overlay.setBackgroundColor(C_BG);
        overlay.setClickable(true);   // the native UI underneath gets no touches
        ScrollView sv = new ScrollView(this);
        sv.setFillViewport(true);
        column = new LinearLayout(this);
        column.setOrientation(LinearLayout.VERTICAL);
        sv.addView(column, new FrameLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT,
                Gravity.CENTER_HORIZONTAL));
        overlay.addView(sv, new FrameLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));
        addContentView(overlay, new ViewGroup.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));

        Intent in = getIntent();
        takeLink(in);
        String given = in != null ? in.getStringExtra("target") : null;
        boolean chooser = in != null && in.getBooleanExtra("chooser", false);
        message = in != null && in.getStringExtra("msg") != null ? in.getStringExtra("msg") : "";
        if (given != null && !given.isEmpty()) { connect("tcp:" + given); return; }
        if (!chooser && UsbLink.hasDevice(this)) { connect("usb"); return; }
        if (!chooser && !recent.items.isEmpty()) {
            String t = recent.items.get(0).target;
            if (t.startsWith("ble:") && needBtPermissions()) { autoAfterPermissions = true; requestBtPermissions(); render(); return; }
            connect(t);
            return;
        }
        render();
        if (needBtPermissions()) requestBtPermissions(); else startScan();
    }

    /** A meshcore:// link (QR code scanned with the camera app): the native UI asks to add / join. */
    private void takeLink(Intent in) {
        android.net.Uri u = in != null ? in.getData() : null;
        if (u != null && "meshcore".equalsIgnoreCase(u.getScheme())) NodeLink.nativeOpenLink(u.toString());
    }

    @Override protected void onNewIntent(Intent in) {   // already running (singleInstance)
        super.onNewIntent(in);
        setIntent(in);
        takeLink(in);
        if (in != null && UsbManager.ACTION_USB_DEVICE_ATTACHED.equals(in.getAction()) && state == State.LIST) render();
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

    @Override public void onConfigurationChanged(Configuration c) {
        super.onConfigurationChanged(c);
        if (state != State.CONNECTED) render();   // column width follows the screen
    }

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
    private void requestBtPermissions() { if (Build.VERSION.SDK_INT >= 23) requestPermissions(btPermissions(), REQ_BT); }

    @Override
    public void onRequestPermissionsResult(int code, String[] perms, int[] results) {
        if (code != REQ_BT) { super.onRequestPermissionsResult(code, perms, results); return; }
        if (autoAfterPermissions) {
            autoAfterPermissions = false;
            if (!needBtPermissions() && !recent.items.isEmpty()) { connect(recent.items.get(0).target); return; }
        }
        if (state == State.LIST) { startScan(); render(); }
    }

    // ---- connecting ----
    private BluetoothAdapter adapter() {
        BluetoothManager bm = (BluetoothManager) getSystemService(Context.BLUETOOTH_SERVICE);
        return bm != null ? bm.getAdapter() : null;
    }

    private void hideKeyboard() {   // the address field's keyboard otherwise stays over the node UI (KitKat)
        View f = getCurrentFocus();
        if (f != null) ((android.view.inputmethod.InputMethodManager) getSystemService(INPUT_METHOD_SERVICE))
                .hideSoftInputFromWindow(f.getWindowToken(), 0);
    }

    private void connect(String target) {
        hideKeyboard();
        pending = target;
        state = State.CONNECTING;
        stopScan();
        render();
        if (target.equals("usb")) {
            if (!UsbLink.hasDevice(this)) { connectFailed("No USB node is plugged in."); return; }
            UsbLink.start(this);
        } else if (target.startsWith("ble:")) {
            BluetoothAdapter ba = adapter();
            if (ba == null || !ba.isEnabled()) { connectFailed("Bluetooth is off."); return; }
            if (needBtPermissions()) { connectFailed("MeshSyd needs the Bluetooth permission."); return; }
            try { BleLink.start(this, ba.getRemoteDevice(target.substring(4))); }
            catch (IllegalArgumentException e) { connectFailed("Not a Bluetooth address."); }
        } else if (target.startsWith("tcp:")) {
            prefs.edit().putString("tcp", target.substring(4)).apply();
            NodeLink.nativeSetTcpTarget(target.substring(4));   // native code opens the socket
        }
    }

    /** Saved data of this Recent node (contacts, channels, history), from an earlier connection. */
    private boolean hasOffline(Recent.Entry e) {
        return e != null && !e.id.isEmpty() && new java.io.File(getFilesDir(), e.id + "/node.snap").exists();
    }

    /** Browse a Recent node's saved data without connecting: read-only, nothing is sent (the MQTT feed works). */
    private void openOffline(Recent.Entry e) {
        pending = "offline:" + e.target;
        state = State.CONNECTING;
        stopScan();
        render();
        NodeLink.nativeOpenOffline(e.id);
    }

    private void cancel() {   // Bluetooth / USB only: a TCP attempt is the native side's, it times out
        BleLink.stop(this);
        UsbLink.stop(this);
        if (!pending.startsWith("tcp:") && !pending.startsWith("offline:")) NodeLink.nativeCancel();   // (else the next link carries on with it)
        message = "";
        showList();
    }

    /** NodeLink.onConnectFailed (native), or a failure found here. */
    void connectFailed(String why) {
        if (state == State.CONNECTED) return;
        if (pending.startsWith("ble:") && BleLink.note != null) why = BleLink.note;   // e.g. Android 4.4, stock node
        BleLink.stop(this);
        UsbLink.stop(this);
        boolean off = pending.startsWith("offline:");
        Recent.Entry e = recent.find(off ? pending.substring(8) : pending);
        String what = e != null ? e.title() : new Recent.Entry(pending, "").title();
        message = (off ? "Couldn't open " + what + " offline" : "Couldn't connect to " + what) +
                  (why == null || why.isEmpty() ? "." : ": " + why);
        failedEntry = pending.startsWith("offline:") ? null : e;
        showList();
    }

    /** NodeLink.onConnected (native): the node answered, or (id "!...") its saved data opened offline. */
    void connected(String nodeName, String id) {
        state = State.CONNECTED;
        stopScan();
        boolean offline = id != null && id.startsWith("!");
        if (!pending.isEmpty() && !offline) recent.used(pending, nodeName, id);
        hideKeyboard();
        overlay.setVisibility(View.GONE);
        LinkService.start(this, (offline ? "Offline \u00B7 " : "Connected to ") + nodeName);
        if (Build.VERSION.SDK_INT >= 33 && checkSelfPermission("android.permission.POST_NOTIFICATIONS") != PackageManager.PERMISSION_GRANTED)
            requestPermissions(new String[] { "android.permission.POST_NOTIFICATIONS" }, REQ_BT + 1);
    }

    @Override protected void onResume() {
        super.onResume();
        Notifier.foreground = true;
        Notifier.cancelAll(this);
        if (state == State.LIST) { startScan(); renderNearby(); }   // Bluetooth may have been switched on meanwhile
        usbPoll.removeCallbacks(usbCheck);
        usbPoll.postDelayed(usbCheck, 1500);
    }

    @Override protected void onPause() {
        usbPoll.removeCallbacks(usbCheck);
        Notifier.foreground = false;
        super.onPause();
    }

    /** NodeLink.restart (native): Home > Disconnect, or the link dropped. */
    void restartToConnect(String why) {
        Awake.set(this, false);
        LinkService.stop(this);
        BleLink.stop(this);
        UsbLink.stop(this);
        Intent next = new Intent(this, MeshSydActivity.class).putExtra("chooser", true).putExtra("msg", why == null ? "" : why);
        RestartActivity.restart(this, next);
    }

    private void quit() {
        stopScan();
        NodeLink.nativeOnState(-2);
    }

    private void showList() {
        state = State.LIST;
        render();
        if (!needBtPermissions()) startScan();
        usbPoll.removeCallbacks(usbCheck);
        usbPoll.postDelayed(usbCheck, 1500);
    }

    // ---- Bluetooth: paired + scanned MeshCore nodes (Nordic UART service) ----
    private void startScan() {
        BluetoothAdapter ba = adapter();
        if (ba == null || !ba.isEnabled() || needBtPermissions()) return;
        try {   // paired first (no scan needed); the node shows up as "MeshCore-<name>"
            for (BluetoothDevice d : ba.getBondedDevices())
                if (d.getType() != BluetoothDevice.DEVICE_TYPE_CLASSIC && isMeshCore(d)) addNearby(d);
        } catch (SecurityException ignored) { }
        if (scanner != null) return;
        if (Build.VERSION.SDK_INT < 21) { startScan18(ba); return; }   // KitKat: the old scan (stream mode, BleLink)
        startScan21(ba);
        if (Build.VERSION.SDK_INT < 31)
            new Handler().postDelayed(() -> { if (state == State.LIST && nearby.isEmpty()) renderNearby(); }, 6000);
    }
    @android.annotation.TargetApi(21)
    private void startScan21(BluetoothAdapter ba) {
        BluetoothLeScanner sc = ba.getBluetoothLeScanner();
        if (sc == null) return;
        if (scanCb == null) scanCb = new ScanCallback() {
            @Override public void onScanResult(int type, ScanResult r) { runOnUiThread(() -> addNearby(r.getDevice())); }
        };
        ScanFilter f = new ScanFilter.Builder().setServiceUuid(new ParcelUuid(BleLink.NUS)).build();
        ScanSettings s = new ScanSettings.Builder().setScanMode(ScanSettings.SCAN_MODE_LOW_LATENCY).build();
        try { sc.startScan(Collections.singletonList(f), s, (ScanCallback) scanCb); scanner = sc; } catch (Exception e) { }
    }
    /** Android 4.4: BluetoothAdapter.startLeScan, unfiltered (its UUID filter misses 128-bit UUIDs); keep what
     *  advertises the UART service or a MeshCore name. */
    @SuppressWarnings("deprecation")
    private void startScan18(BluetoothAdapter ba) {
        if (scanCb == null) scanCb = (BluetoothAdapter.LeScanCallback) (d, rssi, rec) -> {
            if (hasNus(rec) || bleName(d).startsWith("MeshCore")) runOnUiThread(() -> addNearby(d));
        };
        try { if (ba.startLeScan((BluetoothAdapter.LeScanCallback) scanCb)) scanner = ba; } catch (Exception ignored) { }
    }
    private static boolean hasNus(byte[] rec) {   // the 128-bit UUID, little endian, anywhere in the advert
        if (rec == null) return false;
        java.nio.ByteBuffer b = java.nio.ByteBuffer.allocate(16).order(java.nio.ByteOrder.LITTLE_ENDIAN);
        b.putLong(BleLink.NUS.getLeastSignificantBits()).putLong(BleLink.NUS.getMostSignificantBits());
        byte[] u = b.array();
        outer:
        for (int i = 0; i + 16 <= rec.length; i++) {
            for (int k = 0; k < 16; k++) if (rec[i + k] != u[k]) continue outer;
            return true;
        }
        return false;
    }
    private void stopScan() {
        if (scanner == null) return;
        try {
            if (Build.VERSION.SDK_INT < 21) stopScan18(); else stopScan21();
        } catch (Exception ignored) { }
        scanner = null;
    }
    @SuppressWarnings("deprecation")
    private void stopScan18() { ((BluetoothAdapter) scanner).stopLeScan((BluetoothAdapter.LeScanCallback) scanCb); }
    @android.annotation.TargetApi(21)
    private void stopScan21() { ((BluetoothLeScanner) scanner).stopScan((ScanCallback) scanCb); }
    private void addNearby(BluetoothDevice d) {
        for (BluetoothDevice x : nearby) if (x.getAddress().equals(d.getAddress())) return;
        nearby.add(d);
        if (state == State.LIST) renderNearby();
    }
    /** Paired devices aren't scanned: keep the ones that look like MeshCore (UART service or the name
     *  MeshCore firmware advertises), not every BLE gadget (e.g. Meshtastic radios). */
    private boolean isMeshCore(BluetoothDevice d) {
        try {
            ParcelUuid[] u = d.getUuids();
            if (u != null) for (ParcelUuid p : u) if (p.getUuid().equals(BleLink.NUS)) return true;
        } catch (SecurityException ignored) { }
        return bleName(d).startsWith("MeshCore");
    }

    private String bleName(BluetoothDevice d) {
        String n;
        try { n = d.getName(); } catch (SecurityException e) { n = null; }
        return n == null || n.isEmpty() ? d.getAddress() : n;
    }

    // ---- the screen ----
    private int dp(float v) { return (int) TypedValue.applyDimension(TypedValue.COMPLEX_UNIT_DIP, v, getResources().getDisplayMetrics()); }

    private GradientDrawable rounded(int color, float radiusDp) {
        GradientDrawable g = new GradientDrawable();
        g.setColor(color);
        g.setCornerRadius(dp(radiusDp));
        return g;
    }

    private TextView text(ViewGroup p, String s, float sp, int color, boolean bold) {
        TextView t = new TextView(this);
        t.setText(s);
        t.setTextSize(TypedValue.COMPLEX_UNIT_SP, sp);
        t.setTextColor(color);
        if (bold) t.setTypeface(Typeface.DEFAULT_BOLD);
        p.addView(t);
        return t;
    }

    private TextView button(ViewGroup p, String s, int bg, int fg, View.OnClickListener cb) {
        TextView b = text(p, s, 15, fg, true);
        b.setGravity(Gravity.CENTER);
        b.setBackground(rounded(bg, 12));
        b.setPadding(dp(18), dp(12), dp(18), dp(12));
        b.setOnClickListener(cb);
        return b;
    }

    private void section(String title) {
        TextView t = text(column, title.toUpperCase(), 12, C_TXT3, true);
        if (Build.VERSION.SDK_INT >= 21) t.setLetterSpacing(0.08f);
        ((LinearLayout.LayoutParams) t.getLayoutParams()).setMargins(dp(4), dp(22), 0, dp(8));
    }

    /** A card: round badge, title + detail, optional ✕ (remove). */
    private View row(ViewGroup p, String badge, String title, String detail, View.OnClickListener open, View.OnClickListener remove) {
        LinearLayout r = new LinearLayout(this);
        r.setOrientation(LinearLayout.HORIZONTAL);
        r.setGravity(Gravity.CENTER_VERTICAL);
        r.setBackground(rounded(C_CARD, 12));
        r.setPadding(dp(12), dp(10), dp(4), dp(10));
        r.setOnClickListener(open);
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        lp.bottomMargin = dp(8);
        p.addView(r, lp);
        TextView b = text(r, badge, 15, C_ACCENT, true);
        b.setGravity(Gravity.CENTER);
        GradientDrawable circle = new GradientDrawable();
        circle.setShape(GradientDrawable.OVAL);
        circle.setColor(C_ACC_SOFT);
        b.setBackground(circle);
        b.setLayoutParams(new LinearLayout.LayoutParams(dp(38), dp(38)));
        LinearLayout tc = new LinearLayout(this);
        tc.setOrientation(LinearLayout.VERTICAL);
        tc.setPadding(dp(12), 0, dp(8), 0);
        r.addView(tc, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1));
        text(tc, title, 16, C_TXT, true).setSingleLine(true);
        text(tc, detail, 13, C_TXT2, false).setSingleLine(true);
        if (remove != null) {
            TextView x = text(r, "✕", 18, C_TXT3, false);
            x.setGravity(Gravity.CENTER);
            x.setLayoutParams(new LinearLayout.LayoutParams(dp(44), dp(44)));
            x.setContentDescription("Remove");
            x.setOnClickListener(remove);
        }
        return r;
    }

    private void render() {
        column.removeAllViews();
        nearbyBox = null;
        int w = Math.min(getResources().getDisplayMetrics().widthPixels, dp(560));
        column.setLayoutParams(new FrameLayout.LayoutParams(w, ViewGroup.LayoutParams.WRAP_CONTENT, Gravity.CENTER_HORIZONTAL));
        column.setPadding(dp(18), dp(28), dp(18), dp(24));

        text(column, "MeshSyd", 28, C_TXT, true);
        text(column, "Connect to a MeshCore companion node", 14, C_TXT2, false);

        if (state == State.CONNECTING) {
            boolean off = pending.startsWith("offline:");
            Recent.Entry e = recent.find(off ? pending.substring(8) : pending);
            if (e == null) e = new Recent.Entry(pending, "");
            LinearLayout card = new LinearLayout(this);
            card.setOrientation(LinearLayout.VERTICAL);
            card.setGravity(Gravity.CENTER_HORIZONTAL);
            card.setBackground(rounded(C_CARD, 14));
            card.setPadding(dp(18), dp(24), dp(18), dp(20));
            LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            lp.topMargin = dp(28);
            column.addView(card, lp);
            ProgressBar pb = new ProgressBar(this);
            card.addView(pb, new LinearLayout.LayoutParams(dp(40), dp(40)));
            TextView t = text(card, (off ? "Opening " : "Connecting to ") + e.title() + "…", 17, C_TXT, true);
            t.setPadding(0, dp(14), 0, dp(2));
            text(card, off ? "Saved data, offline" : e.detail(), 13, C_TXT2, false);
            if (!off && !pending.startsWith("tcp:")) {
                TextView c = button(card, "Cancel", C_CARD2, C_TXT, v -> cancel());
                ((LinearLayout.LayoutParams) c.getLayoutParams()).topMargin = dp(18);
            }
            return;
        }

        if (!message.isEmpty()) {
            TextView m = text(column, message, 14, C_RED, false);
            m.setBackground(rounded(C_RED_BG, 10));
            m.setPadding(dp(14), dp(10), dp(14), dp(10));
            ((LinearLayout.LayoutParams) m.getLayoutParams()).topMargin = dp(18);
            if (hasOffline(failedEntry)) {
                final Recent.Entry fe = failedEntry;
                TextView b = button(column, "Open " + fe.title() + " offline", C_CARD2, C_ACCENT, v -> openOffline(fe));
                ((LinearLayout.LayoutParams) b.getLayoutParams()).topMargin = dp(10);
            }
        }

        usbShown = UsbLink.hasDevice(this);
        if (usbShown) {
            section("USB");
            row(column, "U", "USB serial node", "Plugged in", v -> connect("usb"), null);
        }

        if (!recent.items.isEmpty()) {
            section("Recent");
            for (Recent.Entry e : new ArrayList<>(recent.items)) {
                View r = row(column, e.kind().substring(0, 1), e.title(), e.detail(), v -> connect(e.target),
                    v -> { recent.remove(e); render(); });
                if (hasOffline(e)) {   // its saved data, without connecting
                    TextView o = text((ViewGroup) r, "Offline", 13, C_ACCENT, true);
                    o.setGravity(Gravity.CENTER);
                    o.setBackground(rounded(C_ACC_SOFT, 10));
                    o.setPadding(dp(10), dp(6), dp(10), dp(6));
                    o.setContentDescription("Open offline");
                    o.setOnClickListener(v -> openOffline(e));
                    ViewGroup g = (ViewGroup) r;   // before the ✕
                    g.removeView(o);
                    g.addView(o, g.getChildCount() - 1);
                }
            }
        }

        section("Nearby Bluetooth");
        nearbyBox = new LinearLayout(this);
        nearbyBox.setOrientation(LinearLayout.VERTICAL);
        column.addView(nearbyBox);
        renderNearby();

        section("Network");
        LinearLayout net = new LinearLayout(this);
        net.setOrientation(LinearLayout.HORIZONTAL);
        net.setGravity(Gravity.CENTER_VERTICAL);
        column.addView(net);
        EditText addr = new EditText(this);
        addr.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_VARIATION_URI);
        addr.setSingleLine(true);
        addr.setImeOptions(EditorInfo.IME_ACTION_GO);
        addr.setHint("host:port (WiFi companion)");
        addr.setText(prefs.getString("tcp", ""));
        addr.setTextColor(C_TXT);
        addr.setHintTextColor(C_TXT3);
        addr.setTextSize(TypedValue.COMPLEX_UNIT_SP, 15);
        GradientDrawable box = rounded(C_CARD, 12);
        box.setStroke(dp(1), C_BORDER);
        addr.setBackground(box);
        addr.setPadding(dp(14), dp(12), dp(14), dp(12));
        net.addView(addr, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1));
        Runnable go = () -> {
            String a = addr.getText().toString().trim();
            if (!a.isEmpty()) { message = ""; connect("tcp:" + a); }
        };
        addr.setOnEditorActionListener((v, id, ev) -> { go.run(); return true; });
        TextView c = button(net, "Connect", C_ACCENT, C_ACC_INK, v -> go.run());
        ((LinearLayout.LayoutParams) c.getLayoutParams()).leftMargin = dp(8);

        TextView q = button(column, "Quit", C_BG, C_TXT2, v -> quit());
        LinearLayout.LayoutParams qp = (LinearLayout.LayoutParams) q.getLayoutParams();
        qp.topMargin = dp(26);
        qp.gravity = Gravity.CENTER_HORIZONTAL;
    }

    private void renderNearby() {
        if (nearbyBox == null) return;
        nearbyBox.removeAllViews();
        BluetoothAdapter ba = adapter();
        String note = null;
        if (ba == null) note = "This device has no Bluetooth.";
        else if (!ba.isEnabled()) note = "Bluetooth is off.";
        else if (needBtPermissions()) note = "Allow Bluetooth to find nodes nearby.";
        int shown = 0;
        if (note == null) {
            for (BluetoothDevice d : nearby) {
                if (recent.find("ble:" + d.getAddress()) != null) continue;   // already under Recent
                boolean paired;
                try { paired = d.getBondState() == BluetoothDevice.BOND_BONDED; } catch (SecurityException e) { paired = false; }
                row(nearbyBox, "B", bleName(d), d.getAddress() + (paired ? " · paired" : ""),
                    v -> { message = ""; connect("ble:" + d.getAddress()); }, null);
                shown++;
            }
            if (shown == 0) note = Build.VERSION.SDK_INT < 31 ? "Searching… (Location must be on to scan)" : "Searching…";
        }
        if (note != null) {
            TextView t = text(nearbyBox, note, 14, C_TXT3, false);
            t.setPadding(dp(4), 0, 0, 0);
            if (needBtPermissions() && ba != null && ba.isEnabled()) t.setOnClickListener(v -> requestBtPermissions());
        }
    }

    @Override
    protected void onDestroy() {
        Awake.set(this, false);
        LinkService.stop(this);
        stopScan();
        UsbLink.stop(this);
        BleLink.stop(this);
        if (NodeLink.activity == this) NodeLink.activity = null;
        super.onDestroy();
    }
}
