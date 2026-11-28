#include "platform/posix/sync.h"

/* IDBFS 的 fsync 同步整个挂载点。由原子替换在 rename 成功后同步一次。 */
int fd2_sync_before_replace(int fd) {
    (void)fd;
    return 0;
}
