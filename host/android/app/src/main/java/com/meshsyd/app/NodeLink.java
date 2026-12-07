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
    static native void nativeSetTcpTarget(String target);
    static native void nativeSetImeInset(int px);   // window pixels covered by the system keyboard

    interface Writer { boolean write(byte[] stream); }
    static volatile Writer writer;

    /** Called from the native (SDL) thread. */
    public static boolean write(byte[] data) {
        Writer w = writer;
        return w != null && w.write(data);
    }

    private NodeLink() { }
}
