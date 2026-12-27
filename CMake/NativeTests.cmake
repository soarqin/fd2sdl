if(WIN32)
    add_library(fd_process_job STATIC tests/platform/windows/process_job.c)
    target_link_libraries(fd_process_job PUBLIC user32)
    # 仅Win32宏桩，不创建窗口或依赖Python/WGC/SDL。
    add_executable(fd2_field_play_input_driver_focus_test
        tests/platform/windows/field_play_input_driver_focus_test.c)
    target_link_libraries(fd2_field_play_input_driver_focus_test PRIVATE fd_process_job shell32)
    add_test(NAME field_play_input_driver_focus COMMAND fd2_field_play_input_driver_focus_test)
    set_tests_properties(field_play_input_driver_focus PROPERTIES TIMEOUT 30)
    if(MSVC)
        add_executable(fd_windows_job tests/platform/windows/job_main.c)
        target_link_libraries(fd_windows_job PRIVATE fd_process_job)
        if(FD_ENABLE_GUI_TESTS)
            add_executable(fd2_field_play_input_driver
                tests/platform/windows/field_play_input_driver.c tests/platform/windows/window_capture.cpp)
            target_link_libraries(fd2_field_play_input_driver PRIVATE fd_process_job)
            add_executable(fd2_window_capture_series_test tests/platform/windows/window_capture_series_test.cpp)
            foreach(target IN ITEMS fd2_field_play_input_driver fd2_window_capture_series_test)
                set_target_properties(${target} PROPERTIES CXX_STANDARD 17)
                target_link_libraries(${target} PRIVATE user32 d3d11 dxgi windowsapp dwmapi windowscodecs ole32 shell32)
            endforeach()
            target_compile_definitions(fd2_window_capture_series_test PRIVATE
                _WIN32_WINNT=0x0A00 NTDDI_VERSION=0x0A00000A)
            add_test(NAME window_capture_series COMMAND fd2_window_capture_series_test)
            set_tests_properties(window_capture_series PROPERTIES TIMEOUT 30 LABELS "process;evidence")
        endif()
        add_executable(fd2_process_audio_capture tests/platform/windows/process_audio_capture_win.cpp)
        target_link_libraries(fd2_process_audio_capture PRIVATE mmdevapi ole32 uuid)
        target_link_options(fd2_process_audio_capture PRIVATE
            /SUBSYSTEM:WINDOWS /ENTRY:wmainCRTStartup)
        add_executable(fd2_process_audio_capture_test tests/platform/windows/process_audio_capture_test.cpp)
        target_compile_options(fd2_process_audio_capture PRIVATE /W4)
        foreach(fd2_test IN ITEMS fd2_process_audio_capture fd2_process_audio_capture_test)
            set_target_properties(${fd2_test} PROPERTIES CXX_STANDARD 17)
            target_compile_definitions(${fd2_test} PRIVATE
                _WIN32_WINNT=0x0A00 NTDDI_VERSION=0x0A00000A)
        endforeach()
        target_link_libraries(fd2_process_audio_capture_test PRIVATE mmdevapi ole32 uuid)
        add_test(NAME process_audio_capture COMMAND fd2_process_audio_capture_test)
        set_tests_properties(process_audio_capture PROPERTIES TIMEOUT 30 LABELS "process;evidence")
        add_test(NAME graphics_job
            COMMAND ${Python3_EXECUTABLE} -B
                ${PROJECT_SOURCE_DIR}/tests/platform/windows/field_play_job_test.py
                --driver $<TARGET_FILE:fd_windows_job>
                --artifacts ${PROJECT_SOURCE_DIR}/build/test-artifacts/runs/graphics-job)
        set_tests_properties(graphics_job PROPERTIES
            TIMEOUT 60 LABELS "integration;process" RUN_SERIAL TRUE)
        if((FD_BUILD_FDPS AND FDPSSDL_TEST_ORIGINAL) OR (FD_BUILD_FD2 AND FD2SDL_TEST_ORIGINAL))
            execute_process(COMMAND ${Python3_EXECUTABLE} -c "import PIL"
                RESULT_VARIABLE fd2_pillow_status ERROR_QUIET)
        endif()
        if(FD_BUILD_FDPS AND FDPSSDL_TEST_ORIGINAL AND fd2_pillow_status EQUAL 0 AND
           Python3_VERSION VERSION_GREATER_EQUAL "3.10" AND FDPSSDL_ORIGINAL_COMPLETE_ENDING_RECORDING AND
           EXISTS "${FDPSSDL_ORIGINAL_COMPLETE_ENDING_RECORDING}/target-frame-clock-sequence/SHA256SUMS")
            add_test(NAME fdps_original_final_target_sequence COMMAND ${Python3_EXECUTABLE} -B
                "${PROJECT_SOURCE_DIR}/tests/platform/windows/fdps_reference_ending_window.py" --target-sequence
                "$<TARGET_FILE:fdps_opening_reference_test>" "${FDPSSDL_ORIGINAL_INSTALL}"
                "${fdps_reference_cd2}" "${FDPSSDL_ORIGINAL_COMPLETE_ENDING_RECORDING}")
            set_tests_properties(fdps_original_final_target_sequence PROPERTIES
                TIMEOUT 35 LABELS "original-resources")
        endif()
        if(FD_ENABLE_GUI_TESTS AND FD_BUILD_FDPS AND FDPSSDL_TEST_ORIGINAL)
            set(FDPSSDL_ORIGINAL_TITLE_SAVE_RECORDING "${fdps_prologue_root}/title-with-save"
                CACHE PATH "Original title after cancelling the FDPS manual load window")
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
                foreach(stage_case IN ITEMS 1 2 3 4 5 6 8 9 10 11 12 13 14 15 16 18 19 20 21 21_no_reward 22 22_no_trade 23 24 24_member 25 25_member 27 28)
                    string(REGEX MATCH "^[0-9]+" stage "${stage_case}")
                    set(prefix FDPSSDL_ORIGINAL_STAGE${stage})
                    set(recording_name "stage${stage}")
                    set(strike_save "FDE.SAV")
                    set(handoff_suffix "-handoff")
                    set(victory_suffix "-victory-dialogue")
                    if(stage EQUAL 21)
                        set(strike_save "reward.SAV")
                        if(stage_case STREQUAL "21_no_reward")
                            set(prefix FDPSSDL_ORIGINAL_STAGE21_NO_REWARD)
                            set(strike_save "no-reward.SAV")
                            set(handoff_suffix "-handoff-no-reward")
                            set(victory_suffix "-victory-dialogue-no-reward")
                        endif()
                    elseif(stage EQUAL 22)
                        set(strike_save "trade.SAV")
                        if(stage_case STREQUAL "22_no_trade")
                            set(prefix FDPSSDL_ORIGINAL_STAGE22_NO_TRADE)
                            set(strike_save "no-trade.SAV")
                            set(handoff_suffix "-handoff-no-trade")
                            set(victory_suffix "-victory-dialogue-no-trade")
                        endif()
                    endif()
                    if(stage EQUAL 2 OR stage EQUAL 5 OR stage EQUAL 12)
                        set(strike_save "unit2.SAV")
                    endif()
                    if(stage EQUAL 13)
                        set(strike_save "handoff.SAV")
                    endif()
                    if(stage EQUAL 15)
                        set(strike_save "from-stage14.SAV")
                    endif()
                    if(stage EQUAL 18)
                        set(strike_save "from-ordinary.SAV")
                    endif()
                    if(stage EQUAL 19 OR stage EQUAL 20 OR stage EQUAL 28)
                        math(EXPR previous "${stage} - 1")
                        set(strike_save "from-stage${previous}.SAV")
                    endif()
                    if(stage EQUAL 5 OR stage EQUAL 12)
                        # 原班队员 2 完成最后一击时不会升级，下一关的 HP 和存档可精确比较。
                        set(prefix FDPSSDL_ORIGINAL_STAGE${stage}_MEMBER)
                        set(recording_name "stage${stage}-member")
                    endif()
                    if(stage_case MATCHES "_member$")
                        set(prefix FDPSSDL_ORIGINAL_STAGE${stage}_MEMBER)
                        set(recording_name "stage${stage}-member")
                        set(strike_save "member5.SAV")
                    endif()
                    set(fixture "${PROJECT_SOURCE_DIR}/build/test-artifacts/fdps-native-dispatch/stage${stage}-last-strike/${strike_save}")
                    if(stage EQUAL 9)
                        set(fixture "${FDPSSDL_ORIGINAL_STAGE9_ENTRY_SAVE}")
                    endif()
                    set(${prefix}_VICTORY_SAVE "${fixture}" CACHE FILEPATH "Original-format save before the stage ${stage} victory")
                    set(${prefix}_VICTORY_RECORDING "${fdps_prologue_root}/${recording_name}${victory_suffix}"
                        CACHE PATH "Original stage ${stage} victory dialogue and animation frames")
                    set(${prefix}_HANDOFF_RECORDING "${fdps_prologue_root}/${recording_name}${handoff_suffix}"
                        CACHE PATH "Original stage ${stage} victory, village, following chapter and first-turn save")
                    set(recordings "")
                    foreach(kind IN ITEMS VICTORY HANDOFF)
                        set(directory "${${prefix}_${kind}_RECORDING}")
                        if(kind STREQUAL "HANDOFF" AND (stage EQUAL 20 OR stage EQUAL 22 OR stage_case STREQUAL "21_no_reward") AND
                           directory STREQUAL "${fdps_prologue_root}/${recording_name}${handoff_suffix}" AND
                           "${${prefix}_VICTORY_RECORDING}" STREQUAL "${fdps_prologue_root}/${recording_name}${victory_suffix}" AND
                           EXISTS "${directory}-terrain/SHA256SUMS")
                            # 带时钟的完整实跑已经包含击倒、胜利和战后画面。
                            set(recordings "")
                            set(directory "${directory}-terrain")
                        endif()
                        if(EXISTS "${directory}/SHA256SUMS")
                            list(APPEND recordings "${directory}")
                        endif()
                    endforeach()
                    if(stage EQUAL 13 AND (NOT EXISTS "${${prefix}_HANDOFF_RECORDING}/SHA256SUMS" OR
                       NOT EXISTS "${${prefix}_HANDOFF_RECORDING}/../stage13-script-turn/SHA256SUMS"))
                        message(STATUS "Stage 13 window test requires the handoff and ICON14 action recordings")
                        continue()
                    endif()
                    if(EXISTS "${${prefix}_VICTORY_SAVE}" AND recordings)
                        set(test fdps_original_stage${stage_case}_victory_window)
                        set(timeout 340)
                        if(stage EQUAL 8 OR stage EQUAL 12 OR stage EQUAL 16 OR stage EQUAL 18 OR stage EQUAL 20 OR stage EQUAL 21 OR stage EQUAL 22 OR stage EQUAL 23 OR stage EQUAL 24)
                            set(timeout 600)
                        endif()
                        math(EXPR job_ms "(${timeout} - 15) * 1000")
                        add_test(NAME ${test} COMMAND fd2_field_play_input_driver run-job ${job_ms}
                            ${Python3_EXECUTABLE} -B "${PROJECT_SOURCE_DIR}/tests/platform/windows/fdps_reference_stage1_window.py"
                            "$<TARGET_FILE:fdpssdl>" "$<TARGET_FILE:fd2_field_play_input_driver>"
                            "${PROJECT_SOURCE_DIR}/build/test-artifacts/runs/fdps-stage${stage}" "${FDPSSDL_ORIGINAL_INSTALL}"
                            "${fdps_reference_cd1}" "${fdps_reference_cd2}" "${${prefix}_VICTORY_SAVE}" ${recordings})
                        set_tests_properties(${test} PROPERTIES RUN_SERIAL TRUE TIMEOUT ${timeout} LABELS "e2e;graphics;original-resources")
                    endif()
                endforeach()
                set(player_chest_fixture "${fdps_prologue_root}/stage1-handoff/stage2.SAV")
                foreach(answer IN ITEMS yes refuse save-yes save-refuse save-escape)
                    set(reference "${fdps_prologue_root}/stage2-player-chest-${answer}")
                    if(EXISTS "${player_chest_fixture}" AND EXISTS "${reference}/SHA256SUMS")
                        string(REPLACE "-" "_" label "${answer}")
                        set(test fdps_original_player_chest_${label}_window)
                        set(timeout 95)
                        if(answer MATCHES "^save-")
                            set(timeout 190)
                        endif()
                        math(EXPR job_ms "(${timeout} - 15) * 1000")
                        add_test(NAME ${test} COMMAND fd2_field_play_input_driver run-job ${job_ms}
                            ${Python3_EXECUTABLE} -B "${PROJECT_SOURCE_DIR}/tests/platform/windows/fdps_reference_player_chest_window.py"
                            "$<TARGET_FILE:fdpssdl>" "$<TARGET_FILE:fd2_field_play_input_driver>"
                            "${PROJECT_SOURCE_DIR}/build/test-artifacts/runs/fdps-player-chest" "${FDPSSDL_ORIGINAL_INSTALL}"
                            "${fdps_reference_cd1}" "${fdps_reference_cd2}" "${player_chest_fixture}" "${reference}")
                        set_tests_properties(${test} PROPERTIES RUN_SERIAL TRUE TIMEOUT ${timeout} LABELS "e2e;graphics;original-resources")
                    endif()
                endforeach()
                set(inventory_save "${FDPSSDL_ORIGINAL_FIELD_SAVE_RECORDING}/round3.SAV")
                foreach(items IN ITEMS mp stat-items targeting reusable story-a story-b story-c special-aim damage-a damage-b damage-c damage-d damage-e quake-rays)
                    string(REPLACE "-" "_" label "${items}")
                    set(reference "${fdps_prologue_root}/field-${items}")
                    if(EXISTS "${reference}/SHA256SUMS" AND EXISTS "${reference}/fixture.sav")
                        set(test fdps_original_field_${label}_window)
                        add_test(NAME ${test} COMMAND fd2_field_play_input_driver run-job 220000
                            ${Python3_EXECUTABLE} -B "${PROJECT_SOURCE_DIR}/tests/platform/windows/fdps_reference_field_item_window.py"
                            "$<TARGET_FILE:fdpssdl>" "$<TARGET_FILE:fd2_field_play_input_driver>"
                            "${PROJECT_SOURCE_DIR}/build/test-artifacts/runs/fdps-field-${items}" "${FDPSSDL_ORIGINAL_INSTALL}"
                            "${fdps_reference_cd1}" "${fdps_reference_cd2}" "${reference}")
                        set_tests_properties(${test} PROPERTIES RUN_SERIAL TRUE TIMEOUT 235 LABELS "e2e;graphics;original-resources")
                    endif()
                endforeach()
                foreach(panel IN ITEMS settings information)
                    set(reference "${fdps_prologue_root}/field-${panel}")
                    if(EXISTS "${reference}/SHA256SUMS" AND EXISTS "${inventory_save}")
                        set(test fdps_original_field_${panel}_window)
                        add_test(NAME ${test} COMMAND fd2_field_play_input_driver run-job 190000
                            ${Python3_EXECUTABLE} -B "${PROJECT_SOURCE_DIR}/tests/platform/windows/fdps_reference_settings_window.py"
                            "${panel}" "$<TARGET_FILE:fdpssdl>" "$<TARGET_FILE:fd2_field_play_input_driver>"
                            "${PROJECT_SOURCE_DIR}/build/test-artifacts/runs/fdps-field-${panel}" "${FDPSSDL_ORIGINAL_INSTALL}"
                            "${fdps_reference_cd1}" "${fdps_reference_cd2}" "${inventory_save}" "${reference}")
                        set_tests_properties(${test} PROPERTIES RUN_SERIAL TRUE TIMEOUT 200 LABELS "e2e;graphics;original-resources")
                    endif()
                endforeach()
                foreach(case IN ITEMS chest mode11 mode11-right revival quake spell13-map spell13-duel)
                    set(reference "${fdps_prologue_root}/field-ai-${case}")
                    if(EXISTS "${reference}/SHA256SUMS" AND (NOT case STREQUAL "quake" OR EXISTS "${reference}-alternate/SHA256SUMS"))
                        string(REPLACE "-" "_" test "fdps_original_field_ai_${case}_window")
                        add_test(NAME ${test} COMMAND fd2_field_play_input_driver run-job 165000
                            ${Python3_EXECUTABLE} -B "${PROJECT_SOURCE_DIR}/tests/platform/windows/fdps_reference_ai_round_window.py"
                            "$<TARGET_FILE:fdpssdl>" "$<TARGET_FILE:fd2_field_play_input_driver>"
                            "${PROJECT_SOURCE_DIR}/build/test-artifacts/runs/fdps-ai-${case}" "${FDPSSDL_ORIGINAL_INSTALL}"
                            "${fdps_reference_cd1}" "${fdps_reference_cd2}" "${reference}")
                        set_tests_properties(${test} PROPERTIES RUN_SERIAL TRUE TIMEOUT 175 LABELS "e2e;graphics;original-resources")
                    endif()
                endforeach()
                set(short_attack_reference "${fdps_prologue_root}/field-ai-short-physical")
                if(EXISTS "${short_attack_reference}/SHA256SUMS")
                    add_test(NAME fdps_original_field_ai_short_attack_window COMMAND fd2_field_play_input_driver run-job 120000
                        ${Python3_EXECUTABLE} -B "${PROJECT_SOURCE_DIR}/tests/platform/windows/fdps_reference_short_ai_attack_window.py"
                        "$<TARGET_FILE:fdpssdl>" "$<TARGET_FILE:fd2_field_play_input_driver>"
                        "${PROJECT_SOURCE_DIR}/build/test-artifacts/runs/fdps-ai-short-attack" "${FDPSSDL_ORIGINAL_INSTALL}"
                        "${fdps_reference_cd1}" "${fdps_reference_cd2}" "${short_attack_reference}")
                    set_tests_properties(fdps_original_field_ai_short_attack_window PROPERTIES RUN_SERIAL TRUE TIMEOUT 135
                        LABELS "e2e;graphics;original-resources")
                endif()
                foreach(variant IN ITEMS quake quake11)
                    set(reference "${fdps_prologue_root}/field-player-${variant}")
                    if(EXISTS "${reference}/SHA256SUMS")
                        set(test fdps_original_field_player_${variant}_window)
                        add_test(NAME ${test} COMMAND fd2_field_play_input_driver run-job 165000
                            ${Python3_EXECUTABLE} -B "${PROJECT_SOURCE_DIR}/tests/platform/windows/fdps_reference_player_quake_window.py"
                            "$<TARGET_FILE:fdpssdl>" "$<TARGET_FILE:fd2_field_play_input_driver>"
                            "${PROJECT_SOURCE_DIR}/build/test-artifacts/runs/fdps-field-player-${variant}" "${FDPSSDL_ORIGINAL_INSTALL}"
                            "${fdps_reference_cd1}" "${fdps_reference_cd2}" "${reference}")
                        set_tests_properties(${test} PROPERTIES RUN_SERIAL TRUE TIMEOUT 175 LABELS "e2e;graphics;original-resources")
                    endif()
                endforeach()
                foreach(spell IN ITEMS 20 21 26 27 28 29 30 31 31-ray 33 34 35 36 38 39)
                    set(reference "${fdps_prologue_root}/field-spell${spell}")
                    if(spell STREQUAL "20" AND EXISTS "${reference}-render-clock/SHA256SUMS")
                        set(reference "${reference}-render-clock")
                    elseif(spell STREQUAL "33" AND EXISTS "${reference}-clock/SHA256SUMS")
                        set(reference "${reference}-clock")
                    elseif(spell MATCHES "^(20|21)$" AND EXISTS "${reference}-effect-clock/SHA256SUMS")
                        set(reference "${reference}-effect-clock")
                    endif()
                    if(EXISTS "${reference}/SHA256SUMS")
                        set(test fdps_original_field_spell${spell}_window)
                        set(spell_timeout 135)
                        if(spell STREQUAL "20")
                            set(spell_timeout 160)
                        endif()
                        add_test(NAME ${test} COMMAND fd2_field_play_input_driver run-job ${spell_timeout}000
                            ${Python3_EXECUTABLE} -B "${PROJECT_SOURCE_DIR}/tests/platform/windows/fdps_reference_party_spell_window.py"
                            "$<TARGET_FILE:fdpssdl>" "$<TARGET_FILE:fd2_field_play_input_driver>"
                            "${PROJECT_SOURCE_DIR}/build/test-artifacts/runs/fdps-field-spell${spell}" "${FDPSSDL_ORIGINAL_INSTALL}"
                            "${fdps_reference_cd1}" "${fdps_reference_cd2}" "${reference}")
                        math(EXPR spell_outer_timeout "${spell_timeout}+10")
                        set_tests_properties(${test} PROPERTIES RUN_SERIAL TRUE TIMEOUT ${spell_outer_timeout} LABELS "e2e;graphics;original-resources")
                    endif()
                endforeach()
                foreach(inspect IN ITEMS field-unit-inspect field-unit-exclusions field-overview)
                    set(reference "${fdps_prologue_root}/${inspect}")
                    set(inspect_save "${fdps_prologue_root}/stage21-handoff/stage22.SAV")
                    if(inspect STREQUAL "field-unit-inspect")
                        set(inspect_save "${inventory_save}")
                    endif()
                    if(EXISTS "${reference}/SHA256SUMS" AND EXISTS "${inspect_save}")
                        string(REPLACE "-" "_" test "fdps_original_${inspect}_window")
                        add_test(NAME ${test} COMMAND fd2_field_play_input_driver run-job 360000
                            ${Python3_EXECUTABLE} -B "${PROJECT_SOURCE_DIR}/tests/platform/windows/fdps_reference_unit_inspect_window.py"
                            "$<TARGET_FILE:fdpssdl>" "$<TARGET_FILE:fd2_field_play_input_driver>"
                            "${PROJECT_SOURCE_DIR}/build/test-artifacts/runs/fdps-${inspect}" "${FDPSSDL_ORIGINAL_INSTALL}"
                            "${fdps_reference_cd1}" "${fdps_reference_cd2}" "${inspect_save}" "${reference}")
                        set_tests_properties(${test} PROPERTIES RUN_SERIAL TRUE TIMEOUT 375 LABELS "e2e;graphics;original-resources")
                    endif()
                endforeach()
                foreach(command IN ITEMS discard equip give)
                    set(reference "${fdps_prologue_root}/field-${command}")
                    if(EXISTS "${reference}/SHA256SUMS" AND EXISTS "${inventory_save}")
                        set(test fdps_original_field_${command}_window)
                        set(inventory_timeout 360)
                        if(command STREQUAL "give")
                            set(inventory_timeout 720)
                        endif()
                        math(EXPR inventory_outer_timeout "${inventory_timeout}+15")
                        add_test(NAME ${test} COMMAND fd2_field_play_input_driver run-job ${inventory_timeout}000
                            ${Python3_EXECUTABLE} -B "${PROJECT_SOURCE_DIR}/tests/platform/windows/fdps_reference_inventory_window.py"
                            "$<TARGET_FILE:fdpssdl>" "$<TARGET_FILE:fd2_field_play_input_driver>"
                            "${PROJECT_SOURCE_DIR}/build/test-artifacts/runs/fdps-field-${command}" "${FDPSSDL_ORIGINAL_INSTALL}"
                            "${fdps_reference_cd1}" "${fdps_reference_cd2}" "${inventory_save}" "${reference}")
                        set_tests_properties(${test} PROPERTIES RUN_SERIAL TRUE TIMEOUT ${inventory_outer_timeout} LABELS "e2e;graphics;original-resources")
                    endif()
                endforeach()
                if(EXISTS "${FDPSSDL_ORIGINAL_STAGE7_RESCUE_SAVE}" AND EXISTS "${FDPSSDL_ORIGINAL_STAGE7_RESCUE_RECORDING}/SHA256SUMS")
                    add_test(NAME fdps_original_stage7_rescue_window COMMAND fd2_field_play_input_driver run-job 485000
                        ${Python3_EXECUTABLE} -B "${PROJECT_SOURCE_DIR}/tests/platform/windows/fdps_reference_stage7_window.py"
                        "$<TARGET_FILE:fdpssdl>" "$<TARGET_FILE:fd2_field_play_input_driver>"
                        "${PROJECT_SOURCE_DIR}/build/test-artifacts/runs/fdps-stage7" "${FDPSSDL_ORIGINAL_INSTALL}"
                        "${fdps_reference_cd1}" "${fdps_reference_cd2}" "${FDPSSDL_ORIGINAL_STAGE7_RESCUE_SAVE}"
                        "${FDPSSDL_ORIGINAL_STAGE7_RESCUE_RECORDING}")
                    set_tests_properties(fdps_original_stage7_rescue_window PROPERTIES RUN_SERIAL TRUE TIMEOUT 500 LABELS "e2e;graphics;original-resources")
                endif()
                foreach(duel IN ITEMS 14-accept 14-decline 14-reward 14-full 14-loss 18-accept 18-decline 18-reward 18-loss 23-accept 23-decline 23-reward 23-loss)
                    string(REPLACE "-" ";" parts "${duel}")
                    list(GET parts 0 stage)
                    list(GET parts 1 answer)
                    if(stage EQUAL 23 AND (answer STREQUAL "accept" OR answer STREQUAL "decline"))
                        set(fixture "${PROJECT_SOURCE_DIR}/build/test-artifacts/fdps-native-dispatch/stage23-last-strike/deployed.SAV")
                        set(directory "${fdps_prologue_root}/stage23-duel-${answer}")
                    elseif(stage EQUAL 18 AND (answer STREQUAL "accept" OR answer STREQUAL "decline"))
                        set(variant "deployed-ordinary")
                        if(answer STREQUAL "decline")
                            set(variant "offer-special")
                        endif()
                        set(fixture "${PROJECT_SOURCE_DIR}/build/test-artifacts/fdps-native-dispatch/stage18-last-strike/${variant}.SAV")
                        set(directory "${fdps_prologue_root}/stage18-duel-${answer}")
                    elseif(answer STREQUAL "accept" OR answer STREQUAL "decline")
                        set(fixture "${FDPSSDL_ORIGINAL_STAGE14_DUEL_SAVE}")
                        set(directory "${fdps_prologue_root}/stage14-duel-${answer}")
                    else()
                        set(variant "${answer}")
                        if(answer STREQUAL "loss")
                            set(variant "loss-counter")
                        endif()
                        if(stage EQUAL 18 OR stage EQUAL 23)
                            set(fixture "${PROJECT_SOURCE_DIR}/build/test-artifacts/fdps-native-dispatch/stage${stage}-duel-field/${variant}/FDE.SAV")
                        else()
                            set(fixture "${FDPSSDL_ORIGINAL_STAGE14_DUEL_FIELD}/${variant}/FDE.SAV")
                        endif()
                        set(directory "${fdps_prologue_root}/stage${stage}-duel-result-${variant}")
                    endif()
                    if(EXISTS "${fixture}" AND EXISTS "${directory}/SHA256SUMS")
                        set(test fdps_original_stage${stage}_duel_${answer}_window)
                        add_test(NAME ${test} COMMAND fd2_field_play_input_driver run-job 210000
                            ${Python3_EXECUTABLE} -B "${PROJECT_SOURCE_DIR}/tests/platform/windows/fdps_reference_stage1_window.py"
                            "$<TARGET_FILE:fdpssdl>" "$<TARGET_FILE:fd2_field_play_input_driver>"
                            "${PROJECT_SOURCE_DIR}/build/test-artifacts/runs/fdps-stage${stage}" "${FDPSSDL_ORIGINAL_INSTALL}"
                            "${fdps_reference_cd1}" "${fdps_reference_cd2}" "${fixture}" "${directory}")
                        set_tests_properties(${test} PROPERTIES RUN_SERIAL TRUE TIMEOUT 225 LABELS "e2e;graphics;original-resources")
                    endif()
                endforeach()
                foreach(room IN ITEMS 2 3)
                    set(directory "${fdps_prologue_root}/stage10-handoff-room${room}")
                    if(EXISTS "${FDPSSDL_ORIGINAL_STAGE10_VICTORY_SAVE}" AND EXISTS "${directory}/SHA256SUMS")
                        set(test fdps_original_stage10_room${room}_window)
                        set(recordings "${directory}")
                        if(EXISTS "${FDPSSDL_ORIGINAL_STAGE10_HANDOFF_RECORDING}/SHA256SUMS")
                            # 问房之前三路使用同档和同一套战斗输入。共用原版实录中的选敌姿态。
                            list(PREPEND recordings "${FDPSSDL_ORIGINAL_STAGE10_HANDOFF_RECORDING}")
                        endif()
                        add_test(NAME ${test} COMMAND fd2_field_play_input_driver run-job 325000
                            ${Python3_EXECUTABLE} -B "${PROJECT_SOURCE_DIR}/tests/platform/windows/fdps_reference_stage1_window.py"
                            "$<TARGET_FILE:fdpssdl>" "$<TARGET_FILE:fd2_field_play_input_driver>"
                            "${PROJECT_SOURCE_DIR}/build/test-artifacts/runs/fdps-stage10" "${FDPSSDL_ORIGINAL_INSTALL}"
                            "${fdps_reference_cd1}" "${fdps_reference_cd2}" "${FDPSSDL_ORIGINAL_STAGE10_VICTORY_SAVE}" ${recordings})
                        set_tests_properties(${test} PROPERTIES RUN_SERIAL TRUE TIMEOUT 340 LABELS "e2e;graphics;original-resources")
                    endif()
                endforeach()
                set(FDPSSDL_ORIGINAL_STAGE17_SPECIAL_SAVE "${PROJECT_SOURCE_DIR}/build/test-artifacts/fdps-native-dispatch/stage17-special/FDE.SAV"
                    CACHE FILEPATH "Original-format stage 17 save prepared for the hidden victory")
                foreach(route IN ITEMS ordinary special)
                    string(TOUPPER "${route}" route_var)
                    set(FDPSSDL_ORIGINAL_STAGE17_${route_var}_RECORDING "${fdps_prologue_root}/stage17-handoff-${route}"
                        CACHE PATH "Local DOSBox-X stage 17 ${route} victory and CD2 handoff")
                    set(recording "${FDPSSDL_ORIGINAL_STAGE17_${route_var}_RECORDING}")
                    set(fixture "${FDPSSDL_ORIGINAL_TURN_EVENT_25_RECORDING}/turn13/dos/FDE.SAV")
                    if(route STREQUAL "special")
                        set(fixture "${FDPSSDL_ORIGINAL_STAGE17_SPECIAL_SAVE}")
                    endif()
                    if(EXISTS "${recording}/SHA256SUMS" AND EXISTS "${fixture}")
                        set(test "fdps_original_stage17_${route}_window")
                        add_test(NAME ${test} COMMAND fd2_field_play_input_driver run-job 310000
                            ${Python3_EXECUTABLE} -B "${PROJECT_SOURCE_DIR}/tests/platform/windows/fdps_reference_stage17_window.py"
                            "$<TARGET_FILE:fdpssdl>" "$<TARGET_FILE:fd2_field_play_input_driver>"
                            "${PROJECT_SOURCE_DIR}/build/test-artifacts/runs/fdps-stage17" "${FDPSSDL_ORIGINAL_INSTALL}"
                            "${fdps_reference_cd1}" "${fdps_reference_cd2}" "${fixture}" "${recording}" "$<TARGET_FILE:fdps_resume_test>")
                        set_tests_properties(${test} PROPERTIES RUN_SERIAL TRUE TIMEOUT 325 LABELS "e2e;graphics;original-resources")
                    endif()
                endforeach()
                if(FDPSSDL_ORIGINAL_OPENING_RECORDING)
                    add_test(NAME fdps_original_opening_window COMMAND fd2_field_play_input_driver run-job 390000
                        ${Python3_EXECUTABLE} -B "${PROJECT_SOURCE_DIR}/tests/platform/windows/fdps_reference_opening_window.py"
                        "$<TARGET_FILE:fdpssdl>" "$<TARGET_FILE:fd2_field_play_input_driver>"
                        "${PROJECT_SOURCE_DIR}/build/test-artifacts/runs/fdps-original-opening" "${FDPSSDL_ORIGINAL_INSTALL}"
                        "${fdps_reference_cd1}" "${fdps_reference_cd2}" "${FDPSSDL_ORIGINAL_OPENING_RECORDING}"
                        "${FDPSSDL_ORIGINAL_OPENING_PAGES}")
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
                        "${fdps_reference_cd1}" "${fdps_reference_cd2}" "${FDPSSDL_ORIGINAL_FIRST_VICTORY_RECORDING}"
                        "${FDPSSDL_ORIGINAL_FIRST_VICTORY_PAGES}")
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
                    set(ending_page24_args "")
                    if(EXISTS "${FDPSSDL_ORIGINAL_COMPLETE_ENDING_RECORDING}/page24-phases/SHA256SUMS")
                        list(APPEND ending_page24_args "${FDPSSDL_ORIGINAL_COMPLETE_ENDING_RECORDING}/page24-phases")
                    endif()
                    add_test(NAME fdps_original_ending_window COMMAND fd2_field_play_input_driver run-job 240000
                        ${Python3_EXECUTABLE} -B "${PROJECT_SOURCE_DIR}/tests/platform/windows/fdps_reference_ending_window.py"
                        "$<TARGET_FILE:fdpssdl>" "$<TARGET_FILE:fd2_field_play_input_driver>"
                        "${PROJECT_SOURCE_DIR}/build/test-artifacts/runs/fdps-original-ending" "${FDPSSDL_ORIGINAL_INSTALL}"
                        "${fdps_reference_cd1}" "${fdps_reference_cd2}" "${FDPSSDL_ORIGINAL_ENDING_RECORDING}" ${ending_page24_args})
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
                    if(EXISTS "${FDPSSDL_ORIGINAL_MANUAL_LOAD_RECORDING}/SHA256SUMS" AND
                       EXISTS "${FDPSSDL_ORIGINAL_TITLE_SAVE_RECORDING}/SHA256SUMS" AND
                       EXISTS "${FDPSSDL_ORIGINAL_FIELD_SAVE_RECORDING}/SHA256SUMS")
                        set(fdps_manual_inputs "${FDPSSDL_ORIGINAL_INSTALL}" "${fdps_reference_cd1}" "${fdps_reference_cd2}"
                            "${FDPSSDL_ORIGINAL_ATTACK_RECORDING}" "${FDPSSDL_ORIGINAL_FIELD_SAVE_RECORDING}"
                            "${FDPSSDL_ORIGINAL_MANUAL_LOAD_RECORDING}" "${FDPSSDL_ORIGINAL_TITLE_SAVE_RECORDING}")
                        add_test(NAME fdps_original_manual_load_window COMMAND fd2_field_play_input_driver run-job 160000
                            ${Python3_EXECUTABLE} -B "${PROJECT_SOURCE_DIR}/tests/platform/windows/fdps_reference_manual_window.py"
                            "$<TARGET_FILE:fdpssdl>" "$<TARGET_FILE:fd2_field_play_input_driver>"
                            "${PROJECT_SOURCE_DIR}/build/test-artifacts/runs/fdps-original-manual" ${fdps_manual_inputs})
                        set_tests_properties(fdps_original_manual_load_window PROPERTIES RUN_SERIAL TRUE TIMEOUT 180
                            LABELS "e2e;graphics;original-resources")
                        foreach(scene IN ITEMS tavern tavern-services tavern-quit tavern-late tavern-bonus church-services church-no-ranks church-growth church-decline church-rank219 church-rank224 church-rank225 church-rankgap shop-equip hidden-keys shop-trade)
                            set(reference "${fdps_prologue_root}/village-${scene}")
                            if(EXISTS "${reference}/SHA256SUMS")
                                set(tavern_app fdpssdl)
                                if(scene MATCHES "^(tavern-bonus|church-services|church-growth|church-decline|church-rank(219|224|225|gap)|shop-equip|shop-trade)$")
                                    set(tavern_app fdps_tavern_clock_test)
                                endif()
                                add_test(NAME fdps_original_${scene}_window COMMAND fd2_field_play_input_driver run-job 350000
                                    ${Python3_EXECUTABLE} -B "${PROJECT_SOURCE_DIR}/tests/platform/windows/fdps_reference_manual_window.py" --tavern
                                    "$<TARGET_FILE:${tavern_app}>" "$<TARGET_FILE:fd2_field_play_input_driver>"
                                    "${PROJECT_SOURCE_DIR}/build/test-artifacts/runs/fdps-${scene}" ${fdps_manual_inputs} "${reference}")
                                set_tests_properties(fdps_original_${scene}_window PROPERTIES RUN_SERIAL TRUE TIMEOUT 365
                                    LABELS "e2e;graphics;original-resources")
                            endif()
                        endforeach()
                        if(EXISTS "${fdps_prologue_root}/village-inspect-jump/SHA256SUMS" AND
                           EXISTS "${fdps_prologue_root}/village-church-services/SHA256SUMS")
                            add_test(NAME fdps_original_inspect_jump_window COMMAND fd2_field_play_input_driver run-job 420000
                                ${Python3_EXECUTABLE} -B "${PROJECT_SOURCE_DIR}/tests/platform/windows/fdps_reference_inspect_jump.py"
                                --compare "$<TARGET_FILE:fdpssdl>" "$<TARGET_FILE:fd2_field_play_input_driver>"
                                "${FDPSSDL_ORIGINAL_INSTALL}" "${fdps_reference_cd1}" "${fdps_reference_cd2}"
                                "${fdps_prologue_root}/village-church-services" "${fdps_prologue_root}/village-inspect-jump")
                            set_tests_properties(fdps_original_inspect_jump_window PROPERTIES RUN_SERIAL TRUE TIMEOUT 435
                                LABELS "e2e;graphics;original-resources")
                        endif()
                        if(EXISTS "${FDPSSDL_ORIGINAL_MANUAL_CHAPTER_RECORDING}/SHA256SUMS")
                            add_test(NAME fdps_original_manual_chapter_window COMMAND fd2_field_play_input_driver run-job 230000
                                ${Python3_EXECUTABLE} -B "${PROJECT_SOURCE_DIR}/tests/platform/windows/fdps_reference_manual_window.py"
                                "$<TARGET_FILE:fdpssdl>" "$<TARGET_FILE:fd2_field_play_input_driver>"
                                "${PROJECT_SOURCE_DIR}/build/test-artifacts/runs/fdps-original-manual-chapter"
                                ${fdps_manual_inputs} "${FDPSSDL_ORIGINAL_MANUAL_CHAPTER_RECORDING}")
                            set_tests_properties(fdps_original_manual_chapter_window PROPERTIES RUN_SERIAL TRUE TIMEOUT 250
                                LABELS "e2e;graphics;original-resources")
                        endif()
                    endif()
                    if(EXISTS "${FDPSSDL_ORIGINAL_FIELD_SAVE_RECORDING}/SHA256SUMS" AND
                       EXISTS "${FDPSSDL_ORIGINAL_FIELD_SAVE_MENU_RECORDING}/SHA256SUMS")
                        set(stage14_recording "")
                        if(EXISTS "${fdps_prologue_root}/stage13-handoff/SHA256SUMS")
                            set(stage14_recording "${fdps_prologue_root}/stage13-handoff")
                        endif()
                        add_test(NAME fdps_original_field_save_window COMMAND fd2_field_play_input_driver run-job 150000
                            ${Python3_EXECUTABLE} -B "${PROJECT_SOURCE_DIR}/tests/platform/windows/fdps_reference_resume_window.py"
                            "$<TARGET_FILE:fdpssdl>" "$<TARGET_FILE:fd2_field_play_input_driver>"
                            "${PROJECT_SOURCE_DIR}/build/test-artifacts/runs/fdps-original-field-save" "${FDPSSDL_ORIGINAL_INSTALL}"
                            "${fdps_reference_cd1}" "${fdps_reference_cd2}" "${FDPSSDL_ORIGINAL_ATTACK_RECORDING}"
                            "${FDPSSDL_ORIGINAL_FIELD_SAVE_RECORDING}" "${FDPSSDL_ORIGINAL_FIELD_SAVE_MENU_RECORDING}" ${stage14_recording})
                        set_tests_properties(fdps_original_field_save_window PROPERTIES RUN_SERIAL TRUE TIMEOUT 170
                            LABELS "e2e;graphics;original-resources")
                    endif()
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
        if(FD_ENABLE_GUI_TESTS AND FD_BUILD_FD2 AND FD2SDL_TEST_ORIGINAL)
            if(fd2_pillow_status EQUAL 0)
                add_test(NAME launcher_window COMMAND fd2_field_play_input_driver run-job 120000
                    ${Python3_EXECUTABLE} -B "${PROJECT_SOURCE_DIR}/tests/platform/windows/launcher_windows_test.py"
                    $<TARGET_FILE:fd2sdl> $<TARGET_FILE:fd2_field_play_input_driver>
                    "${CMAKE_BINARY_DIR}/test-artifacts/launcher")
                set_tests_properties(launcher_window PROPERTIES RUN_SERIAL TRUE TIMEOUT 140
                    LABELS "e2e;graphics;original-resources" REQUIRED_FILES "${fd2_original_files}")
                set(FD2SDL_OPENING_REFERENCE "" CACHE PATH "FD2 empty START recording from DOSBox-X")
                set(FD2SDL_OPENING_CANDIDATE "" CACHE PATH "FD2 empty START recording from the current SDL binary")
                set(FD2SDL_RELOAD_REFERENCE "" CACHE PATH "FD2 DOSBox-X reloads from the two first saves")
                set(FD2SDL_FIRST_END_REFERENCE "" CACHE PATH "FD2 DOSBox-X first END from the natural turn 1 save")
                set(FD2SDL_WALK_REFERENCE "" CACHE PATH "FD2 DOSBox-X turn 2 move cancellation and WAIT")
                set(FD2SDL_FIRST_VICTORY_REFERENCE "" CACHE PATH "FD2 DOSBox-X natural stage 0 victory and hotel save")
                set(FD2SDL_COUNTER_REWARD_REFERENCE "" CACHE PATH "FD2 natural victory recording with separate turn 5 and 7 counter rewards")
                set(FD2SDL_DEFEAT_REFERENCE "" CACHE PATH "FD2 DOSBox-X controlled defeat and intro replay")
                set(FD2SDL_STAGE1_ENTRY_REFERENCE "" CACHE PATH "FD2 DOSBox-X stage 1 entry and active save")
                set(FD2SDL_VILLAGER_DEFEAT_REFERENCE "" CACHE PATH "FD2 DOSBox-X controlled loss of all villagers")
                set(FD2SDL_STAGE_REFERENCES "" CACHE STRING "Semicolon-separated FD2 DOSBox-X stage recording directories")
                set(FD2SDL_STAGE_IMAGE "" CACHE FILEPATH "Validated FD2 LE image for stage entry, restart and animation checks")
                set(FD2SDL_STAGE_OUTPUT_ROOT "" CACHE PATH "New FD2 replay directory under build/test-artifacts/runs")
                set(fd2_stage_image "")
                if(FD2SDL_STAGE_IMAGE)
                    get_filename_component(fd2_stage_image "${FD2SDL_STAGE_IMAGE}" ABSOLUTE BASE_DIR "${PROJECT_SOURCE_DIR}")
                endif()
                set(fd2_stage_output_root "")
                if(FD2SDL_STAGE_OUTPUT_ROOT)
                    get_filename_component(fd2_stage_output_root "${FD2SDL_STAGE_OUTPUT_ROOT}" ABSOLUTE BASE_DIR "${PROJECT_SOURCE_DIR}")
                endif()
                if(NOT FD2SDL_STAGE_REFERENCES)
                    message(STATUS "FD2 stage window comparisons not registered: set FD2SDL_STAGE_REFERENCES")
                endif()
                foreach(record IN LISTS FD2SDL_STAGE_REFERENCES)
                    get_filename_component(record "${record}" ABSOLUTE BASE_DIR "${PROJECT_SOURCE_DIR}")
                    get_filename_component(route "${record}" NAME)
                    set(stage_files ${fd2_original_files} "${record}/report.json" "${record}/profile.json")
                    set(stage_script fd2_stage_replay.py)
                    set(stage_options --recording "${record}")
                    if(route MATCHES "^chest-stage25-box([0-4])-(take|cancel|no|full)-[0-9]+$")
                        set(chest_input "${PROJECT_SOURCE_DIR}/build/test-artifacts/dosbox-reference/fd2/stage-opcodes/stage25-58/fixture.sav")
                        set(stage_options --reference "${record}" --source "${chest_input}"
                            --box "${CMAKE_MATCH_1}" --choice "${CMAKE_MATCH_2}")
                        if(NOT EXISTS "${chest_input}")
                            message(STATUS "FD2 ${route} not registered: missing stage25-58/fixture.sav")
                            continue()
                        endif()
                        list(APPEND stage_files "${chest_input}")
                        set(stage_script fd2_linked_chests_window.py)
                    elseif(NOT route MATCHES "^(settle|entry|restart|defeat)-[A-Za-z0-9_+-]+-[0-9]+$")
                        message(FATAL_ERROR "Invalid FD2 stage recording name: ${route}")
                    endif()
                    if(route MATCHES "^(entry|restart)-" AND NOT (fd2_stage_image AND EXISTS "${fd2_stage_image}"))
                        message(STATUS "FD2 ${route} not registered: requires FD2SDL_STAGE_IMAGE")
                        continue()
                    endif()
                    if(fd2_stage_image AND EXISTS "${fd2_stage_image}")
                        list(APPEND stage_files "${fd2_stage_image}")
                        list(APPEND stage_options --image "${fd2_stage_image}")
                    endif()
                    if(NOT EXISTS "${record}/report.json" OR NOT EXISTS "${record}/profile.json")
                        message(STATUS "FD2 ${route} not registered: missing receipt or profile in ${record}")
                        continue()
                    endif()
                    set(stage_job_ms 420000)
                    set(stage_timeout 450)
                    if(fd2_stage_output_root)
                        list(APPEND stage_options --output "${fd2_stage_output_root}/${route}")
                    endif()
                    if(route MATCHES "^settle-(stage26-five|stage29-six)-")
                        set(stage_job_ms 1080000)
                        set(stage_timeout 1110)
                    endif()
                    add_test(NAME fd2_stage_${route} COMMAND fd2_field_play_input_driver run-job ${stage_job_ms}
                        ${Python3_EXECUTABLE} -B "${PROJECT_SOURCE_DIR}/tests/platform/windows/${stage_script}"
                        --driver $<TARGET_FILE:fd2_field_play_input_driver> --game $<TARGET_FILE:fd2sdl>
                        --check-phases ${stage_options})
                    set_tests_properties(fd2_stage_${route} PROPERTIES RUN_SERIAL TRUE TIMEOUT ${stage_timeout}
                        LABELS "e2e;graphics;original-resources;fd2-reference;fd2-stage"
                        REQUIRED_FILES "${stage_files}")
                endforeach()
                if(FD2SDL_COUNTER_REWARD_REFERENCE)
                    foreach(turn IN ITEMS 5 7)
                        math(EXPR next_turn "${turn} + 1")
                        add_test(NAME fd2_turn${turn}_counter_reward_window COMMAND fd2_field_play_input_driver run-job 420000
                            ${Python3_EXECUTABLE} -B "${PROJECT_SOURCE_DIR}/tests/platform/windows/fd2_reinforcement_window.py"
                            --game $<TARGET_FILE:fd2sdl> --driver $<TARGET_FILE:fd2_field_play_input_driver>
                            --counter-from "${FD2SDL_COUNTER_REWARD_REFERENCE}" --until ${next_turn})
                        set_tests_properties(fd2_turn${turn}_counter_reward_window PROPERTIES RUN_SERIAL TRUE TIMEOUT 450
                            LABELS "e2e;graphics;original-resources;fd2-reference"
                            REQUIRED_FILES "${fd2_original_files};${FD2SDL_COUNTER_REWARD_REFERENCE}/report.json")
                    endforeach()
                else()
                    message(STATUS "FD2 counter reward window tests not registered: requires FD2SDL_COUNTER_REWARD_REFERENCE")
                endif()
                if(FD2SDL_FIRST_VICTORY_REFERENCE)
                    add_test(NAME fd2_first_victory_save_window COMMAND fd2_field_play_input_driver run-job 420000
                        ${Python3_EXECUTABLE} -B "${PROJECT_SOURCE_DIR}/tests/platform/windows/fd2_settlement_window.py"
                        --game $<TARGET_FILE:fd2sdl> --driver $<TARGET_FILE:fd2_field_play_input_driver>
                        --victory-reference "${FD2SDL_FIRST_VICTORY_REFERENCE}")
                    set_tests_properties(fd2_first_victory_save_window PROPERTIES RUN_SERIAL TRUE TIMEOUT 450
                        LABELS "e2e;graphics;original-resources;fd2-reference"
                        REQUIRED_FILES "${fd2_original_files};${FD2SDL_FIRST_VICTORY_REFERENCE}/report.json;${FD2SDL_FIRST_VICTORY_REFERENCE}/profile.json;${FD2SDL_FIRST_VICTORY_REFERENCE}/hotel.SAV")
                else()
                    message(STATUS "fd2_first_victory_save_window not registered: requires FD2SDL_FIRST_VICTORY_REFERENCE")
                endif()
                if(FD2SDL_STAGE1_ENTRY_REFERENCE AND FD2SDL_VILLAGER_DEFEAT_REFERENCE)
                    set(villager_source "${FD2SDL_STAGE1_ENTRY_REFERENCE}/stage1-entry-measured.SAV")
                    add_test(NAME fd2_villager_defeat_window COMMAND fd2_field_play_input_driver run-job 240000
                        ${Python3_EXECUTABLE} -B "${PROJECT_SOURCE_DIR}/tests/platform/windows/fd2_defeat_window.py"
                        --game $<TARGET_FILE:fd2sdl> --driver $<TARGET_FILE:fd2_field_play_input_driver>
                        --villagers "${villager_source}" --reference "${FD2SDL_VILLAGER_DEFEAT_REFERENCE}")
                    set_tests_properties(fd2_villager_defeat_window PROPERTIES RUN_SERIAL TRUE TIMEOUT 270
                        LABELS "e2e;graphics;original-resources;fd2-reference"
                        REQUIRED_FILES "${fd2_original_files};${villager_source};${FD2SDL_VILLAGER_DEFEAT_REFERENCE}/report.json;${FD2SDL_VILLAGER_DEFEAT_REFERENCE}/profile.json")
                else()
                    message(STATUS "fd2_villager_defeat_window not registered: requires stage 1 and villager recordings")
                endif()
                if(FD2SDL_DEFEAT_REFERENCE)
                    add_test(NAME fd2_defeat_intro_window COMMAND fd2_field_play_input_driver run-job 240000
                        ${Python3_EXECUTABLE} -B "${PROJECT_SOURCE_DIR}/tests/platform/windows/fd2_defeat_window.py"
                        --game $<TARGET_FILE:fd2sdl> --driver $<TARGET_FILE:fd2_field_play_input_driver>
                        --reference "${FD2SDL_DEFEAT_REFERENCE}")
                    set_tests_properties(fd2_defeat_intro_window PROPERTIES RUN_SERIAL TRUE TIMEOUT 270
                        LABELS "e2e;graphics;original-resources;fd2-reference"
                        REQUIRED_FILES "${fd2_original_files};${FD2SDL_DEFEAT_REFERENCE}/report.json;${FD2SDL_DEFEAT_REFERENCE}/profile.json")
                else()
                    message(STATUS "fd2_defeat_intro_window not registered: requires FD2SDL_DEFEAT_REFERENCE")
                endif()
                if(FD2SDL_OPENING_REFERENCE)
                    add_test(NAME fd2_empty_start_window COMMAND fd2_field_play_input_driver run-job 900000
                        ${Python3_EXECUTABLE} -B "${PROJECT_SOURCE_DIR}/tests/platform/windows/fd2_opening_window.py"
                        --game $<TARGET_FILE:fd2sdl> --driver $<TARGET_FILE:fd2_field_play_input_driver>
                        --reference "${FD2SDL_OPENING_REFERENCE}"
                        --runs "${PROJECT_SOURCE_DIR}/build/test-artifacts/runs/fd2-opening")
                    set_tests_properties(fd2_empty_start_window PROPERTIES RUN_SERIAL TRUE TIMEOUT 930
                        LABELS "e2e;graphics;original-resources;fd2-reference"
                        REQUIRED_FILES "${fd2_original_files};${FD2SDL_OPENING_REFERENCE}/report.json;${FD2SDL_OPENING_REFERENCE}/profile.json;${FD2SDL_OPENING_REFERENCE}/natural-stage0-measured.SAV")
                else()
                    message(STATUS "fd2_empty_start_window not registered: set FD2SDL_OPENING_REFERENCE")
                endif()
                if(FD2SDL_OPENING_REFERENCE AND FD2SDL_OPENING_CANDIDATE AND FD2SDL_RELOAD_REFERENCE)
                    add_test(NAME fd2_first_save_interop_window COMMAND fd2_field_play_input_driver run-job 480000
                        ${Python3_EXECUTABLE} -B "${PROJECT_SOURCE_DIR}/tests/platform/windows/fd2_opening_reload.py"
                        --game $<TARGET_FILE:fd2sdl> --driver $<TARGET_FILE:fd2_field_play_input_driver>
                        --reference "${FD2SDL_OPENING_REFERENCE}" --candidate "${FD2SDL_OPENING_CANDIDATE}"
                        --recordings "${FD2SDL_RELOAD_REFERENCE}"
                        --runs "${PROJECT_SOURCE_DIR}/build/test-artifacts/runs/fd2-reload")
                    set_tests_properties(fd2_first_save_interop_window PROPERTIES RUN_SERIAL TRUE TIMEOUT 510
                        LABELS "e2e;graphics;original-resources;fd2-reference"
                        REQUIRED_FILES "${fd2_original_files};${FD2SDL_OPENING_REFERENCE}/natural-stage0-measured.SAV;${FD2SDL_OPENING_CANDIDATE}/natural-stage0-measured.SAV;${FD2SDL_RELOAD_REFERENCE}/from-original/report.json;${FD2SDL_RELOAD_REFERENCE}/from-sdl/report.json")
                else()
                    message(STATUS "fd2_first_save_interop_window not registered: requires both opening records and FD2SDL_RELOAD_REFERENCE")
                endif()
                if(FD2SDL_OPENING_REFERENCE AND FD2SDL_FIRST_END_REFERENCE)
                    if(FD2SDL_WALK_REFERENCE)
                        add_test(NAME fd2_walk_cancel_window COMMAND fd2_field_play_input_driver run-job 360000
                            ${Python3_EXECUTABLE} -B "${PROJECT_SOURCE_DIR}/tests/platform/windows/fd2_reinforcement_window.py"
                            --game $<TARGET_FILE:fd2sdl> --driver $<TARGET_FILE:fd2_field_play_input_driver>
                            --reference "${FD2SDL_OPENING_REFERENCE}" --first-end "${FD2SDL_FIRST_END_REFERENCE}"
                            --walk --until 3 --walk-reference "${FD2SDL_WALK_REFERENCE}")
                        set_tests_properties(fd2_walk_cancel_window PROPERTIES RUN_SERIAL TRUE TIMEOUT 390
                            LABELS "e2e;graphics;original-resources;fd2-reference"
                            REQUIRED_FILES "${fd2_original_files};${FD2SDL_WALK_REFERENCE}/report.json;${FD2SDL_WALK_REFERENCE}/profile.json;${FD2SDL_WALK_REFERENCE}/turn-003.SAV")
                    else()
                        message(STATUS "fd2_walk_cancel_window not registered: requires FD2SDL_WALK_REFERENCE")
                    endif()
                    add_test(NAME fd2_turn2_save_window COMMAND fd2_field_play_input_driver run-job 480000
                        ${Python3_EXECUTABLE} -B "${PROJECT_SOURCE_DIR}/tests/platform/windows/fd2_end_turn_window.py"
                        --game $<TARGET_FILE:fd2sdl> --driver $<TARGET_FILE:fd2_field_play_input_driver>
                        --reference "${FD2SDL_OPENING_REFERENCE}" --recording "${FD2SDL_FIRST_END_REFERENCE}"
                        --runs "${PROJECT_SOURCE_DIR}/build/test-artifacts/runs/fd2-end-turn")
                    set_tests_properties(fd2_turn2_save_window PROPERTIES RUN_SERIAL TRUE TIMEOUT 510
                        LABELS "e2e;graphics;original-resources;fd2-reference"
                        REQUIRED_FILES "${fd2_original_files};${FD2SDL_OPENING_REFERENCE}/natural-stage0-measured.SAV;${FD2SDL_FIRST_END_REFERENCE}/report.json;${FD2SDL_FIRST_END_REFERENCE}/profile.json;${FD2SDL_FIRST_END_REFERENCE}/measured.SAV")
                else()
                    message(STATUS "fd2_turn2_save_window not registered: requires the opening and FD2SDL_FIRST_END_REFERENCE")
                endif()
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
                    --artifacts ${PROJECT_SOURCE_DIR}/build/test-artifacts/runs/field-play-input)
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

if(FD_ENABLE_GUI_TESTS AND CMAKE_SYSTEM_NAME STREQUAL "Linux" AND FD_BUILD_FD2)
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
            SDL_VIDEO_DRIVER=x11 $<TARGET_FILE:fd2_native_window_test>)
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
                "${PROJECT_SOURCE_DIR}" "${PROJECT_SOURCE_DIR}/build/test-artifacts/runs/field-play-input")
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
