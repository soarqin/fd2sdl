if(WIN32)
    # 仅Win32宏桩，不创建窗口或依赖Python/WGC/SDL。
    add_executable(fd2_field_play_input_driver_focus_test
        tests/platform/windows/field_play_input_driver_focus_test.c)
    target_link_libraries(fd2_field_play_input_driver_focus_test PRIVATE user32 shell32)
    if(MSVC)
        target_compile_options(fd2_field_play_input_driver_focus_test PRIVATE /W4)
    else()
        target_compile_options(fd2_field_play_input_driver_focus_test PRIVATE
            -Wall -Wextra -Wpedantic)
    endif()
    add_test(NAME field_play_input_driver_focus COMMAND fd2_field_play_input_driver_focus_test)
    set_tests_properties(field_play_input_driver_focus PROPERTIES TIMEOUT 30)
    # WGC 和进程音频工具依赖 MSVC 的 Windows SDK、C++/WinRT 和 WRL。
    if(MSVC)
        add_executable(fd2_field_play_input_driver
            tests/platform/windows/field_play_input_driver.c tests/platform/windows/window_capture.cpp)
        # C++/WinRT 只用于测试工具，音乐生产后端保持 C++14。
        set_target_properties(fd2_field_play_input_driver PROPERTIES CXX_STANDARD 17)
        target_link_libraries(fd2_field_play_input_driver PRIVATE
            user32 d3d11 dxgi windowsapp dwmapi windowscodecs ole32 shell32)
        add_executable(fd2_process_audio_capture tests/platform/windows/process_audio_capture_win.cpp)
        target_link_libraries(fd2_process_audio_capture PRIVATE mmdevapi ole32 uuid)
        target_link_options(fd2_process_audio_capture PRIVATE
            /SUBSYSTEM:WINDOWS /ENTRY:wmainCRTStartup)
        add_executable(fd2_process_audio_capture_test tests/platform/windows/process_audio_capture_test.cpp)
        add_executable(fd2_window_capture_series_test tests/platform/windows/window_capture_series_test.cpp)
        foreach(fd2_test IN ITEMS fd2_process_audio_capture fd2_process_audio_capture_test fd2_window_capture_series_test)
            set_target_properties(${fd2_test} PROPERTIES CXX_STANDARD 17)
            target_compile_definitions(${fd2_test} PRIVATE
                _WIN32_WINNT=0x0A00 NTDDI_VERSION=0x0A00000A)
            target_compile_options(${fd2_test} PRIVATE /W4)
        endforeach()
        target_link_libraries(fd2_process_audio_capture_test PRIVATE mmdevapi ole32 uuid)
        target_link_libraries(fd2_window_capture_series_test PRIVATE
            user32 d3d11 dxgi windowsapp dwmapi windowscodecs ole32 shell32)
        add_test(NAME process_audio_capture COMMAND fd2_process_audio_capture_test)
        add_test(NAME window_capture_series COMMAND fd2_window_capture_series_test)
        set_tests_properties(process_audio_capture window_capture_series PROPERTIES
            TIMEOUT 30 LABELS "process;evidence")
        add_test(NAME graphics_job
            COMMAND ${Python3_EXECUTABLE} -B
                ${PROJECT_SOURCE_DIR}/tests/platform/windows/field_play_job_test.py
                --driver $<TARGET_FILE:fd2_field_play_input_driver>
                --artifacts ${CMAKE_BINARY_DIR}/test-artifacts/graphics-job)
        set_tests_properties(graphics_job PROPERTIES
            TIMEOUT 60 LABELS "integration;process" RUN_SERIAL TRUE)
        if((FD_BUILD_FDPS AND FDPSSDL_TEST_ORIGINAL) OR (FD_BUILD_FD2 AND FD2SDL_TEST_ORIGINAL))
            execute_process(COMMAND ${Python3_EXECUTABLE} -c "import PIL"
                RESULT_VARIABLE fd2_pillow_status ERROR_QUIET)
        endif()
        if(FD_BUILD_FDPS AND FDPSSDL_TEST_ORIGINAL)
            if(fd2_pillow_status EQUAL 0)
                add_test(NAME fdps_launcher_window COMMAND fd2_field_play_input_driver run-job 115000
                    ${Python3_EXECUTABLE} -B "${PROJECT_SOURCE_DIR}/tests/platform/windows/fdps_launcher_windows_test.py"
                    "$<TARGET_FILE:fdpssdl>" "$<TARGET_FILE:fd2_field_play_input_driver>"
                    "${PROJECT_SOURCE_DIR}/build/test-artifacts/runs/fdps-launcher"
                    "${FDPSSDL_ORIGINAL_INSTALL}" "${fdps_reference_cd1}" "${fdps_reference_cd2}")
                set_tests_properties(fdps_launcher_window PROPERTIES RUN_SERIAL TRUE TIMEOUT 130
                    LABELS "e2e;graphics;original-resources")
            endif()
            # 原版窗口对照用 zip(strict=True) 核对记录长度。
            if(fd2_pillow_status EQUAL 0 AND Python3_VERSION VERSION_GREATER_EQUAL "3.10")
                if(FDPSSDL_ORIGINAL_OPENING_RECORDING)
                    add_test(NAME fdps_original_opening_window COMMAND fd2_field_play_input_driver run-job 390000
                        ${Python3_EXECUTABLE} -B "${PROJECT_SOURCE_DIR}/tests/platform/windows/fdps_reference_opening_window.py"
                        "$<TARGET_FILE:fdpssdl>" "$<TARGET_FILE:fd2_field_play_input_driver>"
                        "${PROJECT_SOURCE_DIR}/build/test-artifacts/runs/fdps-original-opening" "${FDPSSDL_ORIGINAL_INSTALL}"
                        "${fdps_reference_cd1}" "${fdps_reference_cd2}" "${FDPSSDL_ORIGINAL_OPENING_RECORDING}")
                    set_tests_properties(fdps_original_opening_window PROPERTIES
                        RUN_SERIAL TRUE TIMEOUT 405 LABELS "e2e;graphics;original-resources")
                endif()
                if(FDPSSDL_ORIGINAL_FIRST_ROUND_RECORDING)
                    set(fdps_first_round_reference "${FDPSSDL_ORIGINAL_FIRST_ROUND_RECORDING}")
                    if(fdps_first_round_hud_recording)
                        list(APPEND fdps_first_round_reference "${fdps_first_round_hud_recording}")
                    endif()
                    add_test(NAME fdps_original_first_round_window COMMAND fd2_field_play_input_driver run-job 95000
                        ${Python3_EXECUTABLE} -B "${PROJECT_SOURCE_DIR}/tests/platform/windows/fdps_reference_first_round_window.py"
                        "$<TARGET_FILE:fdpssdl>" "$<TARGET_FILE:fd2_field_play_input_driver>"
                        "${PROJECT_SOURCE_DIR}/build/test-artifacts/runs/fdps-original-first-round" "${FDPSSDL_ORIGINAL_INSTALL}"
                        "${fdps_reference_cd1}" "${fdps_reference_cd2}" ${fdps_first_round_reference})
                    set_tests_properties(fdps_original_first_round_window PROPERTIES
                        RUN_SERIAL TRUE TIMEOUT 110 LABELS "e2e;graphics;original-resources")
                endif()
                if(FDPSSDL_ORIGINAL_FIRST_VICTORY_RECORDING)
                    add_test(NAME fdps_original_first_victory_window COMMAND fd2_field_play_input_driver run-job 350000
                        ${Python3_EXECUTABLE} -B "${PROJECT_SOURCE_DIR}/tests/platform/windows/fdps_reference_first_victory_window.py"
                        "$<TARGET_FILE:fdpssdl>" "$<TARGET_FILE:fd2_field_play_input_driver>"
                        "${PROJECT_SOURCE_DIR}/build/test-artifacts/runs/fdps-original-first-victory" "${FDPSSDL_ORIGINAL_INSTALL}"
                        "${fdps_reference_cd1}" "${fdps_reference_cd2}" "${FDPSSDL_ORIGINAL_FIRST_VICTORY_RECORDING}")
                    set_tests_properties(fdps_original_first_victory_window PROPERTIES
                        RUN_SERIAL TRUE TIMEOUT 365 LABELS "e2e;graphics;original-resources")
                endif()
                foreach(case IN ITEMS shops village_services bad_ending player_spell church stage26_good spell_heal spell_status spell_off)
                    set(supplemental_recording "${fdps_${case}_recording}")
                    if(supplemental_recording)
                        string(REPLACE "_" "-" case_arg "${case}")
                        add_test(NAME fdps_original_${case}_window COMMAND fd2_field_play_input_driver run-job 520000
                            ${Python3_EXECUTABLE} -B "${PROJECT_SOURCE_DIR}/tests/platform/windows/fdps_reference_supplemental_window.py" ${case_arg}
                            "$<TARGET_FILE:fdpssdl>" "$<TARGET_FILE:fd2_field_play_input_driver>"
                            "${PROJECT_SOURCE_DIR}/build/test-artifacts/runs/fdps-original-${case_arg}" "${FDPSSDL_ORIGINAL_INSTALL}"
                            "${fdps_reference_cd1}" "${fdps_reference_cd2}" "${supplemental_recording}")
                        set_tests_properties(fdps_original_${case}_window PROPERTIES
                            RUN_SERIAL TRUE TIMEOUT 535 LABELS "e2e;graphics;original-resources")
                    endif()
                endforeach()
                if(FDPSSDL_ORIGINAL_ALLIED_VICTORY_RECORDING)
                    add_test(NAME fdps_original_allied_victory_window COMMAND fd2_field_play_input_driver run-job 95000
                        ${Python3_EXECUTABLE} -B "${PROJECT_SOURCE_DIR}/tests/platform/windows/fdps_reference_allied_victory_window.py"
                        "$<TARGET_FILE:fdpssdl>" "$<TARGET_FILE:fd2_field_play_input_driver>"
                        "${PROJECT_SOURCE_DIR}/build/test-artifacts/runs/fdps-original-allied-victory" "${FDPSSDL_ORIGINAL_INSTALL}"
                        "${fdps_reference_cd1}" "${fdps_reference_cd2}" "${FDPSSDL_ORIGINAL_ALLIED_VICTORY_RECORDING}")
                    set_tests_properties(fdps_original_allied_victory_window PROPERTIES
                        RUN_SERIAL TRUE TIMEOUT 110 LABELS "e2e;graphics;original-resources")
                endif()
                if(FDPSSDL_ORIGINAL_DEFEAT_RECORDING)
                    add_test(NAME fdps_original_defeat_window COMMAND fd2_field_play_input_driver run-job 95000
                        ${Python3_EXECUTABLE} -B "${PROJECT_SOURCE_DIR}/tests/platform/windows/fdps_reference_defeat_window.py"
                        "$<TARGET_FILE:fdpssdl>" "$<TARGET_FILE:fd2_field_play_input_driver>"
                        "${PROJECT_SOURCE_DIR}/build/test-artifacts/runs/fdps-original-defeat" "${FDPSSDL_ORIGINAL_INSTALL}"
                        "${fdps_reference_cd1}" "${fdps_reference_cd2}" "${FDPSSDL_ORIGINAL_DEFEAT_RECORDING}")
                    set_tests_properties(fdps_original_defeat_window PROPERTIES
                        RUN_SERIAL TRUE TIMEOUT 110 LABELS "e2e;graphics;original-resources")
                endif()
                if(FDPSSDL_ORIGINAL_ENDING_RECORDING)
                    add_test(NAME fdps_original_ending_window COMMAND fd2_field_play_input_driver run-job 240000
                        ${Python3_EXECUTABLE} -B "${PROJECT_SOURCE_DIR}/tests/platform/windows/fdps_reference_ending_window.py"
                        "$<TARGET_FILE:fdpssdl>" "$<TARGET_FILE:fd2_field_play_input_driver>"
                        "${PROJECT_SOURCE_DIR}/build/test-artifacts/runs/fdps-original-ending" "${FDPSSDL_ORIGINAL_INSTALL}"
                        "${fdps_reference_cd1}" "${fdps_reference_cd2}" "${FDPSSDL_ORIGINAL_ENDING_RECORDING}")
                    set_tests_properties(fdps_original_ending_window PROPERTIES
                        RUN_SERIAL TRUE TIMEOUT 255 LABELS "e2e;graphics;original-resources")
                endif()
                if(FDPSSDL_ORIGINAL_COMPLETE_ENDING_RECORDING)
                    add_test(NAME fdps_original_complete_ending_window COMMAND fd2_field_play_input_driver run-job 650000
                        ${Python3_EXECUTABLE} -B "${PROJECT_SOURCE_DIR}/tests/platform/windows/fdps_reference_ending_window.py" --complete
                        "$<TARGET_FILE:fdpssdl>" "$<TARGET_FILE:fd2_field_play_input_driver>"
                        "${PROJECT_SOURCE_DIR}/build/test-artifacts/runs/fdps-original-complete-ending" "${FDPSSDL_ORIGINAL_INSTALL}"
                        "${fdps_reference_cd1}" "${fdps_reference_cd2}" "${FDPSSDL_ORIGINAL_COMPLETE_ENDING_RECORDING}")
                    set_tests_properties(fdps_original_complete_ending_window PROPERTIES
                        RUN_SERIAL TRUE TIMEOUT 665 LABELS "e2e;graphics;original-resources")
                    if(EXISTS "${FDPSSDL_ORIGINAL_COMPLETE_ENDING_RECORDING}/target-frame-clock-sequence/SHA256SUMS")
                        add_test(NAME fdps_original_final_target_sequence COMMAND ${Python3_EXECUTABLE} -B
                            "${PROJECT_SOURCE_DIR}/tests/platform/windows/fdps_reference_ending_window.py" --target-sequence
                            "$<TARGET_FILE:fdps_opening_reference_test>" "${FDPSSDL_ORIGINAL_INSTALL}"
                            "${fdps_reference_cd2}" "${FDPSSDL_ORIGINAL_COMPLETE_ENDING_RECORDING}")
                        set_tests_properties(fdps_original_final_target_sequence PROPERTIES
                            TIMEOUT 35 LABELS "original-resources")
                    else()
                        message(STATUS "FDPS original target sequence test unavailable without the native sequence recording")
                    endif()
                endif()
                if(FDPSSDL_ORIGINAL_CD2_FIELD_RECORDING)
                    add_test(NAME fdps_original_cd2_field_window COMMAND fd2_field_play_input_driver run-job 80000
                        ${Python3_EXECUTABLE} -B "${PROJECT_SOURCE_DIR}/tests/platform/windows/fdps_reference_cd2_field_window.py"
                        "$<TARGET_FILE:fdpssdl>" "$<TARGET_FILE:fd2_field_play_input_driver>"
                        "${PROJECT_SOURCE_DIR}/build/test-artifacts/runs/fdps-original-cd2-field" "${FDPSSDL_ORIGINAL_INSTALL}"
                        "${fdps_reference_cd1}" "${fdps_reference_cd2}" "${FDPSSDL_ORIGINAL_CD2_FIELD_RECORDING}")
                    set_tests_properties(fdps_original_cd2_field_window PROPERTIES
                        RUN_SERIAL TRUE TIMEOUT 95 LABELS "e2e;graphics;original-resources")
                endif()
                if(FDPSSDL_ORIGINAL_FINAL_FIELD_RECORDING)
                    add_test(NAME fdps_original_final_field_window COMMAND fd2_field_play_input_driver run-job 80000
                        ${Python3_EXECUTABLE} -B "${PROJECT_SOURCE_DIR}/tests/platform/windows/fdps_reference_final_field_window.py"
                        "$<TARGET_FILE:fdpssdl>" "$<TARGET_FILE:fd2_field_play_input_driver>"
                        "${PROJECT_SOURCE_DIR}/build/test-artifacts/runs/fdps-original-final-field" "${FDPSSDL_ORIGINAL_INSTALL}"
                        "${fdps_reference_cd1}" "${fdps_reference_cd2}" "${FDPSSDL_ORIGINAL_FINAL_FIELD_RECORDING}")
                    set_tests_properties(fdps_original_final_field_window PROPERTIES
                        RUN_SERIAL TRUE TIMEOUT 95 LABELS "e2e;graphics;original-resources")
                endif()
                foreach(event IN ITEMS 0 3 5 6 9 10 14 15 17 19 23 24 25 26 31 34 36 40)
                    if(FDPSSDL_ORIGINAL_TURN_EVENT_${event}_RECORDING)
                        set(turns all)
                        set(job_timeout 90000)
                        set(test_timeout 105)
                        if(event EQUAL 0 OR event EQUAL 5 OR event EQUAL 19 OR event EQUAL 36)
                            set(job_timeout 120000)
                            set(test_timeout 135)
                        elseif(event EQUAL 17 OR event EQUAL 26 OR event EQUAL 31 OR event EQUAL 34)
                            set(job_timeout 180000)
                            set(test_timeout 195)
                        endif()
                        if(event EQUAL 6)
                            set(turns 3 5)
                        elseif(event EQUAL 10)
                            set(turns 1 3 4 10 12)
                        elseif(event EQUAL 15)
                            set(turns 3 6 7 8 9 10 11 12 13 19)
                        elseif(event EQUAL 31)
                            set(turns 1 3 5 8 9)
                        elseif(event EQUAL 34)
                            set(turns 1 2 3 4 5 7 15)
                        elseif(event EQUAL 36)
                            set(turns 5 7 8 10 13 15)
                        endif()
                        foreach(turn IN LISTS turns)
                            if((event EQUAL 15 OR event EQUAL 31 OR event EQUAL 34) AND
                                NOT EXISTS "${FDPSSDL_ORIGINAL_TURN_EVENT_${event}_RECORDING}/turn${turn}/EVENT-ORDER-HEADER.BIN")
                                continue()
                            endif()
                            set(test "fdps_original_event${event}")
                            unset(turn_arg)
                            if(NOT turn STREQUAL "all")
                                string(APPEND test "_turn${turn}")
                                set(turn_arg "${turn}")
                            endif()
                            string(APPEND test "_window")
                            set(event_run_dir "fdps-original-event${event}")
                            if(NOT turn STREQUAL "all")
                                string(APPEND event_run_dir "-turn${turn}")
                            endif()
                            add_test(NAME ${test} COMMAND fd2_field_play_input_driver run-job ${job_timeout}
                                ${Python3_EXECUTABLE} -B "${PROJECT_SOURCE_DIR}/tests/platform/windows/fdps_reference_turn_event_window.py"
                                "$<TARGET_FILE:fdpssdl>" "$<TARGET_FILE:fd2_field_play_input_driver>"
                                "${PROJECT_SOURCE_DIR}/build/test-artifacts/runs/${event_run_dir}" "${FDPSSDL_ORIGINAL_INSTALL}"
                                "${fdps_reference_cd1}" "${fdps_reference_cd2}" "${FDPSSDL_ORIGINAL_TURN_EVENT_${event}_RECORDING}" "${event}" ${turn_arg})
                            set_tests_properties(${test} PROPERTIES
                                RUN_SERIAL TRUE TIMEOUT ${test_timeout} LABELS "e2e;graphics;original-resources")
                        endforeach()
                    endif()
                endforeach()
                if(FDPSSDL_ORIGINAL_EVENT44_READY_RECORDING)
                    add_test(NAME fdps_original_event44_ready_window COMMAND fd2_field_play_input_driver run-job 62000
                        ${Python3_EXECUTABLE} -B "${PROJECT_SOURCE_DIR}/tests/platform/windows/fdps_reference_round_ready_window.py"
                        "$<TARGET_FILE:fdpssdl>" "$<TARGET_FILE:fd2_field_play_input_driver>"
                        "${PROJECT_SOURCE_DIR}/build/test-artifacts/runs/fdps-original-event44-ready" "${FDPSSDL_ORIGINAL_INSTALL}"
                        "${fdps_reference_cd1}" "${fdps_reference_cd2}" "${FDPSSDL_ORIGINAL_EVENT44_READY_RECORDING}"
                        "$<TARGET_FILE:fdps_opening_reference_test>")
                    set_tests_properties(fdps_original_event44_ready_window PROPERTIES
                        RUN_SERIAL TRUE TIMEOUT 75 LABELS "e2e;graphics;original-resources")
                endif()
                if(FDPSSDL_ORIGINAL_FINAL_ARRIVAL_RECORDING)
                    add_test(NAME fdps_original_final_arrival_window COMMAND fd2_field_play_input_driver run-job 85000
                        ${Python3_EXECUTABLE} -B "${PROJECT_SOURCE_DIR}/tests/platform/windows/fdps_reference_arrival_window.py"
                        "$<TARGET_FILE:fdpssdl>" "$<TARGET_FILE:fd2_field_play_input_driver>"
                        "${PROJECT_SOURCE_DIR}/build/test-artifacts/runs/fdps-original-final-arrival" "${FDPSSDL_ORIGINAL_INSTALL}"
                        "${fdps_reference_cd1}" "${fdps_reference_cd2}" "${FDPSSDL_ORIGINAL_FINAL_ARRIVAL_RECORDING}")
                    set_tests_properties(fdps_original_final_arrival_window PROPERTIES
                        RUN_SERIAL TRUE TIMEOUT 100 LABELS "e2e;graphics;original-resources")
                endif()
                foreach(event IN ITEMS 7 45 46 ${fdps_reference_reinforcement_events} ${fdps_reference_map07_arrivals})
                    if(event IN_LIST fdps_reference_reinforcement_events OR event IN_LIST fdps_reference_map07_arrivals)
                        set(arrival_recordings "${FDPSSDL_ORIGINAL_ARRIVAL_REINFORCEMENT_RECORDINGS}")
                    else()
                        set(arrival_recordings "${FDPSSDL_ORIGINAL_ARRIVAL_STRATEGY_RECORDINGS}")
                    endif()
                    if(NOT arrival_recordings)
                        continue()
                    endif()
                    set(test "fdps_original_arrival_${event}_window")
                    add_test(NAME ${test} COMMAND fd2_field_play_input_driver run-job 65000
                        ${Python3_EXECUTABLE} -B "${PROJECT_SOURCE_DIR}/tests/platform/windows/fdps_reference_arrival_strategy_window.py"
                        "$<TARGET_FILE:fdpssdl>" "$<TARGET_FILE:fd2_field_play_input_driver>"
                        "${PROJECT_SOURCE_DIR}/build/test-artifacts/runs/${test}" "${FDPSSDL_ORIGINAL_INSTALL}"
                        "${fdps_reference_cd1}" "${fdps_reference_cd2}"
                        "${arrival_recordings}/arrival-event-${event}")
                    set_tests_properties(${test} PROPERTIES
                        RUN_SERIAL TRUE TIMEOUT 80 LABELS "e2e;graphics;original-resources")
                endforeach()
                foreach(event IN LISTS fdps_reference_landings)
                    set(evidence "${FDPSSDL_ORIGINAL_ARRIVAL_REINFORCEMENT_RECORDINGS}/arrival-event-${event}/native-wgc")
                    if(NOT EXISTS "${evidence}/cd-tracks.txt")
                        continue()
                    endif()
                    set(test "fdps_original_arrival_${event}_window")
                    add_test(NAME ${test} COMMAND fd2_field_play_input_driver run-job 150000
                        ${Python3_EXECUTABLE} -B "${PROJECT_SOURCE_DIR}/tests/platform/windows/fdps_reference_landing_window.py"
                        "$<TARGET_FILE:fdpssdl>" "$<TARGET_FILE:fd2_field_play_input_driver>"
                        "${PROJECT_SOURCE_DIR}/build/test-artifacts/runs/${test}" "${FDPSSDL_ORIGINAL_INSTALL}"
                        "${fdps_reference_cd1}" "${fdps_reference_cd2}" "${evidence}")
                    set_tests_properties(${test} PROPERTIES
                        RUN_SERIAL TRUE TIMEOUT 165 LABELS "e2e;graphics;original-resources")
                endforeach()
                if(FDPSSDL_ORIGINAL_ATTACK_RECORDING)
                    add_test(NAME fdps_physical_attack_window COMMAND fd2_field_play_input_driver run-job 55000
                        ${Python3_EXECUTABLE} -B "${PROJECT_SOURCE_DIR}/tests/platform/windows/fdps_reference_attack_window.py"
                        "$<TARGET_FILE:fdpssdl>" "$<TARGET_FILE:fd2_field_play_input_driver>"
                        "${CMAKE_BINARY_DIR}/test-artifacts/fdps-physical-attack"
                        "${FDPSSDL_ORIGINAL_INSTALL}" "${fdps_reference_cd1}" "${FDPSSDL_ORIGINAL_ATTACK_RECORDING}")
                    set_tests_properties(fdps_physical_attack_window PROPERTIES RUN_SERIAL TRUE TIMEOUT 70
                        LABELS "e2e;graphics;original-resources")
                    add_test(NAME fdps_short_attack_window COMMAND fd2_field_play_input_driver run-job 55000
                        ${Python3_EXECUTABLE} -B "${PROJECT_SOURCE_DIR}/tests/platform/windows/fdps_reference_attack_window.py"
                        "$<TARGET_FILE:fdpssdl>" "$<TARGET_FILE:fd2_field_play_input_driver>"
                        "${PROJECT_SOURCE_DIR}/build/test-artifacts/runs/fdps-short-attack"
                        "${FDPSSDL_ORIGINAL_INSTALL}" "${fdps_reference_cd1}" "${FDPSSDL_ORIGINAL_ATTACK_RECORDING}" --short)
                    set_tests_properties(fdps_short_attack_window PROPERTIES RUN_SERIAL TRUE TIMEOUT 70
                        LABELS "e2e;graphics;original-resources")
                endif()
            elseif(FD2SDL_REQUIRE_GUI_TESTS)
                message(FATAL_ERROR "FDPS original-game WGC comparisons require Python 3.10 or newer with Pillow.")
            else()
                message(STATUS "FDPS original-game WGC comparisons unavailable: Python 3.10 or newer with Pillow is required")
            endif()
        endif()
        if(FD_BUILD_FD2 AND FD2SDL_TEST_ORIGINAL)
            if(fd2_pillow_status EQUAL 0)
                add_test(NAME launcher_window COMMAND fd2_field_play_input_driver run-job 120000
                    ${Python3_EXECUTABLE} -B "${PROJECT_SOURCE_DIR}/tests/platform/windows/launcher_windows_test.py"
                    $<TARGET_FILE:fd2sdl> $<TARGET_FILE:fd2_field_play_input_driver>
                    "${CMAKE_BINARY_DIR}/test-artifacts/launcher")
                set_tests_properties(launcher_window PROPERTIES RUN_SERIAL TRUE TIMEOUT 140
                    LABELS "e2e;graphics;original-resources" REQUIRED_FILES "${fd2_original_files}")
            elseif(FD2SDL_REQUIRE_GUI_TESTS)
                message(FATAL_ERROR "The Windows launcher WGC test requires Python Pillow.")
            else()
                message(STATUS "Windows launcher WGC test unavailable: missing Pillow")
            endif()
            add_test(NAME field_play_input
                COMMAND ${Python3_EXECUTABLE} -B
                    ${PROJECT_SOURCE_DIR}/tests/platform/windows/field_play_input_test.py
                    --driver $<TARGET_FILE:fd2_field_play_input_driver>
                    --game $<TARGET_FILE:fd2sdl>
                    --root ${PROJECT_SOURCE_DIR}
                    --artifacts ${CMAKE_BINARY_DIR}/test-artifacts/field-play-input)
            set_tests_properties(field_play_input PROPERTIES
                TIMEOUT 180 LABELS "e2e;graphics;original-resources" RUN_SERIAL TRUE
                REQUIRED_FILES "${fd2_original_files}")
        endif()
    elseif(FD2SDL_REQUIRE_GUI_TESTS)
        message(FATAL_ERROR "Windows GUI tests require MSVC with the Windows SDK and C++/WinRT.")
    else()
        message(STATUS "Windows WGC and process-audio tests require an MSVC build.")
    endif()
endif()

if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND FD_BUILD_FD2)
    find_program(FD2SDL_XVFB_EXECUTABLE Xvfb)
    find_program(FD2SDL_XVFB_RUN_EXECUTABLE xvfb-run)
    find_program(FD2SDL_XAUTH_EXECUTABLE xauth)
    if(FD2SDL_XVFB_EXECUTABLE AND FD2SDL_XVFB_RUN_EXECUTABLE AND FD2SDL_XAUTH_EXECUTABLE)
        set(fd2_xvfb "${FD2SDL_XVFB_RUN_EXECUTABLE}" -a -s "-noreset -screen 0 1024x768x24")
        if(FD2SDL_TEST_ORIGINAL)
            find_program(FD2SDL_XDOTOOL xdotool)
            execute_process(COMMAND ${Python3_EXECUTABLE} -c "from PIL import ImageGrab, features; assert features.check_feature('xcb')"
                RESULT_VARIABLE fd2_linux_capture_status ERROR_QUIET)
        endif()
    endif()
    # 依赖齐备时另注册 Xvfb/XTest 回归，发送真实按键而不调用 field_game API。
    find_package(X11 QUIET)
    if(X11_FOUND AND X11_Xtst_FOUND AND fd2_xvfb)
        add_executable(fd2_native_window_test tests/platform/linux/native_window_test.c src/fd2/input.c)
        target_link_libraries(fd2_native_window_test PRIVATE X11::Xtst ${FD2SDL_SDL3_TARGET})
        add_test(NAME native_window COMMAND ${fd2_xvfb} ${CMAKE_COMMAND} -E env
            SDL_VIDEODRIVER=x11 $<TARGET_FILE:fd2_native_window_test>)
        set_tests_properties(native_window PROPERTIES TIMEOUT 20 LABELS graphics RUN_SERIAL TRUE)
        if(FD2SDL_TEST_ORIGINAL)
            if(FD2SDL_XDOTOOL AND fd2_linux_capture_status EQUAL 0)
                add_test(NAME launcher_window COMMAND ${fd2_xvfb}
                    ${Python3_EXECUTABLE} -B "${PROJECT_SOURCE_DIR}/tests/platform/linux/launcher_window.py"
                    $<TARGET_FILE:fd2sdl> "${PROJECT_SOURCE_DIR}/original_game"
                    "${CMAKE_BINARY_DIR}/test-artifacts/launcher" "${FD2SDL_XDOTOOL}")
                set_tests_properties(launcher_window PROPERTIES TIMEOUT 90 RUN_SERIAL TRUE
                    LABELS "e2e;graphics;original-resources" REQUIRED_FILES "${fd2_original_files}")
            elseif(FD2SDL_REQUIRE_GUI_TESTS)
                message(FATAL_ERROR "Linux launcher window test requires xdotool and Pillow with XCB.")
            else()
                message(STATUS "Linux launcher window test unavailable: missing xdotool or Pillow with XCB")
            endif()
            add_executable(fd2_field_play_input_driver tests/platform/linux/field_play_input_driver.c)
            target_link_libraries(fd2_field_play_input_driver PRIVATE X11::Xtst)
            add_test(NAME field_play_input COMMAND ${fd2_xvfb} ${Python3_EXECUTABLE} -B
                "${PROJECT_SOURCE_DIR}/tests/platform/linux/field_play_input.py"
                $<TARGET_FILE:fd2_field_play_input_driver> $<TARGET_FILE:fd2sdl>
                "${PROJECT_SOURCE_DIR}" "${CMAKE_BINARY_DIR}/test-artifacts/field-play-input")
            set_tests_properties(field_play_input PROPERTIES TIMEOUT 120
                LABELS "e2e;graphics;original-resources" RUN_SERIAL TRUE
                REQUIRED_FILES "${fd2_original_files}")
        endif()
    elseif(FD2SDL_REQUIRE_GUI_TESTS)
        message(FATAL_ERROR "Linux GUI tests require X11, XTest, xvfb-run and xauth.")
    else()
        message(STATUS "Linux GUI tests not registered: install X11, XTest, xvfb-run and xauth.")
    endif()
endif()
