#include "setup.h"
#include "media.h"
#include "common/fs/game_zip.h"
#include "launcher/setup.h"

typedef struct {
    fdps_settings staged;
    fdps_settings *saved;
    fdps_media_status media;
    fdps_disc checked;
    Sint64 checked_size;
    SDL_Time checked_mtime;
} setup_data;

static void reset(void *data, bool no_config) {
    setup_data *setup = data;
    fd_setting items[FDPS_SETTING_CAPACITY];
    size_t count = fdps_settings_table(&setup->staged, items);
    fd_settings_defaults(items, count, &setup->staged.bindings, NULL);
    if (no_config) setup->staged.paths = setup->saved->paths; /* 保留命令行的安装目录。 */
}

static bool restore(const fd_config_file *config, void *data) {
    setup_data *setup = data;
    if (!fdps_settings_read(&setup->staged, config->source)) return false;
    if (!config->path) setup->staged.paths = setup->saved->paths;
    return true;
}

static fd2_replace_result write_settings(fd_config_file *config, void *data) {
    setup_data *setup = data;
    fd2_replace_result result = fdps_settings_write(config, &setup->staged);
    if (result != FD2_REPLACE_FAILED) *setup->saved = setup->staged;
    return result;
}

static bool inspect(void *data, const char *path, bool start) {
    setup_data *setup = data;
    const fdps_paths *paths = &setup->staged.paths;
    fdps_disc *disc = &setup->checked;
    SDL_PathInfo info = {0};
    bool has_file = path && *path && SDL_GetPathInfo(path, &info) && info.type == SDL_PATHTYPE_FILE;
    if (!disc->zip || !has_file || SDL_strcmp(disc->roots[0], path) ||
        info.size != setup->checked_size || info.modify_time != setup->checked_mtime)
        fdps_disc_close(disc);
    setup->media = (fdps_media_status){.cd = {{.pack = FDPS_DISC_UNAVAILABLE}, {.pack = FDPS_DISC_UNAVAILABLE}}};
    if (!disc->roots[0]) {
        if (fdps_disc_init(disc, path, paths->cd1_dir, paths->cd2_dir) != 0) return false;
        setup->checked_size = info.size;
        setup->checked_mtime = info.modify_time;
    }
    bool complete = fdps_media_probe(disc, &setup->media);
    if (disc->zip && !complete) {
        fdps_disc_close(disc);
        return SDL_SetError("Invalid CD1 or CD2 PACK.VFS in ZIP");
    }
    /* 正常启动使用 CD1。CD2 可在游戏请求换盘时再选择。 */
    return !start || (setup->media.hdd_files == FDPS_HDD_ASSET_COUNT && setup->media.cd[0].pack == FDPS_DISC_OK);
}

static const char *pack_label(fdps_disc_result status, bool traditional) {
    switch (status) {
    case FDPS_DISC_OK: return traditional ? "已驗證" : "已验证";
    case FDPS_DISC_WRONG_DISC: return traditional ? "光碟編號不符" : "盘号不符";
    case FDPS_DISC_BAD_PACK: return traditional ? "歸檔無效" : "归档无效";
    default: return traditional ? "無法讀取" : "无法读取";
    }
}

static void describe(void *data, const fd_setting *selected, bool traditional, char detail[2][256]) {
    const setup_data *setup = data;
    const fdps_media_status *media = &setup->media;
    const char *key = selected ? selected->key : "";
    unsigned disc = !SDL_strcmp(key, "cd1_dir") ? 1u : !SDL_strcmp(key, "cd2_dir") ? 2u : 0u;
    if (disc) {
        const fdps_disc_status *status = &media->cd[disc - 1];
        unsigned tracks = fdps_disc_last_track((int)disc) - 1;
        SDL_snprintf(detail[0], 256, traditional ? "CD%u PACK.VFS %s  過場 %u/%u  音軌 %u/%u" :
                     "CD%u PACK.VFS %s  过场 %u/%u  音轨 %u/%u",
                     disc, pack_label(status->pack, traditional), status->cutscene_files,
                     (unsigned)FDPS_CUTSCENE_FILE_COUNT, status->audio_tracks, tracks);
        if (status->audio_tracks < tracks)
            SDL_strlcpy(detail[1], traditional ? "缺少的音軌將靜音播放" : "缺少的音轨将静音播放", 256);
        return;
    }
    SDL_snprintf(detail[0], 256, traditional ? "安裝檔案 %u/%u  CD1 %s  CD2 %s" :
                 "安装文件 %u/%u  CD1 %s  CD2 %s", media->hdd_files, (unsigned)FDPS_HDD_ASSET_COUNT,
                 pack_label(media->cd[0].pack, traditional), pack_label(media->cd[1].pack, traditional));
    if (media->hdd_files < FDPS_HDD_ASSET_COUNT) {
        SDL_strlcpy(detail[1], "缺少 ", 256);
        for (size_t i = 0; i < FDPS_HDD_ASSET_COUNT; ++i)
            if (!media->hdd_file_present[i]) {
                SDL_strlcat(detail[1], fdps_hdd_assets[i], 256);
                SDL_strlcat(detail[1], " ", 256);
            }
    } else if (!SDL_strcmp(key, "save_path") && fd_game_save_override(&fdps_game_profile)) {
        SDL_strlcpy(detail[1], traditional ? "本次使用 FDPSSDL_SAVE_PATH 的存檔路徑" :
                    "本次使用 FDPSSDL_SAVE_PATH 的存档路径", 256);
    }
}

int fdps_setup_run(fd_config_file *config, fdps_settings *settings, fd_game_zip **keep_zip) {
    if (keep_zip) {
        fd_zip_release(*keep_zip);
        *keep_zip = NULL;
    }
    setup_data data = {.staged = *settings, .saved = settings};
    fd_setting items[FDPS_SETTING_CAPACITY];
    const fd_setup_profile profile = {
        .game = &fdps_game_profile, .title = "FDPS-SDL", .version = FDPSSDL_VERSION, .items = items,
        .count = fdps_settings_table(&data.staged, items), .bindings = &data.staged.bindings,
        .data = &data, .zip = true, .keep_sdl = true, .reset = reset, .restore = restore,
        .write = write_settings, .inspect = inspect, .describe = describe
    };
    int result = fd_setup_run(&profile, config, NULL);
    /* 启动游戏时把已解压的 ZIP 引用交给桌面循环，避免紧接着第二次解压。 */
    if (result == 1 && keep_zip && data.checked.zip)
        *keep_zip = fd_zip_acquire(data.checked.roots[0], fdps_zip_assets,
                                   FDPS_ZIP_ASSET_COUNT, FDPS_GAME_ZIP_MAX_BYTES);
    fdps_disc_close(&data.checked);
    return result;
}
