set(FDPSSDL_VERSION 0.0.0) # 首次正式发布前的开发版本。
include(CMake/FDPSMedia.cmake)
include(CMake/CDDA.cmake)
add_library(fdps_cd_audio STATIC src/fdps/cd_audio.c)
target_link_libraries(fdps_cd_audio PUBLIC fdps_media fd_cdda_vorbis)

add_library(fdps_wav STATIC src/fdps/wav.c src/fdps/wav_sfx.c)
target_link_libraries(fdps_wav PUBLIC fd_audio_core PRIVATE fdps_media)
add_library(fdps_fmv STATIC src/fdps/fmvideo.c src/fdps/saf_playback.c)
target_link_libraries(fdps_fmv PUBLIC fdps_wav fd_afm fd_vga_core)

fd_generate_static_data(fdps)
add_library(fdps_save STATIC src/fdps/save.c src/fdps/resume.c src/fdps/session.c src/fdps/opening.c src/common/save/save_crypto.c)
target_link_libraries(fdps_save PUBLIC fdps_media PRIVATE fdps_map fdps_text fdps_icon_script fd_vga_core)

add_library(fdps_app STATIC src/fdps/launcher.c src/fdps/input.c src/fdps/setup.c src/launcher/setup.c
    src/fdps/battle_config.c src/fdps/opening_scene.c src/common/font/glyph16.c)
foreach(target IN ITEMS fdps_cel fdps_media fdps_save fdps_app)
    add_dependencies(${target} fdps_static_data)
    target_include_directories(${target} PRIVATE "${fdps_data_dir}")
endforeach()
target_link_libraries(fdps_app PUBLIC fdps_save PRIVATE fdps_cd_audio fdps_fmv fdps_text fd_host_input)
target_compile_definitions(fdps_app PUBLIC FDPSSDL_VERSION="${FDPSSDL_VERSION}" PRIVATE $<$<NOT:$<BOOL:${EMSCRIPTEN}>>:FD2_FOLDER_PICKER>)
target_include_directories(fdps_app PRIVATE "${PROJECT_BINARY_DIR}/generated")
fd_setup_font(fdps_app src/launcher/setup.c src/common/settings/options.h src/fdps/setup.c
    src/fdps/launcher.c src/fdps/profile.c src/common/settings/settings_core.c)
if(EMSCRIPTEN)
    target_sources(fdps_app PRIVATE src/launcher/folder.c src/launcher/desktop_folder.c)
    add_executable(fdpssdl src/fdps/web.c)
elseif(CMAKE_SYSTEM_NAME STREQUAL "iOS")
    enable_language(OBJC)
    target_compile_definitions(fdps_app PRIVATE FD2_MOBILE FDPS_MOBILE_ZIP FDPS_IOS_ZIP)
    target_sources(fdps_app PRIVATE src/launcher/folder.c src/platform/mobile/imports.c src/platform/ios/folder.m)
    set_source_files_properties(src/platform/ios/folder.m PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
    target_link_libraries(fdps_app PRIVATE "-framework UIKit" "-framework UniformTypeIdentifiers")
    add_executable(fdpssdl MACOSX_BUNDLE src/fdps/main.c)
    set_target_properties(fdpssdl PROPERTIES MACOSX_BUNDLE_INFO_PLIST
        "${FD2_SRC}/platform/ios/Info.plist.in" XCODE_ATTRIBUTE_TARGETED_DEVICE_FAMILY "1,2")
elseif(ANDROID)
    target_compile_definitions(fdps_app PRIVATE FD2_MOBILE FDPS_MOBILE_ZIP)
    target_sources(fdps_app PRIVATE src/launcher/folder.c src/platform/mobile/imports.c
        src/platform/android/folder.c src/platform/android/fdps/folder.c)
    add_library(fdpssdl SHARED src/fdps/main.c)
    set_target_properties(fdpssdl PROPERTIES OUTPUT_NAME main)
else()
    target_link_libraries(fdps_app PRIVATE fd_desktop_picker)
    add_executable(fdpssdl src/fdps/main.c)
endif()
if(APPLE)
    set_target_properties(fdpssdl PROPERTIES MACOSX_BUNDLE TRUE
        MACOSX_BUNDLE_GUI_IDENTIFIER org.fdpssdl.game
        MACOSX_BUNDLE_BUNDLE_NAME FDPS-SDL
        MACOSX_BUNDLE_BUNDLE_VERSION ${FDPSSDL_VERSION}
        MACOSX_BUNDLE_SHORT_VERSION_STRING ${FDPSSDL_VERSION}
        XCODE_ATTRIBUTE_PRODUCT_BUNDLE_IDENTIFIER org.fdpssdl.game)
endif()
target_link_libraries(fdpssdl PRIVATE fdps_app)
