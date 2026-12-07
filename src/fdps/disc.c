/* VFS 1.00 目录与盘片标记，依据 docs/fdps/data-formats.md 的只读核验。 */
#include "disc.h"
#include "common/fs/host_files.h"
#include "vfs.h"

#include <SDL3/SDL.h>
#include <string.h>

static char *join(const char *root, const char *name) {
    char *path = NULL;
    if (root) SDL_asprintf(&path, "%s/%s", root, name);
    return path;
}

static char *subdir(const char *root, const char *lower, const char *upper) {
    char *path = join(root, lower);
    SDL_PathInfo info;
    if (!path || (SDL_GetPathInfo(path, &info) && info.type == SDL_PATHTYPE_DIRECTORY))
        return path;
    char *other = join(root, upper);
    if (other && SDL_GetPathInfo(other, &info) && info.type == SDL_PATHTYPE_DIRECTORY) {
        SDL_free(path);
        return other;
    }
    SDL_free(other);
    return path;
}

int fdps_disc_init(fdps_disc *disc, const char *game_dir, const char *cd1, const char *cd2) {
    if (!disc || disc->roots[0] || !game_dir || !*game_dir) return -1;
    disc->roots[0] = SDL_strdup(game_dir);
    disc->roots[1] = cd1 && *cd1 ? SDL_strdup(cd1) : subdir(game_dir, "cd1", "CD1");
    disc->roots[2] = cd2 && *cd2 ? SDL_strdup(cd2) : subdir(game_dir, "cd2", "CD2");
    if (disc->roots[0] && disc->roots[1] && disc->roots[2]) return 0;
    fdps_disc_close(disc);
    return -1;
}

void fdps_disc_close(fdps_disc *disc) {
    if (!disc) return;
    if (disc->pack) fclose(disc->pack);
    for (size_t i = 0; i < SDL_arraysize(disc->roots); i++) SDL_free(disc->roots[i]);
    for (size_t i = 0; i < SDL_arraysize(disc->selected_roots); i++) SDL_free(disc->selected_roots[i]);
    *disc = (fdps_disc){0};
}

static fdps_disc_result check_pack(FILE *pack, int number) {
    fdps_vfs index = {0};
    if (fdps_vfs_open(&index, pack) != 0) return FDPS_DISC_BAD_PACK;
    const fdps_vfs_entry *marker = fdps_vfs_find(&index, "PASS.DAT");
    int tag = EOF;
    if (marker && marker->size && fseek(pack, (long)marker->offset, SEEK_SET) == 0)
        tag = fgetc(pack);
    fdps_vfs_close(&index);
    if (tag == EOF || fseek(pack, 0, SEEK_SET) != 0) return FDPS_DISC_BAD_PACK;
    return tag == '0' + number ? FDPS_DISC_OK : FDPS_DISC_WRONG_DISC;
}

const char *fdps_disc_directory(const fdps_disc *disc, int number) {
    if (!disc || (number != 1 && number != 2)) return NULL;
    const char *selected = disc->selected_roots[number - 1];
    return selected ? selected : disc->roots[number];
}

static fdps_disc_result open_pack(const char *root, int number, FILE **opened) {
    if (!root) return FDPS_DISC_INVALID;
    char *path = join(root, "PACK.VFS");
    if (!path) return FDPS_DISC_UNAVAILABLE;
    FILE *candidate = fd2_open_read(path);
    SDL_free(path);
    if (!candidate) return FDPS_DISC_UNAVAILABLE;
    fdps_disc_result result = check_pack(candidate, number);
    if (result == FDPS_DISC_OK) *opened = candidate;
    else fclose(candidate);
    return result;
}

fdps_disc_result fdps_disc_probe(const fdps_disc *disc, int number) {
    FILE *pack = NULL;
    fdps_disc_result result = open_pack(fdps_disc_directory(disc, number), number, &pack);
    if (pack) fclose(pack);
    return result;
}

fdps_disc_result fdps_disc_mount(fdps_disc *disc, int number,
                                int (*release)(void *), void *userdata) {
    return fdps_disc_mount_from(disc, number, NULL, release, userdata);
}

fdps_disc_result fdps_disc_mount_from(fdps_disc *disc, int number, const char *directory,
                                     int (*release)(void *), void *userdata) {
    const char *root = fdps_disc_directory(disc, number);
    if (!root || (directory && !*directory)) return FDPS_DISC_INVALID;
    if (!directory && number == disc->active) return FDPS_DISC_OK;

    char *selected = NULL;
    if (directory && SDL_strcmp(root, directory) != 0) {
        selected = SDL_strdup(directory);
        if (!selected) {
            SDL_OutOfMemory();
            return FDPS_DISC_UNAVAILABLE;
        }
    }
    FILE *candidate = NULL;
    fdps_disc_result result = open_pack(selected ? selected : root, number, &candidate);
    if (result != FDPS_DISC_OK) {
        SDL_free(selected);
        return result;
    }
    if (disc->pack && release && release(userdata) != 0) {
        fclose(candidate);
        SDL_free(selected);
        return FDPS_DISC_BUSY;
    }
    if (disc->pack) fclose(disc->pack);
    if (selected) {
        SDL_free(disc->selected_roots[number - 1]);
        disc->selected_roots[number - 1] = selected;
    }
    disc->pack = candidate;
    disc->active = number;
    return FDPS_DISC_OK;
}

static char *resource_path(const char *root, const char *name) {
    if (!name || !*name || strpbrk(name, "/\\:")) return NULL;
    char last = name[strlen(name) - 1];
    if (last == '.' || last == ' ') return NULL;
    return join(root, name);
}

char *fdps_disc_hdd_path(const fdps_disc *disc, const char *name) {
    return disc ? resource_path(disc->roots[0], name) : NULL;
}

char *fdps_disc_path(const fdps_disc *disc, const char *name) {
    return disc ? fdps_disc_file_path_for(disc, disc->active, name) : NULL;
}

char *fdps_disc_file_path_for(const fdps_disc *disc, int number, const char *name) {
    return resource_path(fdps_disc_directory(disc, number), name);
}

char *fdps_disc_track_path(const fdps_disc *disc, unsigned track) {
    return disc ? fdps_disc_track_path_for(disc, disc->active, track) : NULL;
}

unsigned fdps_disc_last_track(int number) {
    if (number == 1) return 22;
    return number == 2 ? 16 : 0;
}

char *fdps_disc_track_path_for(const fdps_disc *disc, int number, unsigned track) {
    if (!disc || track < 2 || track > fdps_disc_last_track(number)) return NULL;
    char name[18];
    SDL_snprintf(name, sizeof(name), "audio/track%02u.ogg", track);
    return join(fdps_disc_directory(disc, number), name);
}
