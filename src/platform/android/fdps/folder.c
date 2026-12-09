/* Android 的双盘资源使用可寻址的文件路径，沿用启动器的异步目录请求。 */
#include "platform/android/import.h"
#include "common/fs/game_zip.h"
#include <jni.h>
#include <stdint.h>

void fd2_platform_open_picker(SDL_Window *window, fd2_folder_request *request, const char *directory) {
    (void)window;
    if (request->kind == FD2_PICK_ZIP) {
        fd_android_open_import(request, NULL, 0, FDPS_GAME_ZIP_MAX_BYTES);
        return;
    }
    JNIEnv *env = SDL_GetAndroidJNIEnv();
    if (!env || (*env)->PushLocalFrame(env, 4) < 0) {
        if (env) (*env)->ExceptionClear(env);
        fd2_folder_complete(request, NULL, "Android file picker unavailable");
        return;
    }
    jobject activity = SDL_GetAndroidActivity();
    jclass cls = activity ? (*env)->GetObjectClass(env, activity) : NULL;
    jmethodID choose = cls ? (*env)->GetMethodID(env, cls, "chooseDirectory", "(J[B)V") : NULL;
    const jsize length = directory ? (jsize)SDL_strlen(directory) : 0;
    jbyteArray path = choose ? (*env)->NewByteArray(env, length) : NULL;
    if (path && length) (*env)->SetByteArrayRegion(env, path, 0, length, (const jbyte *)directory);
    bool called = false;
    if (path && !(*env)->ExceptionCheck(env)) {
        (*env)->CallVoidMethod(env, activity, choose, (jlong)(intptr_t)request, path);
        called = !(*env)->ExceptionCheck(env);
    }
    if ((*env)->ExceptionCheck(env)) (*env)->ExceptionClear(env);
    (*env)->PopLocalFrame(env, NULL);
    if (!called) fd2_folder_complete(request, NULL, "Cannot open Android file picker");
}

JNIEXPORT void JNICALL Java_org_fdpssdl_game_GameActivity_finishPath(
        JNIEnv *env, jclass cls, jlong token, jbyteArray path, jstring error) {
    (void)cls;
    fd2_folder_request *request = (fd2_folder_request *)(intptr_t)token;
    char selected[FD_FOLDER_PATH_SIZE];
    const jsize length = path ? (*env)->GetArrayLength(env, path) : 0;
    if (length >= (jsize)sizeof(selected)) {
        fd2_folder_complete(request, NULL, "Resource path is too long");
        return;
    }
    if (length) (*env)->GetByteArrayRegion(env, path, 0, length, (jbyte *)selected);
    selected[length] = 0;
    const char *message = error ? (*env)->GetStringUTFChars(env, error, NULL) : NULL;
    fd2_folder_complete(request, path ? selected : NULL, error && !message ? "Cannot select path" : message);
    if (message) (*env)->ReleaseStringUTFChars(env, error, message);
}
