add_library(fd_cdda_vorbis STATIC
    src/common/audio/cdda_vorbis.c
    src/third_party/stb/stb_vorbis.c)
target_include_directories(fd_cdda_vorbis PUBLIC "${PROJECT_SOURCE_DIR}/src")
target_link_libraries(fd_cdda_vorbis PUBLIC fd_audio_core)
if(MSVC)
    set_source_files_properties(src/common/audio/cdda_vorbis.c PROPERTIES COMPILE_OPTIONS /W4)
    set_source_files_properties(src/third_party/stb/stb_vorbis.c
        PROPERTIES COMPILE_OPTIONS "/wd4244;/wd4267")
else()
    set_source_files_properties(src/common/audio/cdda_vorbis.c
        PROPERTIES COMPILE_OPTIONS "-Wall;-Wextra;-Wpedantic")
    set_source_files_properties(src/third_party/stb/stb_vorbis.c PROPERTIES COMPILE_OPTIONS -w)
endif()
