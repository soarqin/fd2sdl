/* 无窗口 DOSBox-X 只需要进程树隔离。 */
#include "process_job.h"
#include <string.h>

int main(int argc, char **argv) {
    if (argc < 2 || strcmp(argv[1], "run-job") != 0) return 2;
    return fd_run_job(argc, argv);
}
