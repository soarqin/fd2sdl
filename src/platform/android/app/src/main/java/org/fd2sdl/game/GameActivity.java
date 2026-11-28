package org.fd2sdl.game;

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

public final class GameActivity extends SDLActivity {
    private static final int PICK_TREE = 4202;
    private Import pending;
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

    private static native void finishImport(long request, boolean selected, String error);

    private static final class Import {
        final long request;
        final File output;
        final String[] names;

        Import(long request, String path, String[] names) {
            this.request = request;
            this.output = new File(path);
            this.names = names;
        }
    }

    // 从 SDL 线程进入；系统选择器和 pending 只在 Activity 的 UI 线程访问。
    public void chooseFolder(long request, String path, String[] names) {
        runOnUiThread(() -> {
            if (isFinishing() || isDestroyed() || pending != null) {
                finishImport(request, false, "File picker unavailable");
                return;
            }
            pending = new Import(request, path, names);
            try {
                startActivityForResult(new Intent(Intent.ACTION_OPEN_DOCUMENT_TREE), PICK_TREE);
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
        if (code != PICK_TREE) {
            super.onActivityResult(code, result, data);
            return;
        }
        Import job = pending;
        pending = null;
        if (job == null) return;
        Uri tree = data == null ? null : data.getData();
        if (result != RESULT_OK || tree == null) {
            finishImport(job.request, false, null);
            return;
        }
        new Thread(() -> {
            try {
                importTree(getContentResolver(), tree, job);
                finishImport(job.request, true, null);
            } catch (IOException | RuntimeException error) {
                finishImport(job.request, false, error.toString());
            }
        }, "fd2-import").start();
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
            try (InputStream input = resolver.openInputStream(uri);
                 FileOutputStream out = new FileOutputStream(new File(job.output, name))) {
                if (input == null) throw new IOException("Cannot open " + name);
                int length;
                long total = 0;
                while ((length = input.read(buffer)) != -1) {
                    out.write(buffer, 0, length);
                    total += length;
                }
                if (total == 0) throw new IOException("Empty " + name);
                out.getFD().sync();
            }
        }
    }
}
