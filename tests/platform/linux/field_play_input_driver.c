/* 在用例独占的 Xvfb 中，用 XTest 向正式 SDL 战场发送按键。 */
#include <X11/Xlib.h>
#include <X11/extensions/XTest.h>
#include <X11/keysym.h>
#include <unistd.h>

#include <stdio.h>
#include <string.h>
#include "private_display.h"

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
    if (argc != 2 && argc != 3) return 2;
    if (!private_xvfb_display()) {
        fprintf(stderr, "requires a private xvfb-run display\n");
        return 1;
    }
    Display *display = XOpenDisplay(NULL);
    if (!display) {
        fprintf(stderr, "cannot open X display\n");
        return 1;
    }
    int result = -1;
    if (argc == 3 && !strcmp(argv[1], "key")) {
        static const struct { const char *name; KeySym key; } keys[] = {
            {"Z", XK_z}, {"ENTER", XK_Return}, {"UP", XK_Up}, {"LEFT", XK_Left}, {"RIGHT", XK_Right}
        };
        for (size_t i = 0; i < sizeof(keys)/sizeof(keys[0]); ++i)
            if (!strcmp(argv[2], keys[i].name)) result = tap(display, keys[i].key, 150000);
    } else if (!strcmp(argv[1], "quit")) result = tap(display, XK_Pause, 0);
    else if (!strcmp(argv[1], "wait")) result = drive_wait_round(display, 0);
    else if (!strcmp(argv[1], "wait-focused")) result = drive_wait_round(display, 1);
    else if (!strcmp(argv[1], "attack")) result = drive_attack(display, 0);
    XCloseDisplay(display);
    return result == 0 ? 0 : 1;
}
