#ifndef FDPS_STATIC_IDS_H
#define FDPS_STATIC_IDS_H

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

/* 集合中的 ID 按原版字节存放；查询值超出字节范围时不能截断匹配。 */
static inline bool fdps_has_id(const uint8_t *ids, size_t count, unsigned id) {
    return id <= UINT8_MAX && memchr(ids, (int)id, count) != NULL;
}

#endif
