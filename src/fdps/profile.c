#include "profile.h"
#include "common/settings/ini.h"
#include "disc.h"
#include <string.h>

/* 安装目录必需文件，依据 docs/fdps/data-formats.md 的只读扫描。 */
const char *const fdps_hdd_assets[FDPS_HDD_ASSET_COUNT] = {
    "BACKGRND.VFS", "FIELD.VFS", "FIELD1.VFS", "FIELD2.VFS", "FIGACT.VFS",
    "FIGHT.VFS", "ICONANI.VFS", "MISC.VFS", "FACE.CEL", "ICON.CEL"
};

const fd_game_profile fdps_game_profile = {
    .name = "fdpssdl",
    .environment_prefix = "FDPSSDL",
    .config_filename = "fdpssdl.cfg",
    .config_environment = "FDPSSDL_CONFIG",
    .save_filename = "FDE.SAV",
    .save_environment = "FDPSSDL_SAVE_PATH",
    .required_assets = fdps_hdd_assets,
    .required_asset_count = FDPS_HDD_ASSET_COUNT,
    .portable_config = true
};

static void path_settings(fdps_paths *paths, fd_setting items[FDPS_PATH_COUNT]) {
#define PATH(field, def) {"paths", #field, NULL, NULL, 'H', 0, 0, NULL, def, paths->field, sizeof(paths->field)}
    const fd_setting fields[] = {
        PATH(game_dir, "."), PATH(cd1_dir, ""), PATH(cd2_dir, ""), PATH(save_path, fdps_game_profile.save_filename)
    };
#undef PATH
    SDL_memcpy(items, fields, sizeof(fields));
}

static const fd_setting *path_item(const fd_setting items[FDPS_PATH_COUNT],
                                   const fd_ini_reader *reader, const fd_ini_line *line) {
    if (!line->key || SDL_strcasecmp(reader->section, "paths")) return NULL;
    for (size_t i = 0; i < FDPS_PATH_COUNT; ++i)
        if (!SDL_strcasecmp(items[i].key, line->key)) return &items[i];
    return NULL;
}

bool fdps_paths_read(fdps_paths *paths, const char *source) {
    char *scratch = source ? SDL_strdup(source) : NULL;
    if (source && !scratch) return false;
    fd_setting items[FDPS_PATH_COUNT];
    path_settings(paths, items);
    for (size_t i = 0; i < SDL_arraysize(items); ++i) fd_setting_assign(&items[i], items[i].initial);
    if (!source) return true;
    fd_ini_reader reader;
    fd_ini_begin(&reader, source, scratch);
    fd_ini_line line;
    while (fd_ini_next(&reader, &line)) {
        const fd_setting *item = path_item(items, &reader, &line);
        if (item && !fd_setting_assign(item, line.value)) {
            fd_setting_assign(item, item->initial);
            SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "[paths] %s: invalid value, using '%s'",
                        item->key, item->initial);
        }
    }
    SDL_free(scratch);
    return true;
}

bool fdps_paths_set_directory(fdps_paths *paths, int directory, const char *value) {
    if (directory < FDPS_HDD_PATH || directory > FDPS_CD2_PATH) return false;
    size_t length = SDL_strlen(value);
    /* INI 会去掉首尾空白。已选路径写回再读时必须仍指向同一目录。 */
    if (length && (strchr(" \t", value[0]) || strchr(" \t", value[length - 1]))) return false;
    fd_setting items[FDPS_PATH_COUNT];
    path_settings(paths, items);
    return fd_setting_assign(&items[directory], value);
}

static bool write_paths(SDL_IOStream *out, const fd_setting items[FDPS_PATH_COUNT]) {
    for (size_t i = 0; i < FDPS_PATH_COUNT; ++i)
        if (SDL_IOprintf(out, "%s = %s\n", items[i].key, (const char *)items[i].value) <= 0) return false;
    return true;
}

static bool serialize_paths(const char *source, SDL_IOStream *out, void *userdata) {
    fd_setting items[FDPS_PATH_COUNT];
    path_settings(userdata, items);
    if (!source) source = "";
    char *scratch = SDL_strdup(source);
    if (!scratch) return false;
    fd_ini_reader reader;
    size_t bom = fd_ini_begin(&reader, source, scratch);
    bool ok = !bom || SDL_WriteIO(out, source, bom) == bom, wrote_paths = false;
    fd_ini_line line;
    while (ok && fd_ini_next(&reader, &line)) {
        if (path_item(items, &reader, &line)) continue;
        ok = SDL_WriteIO(out, line.raw, line.size) == line.size;
        if (ok && !wrote_paths && line.header && !SDL_strcasecmp(reader.section, "paths")) {
            ok = (line.raw[line.size - 1] == '\n' || SDL_WriteU8(out, '\n')) && write_paths(out, items);
            wrote_paths = true;
        }
    }
    SDL_free(scratch);
    return ok && (wrote_paths || (SDL_IOprintf(out, "%s[paths]\n", source[bom] ? "\n" : "") > 0 &&
                                 write_paths(out, items)));
}

fd2_replace_result fdps_paths_write(fd_config_file *file, fdps_paths *paths) {
    if (!file->path || file->unreadable) {
        SDL_SetError("configuration is read-only");
        return FD2_REPLACE_FAILED;
    }
    /* cwd 与安装目录重合时，仍保护已核实的原版安装文件。 */
    const char *assets[FDPS_HDD_ASSET_COUNT + 5] = {
        [FDPS_HDD_ASSET_COUNT] = "FDPS.EXE", "FD.EXE", fdps_game_profile.save_filename, "Disk.No", "DIG.INI"
    };
    for (size_t i = 0; i < FDPS_HDD_ASSET_COUNT; ++i) assets[i] = fdps_hdd_assets[i];
    fdps_paths original;
    fdps_disc old = {0}, selected = {0};
    fd2_replace_result result = FD2_REPLACE_FAILED;
    if (!fdps_paths_read(&original, file->source) ||
        fdps_disc_init(&old, original.game_dir, original.cd1_dir, original.cd2_dir) != 0 ||
        fdps_disc_init(&selected, paths->game_dir, paths->cd1_dir, paths->cd2_dir) != 0) goto done;
    const char *before_roots[] = {old.roots[1], old.roots[2]};
    const fd2_output_policy before = {old.roots[0], assets, SDL_arraysize(assets), before_roots, 2};
    /* 编辑路径也不能将配置写回此前指向的只读介质。 */
    if (!fd2_can_replace_file_with_policy(file->path, &before)) goto done;
    const char *selected_roots[] = {selected.roots[1], selected.roots[2]};
    const fd2_output_policy policy = {selected.roots[0], assets, SDL_arraysize(assets), selected_roots, 2};
    result = fd_config_file_write(file, serialize_paths, paths, &policy);
done:
    fdps_disc_close(&selected);
    fdps_disc_close(&old);
    return result;
}

const char *fdps_save_path(const fdps_paths *paths) {
    const char *override = fd_game_save_override(&fdps_game_profile);
    return override ? override : paths->save_path;
}
