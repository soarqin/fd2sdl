package org.fdports.game;

import android.content.ContentResolver;
import android.content.Intent;
import android.database.Cursor;
import android.net.Uri;
import android.provider.DocumentsContract;
import android.provider.DocumentsContract.Document;
import org.libsdl.app.SDLActivity;

import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.util.HashMap;
import java.util.Locale;
import java.util.Map;

public abstract class DataActivity extends SDLActivity {
    private static final int PICK_DATA = 4202;
    private Import pending;
    private static native void finishImport(long request, boolean selected, String error);
    private static native void requestRedraw();

    @Override public void onWindowFocusChanged(boolean focused) {
        super.onWindowFocusChanged(focused);
        if (focused && !mBrokenLibraries) {
            // Surface 重新取得焦点后，在下一次系统绘制时刷新静止的标题或设置页。
            getWindow().getDecorView().postOnAnimation(() -> {
                if (hasWindowFocus() && !isFinishing()) requestRedraw();
            });
        }
    }

    private static final class Import {
        final long request;
        final File output;
        final String[] names;
        final int maxZipBytes;

        Import(long request, String path, String[] names, int maxZipBytes) {
            this.request = request;
            this.output = new File(path);
            this.names = names;
            this.maxZipBytes = maxZipBytes;
        }
    }

    // 从 SDL 线程进入；系统选择器和 pending 只在 Activity 的 UI 线程访问。
    public void chooseData(long request, String path, String[] names, int maxZipBytes) {
        runOnUiThread(() -> {
            if (isFinishing() || isDestroyed() || pending != null) {
                finishImport(request, false, "File picker unavailable");
                return;
            }
            pending = new Import(request, path, names, maxZipBytes);
            try {
                Intent picker = new Intent(maxZipBytes == 0 ? Intent.ACTION_OPEN_DOCUMENT_TREE :
                        Intent.ACTION_OPEN_DOCUMENT);
                if (maxZipBytes != 0) {
                    picker.addCategory(Intent.CATEGORY_OPENABLE);
                    picker.setType("*/*");
                    picker.putExtra(Intent.EXTRA_MIME_TYPES,
                            new String[]{"application/zip", "application/x-zip-compressed"});
                }
                startActivityForResult(picker, PICK_DATA);
            } catch (RuntimeException error) {
                pending = null;
                finishImport(request, false, error.toString());
            }
        });
    }

    @Override protected void onDestroy() {
        if (pending != null) {
            finishImport(pending.request, false, null);
            pending = null;
        }
        super.onDestroy();
    }

    @Override protected void onActivityResult(int code, int result, Intent data) {
        if (code != PICK_DATA) {
            super.onActivityResult(code, result, data);
            return;
        }
        Import job = pending;
        pending = null;
        if (job == null) return;
        Uri source = data == null ? null : data.getData();
        if (result != RESULT_OK || source == null) {
            finishImport(job.request, false, null);
            return;
        }
        new Thread(() -> {
            try {
                if (job.maxZipBytes != 0) {
                    copyFile(getContentResolver(), source, job.output, new byte[32768], job.maxZipBytes);
                } else {
                    importTree(getContentResolver(), source, job);
                }
                finishImport(job.request, true, null);
            } catch (IOException | RuntimeException error) {
                finishImport(job.request, false, error.toString());
            }
        }, "game-data-import").start();
    }

    private static void importTree(ContentResolver resolver, Uri tree, Import job) throws IOException {
        Uri children = DocumentsContract.buildChildDocumentsUriUsingTree(tree,
                DocumentsContract.getTreeDocumentId(tree));
        String[] columns = {Document.COLUMN_DISPLAY_NAME, Document.COLUMN_DOCUMENT_ID, Document.COLUMN_MIME_TYPE};
        Map<String, Uri> files = new HashMap<>();
        try (Cursor cursor = resolver.query(children, columns, null, null, null)) {
            if (cursor == null) throw new IOException("Cannot read directory");
            while (cursor.moveToNext()) {
                String name = cursor.getString(0);
                if (name == null || Document.MIME_TYPE_DIR.equals(cursor.getString(2))) continue;
                for (String required : job.names) {
                    if (!required.equals(name.toUpperCase(Locale.ROOT))) continue;
                    Uri file = DocumentsContract.buildDocumentUriUsingTree(tree, cursor.getString(1));
                    if (files.put(required, file) != null) throw new IOException("Duplicate " + required);
                    break;
                }
            }
        }
        byte[] buffer = new byte[32768];
        for (String name : job.names) {
            Uri uri = files.get(name);
            if (uri == null) throw new IOException("Missing " + name);
            copyFile(resolver, uri, new File(job.output, name), buffer, Long.MAX_VALUE);
        }
    }

    private static void copyFile(ContentResolver resolver, Uri source, File file, byte[] buffer, long limit)
            throws IOException {
        try (InputStream input = resolver.openInputStream(source);
             FileOutputStream out = new FileOutputStream(file)) {
            if (input == null) throw new IOException("Cannot open " + file.getName());
            int length;
            long total = 0;
            while ((length = input.read(buffer)) != -1) {
                if (length > limit - total) throw new IOException("ZIP exceeds " + limit / (1024 * 1024) + " MiB");
                out.write(buffer, 0, length);
                total += length;
            }
            if (total == 0) throw new IOException("Empty " + file.getName());
            out.getFD().sync();
        }
    }
}
