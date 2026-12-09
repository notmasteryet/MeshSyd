package com.meshsyd.app;

import android.content.SharedPreferences;
import java.util.ArrayList;
import java.util.List;
import org.json.JSONArray;
import org.json.JSONObject;

/**
 * Recent connections, newest first, in SharedPreferences ("recent", JSON). A target is
 * "ble:<address>", "tcp:<host:port>" or "usb"; the name is what the node called itself; the id is the node's
 * saved-data folder (first 4 bytes of its public key, hex), for browsing it offline.
 */
final class Recent {
    static final int MAX = 8;

    static final class Entry {
        final String target;
        String name, id = "";
        Entry(String target, String name) { this.target = target; this.name = name == null ? "" : name; }
        String kind() { return target.startsWith("ble:") ? "Bluetooth" : target.startsWith("tcp:") ? "Network" : "USB"; }
        String address() { int i = target.indexOf(':'); return i < 0 ? "" : target.substring(i + 1); }
        String title() { return !name.isEmpty() ? name : target.equals("usb") ? "USB serial" : address(); }
        String detail() { return target.equals("usb") ? "USB" : kind() + " · " + address(); }
    }

    private final SharedPreferences prefs;
    final List<Entry> items = new ArrayList<>();

    Recent(SharedPreferences prefs) {
        this.prefs = prefs;
        try {
            JSONArray a = new JSONArray(prefs.getString("recent", "[]"));
            for (int i = 0; i < a.length(); i++) {
                JSONObject o = a.getJSONObject(i);
                Entry e = new Entry(o.getString("t"), o.optString("n", ""));
                e.id = o.optString("i", "");
                items.add(e);
            }
        } catch (Exception ignored) { }
        String last = prefs.getString("last", "");   // before the Recent list: one "last" target
        if (items.isEmpty() && !last.isEmpty()) { items.add(new Entry(last, "")); save(); }
    }

    Entry find(String target) {
        for (Entry e : items) if (e.target.equals(target)) return e;
        return null;
    }

    /** Connected: to the front, with the node's name. */
    void used(String target, String name, String id) {
        Entry e = find(target);
        if (e != null) items.remove(e); else e = new Entry(target, "");
        if (name != null && !name.isEmpty()) e.name = name;
        if (id != null && !id.isEmpty()) e.id = id;
        items.add(0, e);
        while (items.size() > MAX) items.remove(items.size() - 1);
        save();
    }

    void remove(Entry e) { items.remove(e); save(); }

    private void save() {
        JSONArray a = new JSONArray();
        try {
            for (Entry e : items) a.put(new JSONObject().put("t", e.target).put("n", e.name).put("i", e.id));
        } catch (Exception ignored) { }
        prefs.edit().putString("recent", a.toString()).remove("last").apply();
    }
}
