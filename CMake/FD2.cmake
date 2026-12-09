fd_generate_static_data(fd2)
get_filename_component(fd2_data_parent "${fd2_data_dir}" DIRECTORY)
include_directories("${CMAKE_CURRENT_BINARY_DIR}/generated" "${fd2_data_parent}")

if(EMSCRIPTEN)
    set(fd2_platform web)
elseif(ANDROID)
    set(fd2_platform android)
elseif(CMAKE_SYSTEM_NAME STREQUAL "iOS")
    set(fd2_platform ios)
elseif(APPLE)
    set(fd2_platform macos)
elseif(WIN32)
    set(fd2_platform windows)
else()
    set(fd2_platform linux)
endif()
# 包括直接编译单个游戏模块的测试在内，共享同一个运行时设置实例。
add_library(fd2_settings STATIC src/fd2/settings.c src/fd2/profile.c src/fd2/bindings.c
    src/platform/${fd_host_os}/interrupt.c)
target_include_directories(fd2_settings PUBLIC "${FD2_SRC}/fd2")
target_link_libraries(fd2_settings PUBLIC fd_settings_core fd_host_input)
link_libraries(fd2_settings)
link_libraries(fd2_clock fd_afm fd_vga_core fd_indexed_rle)

# 仅保留影响实际PCM输出的采样、双声部混合和量化核。
add_library(fd2_audio_native STATIC src/fd2/audio_dig.c src/fd2/sb_dma_provider.c
    src/fd2/sb_channel.c src/fd2/audio_sb.c src/common/audio/mixdown_dc.c)
target_include_directories(fd2_audio_native PUBLIC ${FD2_SRC})
target_link_libraries(fd2_audio_native PUBLIC fd2_clock)
if(MSVC)
    target_compile_options(fd2_audio_native PRIVATE /W4 /fp:strict)
else()
    target_compile_options(fd2_audio_native PRIVATE -Wall -Wextra -Wpedantic)
endif()
link_libraries(fd2_audio_native)

add_library(fd2_audio_backend STATIC src/fd2/audio.c)
target_link_libraries(fd2_audio_backend PUBLIC fd_audio_core PRIVATE fd2_settings fd2_audio_native)
link_libraries(fd2_audio_backend)

# 所有消费端（包括独立列源测试）链接同一份只读流程实例。
add_library(fd2_static_definitions STATIC src/fd2/static_data.c)
add_dependencies(fd2_static_definitions fd2_static_data)
target_include_directories(fd2_static_definitions PRIVATE ${FD2_SRC})
link_libraries(fd2_static_definitions)

add_library(fd2_launcher STATIC src/fd2/launcher.c src/launcher/setup.c)
fd_setup_font(fd2_launcher src/launcher/setup.c src/common/settings/options.h src/fd2/settings.c src/fd2/profile.c
    src/common/settings/settings_core.c)
if(ANDROID OR fd2_platform STREQUAL "ios")
    target_compile_definitions(fd2_launcher PUBLIC FD2_MOBILE FD2_FOLDER_PICKER)
    target_sources(fd2_launcher PRIVATE src/launcher/folder.c src/platform/mobile/imports.c)
    if(ANDROID)
        target_sources(fd2_launcher PRIVATE src/platform/android/folder.c)
    else()
        enable_language(OBJC)
        target_compile_definitions(fd2_launcher PRIVATE FD2_IOS_LAUNCHER)
        target_sources(fd2_launcher PRIVATE src/platform/ios/folder.m)
        set_source_files_properties(src/platform/ios/folder.m PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
        target_link_libraries(fd2_launcher PRIVATE "-framework UIKit" "-framework UniformTypeIdentifiers")
    endif()
elseif(NOT EMSCRIPTEN)
    target_compile_definitions(fd2_launcher PUBLIC FD2_FOLDER_PICKER)
    target_link_libraries(fd2_launcher PRIVATE fd_desktop_picker)
endif()
target_link_libraries(fd2_launcher PRIVATE ${FD2SDL_SDL3_TARGET})

set(FD2SDL_CORE_SOURCES
    src/fd2/app_flow.c
    src/fd2/title.c
    src/fd2/input.c
    src/fd2/audio_pcm.c
    src/fd2/bgm.cpp
    src/third_party/nukedopl3.c
    src/third_party/model_ail.c
    src/fd2/field_audio.c
    src/fd2/field_effect.c
    src/fd2/field_defeat.c
    src/fd2/field_command.c
    src/fd2/field_system_menu.c
    src/fd2/field_manual_slot.c
    src/fd2/dialog_flow.c
    src/fd2/archive.c
    src/fd2/image.c
    src/fd2/figani.c
    src/fd2/battle_animation.c
    src/fd2/magic_fx.c
    src/fd2/shape.c
    src/fd2/field.c
    src/fd2/field_unit.c
    src/fd2/field_page.c
    src/fd2/field_background.c
    src/fd2/field_unit_base.c
    src/fd2/field_path.c
    src/fd2/field_move.c
    src/fd2/field_move_profile.c
    src/fd2/field_attack.c
    src/fd2/field_ai.c
    src/fd2/field_combat.c
    src/fd2/field_rng.c

    src/fd2/field_item.c
    src/fd2/field_prepare_item.c
    src/fd2/field_prepare.c
    src/fd2/field_prepare_view.c
    src/fd2/field_magic.c
    src/fd2/field_unit_stats.c
    src/fd2/field_event.c
    src/fd2/field_visual.c
    src/fd2/field_info.c
    src/fd2/field_round.c
    src/fd2/field_game.c
    src/fd2/field_save.c
    src/fd2/field_preview.c
    src/fd2/text.c
    src/fd2/tile.c
    src/fd2/font.c
    src/common/font/glyph16.c
    src/fd2/portrait.c
    src/fd2/map_sprite.c
    src/fd2/save.c
    src/common/save/save_crypto.c
    src/fd2/scene.c
    src/fd2/scene_transition.c
    src/fd2/scene_teleport.c
    src/fd2/scene_cinematic.c
    src/fd2/animation.c
    src/fd2/vga.c
)

# 主程序与依赖正式 session 的状态机测试共享同一组实现对象，避免测试
# 意外遗漏 field_game 的间接资源依赖。
add_library(fd2sdl_core OBJECT ${FD2SDL_CORE_SOURCES})
add_dependencies(fd2sdl_core fd2_static_data)
target_link_libraries(fd2sdl_core PUBLIC ${FD2SDL_SDL3_TARGET})
target_include_directories(fd2sdl_core PRIVATE ${FD2_SRC})

# Xcode 用 C 驱动链接下方的应用和测试；core 的 bgm.cpp 对象依赖 libc++。
if(CMAKE_GENERATOR STREQUAL "Xcode")
    link_libraries("$<$<LINK_LANGUAGE:CXX>:c++>")
endif()

set(fd2_app_sources
    src/platform/${fd2_platform}/main.c
    src/fd2/main.c
    src/fd2/field_play.c
    src/fd2/field_prepare_play.c
    $<TARGET_OBJECTS:fd2sdl_core>
)
if(ANDROID)
    add_library(fd2sdl SHARED ${fd2_app_sources})
    set_target_properties(fd2sdl PROPERTIES OUTPUT_NAME main)
elseif(APPLE)
    add_executable(fd2sdl MACOSX_BUNDLE ${fd2_app_sources})
    set_target_properties(fd2sdl PROPERTIES
        MACOSX_BUNDLE_GUI_IDENTIFIER org.fd2sdl.game
        MACOSX_BUNDLE_BUNDLE_NAME FD2-SDL
        MACOSX_BUNDLE_BUNDLE_VERSION ${PROJECT_VERSION}
        MACOSX_BUNDLE_SHORT_VERSION_STRING ${PROJECT_VERSION}
        XCODE_ATTRIBUTE_PRODUCT_BUNDLE_IDENTIFIER org.fd2sdl.game)
    if(fd2_platform STREQUAL "ios")
        set_target_properties(fd2sdl PROPERTIES MACOSX_BUNDLE_INFO_PLIST
            "${FD2_SRC}/platform/ios/Info.plist.in" XCODE_ATTRIBUTE_TARGETED_DEVICE_FAMILY "1,2")
    endif()
else()
    add_executable(fd2sdl ${fd2_app_sources})
endif()
target_link_libraries(fd2sdl PRIVATE fd2_launcher ${FD2SDL_SDL3_TARGET})
add_dependencies(fd2sdl fd2_static_data)
