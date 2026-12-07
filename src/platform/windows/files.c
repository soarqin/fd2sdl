/* 宿主文件边界。配置与 FD2.SAV 共用 UTF-8 路径及同目录原子替换。 */
#include "common/fs/host_files.h"
#include "platform/host.h"
#include <SDL3/SDL.h>
#include <errno.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <io.h>
static wchar_t *wide_path(const char *path) {
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, NULL, 0);
    wchar_t *wide = n ? malloc((size_t)n * sizeof(*wide)) : NULL;
    if (wide && MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, wide, n)) return wide;
    free(wide);
    return NULL;
}

FILE *fd2_open_read(const char *path) {
    wchar_t *wide = wide_path(path);
    if (!wide) { errno = EINVAL; return NULL; }
    FILE *f = _wfopen(wide, L"rb");
    free(wide);
    return f;
}

/* SDL_GetPathInfo 不公开解析后的目标名。只有文件系统确认为缺失才能跳过。 */
char *fd2_resolved_path(const char *path, bool *missing) {
    *missing = false;
    wchar_t *wide = wide_path(path);
    if (!wide) return NULL;
    HANDLE h = CreateFileW(wide, FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE |
        FILE_SHARE_DELETE, NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
    DWORD error = GetLastError();
    free(wide);
    if (h == INVALID_HANDLE_VALUE) {
        *missing = error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND;
        return NULL;
    }
    DWORD n = GetFinalPathNameByHandleW(h, NULL, 0, FILE_NAME_NORMALIZED);
    wchar_t *name = n ? malloc((size_t)n * sizeof(*name)) : NULL;
    DWORD len = name ? GetFinalPathNameByHandleW(h, name, n, FILE_NAME_NORMALIZED) : 0;
    CloseHandle(h);
    char *out = NULL;
    if (len && len < n) {
        int bytes = WideCharToMultiByte(CP_UTF8, 0, name, -1, NULL, 0, NULL, NULL);
        out = bytes ? malloc(bytes) : NULL;
        if (out && !WideCharToMultiByte(CP_UTF8, 0, name, -1, out, bytes, NULL, NULL)) {
            free(out); out = NULL;
        }
    }
    free(name);
    return out;
}

bool fd2_path_within(const char *path, const char *root) {
    size_t n = strlen(root);
    while (n && (root[n-1] == '/'
                 || root[n-1] == '\\'
                 )) --n;
    return strlen(path) >= n && SDL_strncasecmp(path, root, n) == 0 && (path[n] == '\\' || !path[n]);
}

const char *fd2_filename(const char *path) {
    const char *slash = strrchr(path, '/');
    const char *back = strrchr(path, '\\');
    if (back && (!slash || back > slash)) slash = back;
    return slash ? slash + 1 : path;
}

const char fd2_path_separators[] = "\\/";
bool fd2_path_component_equal(const char *part, const char *name, size_t size) {
    return SDL_strncasecmp(part, name, size) == 0;
}

bool fd2_valid_output_path(const char *path) {
    /* C:name 的父目录取决于每盘当前目录。拒绝该写法及 NTFS 命名流。 */
    const char *name = !strncmp(path, "\\\\?\\", 4) ? path + 4 : path;
    const char *colon = strchr(name, ':');
    if (colon && (colon != name + 1 || !SDL_isalpha((unsigned char)*name) ||
        (colon[1] != '/' && colon[1] != '\\') || strchr(colon + 1, ':')))
        return SDL_SetError("output path requires a regular file: %s", path);
    return true;
}

FILE *fd2_create_exclusive(const char *path) {
    wchar_t wide[32768];
    if(!MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,path,-1,wide,32768))return NULL;
    return _wfopen(wide,L"wbx");
}
int fd2_flush_close(FILE *file) {
    int ok=!ferror(file)&&fflush(file)==0;
    if(ok)ok=_commit(_fileno(file))==0;
    if(fclose(file))ok=0;
    return ok?0:-1;
}
bool fd2_publish_exclusive(const char *tmp, const char *path) {
    wchar_t *from = wide_path(tmp), *to = wide_path(path);
    bool ok = from && to && MoveFileW(from, to);
    free(from);
    free(to);
    return ok;
}

intptr_t fd2_try_lock_file(const char *path) {
    wchar_t *wide = wide_path(path);
    HANDLE file = wide ? CreateFileW(wide, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                    NULL, OPEN_ALWAYS, FILE_FLAG_OPEN_REPARSE_POINT, NULL) : INVALID_HANDLE_VALUE;
    free(wide);
    if (file != INVALID_HANDLE_VALUE) {
        BY_HANDLE_FILE_INFORMATION info;
        OVERLAPPED start = {0};
        if (GetFileInformationByHandle(file, &info) &&
            !(info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) &&
            !info.nFileSizeHigh && !info.nFileSizeLow &&
            LockFileEx(file, LOCKFILE_EXCLUSIVE_LOCK | LOCKFILE_FAIL_IMMEDIATELY, 0, 1, 0, &start))
            return (intptr_t)file;
        CloseHandle(file);
    }
    SDL_SetError("Cannot lock save for update (%s)", path);
    return -1;
}

void fd2_unlock_file(intptr_t lock) {
    HANDLE file = (HANDLE)lock;
    OVERLAPPED start = {0};
    UnlockFileEx(file, 0, 1, 0, &start);
    CloseHandle(file);
}

unsigned fd2_process_id(void) {
    return (unsigned)GetCurrentProcessId();
}

fd2_replace_result fd2_write_atomic(const char *path, const void *data, size_t size) {
    size_t path_len = strlen(path);
    static LONG temp_counter;
    size_t tmp_capacity = path_len + 48u;
    char *tmp_path = malloc(tmp_capacity);
    HANDLE file = INVALID_HANDLE_VALUE;
    if (!tmp_path) {
        return FD2_REPLACE_FAILED;
    }
    wchar_t *destination = wide_path(path), *temporary = NULL;
    if (!destination) { free(tmp_path); return FD2_REPLACE_FAILED; }
    /* CREATE_NEW 拒绝已有文件和符号链接；进程 ID 与原子序号也避免同一
     * 目录内并发 writer 共用固定 .tmp 名称。 */
    for (unsigned int attempt = 0; attempt < 128u; attempt++) {
        unsigned long counter = (unsigned long)InterlockedIncrement(
            &temp_counter);
        int length = snprintf(tmp_path, tmp_capacity, "%s.tmp.%lu.%lu",
                              path, (unsigned long)GetCurrentProcessId(),
                              counter);
        if (length < 0 || (size_t)length >= tmp_capacity) break;
        free(temporary);
        temporary = wide_path(tmp_path);
        if (!temporary) break;
        file = CreateFileW(temporary, GENERIC_WRITE, 0, NULL, CREATE_NEW,
                           FILE_ATTRIBUTE_NORMAL, NULL);
        if (file != INVALID_HANDLE_VALUE) break;
        if (GetLastError() != ERROR_FILE_EXISTS &&
            GetLastError() != ERROR_ALREADY_EXISTS)
            break;
    }
    if (file == INVALID_HANDLE_VALUE) {
        free(temporary);
        free(destination);
        free(tmp_path);
        return FD2_REPLACE_FAILED;
    }
    size_t offset = 0;
    fd2_replace_result result = FD2_REPLACE_OK;
    while (offset < size) {
        DWORD chunk = (DWORD)(size - offset);
        DWORD written = 0;
        if (!WriteFile(file, (const uint8_t *)data + offset, chunk, &written, NULL) ||
            written == 0) {
            result = FD2_REPLACE_FAILED;
            break;
        }
        offset += written;
    }
    if (result == FD2_REPLACE_OK && !FlushFileBuffers(file)) result = FD2_REPLACE_FAILED;
    if (!CloseHandle(file)) result = FD2_REPLACE_FAILED;
    if (result == FD2_REPLACE_OK &&
        !MoveFileExW(temporary, destination,
                     MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        /* 已完整写入的临时文件保留作恢复；原目标仍然存在。 */
        result = FD2_REPLACE_FAILED;
    } else if (result != FD2_REPLACE_OK) {
        (void)DeleteFileW(temporary);
    }
    free(temporary);
    free(destination);
    free(tmp_path);
    return result;
}
