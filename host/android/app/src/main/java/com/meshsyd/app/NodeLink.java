package com.meshsyd.app;

/**
 * The one connection to the node, shared by USB (UsbLink) and Bluetooth (BleLink). Native code sees a
 * byte stream in the serial companion framing ('<' len16 payload out, '>' len16 payload in) and calls
 * write(); links feed received bytes with nativeOnData and report state with nativeOnState:
 * 1 open, -1 failed / disconnected, -2 the user quit. A TCP address picked in the connect dialog is
 * handed over with nativeSetTcpTarget (native code opens the socket itself).
 */
public final class NodeLink {
    static native void nativeInit();
    static native void nativeOnData(byte[] data);
    static native void nativeOnState(int state);
    static native void nativeCancel();   // Cancel on the connection screen: the running attempt ends quietly
    static native void nativeSetTcpTarget(String target);
    static native void nativeOpenOffline(String id);   // browse a node's saved data (no link)
    static native void nativeSetImeInset(int px);
    static native void nativePicturesChanged();         // a picture was written (Pictures.java)
    static native void nativeOpenLink(String url);   // meshcore://contact/add?... / channel/add?...   // window pixels covered by the system keyboard

    interface Writer { boolean write(byte[] stream); }
    static volatile Writer writer;

    /** Called from the native (SDL) thread. */
    public static boolean write(byte[] data) {
        Writer w = writer;
        return w != null && w.write(data);
    }

    /** USB serial: DTR (a repeater's nRF52 console speaks only with it up). false: not USB. */
    interface Dtr { boolean set(boolean on); }
    static volatile Dtr dtr;
    public static boolean isUsb() { return dtr != null; }
    public static boolean setDtr(boolean on) {
        Dtr d = dtr;
        return d != null && d.set(on);
    }

    // ---- the connection screen (MeshSydActivity), called from the native (SDL) thread ----
    static volatile MeshSydActivity activity;

    /** An attempt failed: back to the connection screen, showing why. */
    public static void onConnectFailed(String why) {
        MeshSydActivity a = activity;
        if (a != null) a.runOnUiThread(() -> a.connectFailed(why));
    }
    /** The node answered (or its saved data opened offline: id starts with "!"): hide the screen; remember it
     *  in Recent under its name and data folder id. */
    public static void onConnected(String nodeName, String id) {
        MeshSydActivity a = activity;
        if (a != null) a.runOnUiThread(() -> a.connected(nodeName, id));
    }
    /** Disconnect (Home) or the link dropped: restart into the connection screen. */
    public static void restart(String why) {
        MeshSydActivity a = activity;
        if (a != null) a.runOnUiThread(() -> a.restartToConnect(why));
    }

    /** The text field about to open (native, "1" a message, "0" any other): the keyboard's input type. */
    public static void imeKind(String k) {
        MeshSydActivity a = activity;
        if (a != null) a.runOnUiThread(() -> org.libsdl.app.MeshSydEdit.setKind(a, "1".equals(k) ? 1 : 0));
    }

    /** The text field about to open: its text before the cursor, so the keyboard can delete it. */
    public static void imeText(String before) {
        MeshSydActivity a = activity;
        if (a != null) a.runOnUiThread(() -> org.libsdl.app.MeshSydEdit.setText(a, before));
    }

    /** The clipboard as text (any kind of clip: plain, HTML, a link), "" if none. */
    static String clipText(android.content.Context c) {
        try {
            android.content.ClipboardManager cm = (android.content.ClipboardManager) c.getSystemService(android.content.Context.CLIPBOARD_SERVICE);
            android.content.ClipData d = cm != null ? cm.getPrimaryClip() : null;
            if (d == null || d.getItemCount() == 0) return "";
            CharSequence t = d.getItemAt(0).coerceToText(c);
            return t != null ? t.toString() : "";
        } catch (Exception e) { return ""; }
    }

    /** Contacts > + > Paste: the clipboard to the native UI ("paste:" + text, taken like a link). */
    public static void pasteContact(String unused) {
        MeshSydActivity a = activity;
        if (a != null) a.runOnUiThread(() -> nativeOpenLink("paste:" + clipText(a)));
    }

    /** Settings > Map / a contact's Map: community maps in a web view (MapActivity). maps: "first\nname\turl\n...",
     *  contacts: "key hex\tname\n..." (a map page showing one of them offers to open it here). */
    public static void openMap(String maps, String contacts) {
        MeshSydActivity a = activity;
        if (a != null) a.runOnUiThread(() -> a.startActivity(new android.content.Intent(a, MapActivity.class)
                .putExtra("maps", maps).putExtra("contacts", contacts)));
    }

    /** "Stay awake" (native, "1"/"0"): hold or release the CPU and Wi-Fi locks. */
    public static void keepAwake(String on) {
        MeshSydActivity a = activity;
        if (a != null) Awake.set(a.getApplicationContext(), "1".equals(on));
    }

    /** Native UI: choose a picture for a node; written to path (Pictures.java). */
    public static void pickPicture(String path) {
        MeshSydActivity a = activity;
        if (a != null) a.runOnUiThread(() -> Pictures.pick(a, path));
    }

    /** Native UI: scan a MeshCore QR code with the camera; the link comes back as nativeOpenLink. */
    public static void scanQr(String unused) {
        MeshSydActivity a = activity;
        if (a != null) a.runOnUiThread(() -> Pictures.scanQr(a));
    }

    /** A message arrived (native thread): notify when the app isn't on screen. */
    public static void notifyMessage(String conv, String text) {
        MeshSydActivity a = activity;
        if (a != null) Notifier.message(a.getApplicationContext(), conv, text);
    }

    private NodeLink() { }
}
