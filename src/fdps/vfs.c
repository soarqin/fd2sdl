/* VFS 1.00 未压缩目录，依据 docs/fdps/data-formats.md 的样本核验。 */
#include "common/fs/asset_io.h"
#include "vfs.h"
#include "le_io.h"

#include <limits.h>
#include <stdlib.h>
#include <string.h>

#define read_le32 fdps_read_le32

static int upper(int c) {
    return c >= 'a' && c <= 'z' ? c - 'a' + 'A' : c;
}

static int compare_name(const char *a, const char *b) {
    while (*a && *b && upper(*a) == upper(*b)) { a++; b++; }
    return upper((unsigned char)*a) - upper((unsigned char)*b);
}

static int by_name(const void *left, const void *right) {
    const fdps_vfs_entry *a = left, *b = right;
    return compare_name(a->name, b->name);
}

static int by_offset(const void *left, const void *right) {
    const fdps_vfs_entry *a = left, *b = right;
    return (a->offset > b->offset) - (a->offset < b->offset);
}

static int read_entry(SDL_IOStream *file, fdps_vfs_entry *entry, uint64_t start, uint64_t size) {
    unsigned char raw[26];
    if (SDL_ReadIO(file, raw, sizeof(raw)) != sizeof(raw)) return -1;
    const unsigned char *end = memchr(raw, 0, 13);
    if (!end || end == raw || raw[21]) return -1;
    for (const unsigned char *p = raw; p < end; p++)
        if (*p < 32 || *p > 126 || *p == '/' || *p == '\\' || *p == ':') return -1;
    entry->size = read_le32(raw + 17);
    entry->offset = read_le32(raw + 22);
    if (entry->size != read_le32(raw + 13) || entry->offset < start ||
        (uint64_t)entry->offset + entry->size > size) return -1;
    size_t length = (size_t)(end - raw);
    memcpy(entry->name, raw, length);
    entry->name[length] = 0;
    return 0;
}

static int open_region(fdps_vfs *index, SDL_IOStream *file, const fdps_vfs_entry *container) {
    unsigned char header[11];
    if (!index || index->entries || index->count || !file) return -1;
    Sint64 file_size = SDL_GetIOSize(file);
    if (file_size < 0) return -1;
    uint32_t base = container ? container->offset : 0;
    uint64_t size = container ? container->size : (uint64_t)file_size;
    if (size < sizeof(header) || (uint64_t)base + size > (uint64_t)file_size ||
        SDL_SeekIO(file, (long)base, SDL_IO_SEEK_SET) < 0 ||
        SDL_ReadIO(file, header, sizeof(header)) != sizeof(header) ||
        memcmp(header, "VFS\x01\0", 5)) return -1;
    long directory = (long)header[5] | ((long)header[6] << 8);
    uint32_t count = read_le32(header + 7);
    uint64_t start = (uint64_t)directory + (uint64_t)count * 26u;
    if (directory < (long)sizeof(header) || start > size ||
        (uint64_t)count * sizeof(fdps_vfs_entry) > SIZE_MAX ||
        (uint64_t)base + (uint64_t)directory > (uint64_t)LONG_MAX ||
        SDL_SeekIO(file, (long)base + directory, SDL_IO_SEEK_SET) < 0) return -1;
    if (!count) return 0;

    fdps_vfs_entry *entries = malloc((size_t)count * sizeof(*entries));
    if (!entries) return -1;
    for (uint32_t i = 0; i < count; i++)
        if (read_entry(file, &entries[i], start, size) != 0) goto invalid;
    qsort(entries, count, sizeof(*entries), by_offset);
    for (uint32_t i = 0; i < count; i++) {
        fdps_vfs_entry *entry = &entries[i];
        if (entry->size) {
            if (entry->offset < start) goto invalid;
            start = (uint64_t)entry->offset + entry->size;
        }
        if (entry->offset > UINT32_MAX - base) goto invalid;
        entry->offset += base;
    }
    qsort(entries, count, sizeof(*entries), by_name);
    for (uint32_t i = 1; i < count; i++)
        if (by_name(&entries[i - 1], &entries[i]) == 0) goto invalid;
    *index = (fdps_vfs){entries, count};
    return 0;

invalid:
    free(entries);
    return -1;
}

int fdps_vfs_open(fdps_vfs *index, SDL_IOStream *file) {
    return open_region(index, file, NULL);
}

int fdps_vfs_open_nested(fdps_vfs *index, SDL_IOStream *file, const fdps_vfs_entry *container) {
    return container ? open_region(index, file, container) : -1;
}

void fdps_vfs_close(fdps_vfs *index) {
    if (!index) return;
    free(index->entries);
    *index = (fdps_vfs){0};
}

static int compare_key_to_entry(const void *key, const void *entry) {
    return compare_name((const char *)key, ((const fdps_vfs_entry *)entry)->name);
}

const fdps_vfs_entry *fdps_vfs_find(const fdps_vfs *index, const char *name) {
    if (!index || !name || !index->count) return NULL;
    return bsearch(name, index->entries, index->count, sizeof(*index->entries), compare_key_to_entry);
}
