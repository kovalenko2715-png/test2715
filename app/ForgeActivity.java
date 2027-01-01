package org.kovalenko.bloodforge;

import android.app.NativeActivity;
import android.content.Intent;
import android.database.Cursor;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.net.Uri;
import android.provider.OpenableColumns;
import android.util.Base64;
import java.io.ByteArrayOutputStream;
import java.io.InputStream;

// The one thing a plain NativeActivity cannot do: receive the file chosen in the system file manager.
public class ForgeActivity extends NativeActivity {
    public int pickState;        // 0 waiting, 1 picture ready, 2 cancelled, 3 could not be opened
    public String pickName = "";
    public String image64 = "";

    public void pick() {
        pickState = 0;
        runOnUiThread(() -> {
            try {
                Intent intent = new Intent(Intent.ACTION_OPEN_DOCUMENT);
                intent.addCategory(Intent.CATEGORY_OPENABLE);
                intent.setType("image/*");
                startActivityForResult(intent, 7);
            } catch (Exception e) {
                pickState = 3;
            }
        });
    }

    @Override
    protected void onActivityResult(int request, int result, Intent data) {
        super.onActivityResult(request, result, data);
        if (request != 7) return;
        if (result != RESULT_OK || data == null || data.getData() == null) {
            pickState = 2;
            return;
        }
        try {
            load(data.getData());
            pickState = 1;
        } catch (Exception | OutOfMemoryError e) {
            pickState = 3;
        }
    }

    private void load(Uri uri) throws Exception {
        BitmapFactory.Options options = new BitmapFactory.Options();
        options.inJustDecodeBounds = true;
        try (InputStream in = getContentResolver().openInputStream(uri)) {
            BitmapFactory.decodeStream(in, null, options);
        }
        int side = Math.max(options.outWidth, options.outHeight);
        options.inSampleSize = 1;
        while (side / options.inSampleSize > 1536) options.inSampleSize *= 2;
        options.inJustDecodeBounds = false;
        Bitmap bitmap;
        try (InputStream in = getContentResolver().openInputStream(uri)) {
            bitmap = BitmapFactory.decodeStream(in, null, options);
        }
        ByteArrayOutputStream out = new ByteArrayOutputStream();
        bitmap.compress(Bitmap.CompressFormat.JPEG, 88, out);
        image64 = Base64.encodeToString(out.toByteArray(), Base64.NO_WRAP);
        String name = "картинка";
        try (Cursor c = getContentResolver().query(uri, new String[] {OpenableColumns.DISPLAY_NAME}, null, null, null)) {
            if (c != null && c.moveToFirst() && c.getString(0) != null) name = c.getString(0);
        }
        pickName = name.length() > 60 ? name.substring(0, 60) : name;
    }
}
