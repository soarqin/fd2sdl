# Windows Job 隔离进程树。只用驱动的 run-job 命令，不注册原生窗口用例。
if(NOT WIN32 OR NOT TARGET fd2_field_play_input_driver OR NOT EXISTS "${FD_DOSBOX_X}")
    message(FATAL_ERROR "FD_DOSBOX_X requires Windows MSVC and the pinned SDL2 dosbox-x.exe")
endif()
execute_process(COMMAND "${Python3_EXECUTABLE}" -B -c "from PIL import Image"
    RESULT_VARIABLE fd_guest_pillow)
if(NOT fd_guest_pillow EQUAL 0)
    message(FATAL_ERROR "DOSBox-X offscreen comparisons require Pillow")
endif()

function(fd_guest_replay name case target assets)
    add_dependencies(${target} fd2_field_play_input_driver)
    add_test(NAME ${name} COMMAND fd2_field_play_input_driver run-job 250000 "${Python3_EXECUTABLE}" -B
        "${PROJECT_SOURCE_DIR}/tests/platform/windows/dosbox_replay.py" "${case}" "$<TARGET_FILE:${target}>"
        "${assets}" "${FD_DOSBOX_X}" ${ARGN})
    set_tests_properties(${name} PROPERTIES WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}"
        LABELS "dosbox-replay;headless;original-resources" TIMEOUT 270 RUN_SERIAL TRUE)
endfunction()

if(TARGET fd2_replay_test)
    fd_guest_replay(fd2_title_dosbox_replay fd2 fd2_replay_test "${FD2SDL_REPLAY_ORIGINAL}")
    fd_guest_replay(fd2_physical_dosbox_replay physical fd2_replay_test "${FD2SDL_REPLAY_ORIGINAL}")
endif()
if(FD_BUILD_FDPS AND FDPSSDL_TEST_ORIGINAL)
    set(FDPSSDL_DOSBOX_CD1_CUE "${FDPSSDL_ORIGINAL_INSTALL}/CD/FDPS1.cue" CACHE FILEPATH "Original FDPS first disc cue")
    fd_guest_replay(fdps_title_empty_dosbox_replay empty fdps_launcher_test "${FDPSSDL_ORIGINAL_INSTALL}"
        --cue "${FDPSSDL_DOSBOX_CD1_CUE}")
    fd_guest_replay(fdps_title_saved_dosbox_replay with-save fdps_launcher_test "${FDPSSDL_ORIGINAL_INSTALL}"
        --cue "${FDPSSDL_DOSBOX_CD1_CUE}")
elseif(NOT TARGET fd2_replay_test)
    message(FATAL_ERROR "FD_DOSBOX_X requires FD2SDL_TEST_ORIGINAL or FDPSSDL_TEST_ORIGINAL for an enabled game")
endif()
