package com.meshsyd.app;

import android.content.Intent;
import android.content.SharedPreferences;
import android.os.Bundle;
import org.libsdl.app.SDLActivity;

/**
 * SDL hosts the native MeshSyd UI (host/app/main_sdl.cpp); this picks what it connects to and passes
 * it as argv[1]: "usb" when a serial adapter is plugged in, otherwise a TCP address.
 *
 * TCP address: the last one given with
 *   adb shell am start -n com.meshsyd.app/.MeshSydActivity --es target 192.168.1.50:5000
 * default 10.0.2.2:5000 (the computer, from the emulator: python3 host/tools/fake_node.py --tcp 5000).
 */
public class MeshSydActivity extends SDLActivity {
    private String target = "usb";

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        target = chooseTarget(getIntent());
        super.onCreate(savedInstanceState);   // loads libSDL2.so / libmain.so
        if ("usb".equals(target)) UsbLink.start(this);
    }

    private String chooseTarget(Intent intent) {
        SharedPreferences p = getSharedPreferences("meshsyd", MODE_PRIVATE);
        String given = intent != null ? intent.getStringExtra("target") : null;
        if (given != null && !given.isEmpty()) {
            p.edit().putString("target", given).apply();
            return given;
        }
        if (UsbLink.hasDevice(this)) return "usb";
        return p.getString("target", "10.0.2.2:5000");
    }

    @Override
    protected String[] getLibraries() { return new String[] { "c++_shared", "SDL2", "main" }; }

    @Override
    protected String[] getArguments() { return new String[] { target }; }

    @Override
    protected void onDestroy() {
        UsbLink.stop(this);
        super.onDestroy();
    }
}
