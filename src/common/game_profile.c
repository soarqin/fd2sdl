#include "game_profile.h"

#include <SDL3/SDL.h>

const char *fd_game_save_override(const fd_game_profile *profile) {
    const char *path = SDL_getenv(profile->save_environment);
    return path && *path ? path : NULL;
}

size_t fd_game_probe_assets(const fd_game_profile *profile, const char *directory,
                           bool *present, const char **first_missing) {
    size_t count = 0;
    if (first_missing) *first_missing = NULL;
    for (size_t i = 0; i < profile->required_asset_count; ++i) {
        const char *name = profile->required_assets[i];
        char *path = NULL;
        SDL_PathInfo info;
        bool found = directory && *directory && SDL_asprintf(&path, "%s/%s", directory, name) >= 0 &&
                     SDL_GetPathInfo(path, &info) && info.type == SDL_PATHTYPE_FILE && info.size;
        SDL_free(path);
        if (present) present[i] = found;
        if (found) ++count;
        else if (first_missing && !*first_missing) *first_missing = name;
    }
    return count;
}

fd2_output_policy fd_game_output_policy(const fd_game_profile *profile, const char *game_dir,
                                       const char *const *read_only_roots, size_t read_only_count) {
    return (fd2_output_policy){game_dir, profile->required_assets, profile->required_asset_count,
                              read_only_roots, read_only_count};
}
