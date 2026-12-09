#import <UIKit/UIKit.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>
#import <objc/runtime.h>
#include "launcher/folder.h"
#ifndef FDPS_MOBILE_ZIP
#include "settings.h"
#endif
#include "common/fs/game_zip.h"

@interface FD2FolderPicker : NSObject <UIDocumentPickerDelegate, UIAdaptivePresentationControllerDelegate>
@property(nonatomic, assign) fd2_folder_request *request;
@end

static NSString *copyFile(NSURL *source, NSURL *destination, NSArray *keys, bool zip) {
    NSError *error = nil;
    NSDictionary *info = [source resourceValuesForKeys:keys error:&error];
    if (!info) return error.localizedDescription ?: @"Cannot read file attributes";
    unsigned long long size = [info[NSURLFileSizeKey] unsignedLongLongValue];
    if (![info[NSURLIsRegularFileKey] boolValue] || [info[NSURLIsSymbolicLinkKey] boolValue] || !size)
        return [@"Invalid file: " stringByAppendingString:source.lastPathComponent];
#ifdef FDPS_MOBILE_ZIP
    const unsigned limit = FDPS_GAME_ZIP_MAX_BYTES;
#else
    const unsigned limit = FD2_GAME_ZIP_MAX_BYTES;
#endif
    if (zip && size > limit) return [NSString stringWithFormat:@"ZIP exceeds %u MiB", limit >> 20];
    if (![[NSFileManager defaultManager] copyItemAtURL:source toURL:destination error:&error])
        return error.localizedDescription ?: @"Cannot copy resource";
    return nil;
}

static NSString *copyResources(NSURL *selected, fd2_folder_request *request) {
    NSArray *keys = @[NSURLIsRegularFileKey, NSURLIsSymbolicLinkKey, NSURLFileSizeKey];
    NSURL *destination = [NSURL fileURLWithPath:[NSString stringWithUTF8String:request->staging]
                                    isDirectory:request->kind == FD2_PICK_DIRECTORY];
    if (request->kind == FD2_PICK_ZIP) return copyFile(selected, destination, keys, true);
#ifdef FDPS_MOBILE_ZIP
    return @"Select a prepared game ZIP";
#else
    NSFileManager *files = [NSFileManager defaultManager];
    NSError *error = nil;
    NSArray<NSURL *> *children = [files contentsOfDirectoryAtURL:selected includingPropertiesForKeys:keys
                                                         options:0 error:&error];
    if (!children) return error.localizedDescription ?: @"Cannot read directory";
    for (int i = 0; i < FD2_ASSET_COUNT; ++i) {
        NSString *name = [NSString stringWithUTF8String:fd2_asset_names[i]];
        NSURL *source = nil;
        for (NSURL *file in children) {
            if ([file.lastPathComponent caseInsensitiveCompare:name] != NSOrderedSame) continue;
            if (source) return [@"Duplicate " stringByAppendingString:name];
            source = file;
        }
        if (!source) return [@"Missing " stringByAppendingString:name];
        NSString *failure = copyFile(source, [destination URLByAppendingPathComponent:name], keys, false);
        if (failure) return failure;
    }
    return nil;
#endif
}

@implementation FD2FolderPicker
- (void)cancelImport {
    if (self.request) fd2_folder_complete(self.request, NULL, NULL);
    self.request = NULL;
}
- (void)documentPickerWasCancelled:(UIDocumentPickerViewController *)controller {
    [self cancelImport];
}
- (void)presentationControllerDidDismiss:(UIPresentationController *)controller {
    [self cancelImport];
}
- (void)dealloc {
    if (_request) fd2_folder_complete(_request, NULL, NULL);
}
- (void)documentPicker:(UIDocumentPickerViewController *)controller didPickDocumentsAtURLs:(NSArray<NSURL *> *)urls {
    fd2_folder_request *request = self.request;
    self.request = NULL;
    if (!request) return;
    NSURL *source = urls.firstObject;
    if (!source) {
        fd2_folder_complete(request, NULL, NULL);
        return;
    }
    BOOL scoped = [source startAccessingSecurityScopedResource];
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
        NSFileCoordinator *coordinator = [[NSFileCoordinator alloc] initWithFilePresenter:nil];
        NSError *error = nil;
        __block NSString *failure = nil;
        [coordinator coordinateReadingItemAtURL:source options:0 error:&error byAccessor:^(NSURL *file) {
            failure = copyResources(file, request);
        }];
        if (scoped) [source stopAccessingSecurityScopedResource];
        NSString *message = failure ?: error.localizedDescription;
        fd2_folder_complete(request, request->staging, message.UTF8String);
    });
}
@end

void fd2_platform_open_picker(SDL_Window *window, fd2_folder_request *request, const char *directory) {
    (void)directory;
    UIWindow *native = (__bridge UIWindow *)SDL_GetPointerProperty(SDL_GetWindowProperties(window),
                                                    SDL_PROP_WINDOW_UIKIT_WINDOW_POINTER, NULL);
    void (^present)(void) = ^{
        UIViewController *parent = native.rootViewController;
        if (!parent || !parent.view.window || parent.presentedViewController) {
            fd2_folder_complete(request, NULL, "Document picker unavailable");
            return;
        }
        UIDocumentPickerViewController *picker = [[UIDocumentPickerViewController alloc]
            initForOpeningContentTypes:@[request->kind == FD2_PICK_ZIP ? UTTypeZIP : UTTypeFolder] asCopy:NO];
        FD2FolderPicker *delegate = [[FD2FolderPicker alloc] init];
        delegate.request = request;
        /* UIKit 的 delegate 是弱引用，由选择器持有至关闭。 */
        static char ownerKey;
        objc_setAssociatedObject(picker, &ownerKey, delegate, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
        picker.delegate = delegate;
        [parent presentViewController:picker animated:YES completion:nil];
        picker.presentationController.delegate = delegate;
    };
    if ([NSThread isMainThread]) present();
    else dispatch_async(dispatch_get_main_queue(), present);
}
