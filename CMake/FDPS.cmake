set(FDPSSDL_VERSION 0.0.0) # 首次正式发布前的开发版本。
include(CMake/FDPSMedia.cmake)
include(CMake/CDDA.cmake)
add_library(fdps_cd_audio STATIC src/fdps/cd_audio.c)
target_link_libraries(fdps_cd_audio PUBLIC fdps_media fd_cdda_vorbis)

add_library(fdps_wav STATIC src/fdps/wav.c src/fdps/wav_sfx.c)
target_link_libraries(fdps_wav PUBLIC fd_audio_core PRIVATE fdps_media)
add_library(fdps_fmv STATIC src/fdps/fmvideo.c src/fdps/saf_playback.c)
target_link_libraries(fdps_fmv PUBLIC fdps_wav fd_afm fd_vga_core)

set(fdps_data_dir "${CMAKE_CURRENT_BINARY_DIR}/generated/fdps")
set(fdps_data "${fdps_data_dir}/attack_terrain.inc" "${fdps_data_dir}/fdps_turn_events.inc"
    "${fdps_data_dir}/fdps_village.inc")
add_custom_command(OUTPUT ${fdps_data}
    COMMAND ${Python3_EXECUTABLE} -B "${PROJECT_SOURCE_DIR}/tools/static_data/generate.py"
        --root "${PROJECT_SOURCE_DIR}" --output "${fdps_data_dir}" --fdps-only
    COMMAND ${CMAKE_COMMAND} -E touch_nocreate ${fdps_data}
    DEPENDS "${PROJECT_SOURCE_DIR}/tools/static_data/generate.py"
        "${PROJECT_SOURCE_DIR}/tools/static_data/table_schema.py"
        "${PROJECT_SOURCE_DIR}/data/static/manifest.json"
        "${PROJECT_SOURCE_DIR}/data/static/tables/attack.json"
        "${PROJECT_SOURCE_DIR}/data/static/tables/fdps_turn_events.json"
        "${PROJECT_SOURCE_DIR}/data/static/tables/fdps_village.json"
    VERBATIM)
add_library(fdps_save STATIC src/fdps/save.c src/fdps/resume.c src/fdps/session.c src/fdps/opening.c src/common/save/save_crypto.c
    ${fdps_data})
target_include_directories(fdps_save PRIVATE "${fdps_data_dir}")
target_link_libraries(fdps_save PUBLIC fdps_media PRIVATE fdps_map fdps_text fdps_icon_script fd_vga_core)

add_library(fdps_app STATIC src/fdps/launcher.c src/fdps/input.c src/fdps/setup.c src/launcher/setup.c
    src/fdps/battle_config.c src/fdps/opening_scene.c src/common/font/glyph16.c)
target_link_libraries(fdps_app PUBLIC fdps_save PRIVATE fdps_cd_audio fdps_fmv fdps_text fd_host_input)
target_compile_definitions(fdps_app PUBLIC FDPSSDL_VERSION="${FDPSSDL_VERSION}" PRIVATE FD2_FOLDER_PICKER)
target_include_directories(fdps_app PRIVATE "${PROJECT_BINARY_DIR}/generated")
fd_setup_font(fdps_app src/launcher/setup.c src/common/settings/options.h src/fdps/setup.c
    src/fdps/launcher.c src/fdps/profile.c src/common/settings/settings_core.c)
if(ANDROID)
    target_sources(fdps_app PRIVATE src/launcher/folder.c src/platform/android/fdps/folder.c)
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
