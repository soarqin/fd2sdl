package org.fd2sdl.game;

import org.fdports.game.DataActivity;

public final class GameActivity extends DataActivity {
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
}
