/* 在独立工作目录验证移动端导入、取消以及失败时的目录归属。 */
#include "launcher/launcher.c"
#include <assert.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static fd2_folder_request *callback;
void fd2_platform_choose_folder(SDL_Window *window, fd2_folder_request *request) {
    (void)window;
    callback = request;
}

static void select_import(setup *ui, char *path, size_t size) {
    ui->pending = fd2_folder_open(NULL);
    assert(ui->pending && ui->pending == callback && *callback->staging);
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
    setup ui = {.config = &config};
    char first[32], second[32], failed[32];
    select_import(&ui, first, sizeof(first));
    perform(&ui, SAVE);
    assert(!ui.done && config.found && !strcmp(ui.saved_game_dir, first));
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
    assert(fd2_create_import(current, sizeof(current)));
    assert(strncmp(current, "imports/data-", 13) == 0);
    assert(stat(current, &info) == 0 && S_ISDIR(info.st_mode));
    fd2_config_file config = {0};
    setup ui = {.config = &config, .pending = fd2_folder_open(NULL)};
    assert(ui.pending && ui.pending == callback && strcmp(callback->staging, current));
    SDL_strlcpy(pending, callback->staging, sizeof(pending));
    perform(&ui, EXIT);
    assert(!ui.pending && !ui.done);
    assert(stat(pending, &info) == 0 && S_ISDIR(info.st_mode));
    fd2_folder_complete(callback, callback->staging, NULL);
    assert(stat(pending, &info) == -1 && errno == ENOENT);
    assert(fd2_create_import(pending, sizeof(pending)));
    fd2_clean_old_imports(current);
    assert(stat(pending, &info) == -1 && errno == ENOENT);
    assert(stat(current, &info) == 0 && S_ISDIR(info.st_mode));
    fd2_discard_import(current);
    assert(rmdir("imports") == 0);

    check_save_and_discard();
    assert(mkdir("outside", 0700) == 0 && symlink("outside", "imports") == 0);
    assert(!fd2_create_import(failed, sizeof(failed)) && !failed[0]);
    assert(unlink("imports") == 0 && rmdir("outside") == 0);
    assert(chdir("..") == 0 && rmdir(workspace) == 0);
    return 0;
}
