#ifndef FD2_PLATFORM_HOST_H
#define FD2_PLATFORM_HOST_H
#include "common/fs/host_files.h"
#include <stdbool.h>
#include <stdint.h>

char *fd2_resolved_path(const char *path, bool *missing);
char *fd2_parent_directory(const char *path);
extern const char fd2_path_separators[];
bool fd2_path_component_equal(const char *part, const char *name, size_t size);
const char *fd2_filename(const char *path);
bool fd2_path_within(const char *path, const char *root);
bool fd2_valid_output_path(const char *path);
fd2_replace_result fd2_write_atomic(const char *path, const void *data, size_t size);
FILE *fd2_create_exclusive(const char *path);
int fd2_flush_close(FILE *file);
bool fd2_publish_exclusive(const char *tmp, const char *path);
/* 锁定同目录的空文件。关闭句柄会释放锁，锁文件继续供下次使用。 */
intptr_t fd2_try_lock_file(const char *path);
void fd2_unlock_file(intptr_t lock);
unsigned fd2_process_id(void);
void fd2_request_host_quit(void);
#endif
