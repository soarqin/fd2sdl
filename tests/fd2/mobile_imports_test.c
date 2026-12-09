/* 在独立工作目录验证移动端导入、取消以及失败时的目录归属。 */
#include "fd2/launcher.c"
#include "launcher/setup.c"
#include <assert.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static fd2_folder_request *callback;
void fd2_platform_open_picker(SDL_Window *window, fd2_folder_request *request, const char *directory) {
    (void)directory;
    (void)window;
    callback = request;
}

static void select_import(setup *ui, char *path, size_t size) {
    open_page(ui, PATHS);
    activate_row(ui);
    assert(ui->pending && ui->pending == callback && *callback->staging);
    assert(callback->kind == FD2_PICK_DIRECTORY && !ui->editing);
    SDL_strlcpy(path, callback->staging, size);
    for (int i = 0; i < FD2_ASSET_COUNT; ++i) {
        char asset[128];
        SDL_snprintf(asset, sizeof(asset), "%s/%s", path, fd2_asset_names[i]);
        assert(SDL_SaveFile(asset, "x", 1));
    }
    fd2_folder_complete(callback, path, NULL);
    assert(poll_folder(ui) && ui->imported && ui->available == FD2_ASSET_COUNT);
    assert(!strcmp(fd2_get_settings()->game_dir, path));
}

static void check_save_and_discard(void) {
    int argc = 3;
    char *args[] = {"app", "--config", "settings.cfg", NULL};
    fd2_config_file config;
    assert(fd2_config_open(&config, &argc, args) && !config.found);
    const fd_setup_profile profile = fd2_setup_profile();
    setup ui = {.profile = &profile, .config = &config};
    char first[32], second[32], failed[32];
    select_import(&ui, first, sizeof(first));
    perform(&ui, SAVE);
    assert(!ui.done && config.found && !strcmp(ui.saved_game_dir, first));
    ui.index = 1;
    activate_row(&ui);
    assert(ui.pending && callback == ui.pending && callback->kind == FD2_PICK_ZIP && !ui.editing);
    char bad_zip[64];
    SDL_strlcpy(bad_zip, callback->staging, sizeof(bad_zip));
    assert(SDL_SaveFile(bad_zip, "bad", 3));
    fd2_folder_complete(callback, callback->staging, NULL);
    assert(poll_folder(&ui) && strstr(ui.status, "Cannot read ZIP"));
    assert(!strcmp(fd2_get_settings()->game_dir, first) && ui.available == FD2_ASSET_COUNT);
    assert(access(bad_zip, F_OK) != 0 && errno == ENOENT);
    select_import(&ui, failed, sizeof(failed));
    char *path = config.path;
    config.path = "missing/settings.cfg";
    perform(&ui, SAVE);
    config.path = path;
    assert(!ui.done && !strcmp(ui.imported->staging, failed));
    perform(&ui, EXIT);
    assert(!ui.done && !ui.imported && access(failed, F_OK) != 0 && errno == ENOENT);
    assert(!strcmp(fd2_get_settings()->game_dir, first) && ui.available == FD2_ASSET_COUNT);

    select_import(&ui, second, sizeof(second));
    perform(&ui, SAVE);
    assert(!ui.done && !strcmp(ui.saved_game_dir, second));
    assert(access(first, F_OK) != 0 && errno == ENOENT);
    perform(&ui, EXIT);
    assert(!strcmp(fd2_get_settings()->game_dir, second) && ui.available == FD2_ASSET_COUNT);
    fd2_discard_import(second);
    fd2_config_close(&config);
    assert(unlink("settings.cfg") == 0 && rmdir("imports") == 0);
}

int main(void) {
    char workspace[] = "fd2-import-test-XXXXXX";
    char current[32] = "", pending[32] = "", failed[32] = "";
    struct stat info;
    assert(mkdtemp(workspace) && chdir(workspace) == 0);
    char short_zip_path[sizeof("imports/data-XXXXXX")];
    assert(!fd2_create_import(short_zip_path, sizeof(short_zip_path), true));
    assert(access("imports", F_OK) != 0 && errno == ENOENT);
    assert(fd2_create_import(current, sizeof(current), false));
    assert(strncmp(current, "imports/data-", 13) == 0);
    assert(stat(current, &info) == 0 && S_ISDIR(info.st_mode));
    fd2_config_file config = {0};
    const fd_setup_profile profile = fd2_setup_profile();
    setup ui = {.profile = &profile, .config = &config, .pending = fd2_folder_open(NULL, FD2_PICK_DIRECTORY, NULL)};
    assert(ui.pending && ui.pending == callback && strcmp(callback->staging, current));
    SDL_strlcpy(pending, callback->staging, sizeof(pending));
    perform(&ui, EXIT);
    assert(!ui.pending && !ui.done);
    assert(stat(pending, &info) == 0 && S_ISDIR(info.st_mode));
    fd2_folder_complete(callback, callback->staging, NULL);
    assert(stat(pending, &info) == -1 && errno == ENOENT);
    assert(fd2_create_import(pending, sizeof(pending), false));
    char current_zip[64];
    SDL_snprintf(current_zip, sizeof(current_zip), "%s/%s", current, FD2_IMPORT_ZIP);
    assert(SDL_SaveFile(current_zip, "zip", 3));
    fd2_clean_old_imports(current_zip);
    assert(stat(pending, &info) == -1 && errno == ENOENT);
    assert(stat(current, &info) == 0 && S_ISDIR(info.st_mode));
    fd2_clean_old_imports("/external/game");
    assert(stat(current, &info) == -1 && errno == ENOENT);
    assert(rmdir("imports") == 0);

    check_save_and_discard();
    assert(mkdir("outside", 0700) == 0 && symlink("outside", "imports") == 0);
    assert(!fd2_create_import(failed, sizeof(failed), true) && !failed[0]);
    assert(unlink("imports") == 0 && rmdir("outside") == 0);
    assert(chdir("..") == 0 && rmdir(workspace) == 0);
    return 0;
}
