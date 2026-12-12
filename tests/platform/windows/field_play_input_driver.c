/* Windows 战场输入回归：向本轮 PID/HWND 投递后台消息，并用 WGC 采集该窗口。 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>
#include <errno.h>
#include <stdlib.h>
#include <wchar.h>
#include <stdint.h>

#include <stdio.h>
#include <string.h>

#include "field_play_key_chord.h"
typedef struct { HWND window; DWORD pid; unsigned windows_found; } InputTarget;
typedef WORD KeySym;
#define XK_Return VK_RETURN
#define XK_Down VK_DOWN
#define XK_Up VK_UP
#define XK_Left VK_LEFT
#define XK_Right VK_RIGHT
#define XK_z 'Z'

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

static int run_job(int argc, char **argv) {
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

static BOOL CALLBACK find_window(HWND window, LPARAM param) {
    InputTarget *target = (InputTarget *)param;
    DWORD pid = 0;
    GetWindowThreadProcessId(window, &pid);
    if (pid == target->pid && IsWindowVisible(window) &&
        GetWindow(window, GW_OWNER) == NULL) {
        if (!target->windows_found) target->window = window;
        ++target->windows_found;
    }
    return TRUE;
}

/* 定向消息只进入本PID所属HWND，不激活窗口或改变系统键盘状态。
 * lParam保留真实扫描码／extended及up的previous/transition位；普通
 * WM_KEYDOWN/UP供SDL2/3消息后端接收，不能把Post成功当资源ACK。 */
static int key_message_lparam(WORD symbol, int down, LPARAM *parameter) {
    UINT scan = MapVirtualKeyW(symbol, MAPVK_VK_TO_VSC);
    if (!scan || !parameter) return -1;
    DWORD value = 1u | ((scan & 0xffu) << 16);
    if (symbol == VK_UP || symbol == VK_DOWN || symbol == VK_LEFT ||
        symbol == VK_RIGHT || symbol == VK_HOME || symbol == VK_DELETE ||
        symbol == VK_INSERT || symbol == VK_PRIOR || symbol == VK_NEXT)
        value |= 1u << 24;
    if (!down) value |= 3u << 30;
    *parameter = (LPARAM)(LONG)value;
    return 0;
}

static int post_owned_key(const InputTarget *target, WORD symbol, int down,
                          LPARAM parameter) {
    DWORD owner = 0;
    if (!IsWindow(target->window) ||
        !GetWindowThreadProcessId(target->window, &owner) || owner != target->pid) {
        SetLastError(ERROR_INVALID_WINDOW_HANDLE);
        return -1;
    }
    return PostMessageW(target->window, down ? WM_KEYDOWN : WM_KEYUP,
                         (WPARAM)symbol, parameter) ? 0 : -1;
}

/* 仅防本轮窗口被普通点击激活；显式前台切换仍须由逐键门拒绝。
 * 不修改用户键态，也不把此样式当硬件／RawInput隔离。 */
static int owned_window_noactivate(const InputTarget *target,
                                    LONG_PTR *before, LONG_PTR *after) {
    DWORD owner = 0;
    if (target->windows_found != 1u || !IsWindow(target->window) ||
        !GetWindowThreadProcessId(target->window, &owner) || owner != target->pid) {
        SetLastError(ERROR_INVALID_WINDOW_HANDLE);
        return -1;
    }
    SetLastError(0);
    *before = GetWindowLongPtrW(target->window, GWL_EXSTYLE);
    if (!*before && GetLastError()) return -1;
    LONG_PTR expected = *before | WS_EX_NOACTIVATE;
    if (expected != *before) {
        SetLastError(0);
        if (!SetWindowLongPtrW(target->window, GWL_EXSTYLE, expected) && GetLastError())
            return -1;
    }
    SetLastError(0);
    *after = GetWindowLongPtrW(target->window, GWL_EXSTYLE);
    if ((!*after && GetLastError()) || *after != expected ||
        !GetWindowThreadProcessId(target->window, &owner) || owner != target->pid) {
        if (!GetLastError()) SetLastError(ERROR_INVALID_STATE);
        return -1;
    }
    return 0;
}

static DWORD input_qpc_read(LONGLONG *value, LONGLONG *previous) {
    LARGE_INTEGER sample;
    if (!QueryPerformanceCounter(&sample)) return ERROR_GEN_FAILURE;
    if (sample.QuadPart < 0 || sample.QuadPart < *previous) return ERROR_INVALID_DATA;
    *value = *previous = sample.QuadPart;
    return 0;
}

static int tap_keys_duration(InputTarget *target, const WORD *symbols, unsigned count,
                     unsigned long delay_us, int wave, unsigned bios_scan_expected,
                     unsigned long hold_ms) {
    HWND foreground_before = GetForegroundWindow();
    HWND foreground_after;
    LONG_PTR style_before = 0, style_after = 0;
    int noactivate_verified = 0;
    int foreground_guard_failed = target->window && foreground_before == target->window;
    ULONGLONG started = GetTickCount64(), down_tick = 0, up_tick = 0;
    LONGLONG down_qpc = 0, up_qpc = 0, previous_qpc = -1;
    LARGE_INTEGER qpc_frequency = {0};
    uint64_t hold_qpc_ticks = 0, tail_qpc_ticks = 0;
    int precise_hold = hold_ms != 150u;
    DWORD qpc_error = 0;
    unsigned sent = 0, released = 0, release_retries = 0;
    DWORD error = 0, target_exit_code = STILL_ACTIVE;
    int release_not_needed = 0;
    LPARAM down[2], up[2];
    HANDLE process = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION,
                                  FALSE, target->pid);
    if (!process) { error = GetLastError(); goto done; }
    if (!symbols || !count || count > 2u || !hold_ms || hold_ms > 3000u) {
        error = ERROR_INVALID_PARAMETER;
        goto done;
    }
    if (precise_hold) {
        if (!QueryPerformanceFrequency(&qpc_frequency) || qpc_frequency.QuadPart <= 0 ||
            qpc_frequency.QuadPart > (INT64_MAX - 999) / hold_ms) {
            error = qpc_error = ERROR_INVALID_DATA; goto done;
        }
        hold_qpc_ticks = ((uint64_t)qpc_frequency.QuadPart * hold_ms + 999u) / 1000u;
        tail_qpc_ticks = ((uint64_t)qpc_frequency.QuadPart * 20u + 999u) / 1000u;
    }
    if (foreground_guard_failed) {
        error = ERROR_INVALID_STATE;
        goto done;
    }
    if (owned_window_noactivate(target, &style_before, &style_after) != 0) {
        error = GetLastError();
        if (!error) error = ERROR_GEN_FAILURE;
        goto done;
    }
    noactivate_verified = 1;
    if (wave) {
        wchar_t path[32768]; DWORD length = 32768;
        if (!QueryFullProcessImageNameW(process, 0, path, &length)) {
            error = GetLastError(); goto done;
        }
        const wchar_t *name = wcsrchr(path, L'\\');
        if (_wcsicmp(name ? name + 1 : path, L"dosbox-x.exe") != 0) {
            error = ERROR_INVALID_NAME; goto done;
        }
    }
    for (unsigned i = 0; i < count; ++i) {
        if (key_message_lparam(symbols[i], 1, &down[i]) != 0 ||
            key_message_lparam(symbols[i], 0, &up[i]) != 0) {
            error = ERROR_INVALID_PARAMETER; goto done;
        }
    }
    for (unsigned i = 0; i < count; ++i) {
        ULONGLONG tick = GetTickCount64();
        LONGLONG counter = 0;
        if (GetForegroundWindow() == target->window) {
            foreground_guard_failed = 1;
            error = ERROR_INVALID_STATE;
            break;
        }
        if (precise_hold && (qpc_error = input_qpc_read(&counter, &previous_qpc)) != 0) {
            error = qpc_error; break;
        }
        if (post_owned_key(target, symbols[i], 1, down[i]) != 0) {
            error = GetLastError();
            if (!error) error = ERROR_GEN_FAILURE;
            break;
        }
        if (!sent) { down_tick = tick; down_qpc = counter; }
        ++sent;
    }
    /* 旧tap保150ms；F2长按仅发一次DOWN，交目标自身typematic生产repeat。
     * 正Sleep最多10ms复核owner/存活/前台；最后20ms让出并用QPC截止，
     * 不改变系统timer粒度。QPC仅量宿主投递时点，不代表目标消费时点。 */
    if (sent == count) {
        if(hold_ms==150u)Sleep(150);
        else {
            for (;;) {
                DWORD alive=WaitForSingleObject(process,0);
                if(alive==WAIT_OBJECT_0)break;
                if(alive!=WAIT_TIMEOUT) {
                    error=GetLastError();if(!error)error=ERROR_GEN_FAILURE;break;
                }
                DWORD owner=0;
                if(!IsWindow(target->window) ||
                    !GetWindowThreadProcessId(target->window,&owner) || owner!=target->pid) {
                    error=ERROR_INVALID_WINDOW_HANDLE;break;
                }
                if(GetForegroundWindow()==target->window) {
                    foreground_guard_failed=1;error=ERROR_INVALID_STATE;break;
                }
                LONGLONG counter;
                if((qpc_error=input_qpc_read(&counter,&previous_qpc))!=0) {
                    error=qpc_error;break;
                }
                uint64_t elapsed=(uint64_t)(counter-down_qpc);
                if(elapsed>=hold_qpc_ticks)break;
                /* 独立粗钟只防坏计数器无限等，不代替QPC精度验收门。 */
                if(GetTickCount64()-down_tick>hold_ms+50u) {
                    error=qpc_error=ERROR_TIMEOUT;break;
                }
                Sleep(hold_qpc_ticks-elapsed>tail_qpc_ticks ? 10u:0u);
            }
        }
    }
    if (target->window && GetForegroundWindow() == target->window) {
        foreground_guard_failed = 1;
        if (!error) error = ERROR_INVALID_STATE;
    }
    for (unsigned i = sent; i > 0; --i) {
        DWORD alive=WaitForSingleObject(process,0);
        if (alive == WAIT_OBJECT_0) break;
        if (alive != WAIT_TIMEOUT && !error) {
            error=GetLastError();if(!error)error=ERROR_GEN_FAILURE;
        }
        up_tick = GetTickCount64();
        LONGLONG counter=0;
        DWORD measured=precise_hold ? input_qpc_read(&counter,&previous_qpc):0;
        if(measured) {qpc_error=measured;if(!error)error=measured;}
        if (post_owned_key(target, symbols[i - 1], 0, up[i - 1]) == 0) {
            ++released;
            if(precise_hold && !measured)up_qpc=counter;
        } else {
            if (!error) {
                error = GetLastError();
                if (!error) error = ERROR_GEN_FAILURE;
            }
            /* 释放失败仅重试本轮已DOWN的同一PID/HWND；不触碰全局键态。 */
            ++release_retries;
            if (WaitForSingleObject(process, 0) != WAIT_OBJECT_0) {
                measured=precise_hold ? input_qpc_read(&counter,&previous_qpc):0;
                if(measured) {qpc_error=measured;if(!error)error=measured;}
                if(post_owned_key(target,symbols[i-1],0,up[i-1])==0) {
                    ++released;if(precise_hold && !measured)up_qpc=counter;
                }
            }
        }
    }
    if (sent == count && released != count &&
        WaitForSingleObject(process, 0) == WAIT_OBJECT_0 &&
        GetExitCodeProcess(process, &target_exit_code)) {
        release_not_needed = 1;
        up_tick = GetTickCount64(); /* 观察到退出／免release，不伪称已投递UP。 */
    }
    Sleep((DWORD)((delay_us + 999u) / 1000u));
 done:
    if (process) CloseHandle(process);
    foreground_after = GetForegroundWindow();
    /* 即使DOWN后变成前台，仍先完成上面的本轮UP，再报告失败。 */
    if (target->window && foreground_after == target->window) {
        foreground_guard_failed = 1;
        if (!error) error = ERROR_INVALID_STATE;
    }
    int result = !error && sent == count && count != 0u &&
        (released == count || release_not_needed) ? 0 : -1;
    fprintf(stderr, "fd2 input: {\"backend\":\"PostMessageW HWND\",\"pid\":%lu,"
        "\"hwnd\":\"0x%llx\",\"kind\":\"%s\",\"keys\":%u,"
        "\"key_down_sent\":%s,\"key_up_sent\":%s,\"sent\":%u,\"release\":%u,"
        "\"foreground_before\":\"0x%llx\",\"foreground_after\":\"0x%llx\","
        "\"noactivate_style_before\":\"0x%llx\",\"noactivate_style_after\":\"0x%llx\","
        "\"noactivate_verified\":%s,\"foreground_guard_ok\":%s,"
        "\"down_tick_ms\":%llu,\"up_tick_ms\":%llu,\"elapsed_ms\":%llu,"
        "\"down_qpc\":%llu,\"up_qpc\":%llu,\"qpc_frequency\":%llu,\"qpc_valid\":%s,"
        "\"release_retries\":%u,\"target_exited_before_release\":%s,"
        "\"release_not_needed\":%s,\"target_exit_code\":%lu,"
        "\"modifier_vk\":%u,\"function_vk\":%u,\"bios_scan_expected\":%u,"
        "\"error\":%lu,\"ok\":%s}\n",
        (unsigned long)target->pid, (unsigned long long)(uintptr_t)target->window,
        wave ? "wave" : bios_scan_expected ? "chord" : "key", count,
        sent == count && count ? "true" : "false", released == count && count ? "true" : "false",
        sent, released, (unsigned long long)(uintptr_t)foreground_before,
        (unsigned long long)(uintptr_t)foreground_after,
        (unsigned long long)style_before, (unsigned long long)style_after,
        noactivate_verified ? "true" : "false",
        target->window && !foreground_guard_failed ? "true" : "false",
        (unsigned long long)down_tick, (unsigned long long)up_tick,
        (unsigned long long)(GetTickCount64() - started),
        (unsigned long long)down_qpc,(unsigned long long)up_qpc,
        (unsigned long long)qpc_frequency.QuadPart,
        precise_hold && !qpc_error && sent==count && released==count && count ? "true":"false",
        release_retries,
        release_not_needed ? "true" : "false", release_not_needed ? "true" : "false",
        (unsigned long)target_exit_code,
        bios_scan_expected && symbols && count == 2u ? (unsigned)symbols[0] : 0u,
        bios_scan_expected && symbols && count == 2u ? (unsigned)symbols[1] : 0u,
        bios_scan_expected, (unsigned long)error, result == 0 ? "true" : "false");
    fflush(stderr);
    return result;
}

static int tap_keys(InputTarget *target, const WORD *symbols, unsigned count,
                     unsigned long delay_us, int wave, unsigned bios_scan_expected) {
    return tap_keys_duration(target,symbols,count,delay_us,wave,bios_scan_expected,150u);
}

static int tap(InputTarget *target, KeySym symbol, unsigned long delay_us) {
    return tap_keys(target, &symbol, 1u, delay_us, 0, 0);
}

extern int fd2_capture_window(HWND window, const char *path);
extern int fd2_capture_window_series(HWND window, DWORD pid, const wchar_t *directory,
                                      unsigned long max_ms, unsigned long interval_ms, unsigned long frame_limit);

static int series_number(const char *text, unsigned long maximum, unsigned long *value) {
    unsigned long n = 0;
    if (!text || !*text) return -1;
    for (; *text; ++text) {
        if (*text < '0' || *text > '9') return -1;
        unsigned long digit = (unsigned long)(*text - '0');
        if (n > maximum / 10 || (n == maximum / 10 && digit > maximum % 10)) return -1;
        n = n * 10 + digit;
    }
    if (!n) return -1;
    *value = n;
    return 0;
}

/* DOSBox-X 2026.10.01：F11(host)+W，仅投递到其窗口消息队列；
 * 始终W先松、F11后松，不改变用户全局键态或转移焦点。 */
static int tap_native_wave_record(InputTarget *target) {
    const WORD symbols[] = {VK_F11, 'W'};
    return tap_keys(target, symbols, 2u, 100000u, 1, 0);
}

static int capture(InputTarget *target, const char *path) {
    DWORD pid = 0;
    GetWindowThreadProcessId(target->window, &pid);
    int result = -1;
    if (pid == target->pid) result = fd2_capture_window(target->window, path);
    if (result != 0) {
        pid = 0;
        GetWindowThreadProcessId(target->window, &pid);
        if (pid != target->pid)
            fprintf(stderr, "window closed during capture for PID %lu\n", target->pid);
    }
    return result;
}


#include "../field_play_commands.h"

static WORD mapped_key(const char *name) {
    if (name[0] && !name[1] && ((name[0] >= 'A' && name[0] <= 'Z') || (name[0] >= '0' && name[0] <= '9')))
        return (WORD)name[0];
    const struct { const char *name; WORD key; } keys[] = {
        {"ENTER", VK_RETURN}, {"TAB", VK_TAB}, {"ESC", VK_ESCAPE}, {"SPACE", VK_SPACE},
        {"UP", VK_UP}, {"DOWN", VK_DOWN}, {"LEFT", VK_LEFT}, {"RIGHT", VK_RIGHT},
        {"KP5", VK_NUMPAD5}, {"PERIOD", VK_OEM_PERIOD}, {"MINUS", VK_OEM_MINUS},
        {"F1", VK_F1}, {"F2", VK_F2}, {"F3", VK_F3}, {"F4", VK_F4}, {"F5", VK_F5}, {"F6", VK_F6},
        {"HOME", VK_HOME}, {"INSERT", VK_INSERT}, {"DELETE", VK_DELETE},
        {"PAGEUP", VK_PRIOR}, {"PAGEDOWN", VK_NEXT}
    };
    for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); i++)
        if (strcmp(name, keys[i].name) == 0) return keys[i].key;
    return 0;
}

/* 每次短按继续由投递函数复核窗口和进程，避免为同一组连续按键反复启动工具。 */
static int key_pulse_session(InputTarget *target) {
    if (!target->window) return 1;
    char line[64];
    fputs("fd2 input ready\n", stdout);
    fflush(stdout);
    while (fgets(line, sizeof(line), stdin)) {
        char *newline = strchr(line, '\n'), *space = strchr(line, ' ');
        if (!newline || !space || space >= newline) return 2;
        *newline = '\0';
        *space = '\0';
        unsigned long hold_ms;
        if (series_number(space + 1, 149, &hold_ms) != 0 || !hold_ms) return 2;
        const WORD key = mapped_key(line);
        if (!key) return 2;
        if (tap_keys_duration(target, &key, 1u, 0, 0, 0, hold_ms) != 0) return 1;
        fflush(stderr);
    }
    return ferror(stdin) ? 1 : 0;
}

int main(int argc, char **argv) {
    if (argc > 1 && strcmp(argv[1], "run-job") == 0) return run_job(argc, argv);
    if (argc > 1 && strcmp(argv[1], "capture-series") == 0) {
        unsigned long series_pid = 0, max_ms = 0, interval_ms = 0, frame_limit = 600;
        if ((argc != 6 && argc != 7) || series_number(argv[2], MAXDWORD, &series_pid) != 0 ||
            series_number(argv[4], 120000, &max_ms) != 0 ||
            series_number(argv[5], 120000, &interval_ms) != 0 ||
            (argc == 7 && series_number(argv[6], 3600, &frame_limit) != 0)) {
            fprintf(stderr, "usage: capture-series PID OUTDIR MAX_MS INTERVAL_MS [FRAME_LIMIT]\n");
            return 2;
        }
        SetProcessDPIAware();
        InputTarget series_target = {NULL, (DWORD)series_pid, 0};
        EnumWindows(find_window, (LPARAM)&series_target);
        if (series_target.windows_found != 1u) {
            fprintf(stderr, "capture-series requires exactly one owned visible window, count=%u\n",
                    series_target.windows_found);
            return 1;
        }
        /* 新命令直接保留Windows UTF16路径；不改变旧capture的参数/文件行为。 */
        int wide_count = 0;
        wchar_t **wide = CommandLineToArgvW(GetCommandLineW(), &wide_count);
        if (!wide || wide_count != argc) { if (wide) LocalFree(wide); return 2; }
        int result = fd2_capture_window_series(series_target.window, (DWORD)series_pid,
                                                wide[3], max_ms, interval_ms, frame_limit);
        LocalFree(wide);
        return result;
    }
    if (argc < 3 || argc > 6 || (argc == 6 && strcmp(argv[1], "capture") != 0)) {
        fprintf(stderr, "usage: %s wait|attack|wait-focused|attack-focused|close PID, key PID KEY,\n"
                        "click PID X Y, or capture PID PATH [WIDTH HEIGHT]\n", argv[0]);
        return 2;
    }
    char *end = NULL;
    unsigned long pid = strtoul(argv[2], &end, 10);
    if (!pid || !end || *end) return 2;
    SetProcessDPIAware();
    InputTarget target = {NULL, (DWORD)pid, 0};
    EnumWindows(find_window, (LPARAM)&target);
    if (target.windows_found > 1u) {
        fprintf(stderr, "ambiguous visible windows for PID %lu: count=%u\n",
                pid, target.windows_found);
        target.window = NULL;
    }
    if (strcmp(argv[1], "key-pulse-session") == 0 && argc == 3) return key_pulse_session(&target);
    if(strcmp(argv[1],"hold-key")==0 && argc==5) {
        unsigned long hold_ms=0;
        if(series_number(argv[4],3000u,&hold_ms)!=0 || hold_ms<150u)return 2;
        WORD symbol=strcmp(argv[3],"DOWN")==0?VK_DOWN:
            strcmp(argv[3],"UP")==0?VK_UP:0;
        if(!symbol)return 2;
        return tap_keys_duration(&target,&symbol,1u,0,0,0,hold_ms)==0?0:1;
    }
    /* key失败也输出定向投递收据，窗口不存在时不改用其它对象。 */
    /* 早键验收仍保持150ms DOWN/UP；fast只省发送后的250ms静候，
     * 允许在原300ms纯延时内发送第二个独立按键，owner/前台门不变。 */
    const int pulse = strcmp(argv[1], "key-pulse") == 0;
    if ((pulse && argc == 5) || ((strcmp(argv[1], "key") == 0 || strcmp(argv[1], "key-fast") == 0) && argc == 4)) {
        unsigned long hold_ms = 150;
        if (pulse && (series_number(argv[4], 149, &hold_ms) != 0 || !hold_ms)) return 2;
        unsigned long settle_us = strcmp(argv[1], "key") == 0 ? 250000u : 0u;
        if (strcmp(argv[3], "HOST_W") == 0) {
            if (pulse) return 2;
            return tap_native_wave_record(&target) == 0 ? 0 : 1;
        }
        fd2_driver_key_chord chord;
        if (fd2_driver_key_chord_parse(argv[3], &chord) == 0) {
            if (pulse) return 2;
            const WORD symbols[] = {chord.modifier_vk, chord.function_vk};
            /* 复用HOST_W的modifier先DOWN、function先UP以及owner/失焦门。
             * bios_scan_expected只声明候选键表，必须另验原版实际响应。 */
            return tap_keys(&target, symbols, 2u, settle_us, 0, chord.bios_scan_expected) == 0 ? 0 : 1;
        }
        const WORD key = mapped_key(argv[3]);
        if (!key) return 2;
        return tap_keys_duration(&target, &key, 1u, settle_us, 0, 0, hold_ms) == 0 ? 0 : 1;
    }
    if (!target.window) {
        fprintf(stderr, "no visible window for PID %lu\n", pid);
        return 1;
    }
    if (strcmp(argv[1], "close") == 0) {
        DWORD owner = 0;
        GetWindowThreadProcessId(target.window, &owner);
        return owner == target.pid && PostMessageW(target.window, WM_CLOSE, 0, 0) ? 0 : 1;
    }
    if (strcmp(argv[1], "click") == 0 && argc == 5) {
        unsigned long x = strtoul(argv[3], &end, 10);
        if (end == argv[3] || *end || x > INT16_MAX) return 2;
        unsigned long y = strtoul(argv[4], &end, 10);
        if (end == argv[4] || *end || y > INT16_MAX) return 2;
        RECT client;
        DWORD owner = 0;
        GetWindowThreadProcessId(target.window, &owner);
        if (owner != target.pid || GetForegroundWindow() == target.window ||
            !GetClientRect(target.window, &client) || (LONG)x >= client.right || (LONG)y >= client.bottom) return 1;
        const LPARAM position = MAKELPARAM(x, y);
        /* SDL 的 Windows 后端从移动消息更新按钮事件的坐标。 */
        const BOOL move = PostMessageW(target.window, WM_MOUSEMOVE, 0, position);
        const BOOL down = move && PostMessageW(target.window, WM_LBUTTONDOWN, MK_LBUTTON, position);
        const BOOL up = down && PostMessageW(target.window, WM_LBUTTONUP, 0, position);
        const BOOL background = GetForegroundWindow() != target.window;
        fprintf(stderr, "{\"pid\":%lu,\"hwnd\":\"%p\",\"x\":%lu,\"y\":%lu,\"move\":%d,"
                        "\"down\":%d,\"up\":%d,\"background\":%d}\n",
                pid, (void *)target.window, x, y, !!move, !!down, !!up, !!background);
        return down && up && background ? 0 : 1;
    }
    if (strcmp(argv[1], "capture") == 0) {
        if (argc != 4 && argc != 6) return 2;
        if (argc == 6) {
            unsigned long width, height;
            RECT client;
            if (series_number(argv[4], 8192, &width) || series_number(argv[5], 8192, &height)) return 2;
            if (!GetClientRect(target.window, &client) || client.right != (LONG)width || client.bottom != (LONG)height) {
                fprintf(stderr, "window client geometry does not match %lux%lu\n", width, height);
                return 1;
            }
        }
        return capture(&target, argv[3]) == 0 ? 0 : 1;
    }
    int wait_mode = strcmp(argv[1], "wait") == 0 || strcmp(argv[1], "wait-focused") == 0;
    int attack_mode = strcmp(argv[1], "attack") == 0 || strcmp(argv[1], "attack-focused") == 0;
    if (!wait_mode && !attack_mode)
        return 2;
    int already_focused = strcmp(argv[1], "wait-focused") == 0 ||
                          strcmp(argv[1], "attack-focused") == 0;
    int result = wait_mode
        ? drive_wait_round(&target, already_focused)
        : drive_attack(&target, already_focused);
    return result == 0 ? 0 : 1;
}
