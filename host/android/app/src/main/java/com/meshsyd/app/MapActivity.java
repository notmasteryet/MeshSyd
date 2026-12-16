package com.meshsyd.app;

import android.app.Activity;
import android.content.Intent;
import android.content.SharedPreferences;
import android.graphics.Color;
import android.net.Uri;
import android.os.Bundle;
import android.view.Gravity;
import android.view.KeyEvent;
import android.view.View;
import android.view.ViewGroup;
import android.webkit.WebChromeClient;
import android.webkit.WebResourceRequest;
import android.webkit.WebSettings;
import android.webkit.WebView;
import android.webkit.WebViewClient;
import android.widget.Button;
import android.widget.LinearLayout;

/**
 * Map, for now: a web view of community maps (Settings > Map: their URLs, already filled in with the center),
 * with a bar to go back, switch maps, or open the page in the browser. Taps on nodes work as in a browser. A node
 * the page shows (its key, 8+ hex digits, in the address or newly on the page, e.g. its details popup): one of
 * our contacts gets a bar to open it in MeshSyd; another, with its full key, a bar to add it.
 * The app (and its link to the node) keeps running behind it. Remembers the last map shown.
 */
public class MapActivity extends Activity {
    private String[][] maps;                 // { name, url }
    private String[][] contacts;             // { key hex (lowercase), name }
    private WebView web;
    private Button[] tabs;
    private Button contactBtn;
    private String contactKey;               // the contact to open, or
    private String addLink;                  // meshcore://contact/add?... for a node not in contacts
    private String urlKey;
    private android.content.ClipboardManager clip;
    /** The page copied something ("Link copied"): a node key in it gets the bar, as on the page. */
    private final android.content.ClipboardManager.OnPrimaryClipChangedListener clipListener = () -> {
        String t = NodeLink.clipText(this);
        java.util.regex.Matcher m = HEX.matcher(t);
        String best = null;
        while (m.find()) {
            String h = m.group();
            if (contactFor(h) != null || h.length() == 64) { best = h; break; }
        }
        if (best != null) offer(best, t);
    };                   // a node from the address, kept over the page's (none there)

    /** Watches the page for keys (64 hex digits, or a contact's 8+) that newly appear, e.g. in a node's details,
     *  and reports the latest still shown with the text around it ("" when it's gone). */
    private static final String WATCH_JS =
        "(function(){if(window.__msyd)return;window.__msyd=1;var seen={},cur='',t=0,full=[];" +
        // MeshMapper: its details show an 8-digit prefix; its repeater list has the full keys and names
        "if(/meshmapper/.test(location.host))fetch('/?ajax=1&request=repeaters').then(function(r){return r.json();})" +
        ".then(function(j){full=(j||[]).filter(function(r){return r&&r.hex_id&&r.hex_id.length==64;});}).catch(function(){});" +
        "function lookup(k){if(k.length>=64)return null;k=k.toLowerCase();for(var i=0;i<full.length;i++)" +
        "if(full[i].hex_id.toLowerCase().indexOf(k)==0)return full[i];return null;}" +
        // a shortened key on the page (CoreScope: 16 digits and "…"): the full one in a link next to it
        "function linked(k){k=k.toLowerCase();var a=document.querySelectorAll('a[href]');for(var i=0;i<a.length;i++){" +
        "var m=(a[i].getAttribute('href')||'').match(/[0-9a-fA-F]{64}/);if(m&&m[0].toLowerCase().indexOf(k)==0)return m[0];}return null;}" +
        "var re=/[0-9a-fA-F]{8,64}/g;" +
        "function ctx(k){var w=document.createTreeWalker(document.body,NodeFilter.SHOW_TEXT),n;" +
        "while((n=w.nextNode())){if(n.nodeValue.indexOf(k)>=0){var e=n.parentElement;" +
        "while(e.parentElement&&e.parentElement!==document.body&&(e.parentElement.innerText||'').length<700)e=e.parentElement;" +
        "return e.innerText||'';}}return '';}" +
        "function scan(){t=0;var txt=document.body?document.body.innerText:'',m=txt.match(re)||[],now={},fresh=null;" +
        "for(var i=0;i<m.length;i++){now[m[i]]=1;if(!seen[m[i]])fresh=m[i];}" +
        "if(fresh){cur=fresh;var f=lookup(cur);" +
        "var l=f?null:linked(cur);" +
        "MeshSyd.found(f?f.hex_id+'\t'+(f.name||'')+'\nRepeater':(l||cur)+'\t'+ctx(cur));}" +
        "else if(cur&&!now[cur]){cur='';MeshSyd.found('');}seen=now;}" +
        "new MutationObserver(function(){if(!t)t=setTimeout(scan,400);})" +
        ".observe(document.documentElement,{childList:true,subtree:true,characterData:true});scan();})();";
    private SharedPreferences prefs;

    @Override
    protected void onCreate(Bundle saved) {
        super.onCreate(saved);
        prefs = getSharedPreferences("map", MODE_PRIVATE);
        float dp = getResources().getDisplayMetrics().density;
        int first = -1;
        java.util.ArrayList<String[]> ml = new java.util.ArrayList<>();
        String[] lines = String.valueOf(getIntent().getStringExtra("maps")).split("\n");
        for (int i = 0; i < lines.length; i++) {
            if (i == 0) { try { first = Integer.parseInt(lines[0].trim()); } catch (Exception ignored) { } continue; }
            int t = lines[i].indexOf('\t');
            if (t > 0) ml.add(new String[] { lines[i].substring(0, t), lines[i].substring(t + 1) });
        }
        if (ml.isEmpty()) ml.add(new String[] { "CoreScope", "https://corescope.oklahomamesh.org/#/map" });
        maps = ml.toArray(new String[0][]);
        java.util.ArrayList<String[]> cl = new java.util.ArrayList<>();
        String cs = getIntent().getStringExtra("contacts");
        if (cs != null)
            for (String l : cs.split("\n")) {
                int t = l.indexOf('\t');
                if (t >= 8) cl.add(new String[] { l.substring(0, t).toLowerCase(java.util.Locale.ROOT), l.substring(t + 1) });
            }
        contacts = cl.toArray(new String[0][]);
        tabs = new Button[maps.length];

        LinearLayout root = new LinearLayout(this);
        root.setOrientation(LinearLayout.VERTICAL);
        root.setBackgroundColor(Color.rgb(11, 18, 21));

        LinearLayout bar = new LinearLayout(this);
        bar.setOrientation(LinearLayout.HORIZONTAL);
        bar.setGravity(Gravity.CENTER_VERTICAL);
        int pad = (int) (4 * dp);
        bar.setPadding(pad, pad, pad, pad);
        bar.addView(button("←", v -> finish()), wrap());   // back to MeshSyd
        for (int i = 0; i < maps.length; i++) {
            final int k = i;
            tabs[i] = button(maps[i][0], v -> show(k));
            LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1);
            bar.addView(tabs[i], lp);
        }
        bar.addView(button("Browser", v -> {   // the page as it is now, in the browser
            String u = web.getUrl();
            if (u == null) return;
            try { startActivity(new Intent(Intent.ACTION_VIEW, Uri.parse(u))); } catch (Exception ignored) { }
        }), wrap());
        root.addView(bar, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        contactBtn = button("", v -> {   // the page's node: open our contact, or add it (MeshSyd asks first)
            if (contactKey != null) NodeLink.nativeOpenLink("meshsyd://contact/" + contactKey);
            else if (addLink != null) NodeLink.nativeOpenLink(addLink);
            else return;
            finish();
        });
        contactBtn.setVisibility(View.GONE);
        root.addView(contactBtn, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));

        web = new WebView(this);
        WebSettings s = web.getSettings();
        s.setJavaScriptEnabled(true);
        s.setDomStorageEnabled(true);
        s.setDatabaseEnabled(true);
        s.setLoadWithOverviewMode(true);
        s.setUseWideViewPort(true);
        s.setBuiltInZoomControls(true);
        s.setDisplayZoomControls(false);
        s.setSupportMultipleWindows(false);   // target=_blank links open here
        web.setWebChromeClient(new WebChromeClient());
        web.addJavascriptInterface(new Object() {
            @android.webkit.JavascriptInterface
            public void found(String s) { runOnUiThread(() -> onPageNode(s)); }
        }, "MeshSyd");
        web.setWebViewClient(new WebViewClient() {
            @Override
            public boolean shouldOverrideUrlLoading(WebView v, WebResourceRequest r) {
                return external(r.getUrl());
            }
            @Override
            @SuppressWarnings("deprecation")
            public boolean shouldOverrideUrlLoading(WebView v, String url) {   // Android 6 and older
                return external(Uri.parse(url));
            }
            @Override
            public void doUpdateVisitedHistory(WebView v, String url, boolean reload) {   // also in-page (#/..., pushState)
                findContact(url);
            }
            @Override
            public void onPageFinished(WebView v, String url) {
                findContact(url);
                v.evaluateJavascript(WATCH_JS, null);
            }
        });
        root.addView(web, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, 0, 1));
        setContentView(root);

        clip = (android.content.ClipboardManager) getSystemService(CLIPBOARD_SERVICE);
        if (clip != null) clip.addPrimaryClipChangedListener(clipListener);
        if (saved != null) web.restoreState(saved);
        else show(first >= 0 ? first : prefs.getInt("last", 0));
    }

    private static final java.util.regex.Pattern HEX = java.util.regex.Pattern.compile("[0-9a-fA-F]{8,64}");

    /** A key (8+ hex digits, any case) in the address: one of our contacts, offer to open it. */
    private void findContact(String url) {
        urlKey = null;
        if (url != null) {
            java.util.regex.Matcher m = HEX.matcher(url);
            while (m.find() && urlKey == null) if (contactFor(m.group()) != null) urlKey = m.group();
        }
        offer(urlKey, "");
    }

    /** The page shows a node ("key\tits text", or "" when it's gone): offer to open or add it. */
    private void onPageNode(String s) {
        int t = s.indexOf('\t');
        if (t < 0) { offer(urlKey, ""); return; }
        offer(s.substring(0, t), s.substring(t + 1));
    }

    private String[] contactFor(String hex) {
        String h = hex.toLowerCase(java.util.Locale.ROOT);
        for (String[] c : contacts) if (c[0].startsWith(h) || (h.length() >= c[0].length() && h.startsWith(c[0]))) return c;
        return null;
    }

    private void offer(String key, String text) {
        contactKey = null; addLink = null;
        String[] c = key == null ? null : contactFor(key);
        if (c != null) {
            contactKey = c[0];
            contactBtn.setText("Open contact: " + c[1]);
        } else if (key != null && key.length() == 64) {   // a full key: we can add it
            String name = guessName(text, key);
            int type = guessType(text);
            addLink = "meshcore://contact/add?name=" + Uri.encode(name) + "&public_key=" + key.toLowerCase(java.util.Locale.ROOT)
                    + "&type=" + type;
            contactBtn.setText("Add contact: " + name);
        }
        contactBtn.setVisibility(contactKey != null || addLink != null ? View.VISIBLE : View.GONE);
    }

    /** Its role in the details: a line of its own ("REPEATER", "Role" then "room"), else a word anywhere. */
    private static int guessType(String text) {
        for (String l : text.split("\n")) {
            String w = l.trim().toLowerCase(java.util.Locale.ROOT);
            if (w.equals("repeater")) return 2;
            if (w.equals("room") || w.equals("room server")) return 3;
            if (w.equals("sensor")) return 4;
            if (w.equals("companion") || w.equals("client") || w.equals("chat")) return 1;
        }
        String low = text.toLowerCase(java.util.Locale.ROOT);
        return low.contains("room server") ? 3 : low.contains("sensor") ? 4 : low.contains("companion") ? 1 : 2;
    }

    /** The node's name in its details: the first line that isn't the key, a number or a "Label:" field. */
    private static String guessName(String text, String key) {
        for (String l : text.split("\n")) {
            l = l.trim();
            if (l.isEmpty() || l.contains(key) || HEX.matcher(l).matches() || l.matches("[-+0-9.,:%\\s]+")) continue;
            if (l.endsWith(":") || l.length() > 40) continue;
            return l;
        }
        return key.substring(0, 8);
    }

    /** Web pages stay here; anything else (mailto:, geo:, intent:) goes to whatever app handles it. */
    private boolean external(Uri u) {
        String sc = u.getScheme();
        if ("http".equals(sc) || "https".equals(sc)) return false;
        try { startActivity(new Intent(Intent.ACTION_VIEW, u)); } catch (Exception ignored) { }
        return true;
    }

    private void show(int k) {
        if (k < 0 || k >= maps.length) k = 0;
        prefs.edit().putInt("last", k).apply();
        for (int i = 0; i < tabs.length; i++) tabs[i].setAlpha(i == k ? 1f : 0.55f);
        web.loadUrl(maps[k][1]);
    }

    private Button button(String text, View.OnClickListener l) {
        Button b = new Button(this);
        b.setText(text);
        b.setAllCaps(false);
        b.setOnClickListener(l);
        return b;
    }

    private static LinearLayout.LayoutParams wrap() {
        return new LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
    }

    @Override
    protected void onSaveInstanceState(Bundle out) {
        super.onSaveInstanceState(out);
        web.saveState(out);
    }

    @Override
    public boolean onKeyDown(int code, KeyEvent e) {   // back: the page's history first, then MeshSyd
        if (code == KeyEvent.KEYCODE_BACK && web.canGoBack()) { web.goBack(); return true; }
        return super.onKeyDown(code, e);
    }

    @Override
    protected void onDestroy() {
        if (clip != null) clip.removePrimaryClipChangedListener(clipListener);
        if (web != null) { web.stopLoading(); web.destroy(); }
        super.onDestroy();
    }
}
