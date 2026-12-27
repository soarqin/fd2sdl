#ifndef FD_WINDOWS_PROCESS_JOB_H
#define FD_WINDOWS_PROCESS_JOB_H

/* 参数格式为 run-job TIMEOUT_MS PROGRAM [ARGS...]，调用者已核对命令名。 */
int fd_run_job(int argc, char **argv);

#endif
