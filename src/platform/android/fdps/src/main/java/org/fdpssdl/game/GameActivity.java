package org.fdpssdl.game;

import android.app.AlertDialog;
import org.fdports.game.DataActivity;

import java.io.File;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.util.Arrays;

public final class GameActivity extends DataActivity {
    private long pending;
    private AlertDialog dialog;
    private static native void finishPath(long request, byte[] path, String error);

    // 目录和盘内文件由原有的文件读取接口直接打开。配置和存档留在私有目录。
    public void chooseDirectory(long request, byte[] initial) {
        runOnUiThread(() -> {
            if (isFinishing() || isDestroyed() || pending != 0) {
                finishPath(request, null, "File picker unavailable");
                return;
            }
            pending = request;
            try {
                File external = getExternalFilesDir(null);
                if (external == null) throw new IOException("Game data directory unavailable");
                File root = external.getCanonicalFile();
                File start = new File(new String(initial, StandardCharsets.UTF_8));
                if (!start.isAbsolute()) start = new File(root, start.getPath());
                start = start.getCanonicalFile();
                if (!start.isDirectory() || !start.getPath().startsWith(root.getPath() + File.separator))
                    start = root;
                browse(root, start);
            } catch (IOException | RuntimeException error) {
                complete(null, error.toString());
            }
        });
    }

    private void browse(File root, File dir) {
        String[] names = dir.list((parent, name) -> new File(parent, name).isDirectory());
        if (names == null) {
            complete(null, "Cannot read directory");
            return;
        }
        Arrays.sort(names, String.CASE_INSENSITIVE_ORDER);
        int offset = dir.equals(root) ? 0 : 1;
        String[] entries = new String[names.length + offset];
        if (offset != 0) entries[0] = "..";
        for (int i = 0; i < names.length; i++)
            entries[offset + i] = names[i] + "/";
        dismissDialog();
        dialog = new AlertDialog.Builder(this).setTitle(dir.getPath())
                .setItems(entries, (unused, index) -> {
                    File next = index < offset ? dir.getParentFile() : new File(dir, names[index - offset]);
                    browse(root, next);
                })
                .setPositiveButton(android.R.string.ok, (unused, index) -> complete(dir, null))
                .setNegativeButton(android.R.string.cancel, (unused, index) -> complete(null, null))
                .setOnCancelListener(unused -> complete(null, null))
                .show();
    }

    private void dismissDialog() {
        if (dialog != null) {
            dialog.dismiss();
            dialog = null;
        }
    }

    private void complete(File path, String error) {
        dismissDialog();
        if (pending == 0) return;
        long request = pending;
        pending = 0;
        finishPath(request, path == null ? null : path.getPath().getBytes(StandardCharsets.UTF_8), error);
    }

    @Override protected void onDestroy() {
        complete(null, null);
        super.onDestroy();
    }
}
