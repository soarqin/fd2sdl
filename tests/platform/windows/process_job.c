/* 实窗与离屏回放共用进程树管理，不依赖截图或输入驱动。 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <wchar.h>

#include "process_job.h"

/* Win32 Job 是本轮命令树的 owner；句柄不继承，宿主意外退出也会回收子孙。
 * 必须先挂入 Job 再恢复主线程，不能让 Python／CTest 先生成未受约束的窗口。 */
static int append_job_argument(wchar_t *line, size_t *length, const char *argument) {
    int count = MultiByteToWideChar(CP_ACP, 0, argument, -1, NULL, 0);
    if (!count) return -1;
    wchar_t *wide = malloc((size_t)count * sizeof(*wide));
    if (!wide || !MultiByteToWideChar(CP_ACP, 0, argument, -1, wide, count)) {
        free(wide);
        return -1;
    }
    size_t used = *length;
#define APPEND_JOB_CHAR(c) do { if (used >= 32766u) goto too_long; line[used++] = (c); } while (0)
    if (used) APPEND_JOB_CHAR(L' ');
    APPEND_JOB_CHAR(L'"');
    for (const wchar_t *part = wide; ; ) {
        size_t slashes = 0;
        while (*part == L'\\') { slashes++; part++; }
        size_t escaped = (*part == L'"' || !*part) ? slashes * 2u : slashes;
        for (size_t i = 0; i < escaped; i++) APPEND_JOB_CHAR(L'\\');
        if (!*part) break;
        if (*part == L'"') APPEND_JOB_CHAR(L'\\');
        APPEND_JOB_CHAR(*part++);
    }
    APPEND_JOB_CHAR(L'"');
    line[used] = 0;
    *length = used;
    free(wide);
    return 0;
too_long:
    free(wide);
    return -1;
#undef APPEND_JOB_CHAR
}

static int job_active_processes(HANDLE job, DWORD *count) {
    JOBOBJECT_BASIC_ACCOUNTING_INFORMATION accounting;
    if (!QueryInformationJobObject(job, JobObjectBasicAccountingInformation,
                                   &accounting, sizeof(accounting), NULL))
        return -1;
    *count = accounting.ActiveProcesses;
    return 0;
}

static int wait_job_empty(HANDLE job, DWORD timeout) {
    ULONGLONG deadline = GetTickCount64() + timeout;
    do {
        DWORD active = 0;
        if (job_active_processes(job, &active) != 0) return -1;
        if (!active) return 1;
        Sleep(25);
    } while (GetTickCount64() < deadline);
    return 0;
}

/* 只记录强制收尾前仍属于本轮 Job 的成员，不把 worker 返回前的快照当作被终止者。 */
static void log_forced_job_members(HANDLE job) {
    DWORD active = 0;
    if (job_active_processes(job, &active) != 0) return;
    for (unsigned attempt = 0; attempt < 3; attempt++) {
        size_t bytes = sizeof(JOBOBJECT_BASIC_PROCESS_ID_LIST) +
                       (size_t)active * sizeof(ULONG_PTR);
        if (bytes > MAXDWORD) return;
        JOBOBJECT_BASIC_PROCESS_ID_LIST *list = calloc(1, bytes);
        if (!list) return;
        BOOL queried = QueryInformationJobObject(job, JobObjectBasicProcessIdList,
                                                 list, (DWORD)bytes, NULL);
        if (!queried) {
            DWORD error = GetLastError();
            active = list->NumberOfAssignedProcesses;
            free(list);
            if (error == ERROR_MORE_DATA) continue;
            fprintf(stderr, "fd2 job: forced_members_query_error=%lu\n", error);
            return;
        }
        for (DWORD i = 0; i < list->NumberOfProcessIdsInList; i++) {
            DWORD pid = (DWORD)list->ProcessIdList[i], length = 32768;
            wchar_t image[32768] = {0};
            HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
            BOOL member = FALSE;
            if (process && IsProcessInJob(process, job, &member) && member) {
                BOOL named = QueryFullProcessImageNameW(process, 0, image, &length);
                fprintf(stderr, "fd2 job: forced_member=%lu image=%ls image_error=%lu\n",
                        pid, named ? image : L"<unavailable>", named ? 0 : GetLastError());
            }
            if (process) CloseHandle(process);
        }
        free(list);
        return;
    }
    fprintf(stderr, "fd2 job: forced_members_changed_during_query=1\n");
}

static BOOL CALLBACK close_job_window(HWND window, LPARAM parameter) {
    DWORD pid = 0;
    GetWindowThreadProcessId(window, &pid);
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (process) {
        BOOL member = FALSE;
        if (IsProcessInJob(process, (HANDLE)parameter, &member) && member)
            PostMessageW(window, WM_CLOSE, 0, 0);
        CloseHandle(process);
    }
    return TRUE;
}

int fd_run_job(int argc, char **argv) {
    if (argc < 4) return 2;
    char *end = NULL;
    errno = 0;
    unsigned long timeout = strtoul(argv[2], &end, 10);
    if (errno || !timeout || !end || *end || timeout >= INFINITE) return 2;
    wchar_t *command = calloc(32768u, sizeof(*command));
    size_t length = 0;
    if (!command) return 126;
    for (int i = 3; i < argc; i++) {
        if (append_job_argument(command, &length, argv[i]) != 0) {
            fprintf(stderr, "job command line invalid or too long\n");
            free(command);
            return 126;
        }
    }
    HANDLE job = CreateJobObjectW(NULL, NULL); /* NULL security: non-inheritable. */
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits = {0};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (!job || !SetInformationJobObject(job, JobObjectExtendedLimitInformation,
                                         &limits, sizeof(limits))) {
        fprintf(stderr, "cannot create process-tree job: error=%lu\n", GetLastError());
        if (job) CloseHandle(job);
        free(command);
        return 126;
    }
    STARTUPINFOW startup = {0};
    PROCESS_INFORMATION child = {0};
    startup.cb = sizeof(startup);
    startup.dwFlags = STARTF_USESTDHANDLES;
    startup.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    startup.hStdOutput = GetStdHandle(STD_OUTPUT_HANDLE);
    startup.hStdError = GetStdHandle(STD_ERROR_HANDLE);
    BOOL created = CreateProcessW(NULL, command, NULL, NULL, TRUE,
                                  CREATE_SUSPENDED | CREATE_NO_WINDOW,
                                  NULL, NULL, &startup, &child);
    free(command);
    if (!created) {
        fprintf(stderr, "cannot create job worker: error=%lu\n", GetLastError());
        CloseHandle(job);
        return 126;
    }
    if (!AssignProcessToJobObject(job, child.hProcess)) {
        fprintf(stderr, "cannot assign suspended worker to job: error=%lu\n", GetLastError());
        TerminateProcess(child.hProcess, 126);
        WaitForSingleObject(child.hProcess, 5000);
        CloseHandle(child.hThread);
        CloseHandle(child.hProcess);
        CloseHandle(job);
        return 126;
    }
    int result = 126, timed_out = 0, residual = 0, forced = 0, cleaned = 0;
    DWORD worker_exit = STILL_ACTIVE, active = 0;
    if (ResumeThread(child.hThread) == (DWORD)-1) {
        fprintf(stderr, "cannot resume job worker: error=%lu\n", GetLastError());
    } else {
        DWORD waited = WaitForSingleObject(child.hProcess, (DWORD)timeout);
        if (waited == WAIT_TIMEOUT) {
            timed_out = 1;
            result = 124;
        } else if (waited == WAIT_OBJECT_0 && GetExitCodeProcess(child.hProcess, &worker_exit)) {
            result = (int)worker_exit;
        }
    }
    CloseHandle(child.hThread);
    /* 进程句柄先变为 signaled，Job 记账可能稍后归零；先等自然收尾，
     * 仍存活的子孙才算残留。等待结束后仍须重新查询并确认整树已空。 */
    if (worker_exit != STILL_ACTIVE)
        (void)wait_job_empty(job, 250);
    if (job_active_processes(job, &active) != 0) {
        fprintf(stderr, "cannot inspect job membership: error=%lu\n", GetLastError());
        result = 126;
    } else if (active && !timed_out && worker_exit != STILL_ACTIVE) {
        residual = 1;
        result = 125; /* worker finished but left live descendants: never pass. */
    }
    if (active || result == 126) {
        EnumWindows(close_job_window, (LPARAM)job);
        cleaned = wait_job_empty(job, 5000) == 1;
        if (!cleaned) {
            forced = 1;
            log_forced_job_members(job);
            if (!TerminateJobObject(job, 137))
                fprintf(stderr, "cannot terminate owned job: error=%lu\n", GetLastError());
            cleaned = wait_job_empty(job, 5000) == 1;
        }
    } else {
        cleaned = 1;
    }
    if (!cleaned || (forced && result == 0)) result = 126;
    GetExitCodeProcess(child.hProcess, &worker_exit);
    fprintf(stderr, "fd2 job: root=%lu worker_exit=%lu timed_out=%d residual=%d forced=%d cleaned=%d result=%d\n",
            child.dwProcessId, worker_exit, timed_out, residual, forced, cleaned, result);
    fflush(stderr);
    CloseHandle(child.hProcess);
    CloseHandle(job); /* 最后兜底：所有未结束的本轮成员随句柄关闭终止。 */
    return result;
}
