#include "fd2/input.h"
#include "platform/host.h"
#include <signal.h>
#include <string.h>

#include <windows.h>
static volatile LONG host_quit_requested;


int fd2_input_host_quit_requested(void) {
    return InterlockedCompareExchange(&host_quit_requested, 0, 0) != 0;
}

void fd2_request_host_quit(void) {
    (void)InterlockedExchange(&host_quit_requested, 1);
}

static BOOL WINAPI input_console_handler(DWORD control_type) {
    if (control_type == CTRL_C_EVENT || control_type == CTRL_BREAK_EVENT ||
        control_type == CTRL_CLOSE_EVENT || control_type == CTRL_LOGOFF_EVENT ||
        control_type == CTRL_SHUTDOWN_EVENT) {
        (void)InterlockedExchange(&host_quit_requested, 1);
        return TRUE;
    }
    return FALSE;
}

void fd2_input_install_interrupt_handlers(void) {
    (void)InterlockedExchange(&host_quit_requested, 0);
    (void)SetConsoleCtrlHandler(input_console_handler, TRUE);
}
