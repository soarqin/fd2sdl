#include "common/fs/asset_io.h"
#include "fdps/media.h"
#include "fdps/wav.h"
#include "common/audio/audio.h"
#include "common/fs/host_files.h"

#include <SDL3/SDL.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(expr) do { if (!(expr)) { \
    fprintf(stderr, "disc:%d: %s\n", __LINE__, #expr); return 1; \
} } while (0)

typedef struct { int calls, fail; } release_state;

static int release_disc(void *data) {
    release_state *state = data;
    state->calls++;
    return state->fail;
}

static int expect_resource(char *path, int first) {
    FILE *file = path ? fd2_open_read(path) : NULL;
    SDL_free(path);
    if (!file) return 0;
    int value = fgetc(file);
    fclose(file);
    return value == first;
}

static fd_config_file open_config(const char *path) {
    char *args[] = {"fdpssdl", "--config", (char *)path, NULL};
    int argc = 3;
    fd_config_file file;
    if (!fd_config_file_open(&file, &fdps_game_profile, &argc, args)) file.unreadable = true;
    return file;
}

static int config_round_trip(void) {
    const char source[] = "\xef\xbb\xbf# keep\r\n[ PATHS ]\r\ncd1_dir = wrong\r\n"
                          "extra = untouched\r\n[paths]\r\ncd1_dir = CD1\r\n"
                          "save_path = old.SAV\r\n[video]\r\nfilter = nearest\r\nwindow_scale = 3\r\n"
                          "[rules]\r\nlevel_up_growth = max_minus_one\r\ndisable_rest_healing = on\r\n"
                          "[keyboard]\r\nCtrl+Enter = J\r\n[gamepad]\r\nstick_up = Space\r\n"
                          "[campaign]\r\npreset = presets/keep.cfg";
    CHECK(SDL_SaveFile("edit.cfg", source, sizeof(source) - 1));
    fd_config_file file = open_config("edit.cfg");
    fdps_settings options;
    CHECK(file.found && !file.unreadable && fdps_settings_read(&options, file.source));
    fdps_paths *paths = &options.paths;
    CHECK(!strcmp(paths->cd1_dir, "CD1") && !strcmp(paths->save_path, "old.SAV"));
    CHECK(!fdps_paths_set_directory(paths, FDPS_HDD_PATH, ""));
    CHECK(!fdps_paths_set_directory(paths, FDPS_CD1_PATH, "new \t"));
    CHECK(!fdps_paths_set_directory(paths, FDPS_CD1_PATH, "new\r\n[paths]"));
    CHECK(!strcmp(paths->cd1_dir, "CD1"));
    CHECK(fdps_paths_set_directory(paths, FDPS_CD1_PATH, ""));
    CHECK(fdps_paths_set_directory(paths, FDPS_CD2_PATH, "盘片目录"));
    CHECK(fdps_settings_write(&file, &options) == FD2_REPLACE_OK);
    const char prefix[] = "\xef\xbb\xbf# keep\r\n[ PATHS ]\r\n";
    CHECK(!strncmp(file.source, prefix, sizeof(prefix) - 1));
    CHECK(strstr(file.source, "extra = untouched\r\n"));
    CHECK(!strstr(file.source, "cd1_dir = wrong") && !strstr(file.source, "cd1_dir = CD1"));
    fd_config_file_close(&file);
    file = open_config("edit.cfg");
    CHECK(file.found && !file.unreadable && fdps_settings_read(&options, file.source));
    CHECK(!*paths->cd1_dir && !strcmp(paths->cd2_dir, "盘片目录") && !strcmp(paths->save_path, "old.SAV"));
    CHECK(options.window_scale == 3 && options.filter == FD_FILTER_NEAREST && options.volume == 100 &&
          options.key_repeat_delay_ms == 500 && options.new_game_info_board == 1);
    CHECK(options.rules.level_up_growth == FD_GROWTH_MAX_MINUS_ONE && options.rules.disable_rest_healing &&
          !options.rules.ai_attack_high_defense && !fdps_settings_gameplay_is_default(&options));
    const fd_binding key = fd_keyboard_binding(&options.bindings, SDL_SCANCODE_J);
    CHECK(key.key == SDL_SCANCODE_RETURN && (key.mods & SDL_KMOD_CTRL));
    CHECK(fd_pad_binding(&options.bindings, FD_STICK_UP).key == SDL_SCANCODE_SPACE);
    options.rules.level_up_growth = FD_GROWTH_MAX;
    options.show_on_start = 1;
    CHECK(fdps_settings_write(&file, &options) == FD2_REPLACE_OK &&
          strstr(file.source, "[campaign]\r\npreset = presets/keep.cfg") &&
          strstr(file.source, "extra = untouched\r\n"));
    fd_config_file_close(&file);
    file = open_config("edit.cfg");
    CHECK(fdps_settings_read(&options, file.source) && options.rules.level_up_growth == FD_GROWTH_MAX &&
          options.show_on_start && !strcmp(options.paths.cd2_dir, "盘片目录") &&
          fd_keyboard_binding(&options.bindings, SDL_SCANCODE_J).key == SDL_SCANCODE_RETURN &&
          fd_pad_binding(&options.bindings, FD_STICK_UP).key == SDL_SCANCODE_SPACE);
    fd_config_file_close(&file);
    return 0;
}

static int protected_config(const char *destination, const char *data, const char *selected_cd2) {
    CHECK(SDL_SaveFile(destination, data, strlen(data)));
    fd_config_file file = open_config(destination);
    fdps_settings options;
    CHECK(file.found && !file.unreadable && fdps_settings_read(&options, file.source));
    CHECK(fdps_paths_set_directory(&options.paths, FDPS_CD2_PATH, selected_cd2));
    CHECK(fdps_settings_write(&file, &options) == FD2_REPLACE_FAILED);
    char *disk = SDL_LoadFile(destination, NULL);
    CHECK(disk && !strcmp(disk, data) && !strcmp(file.source, data));
    SDL_free(disk);
    fd_config_file_close(&file);
    return 0;
}

static bool first_sample(fd2_audio *audio, float expected) {
    float stereo[2];
    return fd2_audio_render_offline(audio, stereo, 1) == 1 &&
           stereo[0] == expected && stereo[1] == expected;
}

static int test_sound_media(void) {
    fdps_disc disc = {0};
    CHECK(fdps_disc_init(&disc, "sound media", NULL, NULL) == 0);
    const fd_audio_config config = {.sample_rate = 48000};
    fd2_audio *audio = fd_audio_create_with_output(&config, NULL);
    CHECK(audio);
    CHECK(fdps_wav_play_misc_sfx(audio, &disc, 1, true, "CUE.WAV", 1.0f, NULL) == -1);
    CHECK(fdps_wav_play_misc_sfx(audio, &disc, 0, false, "direct.wav", 1.0f, NULL) == 0);
    CHECK(first_sample(audio, 0.5f) && fd2_audio_stop_bus(audio, FD2_AUDIO_BUS_SFX) == 0);
    CHECK(fdps_wav_play_misc_sfx(audio, &disc, 0, true, "cue.wav", 1.0f, NULL) == 0);
    CHECK(first_sample(audio, 0.25f) && fd2_audio_stop_bus(audio, FD2_AUDIO_BUS_SFX) == 0);

    CHECK(fdps_disc_mount_from(&disc, 1, "sound media/without sound", NULL, NULL) == FDPS_DISC_OK);
    CHECK(SDL_SeekIO(disc.pack, 3, SDL_IO_SEEK_SET) >= 0);
    CHECK(fdps_wav_play_misc_sfx(audio, &disc, 1, true, "CUE.WAV", 1.0f, NULL) == -1 && SDL_TellIO(disc.pack) == 3);
    CHECK(fdps_disc_mount_from(&disc, 1, "sound media/CD1", NULL, NULL) == FDPS_DISC_OK);
    SDL_IOStream *old = disc.pack;
    CHECK(SDL_SeekIO(old, 3, SDL_IO_SEEK_SET) >= 0);
    CHECK(fdps_wav_play_misc_sfx(audio, &disc, 1, true, "MISSING.WAV", 1.0f, NULL) == -1 && SDL_TellIO(old) == 3);
    uint64_t old_voice = 0;
    CHECK(fdps_wav_play_misc_sfx(audio, &disc, 1, true, "BROKEN.WAV", 1.0f, &old_voice) == -1);
    CHECK(!old_voice && SDL_TellIO(old) == 3);
    CHECK(fdps_disc_mount(&disc, 2, NULL, NULL) == FDPS_DISC_WRONG_DISC);
    CHECK(disc.pack == old && disc.active == 1 && SDL_TellIO(old) == 3);
    CHECK(fdps_wav_play_misc_sfx(audio, &disc, 1, true, "CUE.WAV", 0.5f, &old_voice) == 0);
    CHECK(old_voice && SDL_TellIO(old) == 3);

    const char *replacement = "sound media/replacement CD2";
    release_state state = {.fail = 1};
    CHECK(fdps_disc_mount_from(&disc, 2, replacement, release_disc, &state) == FDPS_DISC_BUSY);
    CHECK(state.calls == 1 && disc.pack == old && disc.active == 1 && SDL_TellIO(old) == 3);
    CHECK(first_sample(audio, -0.25f));
    state.fail = 0;
    CHECK(fdps_disc_mount_from(&disc, 2, replacement, release_disc, &state) == FDPS_DISC_OK);
    CHECK(state.calls == 2 && disc.active == 2 && SDL_SeekIO(disc.pack, 5, SDL_IO_SEEK_SET) >= 0);
    CHECK(fdps_wav_play_misc_sfx(audio, &disc, 1, true, "CUE.WAV", 1.0f, NULL) == -1 && SDL_TellIO(disc.pack) == 5);
    uint64_t new_voice = 0;
    CHECK(fdps_wav_play_misc_sfx(audio, &disc, 2, true, "CUE.WAV", 1.0f, &new_voice) == 0);
    CHECK(new_voice && new_voice != old_voice && SDL_TellIO(disc.pack) == 5);
    fdps_disc_close(&disc);
    CHECK(first_sample(audio, 0.25f)); /* 两份已提交样本都能脱离盘片播放。 */
    CHECK(fd2_audio_stop_sfx(audio, old_voice) == 1);
    CHECK(first_sample(audio, 0.5f) && fd2_audio_stop_sfx(audio, new_voice) == 1);
    CHECK(first_sample(audio, 0.0f));
    fd2_audio_destroy(audio);
    puts("fdps_disc: WAV installation, active disc, swap retry and independent sample lifetimes passed");
    return 0;
}

int main(void) {
    fdps_disc disc = {0};
    release_state state = {0};
    CHECK(fdps_disc_init(&disc, ".", NULL, NULL) == 0);
    CHECK(!fdps_disc_path(&disc, "sample.bin") && !fdps_disc_track_path(&disc, 2));
    CHECK(fdps_disc_mount(&disc, 1, release_disc, &state) == FDPS_DISC_OK);
    CHECK(disc.active == 1 && state.calls == 0 && fd_asset_get_byte(disc.pack) == 'V');
    CHECK(expect_resource(fdps_disc_hdd_path(&disc, "asset.dat"), 'i'));
    CHECK(expect_resource(fdps_disc_path(&disc, "sample.bin"), 'C'));
    CHECK(!fdps_disc_path(&disc, "../asset.dat"));
    CHECK(!fdps_disc_path(&disc, ".. "));
    CHECK(!fdps_disc_hdd_path(&disc, "asset.dat:stream"));
    char *track = fdps_disc_track_path(&disc, 22);
    CHECK(track && strstr(track, "/audio/track22.ogg"));
    SDL_free(track);

    SDL_IOStream *old = disc.pack;
    Sint64 position = SDL_TellIO(old);
    fdps_media_status status;
    CHECK(!fdps_media_probe(&disc, &status) && status.hdd_files == 0);
    CHECK(status.cd[0].pack == FDPS_DISC_OK && status.cd[1].pack == FDPS_DISC_OK);
    CHECK(disc.active == 1 && disc.pack == old && SDL_TellIO(old) == position && state.calls == 0);
    const fdps_media_program initial_program = {.battle_tracks = {{2, 3}},
        .terrain = {{.first = 240, .count = 1, .colors = {{0, 1, 2}}}}};
    fdps_media_program program = initial_program;
    CHECK(!fdps_media_load_program(&disc, &program) && SDL_memcmp(&program, &initial_program, sizeof(program)) == 0);
    CHECK(SDL_SaveFile("FDPS.EXE", "MZ", 2));
    CHECK(!fdps_media_load_program(&disc, &program) && SDL_memcmp(&program, &initial_program, sizeof(program)) == 0);
    CHECK(disc.active == 1 && disc.pack == old && SDL_TellIO(old) == position);
    state.fail = 1;
    CHECK(fdps_disc_mount(&disc, 2, release_disc, &state) == FDPS_DISC_BUSY);
    CHECK(disc.active == 1 && disc.pack == old && fd_asset_get_byte(disc.pack) == 'F');
    state.fail = 0;
    CHECK(fdps_disc_mount(&disc, 2, release_disc, &state) == FDPS_DISC_OK);
    CHECK(disc.active == 2 && state.calls == 2 && fd_asset_get_byte(disc.pack) == 'V');
    CHECK(expect_resource(fdps_disc_path(&disc, "sample.bin"), 'c'));
    CHECK(expect_resource(fdps_disc_hdd_path(&disc, "asset.dat"), 'i'));
    CHECK(expect_resource(fdps_disc_path(&disc, "asset.dat"), 'd'));
    CHECK(!fdps_disc_track_path(&disc, 22));
    track = fdps_disc_track_path(&disc, 16);
    CHECK(track && strstr(track, "/cd2/audio/track16.ogg"));
    SDL_free(track);
    CHECK(fdps_disc_mount(&disc, 1, release_disc, &state) == FDPS_DISC_OK && state.calls == 3);

    const char *assets[] = {"asset.dat"};
    const char *read_only[] = {disc.roots[1], disc.roots[2]};
    const fd2_output_policy policy = {disc.roots[0], assets, 1, read_only, 2};
    CHECK(fd2_replace_file_with_policy("asset.dat", "x", 1, &policy) == FD2_REPLACE_FAILED);
    CHECK(fd2_replace_file_with_policy("CD1/PACK.VFS", "x", 1, &policy) == FD2_REPLACE_FAILED);
    CHECK(fd2_replace_file_with_policy("cd2/new", "x", 1, &policy) == FD2_REPLACE_FAILED);
    CHECK(!fd2_capture_directory_with_policy("cd2", &policy));
    CHECK(fd2_replace_file_with_policy("saved.bin", "x", 1, &policy) == FD2_REPLACE_OK);
    if (SDL_GetPathInfo("alias", NULL)) {
        CHECK(fd2_replace_file_with_policy("alias/new", "x", 1, &policy) == FD2_REPLACE_FAILED);
        CHECK(!fd2_capture_directory_with_policy("alias", &policy));
    }
    fdps_disc_close(&disc);
    CHECK(!disc.pack && !disc.active && !disc.roots[0]);

    const char *bad_roots[] = {"wrong", "bad", "missing", "pack1-only"};
    const fdps_disc_result failures[] = {FDPS_DISC_WRONG_DISC, FDPS_DISC_BAD_PACK,
                                         FDPS_DISC_UNAVAILABLE, FDPS_DISC_UNAVAILABLE};
    for (size_t i = 0; i < SDL_arraysize(bad_roots); i++) {
        CHECK(fdps_disc_init(&disc, ".", NULL, bad_roots[i]) == 0);
        CHECK(fdps_disc_mount(&disc, 1, NULL, NULL) == FDPS_DISC_OK);
        old = disc.pack;
        CHECK(fdps_disc_probe(&disc, 2) == failures[i] && disc.pack == old && disc.active == 1);
        CHECK(fdps_disc_mount(&disc, 2, release_disc, &state) == failures[i]);
        CHECK(disc.pack == old && disc.active == 1 && state.calls == 3);
        fdps_disc_close(&disc);
    }
    CHECK(config_round_trip() == 0);
    CHECK(protected_config("cd2/protected.cfg", "[paths]\ncd2_dir = cd2\n", "wrong") == 0);
    CHECK(protected_config("cd2/protected.cfg", "[paths]\ncd2_dir = wrong\n", "cd2") == 0);
    if (SDL_GetPathInfo("alias", NULL))
        CHECK(protected_config("alias/protected.cfg", "# keep\n", "wrong") == 0);
    CHECK(protected_config("Disk.No", "1\n", "cd2") == 0);
    CHECK(test_sound_media() == 0);
    puts("fdps_disc: routing, transactional mount, and protected configuration passed");
    return 0;
}
