#include "imports.h"
#include <SDL3/SDL.h>
#ifndef FDPS_MOBILE_ZIP
#include "settings.h"
#endif
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

bool fd2_create_import(char *path, size_t size, bool zip) {
    char staging[] = "imports/data-XXXXXX";
    const char *suffix = zip ? "/" FD2_IMPORT_ZIP : "";
    if (size < sizeof(staging) + strlen(suffix)) return false;
    /* iOS 的 SDL_CreateDirectory 会重定向相对路径；创建与清理都以应用工作目录为准。 */
    if (mkdir("imports", 0700) != 0) {
        struct stat info;
        if (errno != EEXIST || lstat("imports", &info) != 0 || !S_ISDIR(info.st_mode))
            return false;
    }
    if (!mkdtemp(staging)) return false;
    SDL_snprintf(path, size, "%s%s", staging, suffix);
    return true;
}

static bool import_name(const char *name) {
    const char *alphabet = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789";
    return strncmp(name, "data-", 5) == 0 && strlen(name + 5) == 6 &&
           strspn(name + 5, alphabet) == 6;
}

static bool import_directory(const char *path, char name[12]) {
    if (strncmp(path, "imports/", 8) || strcspn(path + 8, "/") != 11)
        return false;
    const char *suffix = path + 19;
    if (*suffix && strcmp(suffix, "/" FD2_IMPORT_ZIP)) return false;
    memcpy(name, path + 8, 11);
    name[11] = 0;
    return import_name(name);
}

static void remove_files(int root, const char *name) {
    int directory = openat(root, name, O_RDONLY | O_NOFOLLOW | O_DIRECTORY);
    if (directory < 0) return;
#ifndef FDPS_MOBILE_ZIP
    for (int i = 0; i < FD2_ASSET_COUNT; ++i)
        unlinkat(directory, fd2_asset_names[i], 0);
#endif
    unlinkat(directory, FD2_IMPORT_ZIP, 0);
    close(directory);
    unlinkat(root, name, AT_REMOVEDIR);
}

void fd2_discard_import(const char *path) {
    char name[12];
    if (!import_directory(path, name)) return;
    int root = open("imports", O_RDONLY | O_DIRECTORY | O_NOFOLLOW);
    if (root < 0) return;
    remove_files(root, name);
    close(root);
}

void fd2_clean_old_imports(const char *current) {
    char name[12];
    bool keep = current && import_directory(current, name);
    int root = open("imports", O_RDONLY | O_DIRECTORY | O_NOFOLLOW);
    if (root < 0) return;
    DIR *entries = fdopendir(root);
    if (!entries) { close(root); return; }
    struct dirent *entry;
    while ((entry = readdir(entries))) {
        if (import_name(entry->d_name) && (!keep || strcmp(entry->d_name, name)))
            remove_files(root, entry->d_name);
    }
    closedir(entries);
}
