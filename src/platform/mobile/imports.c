#include "imports.h"
#include "settings.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

bool fd2_create_import(char *path, size_t size) {
    char staging[] = "imports/data-XXXXXX";
    if (size < sizeof(staging)) return false;
    /* iOS 的 SDL_CreateDirectory 会重定向相对路径；创建与清理都以应用工作目录为准。 */
    if (mkdir("imports", 0700) != 0) {
        struct stat info;
        if (errno != EEXIST || lstat("imports", &info) != 0 || !S_ISDIR(info.st_mode))
            return false;
    }
    if (!mkdtemp(staging)) return false;
    memcpy(path, staging, sizeof(staging));
    return true;
}

static bool import_name(const char *name) {
    const char *alphabet = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789";
    return strncmp(name, "data-", 5) == 0 && strlen(name + 5) == 6 &&
           strspn(name + 5, alphabet) == 6;
}

static void remove_files(int root, const char *name) {
    int directory = openat(root, name, O_RDONLY | O_NOFOLLOW | O_DIRECTORY);
    if (directory < 0) return;
    for (int i = 0; i < FD2_ASSET_COUNT; ++i)
        unlinkat(directory, fd2_asset_names[i], 0);
    close(directory);
    unlinkat(root, name, AT_REMOVEDIR);
}

void fd2_discard_import(const char *path) {
    if (strncmp(path, "imports/", 8) || !import_name(path + 8)) return;
    int root = open("imports", O_RDONLY | O_DIRECTORY | O_NOFOLLOW);
    if (root < 0) return;
    remove_files(root, path + 8);
    close(root);
}

void fd2_clean_old_imports(const char *current) {
    if (strncmp(current, "imports/", 8) || !import_name(current + 8)) return;
    int root = open("imports", O_RDONLY | O_DIRECTORY | O_NOFOLLOW);
    if (root < 0) return;
    DIR *entries = fdopendir(root);
    if (!entries) { close(root); return; }
    struct dirent *entry;
    while ((entry = readdir(entries))) {
        if (import_name(entry->d_name) && strcmp(entry->d_name, current + 8))
            remove_files(root, entry->d_name);
    }
    closedir(entries);
}
