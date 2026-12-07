#include "fdps/vfs.h"
#include "common/fs/host_files.h"
#include <SDL3/SDL_main.h>

int main(int argc, char **argv) {
    if (argc < 2) {
        fputs("usage: fdps_vfs_inspect ARCHIVE [ARCHIVE ...]\n", stderr);
        return 2;
    }
    int failed = 0;
    for (int i = 1; i < argc; i++) {
        FILE *file = fd2_open_read(argv[i]);
        fdps_vfs index = {0};
        if (file && fdps_vfs_open(&index, file) == 0) {
            printf("%s: %zu entries\n", argv[i], index.count);
        } else {
            fprintf(stderr, "%s: unreadable or unsupported VFS directory\n", argv[i]);
            failed = 1;
        }
        fdps_vfs_close(&index);
        if (file && fclose(file) != 0) failed = 1;
    }
    return failed;
}
