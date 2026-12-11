package com.meshsyd.app;

import android.os.Build;
import android.app.Activity;
import android.content.Intent;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.graphics.Matrix;
import android.media.ExifInterface;
import android.net.Uri;
import android.util.Log;
import android.widget.Toast;

import com.google.zxing.integration.android.IntentIntegrator;
import com.google.zxing.integration.android.IntentResult;

import java.io.File;
import java.io.FileOutputStream;
import java.io.InputStream;

/**
 * Pictures of nodes and the QR scanner, for the native UI (NodeLink.pickPicture / scanQr).
 * A picture is written the way host/app/Pictures.cpp reads it: the centre square, SIZE x SIZE,
 * "MSP1", width and height (u16 LE), then RGB. Low resolution on purpose: just enough for the
 * biggest avatar on screen.
 */
final class Pictures {
    static final int SIZE = 160;
    static final int REQ_PICK = 0x5049;   // "PI"
    private static String pendingPath;    // where the chosen picture goes

    static void pick(Activity a, String path) {
        pendingPath = path;
        Intent i = new Intent(Intent.ACTION_GET_CONTENT);
        i.setType("image/*");
        i.addCategory(Intent.CATEGORY_OPENABLE);
        try {
            a.startActivityForResult(Intent.createChooser(i, "Choose a picture"), REQ_PICK);
        } catch (Exception e) {
            Toast.makeText(a, "No app to choose pictures with", Toast.LENGTH_LONG).show();
        }
    }

    /** ZXing's own camera screen: works without Google Play services (Fire tablets). */
    static void scanQr(Activity a) {
        new IntentIntegrator(a)
                .setDesiredBarcodeFormats(IntentIntegrator.QR_CODE)
                .setPrompt("Point at the MeshCore QR code")
                .setBeepEnabled(false)
                .setOrientationLocked(false)
                .initiateScan();
    }

    /** From the activity's onActivityResult: true when it was ours. */
    static boolean onResult(Activity a, int req, int res, Intent data) {
        if (req == REQ_PICK) {
            String path = pendingPath;
            pendingPath = null;
            if (res == Activity.RESULT_OK && data != null && data.getData() != null && path != null) {
                Uri uri = data.getData();
                new Thread(() -> {   // decoding a camera photo takes a moment
                    boolean ok = save(a, uri, path);
                    a.runOnUiThread(() -> {
                        if (ok) NodeLink.nativePicturesChanged();
                        else Toast.makeText(a, "Could not read that picture", Toast.LENGTH_LONG).show();
                    });
                }).start();
            }
            return true;
        }
        IntentResult r = IntentIntegrator.parseActivityResult(req, res, data);
        if (r == null) return false;
        String text = r.getContents();
        if (text == null) return true;   // cancelled
        if (text.regionMatches(true, 0, "meshcore://", 0, 11)) NodeLink.nativeOpenLink(text);
        else Toast.makeText(a, "Not a MeshCore QR code", Toast.LENGTH_LONG).show();
        return true;
    }

    private static boolean save(Activity a, Uri uri, String path) {
        try {
            BitmapFactory.Options o = new BitmapFactory.Options();
            o.inJustDecodeBounds = true;
            try (InputStream in = a.getContentResolver().openInputStream(uri)) { BitmapFactory.decodeStream(in, null, o); }
            if (o.outWidth <= 0 || o.outHeight <= 0) return false;
            int s = 1;   // decode at no more than ~2x the size we keep
            while (Math.min(o.outWidth, o.outHeight) / (s * 2) >= SIZE * 2) s *= 2;
            BitmapFactory.Options d = new BitmapFactory.Options();
            d.inSampleSize = s;
            Bitmap b;
            try (InputStream in = a.getContentResolver().openInputStream(uri)) { b = BitmapFactory.decodeStream(in, null, d); }
            if (b == null) return false;
            int rot = 0;
            if (Build.VERSION.SDK_INT >= 24) try (InputStream in = a.getContentResolver().openInputStream(uri)) {   // KitKat: no rotation
                switch (new ExifInterface(in).getAttributeInt(ExifInterface.TAG_ORIENTATION, ExifInterface.ORIENTATION_NORMAL)) {
                    case ExifInterface.ORIENTATION_ROTATE_90: rot = 90; break;
                    case ExifInterface.ORIENTATION_ROTATE_180: rot = 180; break;
                    case ExifInterface.ORIENTATION_ROTATE_270: rot = 270; break;
                }
            } catch (Exception ignored) { }
            int side = Math.min(b.getWidth(), b.getHeight());
            Matrix m = new Matrix();
            m.postRotate(rot);
            m.postScale((float) SIZE / side, (float) SIZE / side);
            Bitmap sq = Bitmap.createBitmap(b, (b.getWidth() - side) / 2, (b.getHeight() - side) / 2, side, side, m, true);
            int w = sq.getWidth(), h = sq.getHeight();
            int[] px = new int[w * h];
            sq.getPixels(px, 0, w, 0, 0, w, h);
            byte[] out = new byte[8 + w * h * 3];
            out[0] = 'M'; out[1] = 'S'; out[2] = 'P'; out[3] = '1';
            out[4] = (byte) w; out[5] = (byte) (w >> 8); out[6] = (byte) h; out[7] = (byte) (h >> 8);
            for (int i = 0; i < w * h; i++) {
                out[8 + i * 3] = (byte) (px[i] >> 16);
                out[9 + i * 3] = (byte) (px[i] >> 8);
                out[10 + i * 3] = (byte) px[i];
            }
            File f = new File(path);
            File dir = f.getParentFile();
            if (dir != null) dir.mkdirs();
            File tmp = new File(path + ".tmp");
            try (FileOutputStream fo = new FileOutputStream(tmp)) { fo.write(out); }
            return tmp.renameTo(f);
        } catch (Exception e) {
            Log.w("MeshSyd", "picture: " + e);
            return false;
        }
    }
}
