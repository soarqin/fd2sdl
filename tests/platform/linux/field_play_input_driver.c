/* 正式 SDL 战场输入回归的宿主驱动：Windows HWND消息／Linux XTest。
 * 序列沿用原有 stage 0 输入回归，不调用玩法 API。Windows只向本PID
 * 的窗口投递键盘消息，不激活窗口、不发送全局输入；截图仍为HWND WGC。
 */
#include <X11/Xlib.h>
#include <X11/extensions/XTest.h>
#include <X11/keysym.h>
#include <unistd.h>

#include <stdio.h>
#include <string.h>

typedef Display InputTarget;
static int tap(InputTarget *display, KeySym symbol, unsigned long delay_us) {
    KeyCode code = XKeysymToKeycode(display, symbol);
    if (code == 0) return -1;
    XTestFakeKeyEvent(display, code, True, CurrentTime);
    XFlush(display);
    usleep(50000);
    XTestFakeKeyEvent(display, code, False, CurrentTime);
    XFlush(display);
    usleep(delay_us);
    return 0;
}

#include "../field_play_commands.h"

int main(int argc, char **argv) {
    if (argc != 2 || (strcmp(argv[1], "wait") != 0 && strcmp(argv[1], "attack") != 0 &&
                      strcmp(argv[1], "quit") != 0)) {
        fprintf(stderr, "usage: %s wait|attack|quit\n", argv[0]);
        return 2;
    }
    Display *display = XOpenDisplay(NULL);
    if (!display) {
        fprintf(stderr, "cannot open X display\n");
        return 1;
    }
    int result = strcmp(argv[1], "quit") == 0 ? tap(display, XK_Pause, 0)
        : strcmp(argv[1], "wait") == 0 ? drive_wait_round(display, 0) : drive_attack(display, 0);
    XCloseDisplay(display);
    return result == 0 ? 0 : 1;
}
