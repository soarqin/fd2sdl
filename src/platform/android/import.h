#ifndef FD_ANDROID_IMPORT_H
#define FD_ANDROID_IMPORT_H
#include "launcher/folder.h"

void fd_android_open_import(fd2_folder_request *request, const char *const *assets, int count, int zip_limit);
#endif
