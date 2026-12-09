#include "import.h"
#include "common/fs/game_zip.h"
#ifndef FDPS_MOBILE_ZIP
#include "settings.h"
#endif
#include <jni.h>
#include <stdint.h>

void fd_android_open_import(fd2_folder_request *request, const char *const *assets, int count, int zip_limit) {
    JNIEnv *env = SDL_GetAndroidJNIEnv();
    if (!env || (*env)->PushLocalFrame(env, count + 8) < 0) {
        if (env) (*env)->ExceptionClear(env);
        fd2_folder_complete(request, NULL, "Android file picker unavailable");
        return;
    }
    jobject activity = SDL_GetAndroidActivity();
    jclass cls = activity ? (*env)->GetObjectClass(env, activity) : NULL;
    jmethodID choose = cls ? (*env)->GetMethodID(env, cls, "chooseData",
        "(JLjava/lang/String;[Ljava/lang/String;I)V") : NULL;
    char *cwd = SDL_GetCurrentDirectory();
    char *path = NULL;
    if (cwd) SDL_asprintf(&path, "%s%s", cwd, request->staging);
    SDL_free(cwd);
    bool called = false;
    if (choose && path) {
        jstring output = (*env)->NewStringUTF(env, path);
        bool zip = request->kind == FD2_PICK_ZIP;
        jclass string = output && !zip ? (*env)->FindClass(env, "java/lang/String") : NULL;
        jobjectArray names = string ? (*env)->NewObjectArray(env, count, string, NULL) : NULL;
        for (int i = 0; names && i < count && !(*env)->ExceptionCheck(env); ++i) {
            jstring name = (*env)->NewStringUTF(env, assets[i]);
            if (name) (*env)->SetObjectArrayElement(env, names, i, name);
        }
        if (output && (zip || names) && !(*env)->ExceptionCheck(env)) {
            (*env)->CallVoidMethod(env, activity, choose, (jlong)(intptr_t)request, output,
                                  names, (jint)(zip ? zip_limit : 0));
            called = !(*env)->ExceptionCheck(env);
        }
    }
    if ((*env)->ExceptionCheck(env)) (*env)->ExceptionClear(env);
    (*env)->PopLocalFrame(env, NULL);
    SDL_free(path);
    if (!called) fd2_folder_complete(request, NULL, "Cannot open Android file picker");
}

#ifndef FDPS_MOBILE_ZIP
void fd2_platform_open_picker(SDL_Window *window, fd2_folder_request *request, const char *directory) {
    (void)window;
    (void)directory;
    fd_android_open_import(request, fd2_asset_names, FD2_ASSET_COUNT, FD2_GAME_ZIP_MAX_BYTES);
}
#endif

JNIEXPORT void JNICALL Java_org_fdports_game_DataActivity_finishImport(
        JNIEnv *env, jclass cls, jlong token, jboolean selected, jstring error) {
    (void)cls;
    fd2_folder_request *request = (fd2_folder_request *)(intptr_t)token;
    const char *message = error ? (*env)->GetStringUTFChars(env, error, NULL) : NULL;
    fd2_folder_complete(request, selected ? request->staging : NULL,
                        error && !message ? "Resource import failed" : message);
    if (message) (*env)->ReleaseStringUTFChars(env, error, message);
}

JNIEXPORT void JNICALL Java_org_fdports_game_DataActivity_requestRedraw(JNIEnv *env, jclass cls) {
    (void)env;
    (void)cls;
    if (!SDL_WasInit(SDL_INIT_VIDEO)) return;
    SDL_Event event = {0};
    event.type = SDL_EVENT_WINDOW_EXPOSED;
    SDL_PushEvent(&event);
}
