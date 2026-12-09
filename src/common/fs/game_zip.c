/* 宿主 ZIP 资源入口。只打开必需文件的数据段，档内路径不用于访问宿主文件。 */
#include "game_zip.h"
#include "host_files.h"
#include <SDL3/SDL.h>
#include "third_party/miniz/miniz.h"
#include <string.h>

enum { MAX_ENTRIES = 4096, ZIP_NAME_CAPACITY = 65536 };

typedef struct {
    char *directory;
    mz_uint index;
    int asset;
    mz_uint64 size;
    const char *error;
} zip_entry;

typedef struct {
    void *bytes;
    size_t size;
} zip_asset;

typedef struct fd_game_zip {
    struct fd_game_zip *next;
    unsigned references;
    int limit;
    char *path;
    const char *const *names;
    int asset_count;
    zip_asset *assets;
} game_zip;

static game_zip mounted;
static game_zip *archives;

bool fd2_asset_source_is_file(const char *path) {
    SDL_PathInfo info;
    return path && *path && SDL_GetPathInfo(path, &info) && info.type == SDL_PATHTYPE_FILE;
}

/* 与网页一致：保留安装根前缀的大小写，清单内的相对路径按 DOS 名称匹配。 */
static int asset_entry(char *name, char **directory, const game_zip *data) {
    for (char *at = name; *at; ++at)
        if (*at == '\\') *at = '/';
    while (!strncmp(name, "./", 2)) name += 2;
    if (*name == '/' || (SDL_isalpha((unsigned char)*name) && name[1] == ':')) return -1;

    char *base = name, *slash;
    while ((slash = strchr(base, '/'))) {
        size_t n = (size_t)(slash - base);
        if (!n || (n == 1 && base[0] == '.') || (n == 2 && !memcmp(base, "..", 2))) return -1;
        base = slash + 1;
    }
    size_t length = strlen(name);
    for (int i = 0; i < data->asset_count; ++i) {
        size_t n = strlen(data->names[i]);
        if (length < n || SDL_strcasecmp(name + length - n, data->names[i])) continue;
        size_t prefix = length - n;
        if (prefix && name[prefix - 1] != '/') continue;
        if (prefix) name[prefix - 1] = 0;
        *directory = prefix ? name : "";
        return i;
    }
    return -1;
}

static bool collect_entries(mz_zip_archive *zip, zip_entry *entries, size_t *count,
                            const game_zip *data) {
    char *name = SDL_malloc(ZIP_NAME_CAPACITY);
    if (!name) return SDL_OutOfMemory();
    bool ok = true;
    for (mz_uint index = 0; index < mz_zip_reader_get_num_files(zip); ++index) {
        mz_uint length = mz_zip_reader_get_filename(zip, index, name, ZIP_NAME_CAPACITY);
        if (!length || memchr(name, 0, length - 1)) continue;
        char *directory;
        int asset = asset_entry(name, &directory, data);
        if (asset < 0) continue;
        mz_zip_archive_file_stat stat;
        if (!mz_zip_reader_file_stat(zip, index, &stat)) {
            ok = SDL_SetError("Cannot read ZIP entry: %s", data->names[asset]);
            break;
        }
        mz_uint32 type = (stat.m_external_attr >> 16) & 0170000;
        if (stat.m_is_directory || type == 0040000 || type == 0120000) continue;
        const char *error = NULL;
        if (stat.m_is_encrypted) error = "Encrypted ZIP resource";
        else if (!stat.m_is_supported) error = "Unsupported ZIP compression";
        else if (!stat.m_comp_size || (!stat.m_method && stat.m_comp_size != stat.m_uncomp_size))
            error = "Invalid ZIP resource size";
        char *copy = SDL_strdup(directory);
        if (!copy) { ok = SDL_OutOfMemory(); break; }
        entries[(*count)++] = (zip_entry){copy, index, asset, stat.m_uncomp_size, error};
    }
    SDL_free(name);
    return ok;
}

static int SDLCALL compare_entries(const void *left, const void *right) {
    const zip_entry *a = left, *b = right;
    int order = strcmp(a->directory, b->directory);
    return order ? order : a->asset - b->asset;
}

static const zip_entry *select_directory(zip_entry *entries, size_t count, const game_zip *data) {
    SDL_qsort(entries, count, sizeof(*entries), compare_entries);
    const zip_entry *complete = NULL;
    size_t closest = 0, closest_count = 0;
    int closest_duplicate = -1;
    for (size_t first = 0, end; first < count; first = end) {
        bool empty = !entries[first].size;
        size_t distinct = 1;
        int duplicate = -1;
        for (end = first + 1; end < count && !strcmp(entries[first].directory, entries[end].directory); ++end) {
            if (entries[end - 1].asset == entries[end].asset) duplicate = entries[end].asset;
            else ++distinct;
            empty |= !entries[end].size;
        }
        if (distinct == (size_t)data->asset_count && duplicate < 0 && !empty) {
            if (complete) {
                SDL_SetError("ZIP contains multiple complete resource directories");
                return NULL;
            }
            complete = entries + first;
        }
        if (distinct > closest_count) {
            closest = first;
            closest_count = distinct;
            closest_duplicate = duplicate;
        }
    }
    if (complete) return complete;
    if (closest_duplicate >= 0) {
        SDL_SetError("Duplicate ZIP resource: %s", data->names[closest_duplicate]);
        return NULL;
    }
    for (int i = 0; i < data->asset_count; ++i) {
        if (!closest_count || entries[closest].asset != i) {
            SDL_SetError("Missing ZIP resource: %s", data->names[i]);
            return NULL;
        }
        if (!entries[closest].size) {
            SDL_SetError("Empty ZIP resource: %s", data->names[i]);
            return NULL;
        }
        ++closest;
        --closest_count;
    }
    return NULL;
}

static bool extract_assets(mz_zip_archive *zip, const zip_entry *entries, game_zip *data) {
    size_t total = 0;
    for (int i = 0; i < data->asset_count; ++i) {
        if (entries[i].error) return SDL_SetError("%s: %s", entries[i].error, data->names[i]);
        if (entries[i].size > (size_t)data->limit - total)
            return SDL_SetError("Uncompressed ZIP resources exceed %d MiB", data->limit / (1024 * 1024));
        total += (size_t)entries[i].size;
    }
    for (int i = 0; i < data->asset_count; ++i) {
        size_t size;
        void *bytes = mz_zip_reader_extract_to_heap(zip, entries[i].index, &size, 0);
        if (!bytes)
            return SDL_SetError("Cannot decompress or verify ZIP resource: %s", data->names[i]);
        if (data->assets) data->assets[i] = (zip_asset){bytes, size};
        else mz_free(bytes);
    }
    return true;
}

static bool read_zip(mz_zip_archive *zip, game_zip *data) {
    mz_uint length = mz_zip_reader_get_num_files(zip);
    if (length > MAX_ENTRIES) return SDL_SetError("ZIP contains more than 4096 entries");
    if (!length) return SDL_SetError("Missing ZIP resource: %s", data->names[0]);
    zip_entry *entries = SDL_malloc(length * sizeof(*entries));
    if (!entries) return SDL_OutOfMemory();
    size_t count = 0;
    const zip_entry *selected = collect_entries(zip, entries, &count, data) ?
        select_directory(entries, count, data) : NULL;
    bool ok = selected && extract_assets(zip, selected, data);
    for (size_t i = 0; i < count; ++i) SDL_free(entries[i].directory);
    SDL_free(entries);
    return ok;
}

static void free_assets(game_zip *data) {
    if (data->assets)
        for (int i = 0; i < data->asset_count; ++i) mz_free(data->assets[i].bytes);
    SDL_free(data->assets);
    SDL_free(data->path);
    *data = (game_zip){0};
}

void fd2_zip_unmount(void) {
    free_assets(&mounted);
}

static bool load(game_zip *result, const char *path, bool mount, const char *const *names, int count, int limit) {
    if (!path || !*path) return SDL_SetError("Invalid ZIP path");
    if (!names || count <= 0 || count > MAX_ENTRIES) return SDL_SetError("Invalid ZIP resource list");
    for (int i = 0; i < count; ++i)
        if (!names[i] || !*names[i]) return SDL_SetError("Invalid ZIP resource name");
    SDL_PathInfo info;
    if (SDL_GetPathInfo(path, &info) && info.type == SDL_PATHTYPE_FILE && info.size > (Sint64)limit)
        return SDL_SetError("ZIP exceeds %d MiB", limit / (1024 * 1024));
    FILE *file = fd2_open_read(path);
    if (!file) return SDL_SetError("Cannot open ZIP: %s", path);
    long size = fseek(file, 0, SEEK_END) == 0 ? ftell(file) : -1;
    mz_zip_archive zip = {0};
    game_zip data = {.names = names, .asset_count = count, .limit = limit};
    bool ok;
    if (size > limit) ok = SDL_SetError("ZIP exceeds %d MiB", limit / (1024 * 1024));
    else if (size <= 0 || fseek(file, 0, SEEK_SET) != 0 ||
             !mz_zip_reader_init_cfile(&zip, file, (mz_uint64)size, MZ_ZIP_FLAG_DO_NOT_SORT_CENTRAL_DIRECTORY))
        ok = SDL_SetError("Cannot read ZIP: %s", path);
    else {
        if (mount) {
            data.path = SDL_strdup(path);
            data.assets = SDL_calloc((size_t)count, sizeof(*data.assets));
        }
        ok = mount && (!data.path || !data.assets) ? SDL_OutOfMemory() : read_zip(&zip, &data);
        mz_zip_reader_end(&zip);
    }
    fclose(file);
    if (!ok) {
        free_assets(&data);
        return false;
    }
    if (mount) *result = data;
    return true;
}

bool fd2_zip_load_assets(const char *path, bool mount, const char *const *names, int count) {
    game_zip candidate = {0};
    if (!load(&candidate, path, mount, names, count, FD2_GAME_ZIP_MAX_BYTES)) return false;
    if (mount) {
        fd2_zip_unmount();
        mounted = candidate;
    }
    return true;
}

fd_game_zip *fd_zip_acquire(const char *path, const char *const *names, int count, int limit) {
    if (!path || !*path) {
        SDL_SetError("Invalid ZIP path");
        return NULL;
    }
    for (game_zip *it = archives; it; it = it->next) {
        if (it->names == names && it->asset_count == count && it->limit == limit && !strcmp(path, it->path)) {
            ++it->references;
            return it;
        }
    }
    game_zip *archive = SDL_calloc(1, sizeof(*archive));
    if (!archive) return NULL;
    if (!load(archive, path, true, names, count, limit)) {
        SDL_free(archive);
        return NULL;
    }
    archive->references = 1;
    archive->next = archives;
    archives = archive;
    return archive;
}

void fd_zip_release(fd_game_zip *archive) {
    if (!archive || --archive->references) return;
    game_zip **link = &archives;
    while (*link != archive) link = &(*link)->next;
    *link = archive->next;
    free_assets(archive);
    SDL_free(archive);
}

static bool belongs(const char *path, const game_zip *archive) {
    if (!path || !archive->path) return false;
    size_t prefix = strlen(archive->path);
    return !strncmp(path, archive->path, prefix) && path[prefix] == '/';
}

const char *fd_zip_container(const char *path) {
    if (belongs(path, &mounted)) return mounted.path;
    for (game_zip *it = archives; it; it = it->next)
        if (belongs(path, it)) return it->path;
    return NULL;
}

static const void *find_asset(const game_zip *archive, const char *path, size_t *size) {
    const char *member = path + strlen(archive->path) + 1;
    for (int i = 0; i < archive->asset_count; ++i) {
        if (!strcmp(member, archive->names[i])) {
            *size = archive->assets[i].size;
            return archive->assets[i].bytes;
        }
    }
    return NULL;
}

const void *fd2_zip_asset(const char *path, size_t *size) {
    const void *bytes;
    if (belongs(path, &mounted) && (bytes = find_asset(&mounted, path, size))) return bytes;
    for (game_zip *it = archives; it; it = it->next)
        if (belongs(path, it) && (bytes = find_asset(it, path, size))) return bytes;
    return NULL;
}
