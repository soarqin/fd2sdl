#include "settings.h"
#include "fd2/bindings.h"
#include "common/fs/host_files.h"
#include <assert.h>
#include <string.h>
#ifndef _WIN32
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

static fd2_config_file load(int argc, char **argv) {
    fd2_config_file file;
    assert(fd2_config_open(&file, &argc, argv));
    return file;
}

static bool serialize_binary(const char *source, SDL_IOStream *out, void *unused) {
    (void)source;
    (void)unused;
    const char invalid[] = "new\0config";
    return SDL_WriteIO(out, invalid, sizeof(invalid) - 1) == sizeof(invalid) - 1;
}

static bool serialize_empty(const char *source, SDL_IOStream *out, void *unused) {
    (void)source;
    (void)out;
    (void)unused;
    return true;
}

static void check_asset_probe(void) {
    const char *missing = NULL;
    assert(fd2_check_asset_directory("resources", &missing) == 0 && !strcmp(missing, "ANI.DAT"));
    assert(SDL_SaveFile("resources/ANI.DAT", "data", 4));
    assert(SDL_SaveFile("resources/BG.DAT", "", 0));
    assert(SDL_CreateDirectory("resources/DATO.DAT"));
    assert(fd2_check_asset_directory("resources", &missing) == 1 && !strcmp(missing, "BG.DAT"));
    assert(SDL_SaveFile("resources/BG.DAT", "data", 4));
    assert(fd2_check_asset_directory("resources", &missing) == 2 && !strcmp(missing, "DATO.DAT"));
    assert(fd2_check_asset_directory("", &missing) == 0 && !strcmp(missing, "ANI.DAT"));
}

/* 目录按宿主文件系统查找，ZIP 的大小写规则单独测试。 */
static void check_asset_filename_case(void) {
    char path[96];
    const char *missing = NULL;
    assert(SDL_CreateDirectory("asset-case"));
    assert(SDL_SaveFile("asset-case/probe", "x", 1));
    bool sensitive = !SDL_GetPathInfo("asset-case/PROBE", NULL);
    for (int i = 0; i < FD2_ASSET_COUNT; ++i) {
        SDL_snprintf(path, sizeof(path), "asset-case/%s", fd2_asset_names[i]);
        SDL_strlwr(path);
        assert(SDL_SaveFile(path, "x", 1));
    }
    int count = fd2_check_asset_directory("asset-case", &missing);
    assert(count == (sensitive ? 0 : FD2_ASSET_COUNT));
    SDL_Log("FD2 directory case sensitive=%d lowercase matches=%d", (int)sensitive, count);
    if (sensitive) {
        for (int i = 0; i < FD2_ASSET_COUNT; ++i) {
            assert(missing && !strcmp(missing, fd2_asset_names[i]));
            SDL_snprintf(path, sizeof(path), "asset-case/%s", fd2_asset_names[i]);
            assert(SDL_SaveFile(path, "y", 1));
            assert(fd2_check_asset_directory("asset-case", &missing) == i+1);
        }
    }
    assert(!missing && fd2_check_asset_directory("asset-case", NULL) == FD2_ASSET_COUNT);
}

static void check_config_snapshot(void) {
    const fd_game_profile profile = {
        .config_filename = "core.cfg", .config_environment = "FD2SDL_TEST_CONFIG", .portable_config = true
    };
    const fd2_output_policy policy = {".", NULL, 0, NULL, 0};
    assert(SDL_SaveFile("core.cfg", "old", 3));
    int argc = 1;
    char *args[] = {"app", NULL};
    fd_config_file file;
    assert(SDL_unsetenv_unsafe(profile.config_environment) == 0);
    assert(fd_config_file_open(&file, &profile, &argc, args));
    assert(file.found && file.source && !strcmp(file.source, "old"));
    assert(fd_config_file_write(&file, serialize_binary, NULL, &policy) == FD2_REPLACE_FAILED);
    char *on_disk = SDL_LoadFile("core.cfg", NULL);
    assert(on_disk && !strcmp(on_disk, "old") && !strcmp(file.source, "old"));
    SDL_free(on_disk);
    assert(fd_config_file_write(&file, serialize_empty, NULL, &policy) == FD2_REPLACE_OK);
    assert(file.found && file.source && !*file.source);
    fd_config_file_close(&file);
    assert(fd_config_file_open(&file, &profile, &argc, args));
    assert(file.found && file.source && !*file.source);
    fd_config_file_close(&file);
}

static void check_config_size_limit(void) {
    const size_t limit = 4 * 1024 * 1024;
    char *comment = SDL_malloc(limit);
    assert(comment);
    memset(comment, '#', limit);
    assert(SDL_SaveFile("large.cfg", comment, limit));
    char *args[] = {"app", "--config", "large.cfg", NULL};
    fd2_config_file file = load(3, args);
    assert(file.found && !file.unreadable && fd2_set_game_directory("edited"));
    /* 补齐已知配置后超出读取上限，原文件和可恢复的快照必须保持一致。 */
    assert(fd2_config_write(&file) == FD2_REPLACE_FAILED);
    size_t size;
    char *disk = SDL_LoadFile("large.cfg", &size);
    assert(disk && size == limit && !memcmp(disk, comment, size));
    assert(!strcmp(file.source, disk) && fd2_config_restore(&file));
    assert(!strcmp(fd2_get_settings()->game_dir, "."));
    SDL_free(disk);
    SDL_free(comment);
    fd2_config_close(&file);
}

#ifndef _WIN32
static void check_directory_sync(void) {
    assert(mkdir("write-only", 0700) == 0);
    char *args[] = {"app", "--config", "write-only/settings.cfg", NULL};
    fd2_config_file file = load(3, args);
    assert(!file.found && fd2_set_game_directory("published"));
    /* 写入和 rename 只需目录的写与执行权限；打开目录做 fsync 还需读权限。 */
    assert(chmod("write-only", 0300) == 0);
    int directory = open("write-only", O_RDONLY);
    if (directory >= 0) assert(close(directory) == 0);
    fd2_replace_result result = fd2_config_write(&file);
    assert(chmod("write-only", 0700) == 0);
    assert(result == (directory >= 0 ? FD2_REPLACE_OK : FD2_REPLACE_UNSYNCED));
    char *disk = SDL_LoadFile(file.path, NULL);
    assert(file.found && disk && !strcmp(file.source, disk));
    assert(fd2_config_restore(&file) && !strcmp(fd2_get_settings()->game_dir, "published"));
    assert(fd2_config_write(&file) == FD2_REPLACE_OK);
    SDL_free(disk);
    fd2_config_close(&file);
}
#endif

int main(void) {
    const fd2_settings *s = fd2_get_settings();
    assert(!strcmp(s->game_dir, ".") && !strcmp(fd2_asset_path(FD2_FDOTHER), "./FDOTHER.DAT"));
    assert(!*s->shader && s->filter == FD2_FILTER_AUTO);
    assert(fd2_settings_gameplay_is_default() && s->level_up_growth == FD2_GROWTH_RANDOM);
    assert(s->rodman_recruitment == FD2_RODMAN_WITHOUT_MITTY && s->fix_level_30_experience &&
           !s->ai_attack_high_defense && !s->disable_rest_healing && s->fix_kaylas_promotion);
    char *explicit_args[] = {"fd2sdl", "--field-play", "2", "--config", "chosen.cfg", NULL};
    const char config[] = "\xef\xbb\xbf# header\n[ VIDEO ]\nWindow_Scale=900\nfilter=bad\nOther = Keep\r\n"
        "shader=滤镜/Sharp Bilinear.glsl\n"
        "[broken\r\nWindow_Scale=1\r\n"
        "[paths]\ngame_dir = resources\nsave_path = 用户.SAV\n[extra]\nUntouched= value \n"
        "[pacing]\ntext_speed=fast\n[keyboard]\nEnter = Space, J\nShift+F1 = K\nFutureKey = Q";
    assert(SDL_SaveFile("chosen.cfg", config, sizeof(config)-1));
    fd2_config_file file = load(5, explicit_args);
    assert(file.found && !strcmp(file.path, "chosen.cfg") && explicit_args[3] == NULL);
    assert(s->window_scale == 8 && s->filter == FD2_FILTER_AUTO && s->text_speed == 1);
    assert(!strcmp(s->shader, "滤镜/Sharp Bilinear.glsl"));
    assert(s->level_up_growth == FD2_GROWTH_RANDOM);
    assert(!strcmp(fd2_asset_path(FD2_SAMPLE), "resources/SAMPLE.AD"));
    assert(!fd2_settings_gameplay_is_default());
    assert(SDL_setenv_unsafe("FD2SDL_SAVE_PATH", "override.sav", 1) == 0);
    assert(!strcmp(fd2_save_path(), "override.sav") && !strcmp(s->save_path, "用户.SAV"));
    fd_binding enter = fd_binding_parse(&fd2_bindings, "Enter");
    assert(fd_keyboard_bind(&fd2_bindings, SDL_SCANCODE_RETURN2, enter));
    assert(fd_keyboard_bind(&fd2_bindings, SDL_SCANCODE_KP_COMMA, enter));
    fd_pad_bind(&fd2_bindings, SDL_GAMEPAD_BUTTON_NORTH, enter);
    assert(fd2_config_write(&file) == FD2_REPLACE_OK);
    fd2_settings_defaults();
    assert(!*s->shader);
    assert(fd2_config_restore(&file) && s->text_speed == 1 && !strcmp(s->game_dir, "resources"));
    assert(!strcmp(s->shader, "滤镜/Sharp Bilinear.glsl"));
    assert(fd_pad_binding(&fd2_bindings, SDL_GAMEPAD_BUTTON_NORTH).key == enter.key);
    assert(fd_keyboard_binding(&fd2_bindings, SDL_SCANCODE_KP_COMMA).key == enter.key);
    fd2_config_close(&file);
    char *written = SDL_LoadFile("chosen.cfg", NULL);
    assert(written && !strncmp(written, "\xef\xbb\xbf# header\n", sizeof("\xef\xbb\xbf# header\n") - 1) &&
           strstr(written, "Other = Keep\r\n") &&
           strstr(written, "filter = auto\n") &&
           strstr(written, "[broken\r\nWindow_Scale=1\r\n") &&
           strstr(written, "[extra]\nUntouched= value \n") &&
           strstr(written, "[rules]\nlevel_up_growth = random\n") &&
           strstr(written, "rodman_recruitment = without_mitty\n") &&
           strstr(written, "fix_level_30_experience = on\n") &&
           strstr(written, "ai_attack_high_defense = off\n") &&
           strstr(written, "disable_rest_healing = off\n") &&
           strstr(written, "fix_kaylas_promotion = on\n"));
    assert(!strstr(written, "[video]") && strstr(written, "[ VIDEO ]"));
    SDL_free(written);
    char *args[] = {"fd2sdl", NULL};
    assert(SDL_setenv_unsafe("FD2SDL_CONFIG", "chosen.cfg", 1) == 0);
    file = load(1, args);
    assert(file.found && s->text_speed == 1 && !strcmp(s->save_path, "用户.SAV"));
    assert(fd_keyboard_binding(&fd2_bindings, SDL_SCANCODE_J).key == SDL_SCANCODE_RETURN);
    assert(fd_keyboard_binding(&fd2_bindings, SDL_SCANCODE_KP_COMMA).key == enter.key);
    assert(fd_keyboard_binding(&fd2_bindings, SDL_SCANCODE_RETURN2).key == enter.key);
    assert(fd_keyboard_binding(&fd2_bindings, SDL_SCANCODE_SPACE).key == SDL_SCANCODE_RETURN);
    assert(fd_keyboard_binding(&fd2_bindings, SDL_SCANCODE_K).mods == SDL_KMOD_LSHIFT);
    assert(strstr(file.source, "FutureKey = Q"));
    fd2_settings_defaults();
    assert(fd2_settings_gameplay_is_default() && s->window_scale == 3);
    fd2_config_close(&file);
    assert(SDL_setenv_unsafe("FD2SDL_CONFIG", "new.cfg", 1) == 0);
    file = load(1, args);
    assert(!file.found && !strcmp(file.path, "new.cfg"));
    assert(fd2_set_game_directory("unsaved") && fd2_config_restore(&file) && !strcmp(s->game_dir, "."));
    assert(fd2_set_game_directory("first") && fd2_config_write(&file) == FD2_REPLACE_OK && file.found);
    assert(fd2_set_game_directory("second") && fd2_config_write(&file) == FD2_REPLACE_OK);
    /* 将写入指向测试资源，保存失败后仍恢复到第二次成功保存的值。 */
    char *saved_path = file.path;
    file.path = "resources/keep";
    assert(fd2_set_game_directory("resources") && fd2_config_write(&file) == FD2_REPLACE_FAILED);
    file.path = saved_path;
    assert(fd2_config_restore(&file) && !strcmp(s->game_dir, "second"));
    fd2_config_close(&file);
    const char rules[] = "[Rules]\nlevel_up_growth=MiN\nrodman_recruitment=AlWaYs\n"
        "fix_level_30_experience=off\nai_attack_high_defense=on\ndisable_rest_healing=on\n"
        "fix_kaylas_promotion=off\n";
    assert(SDL_SaveFile("new.cfg", rules, sizeof(rules)-1));
    file = load(1, args);
    assert(file.found && !fd2_settings_gameplay_is_default() && s->level_up_growth == FD2_GROWTH_MIN);
    assert(s->rodman_recruitment == FD2_RODMAN_ALWAYS && !s->fix_level_30_experience &&
           s->ai_attack_high_defense && s->disable_rest_healing && !s->fix_kaylas_promotion);
    fd2_config_close(&file);
    assert(SDL_unsetenv_unsafe("FD2SDL_CONFIG") == 0);
    assert(SDL_SaveFile("fd2sdl.cfg", config, sizeof(config)-1));
    file = load(1, args);
    assert(file.found && !strcmp(file.path, "fd2sdl.cfg"));
    fd2_config_close(&file);
    char *disable[] = {"app", "--no-config", NULL};
    file = load(2, disable);
    assert(!file.path && fd2_settings_gameplay_is_default() && s->level_up_growth == FD2_GROWTH_RANDOM &&
           !*s->shader &&
           s->rodman_recruitment == FD2_RODMAN_WITHOUT_MITTY && s->fix_level_30_experience &&
           !s->ai_attack_high_defense && !s->disable_rest_healing && s->fix_kaylas_promotion &&
           fd2_config_write(&file) == FD2_REPLACE_FAILED);
    fd2_config_close(&file);
    /* 本轮创建的目录别名指向资源树，原文件和新文件都不得覆盖。 */
    assert(fd2_replace_file("alias/new", "bad", 3, "resources") < 0);
    assert(fd2_replace_file("alias/keep", "bad", 3, "resources") < 0);
    assert(fd2_replace_file("original_game/new", "bad", 3, "resources") < 0);
    assert(fd2_replace_file("original_game/new", "bad", 3, ".") < 0);
    char *kept = SDL_LoadFile("resources/keep", NULL);
    assert(kept && !strcmp(kept, "original"));
    SDL_free(kept);
    assert(!SDL_GetPathInfo("resources/new", NULL));
    const fd2_output_policy capture_policy = {"resources", fd2_asset_names, FD2_ASSET_COUNT, NULL, 0};
    assert(!fd2_capture_directory_with_policy("alias", &capture_policy));
#ifdef _WIN32
    assert(fd2_replace_file("C:relative.cfg", "bad", 3, "resources") < 0);
    assert(fd2_replace_file("chosen.cfg:alternate", "bad", 3, "resources") < 0);
#endif
    const char broken[] = "[video]\nwindow_scale=1\0end";
    assert(SDL_SaveFile("broken.cfg", broken, sizeof(broken)));
    char *broken_args[] = {"app", "--config", "broken.cfg", NULL};
    file = load(3, broken_args);
    assert(file.unreadable && fd2_get_settings()->window_scale == 3 &&
           !file.source &&
           fd2_config_write(&file) == FD2_REPLACE_FAILED);
    fd2_config_close(&file);
    assert(fd2_replace_file("用户.cfg", "first", 5, "resources") == 0);
    assert(fd2_replace_file("用户.cfg", "second", 6, "resources") == 0);
    FILE *unicode = fd2_open_read("用户.cfg");
    assert(unicode && fgetc(unicode) == 's' && fclose(unicode) == 0);

    check_asset_probe();
    check_asset_filename_case();
    check_config_snapshot();
    check_config_size_limit();
#ifndef _WIN32
    check_directory_sync();
#endif
    assert(SDL_SaveFile("original_game/FDOTHER.DAT", "legacy", 6));
    fd2_settings_defaults();
    assert(!strcmp(s->game_dir, "original_game"));
    assert(SDL_SaveFile("ANI.DAT", "local", 5));
    fd2_settings_defaults();
    assert(!strcmp(s->game_dir, ".") && !SDL_GetPathInfo(fd2_asset_path(FD2_FDOTHER), NULL));
    assert(fd2_replace_file(fd2_asset_path(FD2_ANI), "bad", 3, s->game_dir) < 0);
    kept = SDL_LoadFile("ANI.DAT", NULL);
    assert(kept && !strcmp(kept, "local"));
    SDL_free(kept);
    assert(SDL_unsetenv_unsafe("FD2SDL_SAVE_PATH") == 0);
    assert(fd2_replace_file(fd2_save_path(), "save", 4, s->game_dir) == 0);

    /* 越界 choices 索引不得越界指针解引用。 */
    int bad_choice = -1;
    char text_buf[32];
    const fd_setting choice_item = {"test", "mode", "mode", "mode", 'H', 0, 1, "off|on", "off", &bad_choice, 0};
    assert(strcmp(fd_setting_text(&choice_item, text_buf), "") == 0);
    bad_choice = 5;
    assert(strcmp(fd_setting_text(&choice_item, text_buf), "") == 0);
    bad_choice = 1;
    assert(strcmp(fd_setting_text(&choice_item, text_buf), "on") == 0);
    return 0;
}
