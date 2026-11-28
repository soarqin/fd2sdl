#include "platform/app.h"
#include "platform/posix/user_directory.h"
#include <SDL3/SDL_main.h>

int main(int argc, char **argv) {
    /* Finder 从根目录启动。终端及便携配置仍使用原工作目录。 */
    char *cwd = SDL_GetCurrentDirectory();
    bool finder = cwd && !SDL_strcmp(cwd, "/");
    SDL_free(cwd);
    if (finder && !fd2_use_user_directory()) return 1;
    return fd2_app_main(argc, argv);
}
