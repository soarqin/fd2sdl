#include "fd2/input.h"
#include "platform/host.h"
#include <signal.h>
#include <string.h>

static volatile sig_atomic_t host_quit_requested;


int fd2_input_host_quit_requested(void) {
    return host_quit_requested != 0;
}

void fd2_request_host_quit(void) {
    host_quit_requested = 1;
}

static void input_signal_handler(int signal_number) {
    (void)signal_number;
    host_quit_requested = 1;
}

void fd2_input_install_interrupt_handlers(void) {
    host_quit_requested = 0;
    (void)signal(SIGINT, input_signal_handler);
    (void)signal(SIGTERM, input_signal_handler);
}
