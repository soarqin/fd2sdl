option(FDPSSDL_TEST_ORIGINAL "Register FDPS tests using original resources and recordings" OFF)

add_test(NAME fdps_version COMMAND fdpssdl --no-config --version)
add_test(NAME fdps_static_data_generated COMMAND ${Python3_EXECUTABLE} -B
    "${PROJECT_SOURCE_DIR}/tools/static_data/generate.py" --root "${PROJECT_SOURCE_DIR}"
    --fdps-only --output "${fdps_data_dir}" --check)
string(REPLACE "." "[.]" fdps_version_pattern "${FDPSSDL_VERSION}")
set_tests_properties(fdps_version PROPERTIES PASS_REGULAR_EXPRESSION "^fdpssdl ${fdps_version_pattern}[\r\n]*$")

add_executable(fdps_input_test tests/fdps/input_test.c src/fdps/input.c)
target_compile_definitions(fdps_input_test PRIVATE FD2_MOBILE)
target_link_libraries(fdps_input_test PRIVATE fdps_media)
add_test(NAME fdps_input COMMAND fdps_input_test)
set_tests_properties(fdps_input PROPERTIES ENVIRONMENT "SDL_VIDEO_DRIVER=dummy" TIMEOUT 15)

if(MSVC AND FDPSSDL_TEST_ORIGINAL)
    add_executable(fdps_tavern_clock_test tests/fdps/tavern_clock.c)
    target_link_libraries(fdps_tavern_clock_test PRIVATE fdps_app)
endif()
add_executable(fdps_launcher_test tests/fdps/launcher_test.c tests/fdps/replay_growth.c)
target_include_directories(fdps_launcher_test PRIVATE "${fdps_data_dir}")
target_link_libraries(fdps_launcher_test PRIVATE fdps_app fd_replay)
foreach(case IN ITEMS render_reset terrain_timing story_focus defeat_actions walk_keys strike_hp inventory_menu reload_icons
                      popup_edges)
    add_test(NAME fdps_${case} COMMAND fdps_launcher_test ${case})
endforeach()
set_tests_properties(fdps_render_reset PROPERTIES ENVIRONMENT "SDL_VIDEO_DRIVER=dummy" TIMEOUT 15)
# Use a known non-save file so both tavern commands exercise the read failure.
set_tests_properties(fdps_inventory_menu PROPERTIES ENVIRONMENT "FDPSSDL_SAVE_PATH=$<TARGET_FILE:fdps_launcher_test>")

target_link_libraries(fdps_disc_test PRIVATE fdps_wav)
add_test(NAME fdps_disc COMMAND ${Python3_EXECUTABLE} -B
    "${PROJECT_SOURCE_DIR}/tests/fdps/disc_fixture.py"
    "$<TARGET_FILE:fdps_disc_test>" "$<TARGET_FILE:fdps_vfs_inspect>"
    "$<TARGET_FILE:fdps_media_check>" "${CMAKE_BINARY_DIR}")
set_tests_properties(fdps_disc PROPERTIES TIMEOUT 30)
add_test(NAME fdps_game_zip COMMAND ${Python3_EXECUTABLE} -B
    "${PROJECT_SOURCE_DIR}/tests/fdps/game_zip_fixture.py" "$<TARGET_FILE:fdps_media_check>"
    "${PROJECT_SOURCE_DIR}/build/test-artifacts")
set_tests_properties(fdps_game_zip PROPERTIES TIMEOUT 30)
add_test(NAME fdps_save COMMAND ${Python3_EXECUTABLE} -B
    "${PROJECT_SOURCE_DIR}/tests/fdps/fdps_save_fixture.py"
    "$<TARGET_FILE:fdpssdl>" "${CMAKE_BINARY_DIR}")
set_tests_properties(fdps_save PROPERTIES TIMEOUT 30)
add_executable(fdps_resume_test tests/fdps/fdps_resume_test.c)
target_link_libraries(fdps_resume_test PRIVATE fdps_app fd_audio_core)
add_test(NAME fdps_save_merge COMMAND ${Python3_EXECUTABLE} -B
    "${PROJECT_SOURCE_DIR}/tests/fdps/fdps_save_merge.py"
    "$<TARGET_FILE:fdpssdl>" "$<TARGET_FILE:fdps_resume_test>" "${CMAKE_BINARY_DIR}")
set_tests_properties(fdps_save_merge PROPERTIES TIMEOUT 45)
add_test(NAME fdps_resume COMMAND ${Python3_EXECUTABLE} -B
    "${PROJECT_SOURCE_DIR}/tests/fdps/fdps_resume_fixture.py"
    "$<TARGET_FILE:fdpssdl>" "$<TARGET_FILE:fdps_resume_test>" "${CMAKE_BINARY_DIR}")
set_tests_properties(fdps_resume PROPERTIES TIMEOUT 30)
add_test(NAME fdps_map COMMAND ${Python3_EXECUTABLE} -B
    "${PROJECT_SOURCE_DIR}/tests/fdps/fdps_map_fixture.py"
    "$<TARGET_FILE:fdps_map_inspect>" "${CMAKE_BINARY_DIR}")
set_tests_properties(fdps_map PROPERTIES TIMEOUT 30)
add_executable(fdps_text_test tests/fdps/fdps_text_test.c)
target_link_libraries(fdps_text_test PRIVATE fdps_text fd_host)
add_test(NAME fdps_text COMMAND ${Python3_EXECUTABLE} -B
    "${PROJECT_SOURCE_DIR}/tests/fdps/fdps_text_fixture.py"
    "$<TARGET_FILE:fdps_text_inspect>" "$<TARGET_FILE:fdps_text_test>" "${CMAKE_BINARY_DIR}")
set_tests_properties(fdps_text PROPERTIES TIMEOUT 30)
add_test(NAME fdps_tables COMMAND ${Python3_EXECUTABLE} -B
    "${PROJECT_SOURCE_DIR}/tests/fdps/fdps_tables_fixture.py"
    "$<TARGET_FILE:fdps_tables_inspect>" "${CMAKE_BINARY_DIR}")
set_tests_properties(fdps_tables PROPERTIES TIMEOUT 30)
add_test(NAME fdps_events COMMAND ${Python3_EXECUTABLE} -B
    "${PROJECT_SOURCE_DIR}/tests/fdps/fdps_events_fixture.py"
    "$<TARGET_FILE:fdps_events_inspect>" "${CMAKE_BINARY_DIR}")
set_tests_properties(fdps_events PROPERTIES TIMEOUT 30)
add_executable(fdps_cel_test tests/fdps/cel_test.c)
target_link_libraries(fdps_cel_test PRIVATE fdps_cel)
add_test(NAME fdps_cel COMMAND fdps_cel_test)
set_tests_properties(fdps_cel PROPERTIES TIMEOUT 15)
add_executable(fdps_saf_test tests/fdps/saf_test.c)
target_link_libraries(fdps_saf_test PRIVATE fdps_saf)
add_test(NAME fdps_saf COMMAND fdps_saf_test)
set_tests_properties(fdps_saf PROPERTIES TIMEOUT 15)

add_executable(fdps_wav_test tests/fdps/wav_test.c)
target_link_libraries(fdps_wav_test PRIVATE fdps_wav fdps_vfs fd_host)
add_test(NAME fdps_wav COMMAND fdps_wav_test)
set_tests_properties(fdps_wav PROPERTIES TIMEOUT 15 LABELS "audio;unit")

add_executable(fdps_fmv_test tests/fdps/fmvideo_test.c)
target_link_libraries(fdps_fmv_test PRIVATE fdps_fmv)
add_test(NAME fdps_fmv COMMAND fdps_fmv_test)
set_tests_properties(fdps_fmv PROPERTIES TIMEOUT 15 LABELS "audio;unit")

add_executable(fd_cdda_vorbis_test tests/fdps/cdda_vorbis_test.c)
target_link_libraries(fd_cdda_vorbis_test PRIVATE fdps_cd_audio)
find_program(FD_TEST_FFMPEG ffmpeg)
if(FD_TEST_FFMPEG)
    add_test(NAME cdda_vorbis COMMAND ${Python3_EXECUTABLE} -B
        "${PROJECT_SOURCE_DIR}/tests/fdps/cdda_vorbis_fixture.py"
        "${FD_TEST_FFMPEG}" "$<TARGET_FILE:fd_cdda_vorbis_test>" "${CMAKE_BINARY_DIR}")
    set_tests_properties(cdda_vorbis PROPERTIES TIMEOUT 30 LABELS "audio;unit")
else()
    message(STATUS "cdda_vorbis regression unavailable: ffmpeg not found")
endif()

if(FDPSSDL_TEST_ORIGINAL)
    include(CMake/FDPSOriginalTests.cmake)
endif()
