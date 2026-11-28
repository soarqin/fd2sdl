#include "sync.h"
#include <unistd.h>

int fd2_sync_before_replace(int fd) {
    return fsync(fd);
}
