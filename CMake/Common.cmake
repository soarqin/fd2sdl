if(WIN32)
    set(fd_host_os windows)
else()
    set(fd_host_os posix)
endif()

add_library(fd_host STATIC src/common/fs/host_files.c src/platform/${fd_host_os}/files.c src/common/audio/output.c)
if(EMSCRIPTEN)
    target_sources(fd_host PRIVATE src/platform/web/sync.c)
elseif(NOT WIN32)
    target_sources(fd_host PRIVATE src/platform/posix/sync.c)
endif()
if(NOT EMSCRIPTEN)
    target_sources(fd_host PRIVATE src/common/fs/game_zip.c src/third_party/miniz/miniz.c)
    target_compile_definitions(fd_host PRIVATE MINIZ_NO_DEFLATE_APIS MINIZ_NO_ZLIB_APIS MINIZ_NO_TIME)
endif()
target_include_directories(fd_host PUBLIC "${PROJECT_SOURCE_DIR}/src")
target_link_libraries(fd_host PUBLIC ${FD2SDL_SDL3_TARGET})

add_library(fd_settings_core STATIC
    src/common/game_profile.c src/common/settings/ini.c src/common/settings/settings_core.c
    src/common/settings/settings_text.c)
target_link_libraries(fd_settings_core PUBLIC fd_host fd_host_input)

add_library(fd_host_input STATIC src/common/input/events.c src/common/input/bindings.c)
target_include_directories(fd_host_input PUBLIC "${PROJECT_SOURCE_DIR}/src")
target_link_libraries(fd_host_input PUBLIC ${FD2SDL_SDL3_TARGET})

add_library(fd_afm STATIC src/common/video/afm.c)
target_include_directories(fd_afm PUBLIC "${PROJECT_SOURCE_DIR}/src")

add_library(fd_indexed_rle STATIC src/common/video/indexed_rle.c)
target_include_directories(fd_indexed_rle PUBLIC "${PROJECT_SOURCE_DIR}/src")

# 单一游戏时间与音频调度。
add_library(fd2_clock STATIC
    src/common/clock/bios_clock.c
    src/common/clock/ail_timer.c)
target_include_directories(fd2_clock PUBLIC "${PROJECT_SOURCE_DIR}/src")
target_link_libraries(fd2_clock PUBLIC ${FD2SDL_SDL3_TARGET})

add_library(fd_audio_core STATIC src/common/audio/audio.c src/common/audio/audio_pcm_capture.c)
target_link_libraries(fd_audio_core PUBLIC fd2_clock fd_host)

add_library(fd_vga_core STATIC src/common/video/vga_core.c
    src/common/video/glsl.c src/common/video/palette.c)
target_link_libraries(fd_vga_core PUBLIC fd2_clock ${FD2SDL_SDL3_TARGET})
