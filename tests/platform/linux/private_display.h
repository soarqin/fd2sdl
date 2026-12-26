#ifndef FD_PRIVATE_DISPLAY_H
#define FD_PRIVATE_DISPLAY_H
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* 防止手工启动 XTest 辅助程序时向当前桌面发键。 */
static int private_xvfb_display(void) {
    const char *display = getenv("DISPLAY"), *auth = getenv("XAUTHORITY");
    return display && display[0] == ':' && display[1] &&
           strspn(display + 1, "0123456789") == strlen(display + 1) &&
           auth && strstr(auth, "/xvfb-run.") && access(auth, R_OK) == 0;
}
#endif
