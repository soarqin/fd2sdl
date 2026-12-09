#ifndef FDPS_VFS_H
#define FDPS_VFS_H

#include "common/fs/asset_io.h"
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

typedef struct {
    char name[14];
    uint32_t offset, size;
} fdps_vfs_entry;

typedef struct {
    fdps_vfs_entry *entries;
    size_t count;
} fdps_vfs;

/* 从只读流建立目录索引。失败保留零值索引，流的位置可能改变。 */
int fdps_vfs_open(fdps_vfs *index, SDL_IOStream *file);
/* 在已索引的归档条目内读取嵌套目录。返回相对整个文件的条目偏移。 */
int fdps_vfs_open_nested(fdps_vfs *index, SDL_IOStream *file, const fdps_vfs_entry *container);
void fdps_vfs_close(fdps_vfs *index);
const fdps_vfs_entry *fdps_vfs_find(const fdps_vfs *index, const char *name);

#endif
