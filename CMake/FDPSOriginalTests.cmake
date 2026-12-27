set(FDPSSDL_ORIGINAL_INSTALL "${PROJECT_SOURCE_DIR}/original_game/fdps" CACHE PATH
    "FDPS reference installation directory")
set(FDPSSDL_ORIGINAL_CD1 "" CACHE PATH "Extracted FDPS CD1 directory (defaults to install/cd1)")
set(FDPSSDL_ORIGINAL_CD2 "" CACHE PATH "Extracted FDPS CD2 directory (defaults to install/cd2)")
set(FDPSSDL_ORIGINAL_ATTACK_RECORDING "" CACHE PATH "Local DOSBox-X first-battle attack recording and prepared save")
set(FDPSSDL_ORIGINAL_FIELD_SAVE_RECORDING "${PROJECT_SOURCE_DIR}/build/test-artifacts/dosbox-reference/fdps/event44-cross-disc-turn3"
    CACHE PATH "Local DOSBox-X turn-3 active save, fwrite buffer and save confirmation")
set(FDPSSDL_ORIGINAL_FIELD_SAVE_MENU_RECORDING "${PROJECT_SOURCE_DIR}/build/test-artifacts/dosbox-reference/fdps/field-save-menu"
    CACHE PATH "Local DOSBox-X field and system menu WGC frames from the turn-3 save")
set(FDPSSDL_ORIGINAL_MANUAL_LOAD_RECORDING "${PROJECT_SOURCE_DIR}/build/test-artifacts/dosbox-reference/fdps/manual-load"
    CACHE PATH "Local DOSBox-X title slot picker and village WGC from the turn-3 save")
set(FDPSSDL_ORIGINAL_MANUAL_CHAPTER_RECORDING "${PROJECT_SOURCE_DIR}/build/test-artifacts/dosbox-reference/fdps/manual-chapter-disc"
    CACHE PATH "Local DOSBox-X stage-1 chapter, wrong disc and confirmed CD2 to CD1 swap")
set(FDPSSDL_ORIGINAL_TITLE_SAVE_RECORDING "${PROJECT_SOURCE_DIR}/build/test-artifacts/dosbox-reference/fdps/title-with-save"
    CACHE PATH "Local DOSBox-X title selection frames with a valid active save")
set(FDPSSDL_ORIGINAL_OPENING_RECORDING "" CACHE PATH "Local DOSBox-X empty-save opening recording")
set(fdps_prologue_root "${PROJECT_SOURCE_DIR}/build/test-artifacts/dosbox-reference/fdps")
set(FDPSSDL_ORIGINAL_STAGE2_ENTRY_SAVE "${fdps_prologue_root}/stage1-handoff/stage2.SAV" CACHE FILEPATH
    "Original first-turn stage 2 save from stage 1 victory")
set(FDPSSDL_ORIGINAL_STAGE3_ENTRY_SAVE "${fdps_prologue_root}/stage2-handoff/stage3.SAV" CACHE FILEPATH
    "Original first-turn stage 3 save from stage 2 victory")
set(FDPSSDL_ORIGINAL_STAGE4_ENTRY_SAVE "${fdps_prologue_root}/stage3-handoff/stage4.SAV" CACHE FILEPATH
    "Original first-turn stage 4 save from stage 3 victory")
set(FDPSSDL_ORIGINAL_STAGE5_ENTRY_SAVE "${fdps_prologue_root}/stage4-handoff/stage5.SAV" CACHE FILEPATH
    "Original first-turn stage 5 save from stage 4 victory")
set(FDPSSDL_ORIGINAL_STAGE7_RESCUE_SAVE "${PROJECT_SOURCE_DIR}/build/test-artifacts/fdps-native-dispatch/stage7-objective/FDE.SAV" CACHE FILEPATH
    "Original-format save before the fourth ally leaves the stage 7 battlefield")
set(FDPSSDL_ORIGINAL_STAGE7_RESCUE_RECORDING "${fdps_prologue_root}/stage7-rescue" CACHE PATH
    "Original stage 7 last-rescue dialogue, reward, actor table and stage 8 save")
set(FDPSSDL_ORIGINAL_STAGE8_ENTRY_SAVE "${fdps_prologue_root}/stage7-rescue/stage8.SAV" CACHE FILEPATH
    "Original first-turn stage 8 save after the last ally leaves stage 7")
set(FDPSSDL_ORIGINAL_STAGE9_ENTRY_SAVE "${PROJECT_SOURCE_DIR}/build/test-artifacts/fdps-native-dispatch/stage9-exit/FDE.SAV" CACHE FILEPATH
    "Original-format save before the final party member reaches the stage 9 exit")
set(FDPSSDL_ORIGINAL_STAGE10_ENTRY_SAVE "${fdps_prologue_root}/stage9-handoff/stage10.SAV" CACHE FILEPATH
    "Original first-turn stage 10 save after the full party leaves stage 9")
set(FDPSSDL_ORIGINAL_STAGE11_ENTRY_SAVE "${fdps_prologue_root}/stage10-handoff/stage11.SAV" CACHE FILEPATH
    "Original first-turn stage 11 save after selecting the left room")
set(FDPSSDL_ORIGINAL_STAGE12_ENTRY_SAVE "${fdps_prologue_root}/stage11-handoff/stage12.SAV" CACHE FILEPATH
    "Original first-turn stage 12 save after the left-room battle")
set(FDPSSDL_ORIGINAL_STAGE13_ENTRY_SAVE "${fdps_prologue_root}/stage12-handoff/stage13.SAV" CACHE FILEPATH
    "Original first-turn stage 13 save after the stage 12 victory")
set(FDPSSDL_ORIGINAL_STAGE14_ENTRY_SAVE "${fdps_prologue_root}/stage13-handoff/stage14.SAV" CACHE FILEPATH
    "Original first-turn save for stage 14")
set(FDPSSDL_ORIGINAL_STAGE15_ENTRY_SAVE "${fdps_prologue_root}/stage14-handoff/stage15.SAV" CACHE FILEPATH
    "Original first-turn save for stage 15")
set(FDPSSDL_ORIGINAL_STAGE16_ENTRY_SAVE "${fdps_prologue_root}/stage15-handoff/stage16.SAV" CACHE FILEPATH
    "Original first-turn save for stage 16")
set(FDPSSDL_ORIGINAL_STAGE14_DUEL_FIELD "${PROJECT_SOURCE_DIR}/build/test-artifacts/fdps-native-dispatch/stage14-duel-field" CACHE PATH
    "Original stage 14 decisive duel saves for the reward, full inventory and loss branches")
set(FDPSSDL_ORIGINAL_STAGE14_DUEL_SAVE "${PROJECT_SOURCE_DIR}/build/test-artifacts/fdps-native-dispatch/stage14-duel/FDE.SAV" CACHE FILEPATH
    "Original-format save before the stage 14 duel invitation")
set(fdps_prologue_pages "${fdps_prologue_root}/prologue-dialogue-through-85")
if(NOT EXISTS "${fdps_prologue_pages}/report.json" AND EXISTS "${fdps_prologue_root}/prologue-dialogue-phases/report.json")
    set(fdps_prologue_pages "${fdps_prologue_root}/prologue-dialogue-phases")
endif()
set(FDPSSDL_ORIGINAL_OPENING_PAGES "${fdps_prologue_pages}"
    CACHE PATH "Local DOSBox-X continuous WGC of ICON00 dialogue checkpoints")
set(FDPSSDL_ORIGINAL_FIRST_ROUND_RECORDING "" CACHE PATH "Local DOSBox-X first-battle player turn handoff")
set(FDPSSDL_ORIGINAL_FIRST_ROUND_HUD_RECORDING "" CACHE PATH "Override the local first-battle continuous DOSBox-X HUD evidence")
set(FDPSSDL_ORIGINAL_FIRST_VICTORY_RECORDING "" CACHE PATH "Local DOSBox-X first victory, village and second opening")
set(fdps_first_victory_pages "${fdps_prologue_root}/first-victory-dialogue-all-pages")
if(NOT EXISTS "${fdps_first_victory_pages}/report.json" AND EXISTS "${fdps_prologue_root}/first-victory-dialogue-phases/report.json")
    set(fdps_first_victory_pages "${fdps_prologue_root}/first-victory-dialogue-phases")
endif()
set(FDPSSDL_ORIGINAL_FIRST_VICTORY_PAGES "${fdps_first_victory_pages}" CACHE PATH "Local DOSBox-X continuous WGC of WIN00 dialogue")
set(FDPSSDL_ORIGINAL_FIRST_VICTORY_CLOCK_RECORDING "" CACHE PATH "Local DOSBox-X first victory dialogue clock and VGA samples")
set(FDPSSDL_ORIGINAL_ALLIED_VICTORY_RECORDING "" CACHE PATH "Local DOSBox-X allied first victory and native water colors")
set(FDPSSDL_ORIGINAL_DEFEAT_RECORDING "" CACHE PATH "Local DOSBox-X first-battle loss and GAMEOVER frames")
set(FDPSSDL_ORIGINAL_ENDING_RECORDING "" CACHE PATH "Local DOSBox-X final victory and first ending screen")
set(FDPSSDL_ORIGINAL_COMPLETE_ENDING_RECORDING "" CACHE PATH "Local DOSBox-X final victory, cast, movie and epilogue")
set(FDPSSDL_ORIGINAL_CD2_FIELD_RECORDING "" CACHE PATH "Local DOSBox-X stage-18 battlefield recording and original save")
set(FDPSSDL_ORIGINAL_FINAL_FIELD_RECORDING "" CACHE PATH "Local DOSBox-X final battlefield recording and original save")
set(FDPSSDL_ORIGINAL_FINAL_FIELD_CLOCK_RECORDING "" CACHE PATH "Local DOSBox-X final battlefield draw clock samples")
set(FDPSSDL_ORIGINAL_FINAL_TARGET_RECORDING "" CACHE PATH "Local DOSBox-X final target draw clock and frame")
set(FDPSSDL_ORIGINAL_FINAL_DIALOGUE_RECORDING "" CACHE PATH "Local DOSBox-X final victory page turns and panel closure")
set(FDPSSDL_ORIGINAL_FINAL_ARRIVAL_RECORDING "" CACHE PATH "Local DOSBox-X MAP29 arrival event 47 and prepared save")
set(FDPSSDL_ORIGINAL_ARRIVAL_STRATEGY_RECORDINGS "" CACHE PATH "Local DOSBox-X recordings of FDPS arrival events 7, 45 and 46")
set(FDPSSDL_ORIGINAL_ARRIVAL_REINFORCEMENT_RECORDINGS "" CACHE PATH "Local DOSBox-X recordings of FDPS arrival events 4, 16, 29 and 30")
set(FDPSSDL_ORIGINAL_FIELD_SPELL_RECORDING "" CACHE PATH "Local DOSBox-X spell impacts and actor records from event 26")
set(FDPSSDL_ORIGINAL_FIELD_AI_ATTACK_RECORDING "" CACHE PATH "Local DOSBox-X first enemy attack after event 44")
set(FDPSSDL_ORIGINAL_FIELD_AI_REWARD_RECORDING "" CACHE PATH "Local DOSBox-X counterattack experience and growth after event 44")
set(FDPSSDL_ORIGINAL_MARCH_OPEN_RECORDING "" CACHE PATH "Local DOSBox-X March opening frames and map clocks")
set(FDPSSDL_ORIGINAL_MARCH_REPLY_RECORDING "" CACHE PATH "Local DOSBox-X March confirmation and reply frames")
set(FDPSSDL_ORIGINAL_FIELD_AI_ROUND_RECORDING "" CACHE PATH "Local DOSBox-X full enemy phase after event 44")
set(FDPSSDL_ORIGINAL_FIELD_AI_RETURN_RECORDING "" CACHE PATH "Local DOSBox-X battlefield redraws after the first two event 44 attacks")
set(FDPSSDL_ORIGINAL_FIELD_ROUND_REST_RECORDING "" CACHE PATH "Local DOSBox-X round rest fixture, actor records and flash frame")
set(FDPSSDL_ORIGINAL_EVENT44_READY_RECORDING "" CACHE PATH "Local DOSBox-X CD1 to CD2 reload of the event 44 turn-3 save")
set(FDPSSDL_ORIGINAL_SHOPS_RECORDING "${PROJECT_SOURCE_DIR}/build/test-artifacts/dosbox-reference/fdps/village-shops"
    CACHE PATH "Local DOSBox-X village item shop and hidden shop recording")
set(FDPSSDL_ORIGINAL_VILLAGE_SERVICES_RECORDING "${PROJECT_SOURCE_DIR}/build/test-artifacts/dosbox-reference/fdps/village-services"
    CACHE PATH "Local DOSBox-X village sale, transfer and equipment recording")
set(FDPSSDL_ORIGINAL_BAD_ENDING_RECORDING "${PROJECT_SOURCE_DIR}/build/test-artifacts/dosbox-reference/fdps/stage26-bad-ending"
    CACHE PATH "Local DOSBox-X stage 26 bad ending recording")
set(FDPSSDL_ORIGINAL_PLAYER_SPELL_RECORDING "${PROJECT_SOURCE_DIR}/build/test-artifacts/dosbox-reference/fdps/player-spell"
    CACHE PATH "Local DOSBox-X player spell selection and settlement")
foreach(case IN ITEMS SHOPS VILLAGE_SERVICES BAD_ENDING PLAYER_SPELL)
    string(TOLOWER "${case}" case_name)
    set(fdps_${case_name}_recording "")
    if(EXISTS "${FDPSSDL_ORIGINAL_${case}_RECORDING}/SHA256SUMS")
        set(fdps_${case_name}_recording "${FDPSSDL_ORIGINAL_${case}_RECORDING}")
    endif()
endforeach()

foreach(case IN ITEMS CHURCH STAGE26_GOOD SPELL_HEAL SPELL_STATUS SPELL_OFF)
    string(TOLOWER "${case}" case_name)
    string(REPLACE "_" "-" case_path "${case_name}")
    set(FDPSSDL_ORIGINAL_${case}_RECORDING "${PROJECT_SOURCE_DIR}/build/test-artifacts/dosbox-reference/fdps/${case_path}"
        CACHE PATH "Local DOSBox-X FDPS ${case_path} evidence")
    set(fdps_${case_name}_recording "")
    if(EXISTS "${FDPSSDL_ORIGINAL_${case}_RECORDING}/SHA256SUMS")
        set(fdps_${case_name}_recording "${FDPSSDL_ORIGINAL_${case}_RECORDING}")
    endif()
endforeach()

foreach(disc IN ITEMS 1 2)
    set(fdps_reference_cd${disc} "${FDPSSDL_ORIGINAL_CD${disc}}")
    if(NOT fdps_reference_cd${disc})
        set(fdps_reference_cd${disc} "${FDPSSDL_ORIGINAL_INSTALL}/cd${disc}")
    endif()
endforeach()

fd_add_replay(fdps_title_replay fdps_launcher_test fdps title "${FDPSSDL_ORIGINAL_INSTALL}")
set(FDPSSDL_ORIGINAL_TITLE_EMPTY_RECORDING "${fdps_prologue_root}/title-empty-save"
    CACHE PATH "DOSBox-X title selection frames with no save")
if(EXISTS "${FDPSSDL_ORIGINAL_TITLE_EMPTY_RECORDING}/SHA256SUMS")
    fd_add_replay(fdps_title_empty_reference_replay fdps_launcher_test fdps title "${FDPSSDL_ORIGINAL_INSTALL}"
        --reference "${FDPSSDL_ORIGINAL_TITLE_EMPTY_RECORDING}")
else()
    message(STATUS "fdps_title_empty_reference_replay not registered: missing title-empty-save/SHA256SUMS")
endif()
if(EXISTS "${FDPSSDL_ORIGINAL_TITLE_SAVE_RECORDING}/SHA256SUMS")
    fd_add_replay(fdps_title_reference_replay fdps_launcher_test fdps title-saved "${FDPSSDL_ORIGINAL_INSTALL}"
        --reference "${FDPSSDL_ORIGINAL_TITLE_SAVE_RECORDING}")
else()
    message(STATUS "fdps_title_reference_replay not registered: missing title-with-save/SHA256SUMS")
endif()

add_test(NAME fdps_original_static_data COMMAND ${Python3_EXECUTABLE} -B
    "${PROJECT_SOURCE_DIR}/tools/fdps/verify_static_data.py" "${FDPSSDL_ORIGINAL_INSTALL}/FDPS.EXE" --field-grids)
set_tests_properties(fdps_original_static_data PROPERTIES LABELS "original-resources" TIMEOUT 30)

add_executable(fdps_opening_reference_test tests/fdps/fdps_opening_test.c)
target_link_libraries(fdps_opening_reference_test PRIVATE fdps_app fd_vga_core)
add_executable(fdps_event_probe EXCLUDE_FROM_ALL tests/fdps/event_probe.c)
target_link_libraries(fdps_event_probe PRIVATE fdps_app)
add_test(NAME fdps_original_village_stock COMMAND ${Python3_EXECUTABLE} -B
    "${PROJECT_SOURCE_DIR}/tools/fdps/verify_village_stock.py" "$<TARGET_FILE:fdps_opening_reference_test>"
    "${FDPSSDL_ORIGINAL_INSTALL}" "${fdps_reference_cd1}")
set_tests_properties(fdps_original_village_stock PROPERTIES LABELS "original-resources" TIMEOUT 30)
foreach(stage IN ITEMS 19 20 21 22 28)
    math(EXPR previous "${stage} - 1")
    set(save "${fdps_prologue_root}/stage${previous}-handoff/stage${stage}.SAV")
    if(EXISTS "${save}")
        set(test fdps_original_stage${stage}_result)
        if(stage EQUAL 28)
            set(test fdps_original_stage28_handoff_result)
        endif()
        add_test(NAME ${test} COMMAND fdps_opening_reference_test
            "${FDPSSDL_ORIGINAL_INSTALL}" "${fdps_reference_cd2}" --stage${stage}-result "${save}")
        set_tests_properties(${test} PROPERTIES LABELS "original-resources" TIMEOUT 30)
    endif()
endforeach()
if(EXISTS "${fdps_prologue_root}/stage21-handoff/stage22.SAV")
    add_test(NAME fdps_original_field_overview COMMAND fdps_opening_reference_test
        "${FDPSSDL_ORIGINAL_INSTALL}" "${fdps_reference_cd2}" --field-overview "${fdps_prologue_root}/stage21-handoff/stage22.SAV")
    set_tests_properties(fdps_original_field_overview PROPERTIES LABELS "original-resources" TIMEOUT 30)
endif()
if(EXISTS "${fdps_prologue_root}/stage21-handoff-no-reward/stage22.SAV")
    add_test(NAME fdps_original_stage22_no_reward_result COMMAND fdps_opening_reference_test
        "${FDPSSDL_ORIGINAL_INSTALL}" "${fdps_reference_cd2}" --stage22-result "${fdps_prologue_root}/stage21-handoff-no-reward/stage22.SAV")
    set_tests_properties(fdps_original_stage22_no_reward_result PROPERTIES LABELS "original-resources" TIMEOUT 30)
endif()
if(EXISTS "${fdps_prologue_root}/stage-20-opening/seed.sav")
    add_test(NAME fdps_original_stage20_opening_result COMMAND fdps_opening_reference_test
        "${FDPSSDL_ORIGINAL_INSTALL}" "${fdps_reference_cd2}" --stage20-result "${fdps_prologue_root}/stage-20-opening/seed.sav")
    set_tests_properties(fdps_original_stage20_opening_result PROPERTIES LABELS "original-resources" TIMEOUT 30)
endif()
foreach(stage IN ITEMS 27 28)
    if(stage EQUAL 27)
        set(save "${fdps_prologue_root}/event44-ready/fixture.sav")
    else()
        set(save "${fdps_prologue_root}/stage-28-opening/opening.sav")
    endif()
    if(EXISTS "${save}")
        set(test fdps_original_stage${stage}_result)
        add_test(NAME ${test} COMMAND fdps_opening_reference_test
            "${FDPSSDL_ORIGINAL_INSTALL}" "${fdps_reference_cd2}" --stage${stage}-result "${save}")
        set_tests_properties(${test} PROPERTIES LABELS "original-resources" TIMEOUT 30)
    endif()
endforeach()
foreach(route IN ITEMS ordinary special)
    set(stage18_save "${fdps_prologue_root}/stage17-handoff-${route}/stage18.SAV")
    if(EXISTS "${stage18_save}")
        add_test(NAME fdps_original_stage18_${route}_result COMMAND fdps_opening_reference_test
            "${FDPSSDL_ORIGINAL_INSTALL}" "${fdps_reference_cd2}" --stage18-result "${stage18_save}")
        set_tests_properties(fdps_original_stage18_${route}_result PROPERTIES LABELS "original-resources" TIMEOUT 30)
    endif()
    foreach(deployment IN ITEMS offer deployed)
        set(offer_save "${PROJECT_SOURCE_DIR}/build/test-artifacts/fdps-native-dispatch/stage18-last-strike/${deployment}-${route}.SAV")
        if(EXISTS "${offer_save}")
            set(test fdps_original_stage18_${route}_${deployment}_duel)
            add_test(NAME ${test} COMMAND fdps_opening_reference_test
                "${FDPSSDL_ORIGINAL_INSTALL}" "${fdps_reference_cd2}" --stage18-duel "${offer_save}")
            set_tests_properties(${test} PROPERTIES LABELS "original-resources" TIMEOUT 30)
        endif()
    endforeach()
endforeach()
foreach(stage IN ITEMS 18 23)
    foreach(variant IN ITEMS reward loss-counter)
        set(directory "${fdps_prologue_root}/stage${stage}-duel-result-${variant}")
        set(fixture "${PROJECT_SOURCE_DIR}/build/test-artifacts/fdps-native-dispatch/stage${stage}-duel-field/${variant}/FDE.SAV")
        if(EXISTS "${fixture}" AND EXISTS "${directory}/SHA256SUMS")
            set(test fdps_original_stage${stage}_${variant}_roster)
            add_test(NAME ${test} COMMAND fdps_opening_reference_test
                "${FDPSSDL_ORIGINAL_INSTALL}" "${fdps_reference_cd2}" --stage${stage}-duel-roster "${fixture}" "${directory}")
            set_tests_properties(${test} PROPERTIES LABELS "original-resources" TIMEOUT 30)
        endif()
    endforeach()
endforeach()
foreach(stage IN ITEMS 2 3 4 5 8 9 10 11 12 13 14 15 16)
    set(entry "${FDPSSDL_ORIGINAL_STAGE${stage}_ENTRY_SAVE}")
    if(EXISTS "${entry}")
        add_test(NAME fdps_original_stage${stage}_result COMMAND fdps_opening_reference_test
            "${FDPSSDL_ORIGINAL_INSTALL}" "${fdps_reference_cd1}" --stage${stage}-result "${entry}")
        set_tests_properties(fdps_original_stage${stage}_result PROPERTIES LABELS "original-resources" TIMEOUT 30)
    endif()
endforeach()
set(fdps_map46_recording "${fdps_prologue_root}/stage5-handoff")
if(EXISTS "${FDPSSDL_ORIGINAL_STAGE5_ENTRY_SAVE}" AND EXISTS "${fdps_map46_recording}/MAP46-ACTORS.BIN")
    add_test(NAME fdps_original_map46_actors COMMAND fdps_opening_reference_test
        "${FDPSSDL_ORIGINAL_INSTALL}" "${fdps_reference_cd1}" --map46-actors
        "${FDPSSDL_ORIGINAL_STAGE5_ENTRY_SAVE}" "${fdps_map46_recording}")
    set_tests_properties(fdps_original_map46_actors PROPERTIES LABELS "original-resources" TIMEOUT 30)
endif()
set(fdps_stage14_recording "${fdps_prologue_root}/stage13-handoff")
set(fdps_duel_recording "${fdps_prologue_root}/stage14-duel-accept")
if(EXISTS "${FDPSSDL_ORIGINAL_STAGE14_DUEL_SAVE}" AND EXISTS "${fdps_duel_recording}/DUEL-ACTORS.BIN" AND
   EXISTS "${fdps_duel_recording}/QUESTION-ACTORS.BIN")
    add_test(NAME fdps_original_stage14_duel COMMAND fdps_opening_reference_test
        "${FDPSSDL_ORIGINAL_INSTALL}" "${fdps_reference_cd1}" --stage14-duel
        "${FDPSSDL_ORIGINAL_STAGE14_DUEL_SAVE}" "${fdps_duel_recording}")
    set_tests_properties(fdps_original_stage14_duel PROPERTIES LABELS "original-resources" TIMEOUT 30)
endif()
if(EXISTS "${fdps_stage14_recording}/MAP14-ACTORS-BEFORE.BIN" AND EXISTS "${fdps_stage14_recording}/MAP14-ACTORS-AFTER.BIN")
    add_test(NAME fdps_original_stage14_rays COMMAND fdps_opening_reference_test
        "${FDPSSDL_ORIGINAL_INSTALL}" "${fdps_reference_cd1}" --stage14-rays "${fdps_stage14_recording}")
    set_tests_properties(fdps_original_stage14_rays PROPERTIES LABELS "original-resources" TIMEOUT 30)
endif()
set(fdps_map52_recording "${fdps_prologue_root}/stage10-scene52")
if(EXISTS "${FDPSSDL_ORIGINAL_STAGE10_ENTRY_SAVE}" AND EXISTS "${fdps_map52_recording}/MAP52-ACTORS.BIN")
    add_test(NAME fdps_original_map52_actors COMMAND fdps_opening_reference_test
        "${FDPSSDL_ORIGINAL_INSTALL}" "${fdps_reference_cd1}" --map52-actors
        "${FDPSSDL_ORIGINAL_STAGE10_ENTRY_SAVE}" "${fdps_map52_recording}")
    set_tests_properties(fdps_original_map52_actors PROPERTIES LABELS "original-resources" TIMEOUT 30)
endif()
if(EXISTS "${fdps_prologue_root}/stage22-handoff/stage23.SAV")
    add_test(NAME fdps_original_stage23_result COMMAND fdps_opening_reference_test
        "${FDPSSDL_ORIGINAL_INSTALL}" "${fdps_reference_cd2}" --stage23-result "${fdps_prologue_root}/stage22-handoff/stage23.SAV")
    set_tests_properties(fdps_original_stage23_result PROPERTIES LABELS "original-resources" TIMEOUT 30)
endif()
if(EXISTS "${fdps_prologue_root}/stage22-handoff-no-trade/stage23.SAV")
    add_test(NAME fdps_original_stage23_no_trade_result COMMAND fdps_opening_reference_test
        "${FDPSSDL_ORIGINAL_INSTALL}" "${fdps_reference_cd2}" --stage23-result "${fdps_prologue_root}/stage22-handoff-no-trade/stage23.SAV")
    set_tests_properties(fdps_original_stage23_no_trade_result PROPERTIES LABELS "original-resources" TIMEOUT 30)
endif()
if(EXISTS "${fdps_prologue_root}/stage-24-opening/opening.sav")
    add_test(NAME fdps_original_stage24_result COMMAND fdps_opening_reference_test
        "${FDPSSDL_ORIGINAL_INSTALL}" "${fdps_reference_cd2}" --stage24-result "${fdps_prologue_root}/stage-24-opening/opening.sav")
    set_tests_properties(fdps_original_stage24_result PROPERTIES LABELS "original-resources" TIMEOUT 30)
endif()
if(EXISTS "${fdps_prologue_root}/stage24-handoff/stage25.SAV")
    add_test(NAME fdps_original_stage25_result COMMAND fdps_opening_reference_test
        "${FDPSSDL_ORIGINAL_INSTALL}" "${fdps_reference_cd2}" --stage25-result "${fdps_prologue_root}/stage24-handoff/stage25.SAV")
    set_tests_properties(fdps_original_stage25_result PROPERTIES LABELS "original-resources" TIMEOUT 30)
endif()
set(stage7_turn4 "${fdps_prologue_root}/turn-event-10/turn4/dos/FDE.SAV")
if(EXISTS "${stage7_turn4}")
    add_test(NAME fdps_original_stage7_result COMMAND fdps_opening_reference_test
        "${FDPSSDL_ORIGINAL_INSTALL}" "${fdps_reference_cd1}" --stage7-result "${stage7_turn4}")
    set_tests_properties(fdps_original_stage7_result PROPERTIES LABELS "original-resources" TIMEOUT 30)
endif()
if(EXISTS "${FDPSSDL_ORIGINAL_STAGE7_RESCUE_SAVE}" AND EXISTS "${FDPSSDL_ORIGINAL_STAGE7_RESCUE_RECORDING}/RESCUE-ACTORS.BIN"
    AND EXISTS "${FDPSSDL_ORIGINAL_STAGE7_RESCUE_RECORDING}/SHA256SUMS")
    add_test(NAME fdps_original_stage7_rescue_departure COMMAND fdps_opening_reference_test
        "${FDPSSDL_ORIGINAL_INSTALL}" "${fdps_reference_cd1}" --map07-rescue
        "${FDPSSDL_ORIGINAL_STAGE7_RESCUE_SAVE}" "${FDPSSDL_ORIGINAL_STAGE7_RESCUE_RECORDING}")
    set_tests_properties(fdps_original_stage7_rescue_departure PROPERTIES LABELS "original-resources" TIMEOUT 30)
endif()
set(fdps_map55_recording "${fdps_prologue_root}/stage7-scene55")
if(EXISTS "${FDPSSDL_ORIGINAL_STAGE7_RESCUE_SAVE}" AND EXISTS "${fdps_map55_recording}/MAP55-ACTORS.BIN"
    AND EXISTS "${fdps_map55_recording}/SHA256SUMS")
    add_test(NAME fdps_original_map55_actors COMMAND fdps_opening_reference_test
        "${FDPSSDL_ORIGINAL_INSTALL}" "${fdps_reference_cd1}" --map55-actors
        "${FDPSSDL_ORIGINAL_STAGE7_RESCUE_SAVE}" "${fdps_map55_recording}")
    set_tests_properties(fdps_original_map55_actors PROPERTIES LABELS "original-resources" TIMEOUT 30)
endif()
add_test(NAME fdps_original_opening COMMAND fdps_opening_reference_test
    "${FDPSSDL_ORIGINAL_INSTALL}" "${fdps_reference_cd1}")
set_tests_properties(fdps_original_opening PROPERTIES LABELS "original-resources" TIMEOUT 60)
if(fdps_shops_recording)
    add_test(NAME fdps_original_village_trades COMMAND fdps_opening_reference_test
        "${FDPSSDL_ORIGINAL_INSTALL}" "${fdps_reference_cd1}" --village-trades "${fdps_shops_recording}")
    set_tests_properties(fdps_original_village_trades PROPERTIES LABELS "original-resources" TIMEOUT 30)
endif()
foreach(items IN ITEMS mp stat-items targeting reusable story-a story-b story-c special-aim)
    string(REPLACE "-" "_" label "${items}")
    set(reference "${fdps_prologue_root}/field-${items}")
    if(EXISTS "${reference}/SHA256SUMS" AND EXISTS "${reference}/fixture.sav")
        add_test(NAME fdps_original_field_${label} COMMAND fdps_opening_reference_test
            "${FDPSSDL_ORIGINAL_INSTALL}" "${fdps_reference_cd2}" --field-${items}
            "${reference}/fixture.sav" "${reference}")
        set_tests_properties(fdps_original_field_${label} PROPERTIES LABELS "original-resources" TIMEOUT 30)
    endif()
endforeach()
function(fdps_add_field_replay label scenario recording)
    set(reference "${fdps_prologue_root}/field-${recording}")
    if(EXISTS "${reference}/SHA256SUMS" AND EXISTS "${reference}/fixture.sav")
        add_test(NAME fdps_original_field_${label} COMMAND "${Python3_EXECUTABLE}" -B
            "${PROJECT_SOURCE_DIR}/tools/fdps/verify_field_damage_session.py" "$<TARGET_FILE:fdps_opening_reference_test>"
            "${FDPSSDL_ORIGINAL_INSTALL}" "${fdps_reference_cd2}" "field-${scenario}" "${reference}")
        set_tests_properties(fdps_original_field_${label} PROPERTIES LABELS "original-resources" TIMEOUT 30)
    endif()
endfunction()
foreach(group IN ITEMS damage-a damage-b damage-c damage-d damage-e quake-rays)
    string(REPLACE "-" "_" label "${group}")
    fdps_add_field_replay("${label}" "${group}" "${group}")
endforeach()
set(chest_reference "${fdps_prologue_root}/field-ai-chest")
if(EXISTS "${chest_reference}/round2.SAV" AND EXISTS "${chest_reference}/fixture.sav")
    add_test(NAME fdps_original_field_ai_chest COMMAND fdps_opening_reference_test
        "${FDPSSDL_ORIGINAL_INSTALL}" "${fdps_reference_cd2}" --ai-chest "${chest_reference}/fixture.sav" "${chest_reference}/round2.SAV")
    set_tests_properties(fdps_original_field_ai_chest PROPERTIES LABELS "original-resources" TIMEOUT 30)
endif()
set(mode11_reference "${fdps_prologue_root}/field-ai-mode11")
foreach(mode IN ITEMS map duel)
    fdps_add_field_replay("spell13_${mode}" "ai-spell13-${mode}" "ai-spell13-${mode}")
endforeach()
foreach(spell IN ITEMS 20 20-clock 20-effect-clock 20-popup-clock 20-render-clock 20-render-clock-b 20-target-raster 20-popup-raster 21 21-clock 21-effect-clock 26 27 28 29 30 31 31-ray 33 33-clock 34 35 36 38 39)
    string(REGEX REPLACE "-(((effect|popup|render)-)?clock(-b)?|(target|popup)-raster)$" "" scenario "${spell}")
    fdps_add_field_replay("spell${spell}" "spell${scenario}" "spell${spell}")
endforeach()
foreach(variant IN ITEMS quake quake11)
    set(reference "${fdps_prologue_root}/field-player-${variant}")
    if(EXISTS "${reference}/AFTER-ACTORS.BIN" AND EXISTS "${reference}/fixture.sav")
        add_test(NAME fdps_original_field_player_${variant} COMMAND fdps_opening_reference_test
            "${FDPSSDL_ORIGINAL_INSTALL}" "${fdps_reference_cd2}" --player-${variant} "${reference}/fixture.sav" "${reference}")
        set_tests_properties(fdps_original_field_player_${variant} PROPERTIES LABELS "original-resources" TIMEOUT 30)
    endif()
endforeach()
foreach(variant IN ITEMS quake quake-alternate)
    set(quake_reference "${fdps_prologue_root}/field-ai-${variant}")
    if(EXISTS "${quake_reference}/round2.SAV" AND EXISTS "${quake_reference}/fixture.sav")
        add_test(NAME fdps_original_field_ai_${variant} COMMAND fdps_opening_reference_test
            "${FDPSSDL_ORIGINAL_INSTALL}" "${fdps_reference_cd1}" --ai-quake "${quake_reference}/fixture.sav" "${quake_reference}/round2.SAV")
        set_tests_properties(fdps_original_field_ai_${variant} PROPERTIES LABELS "original-resources" TIMEOUT 30)
    endif()
endforeach()
if(EXISTS "${mode11_reference}/round2.SAV" AND EXISTS "${mode11_reference}/fixture.sav")
    add_test(NAME fdps_original_field_ai_mode11 COMMAND fdps_opening_reference_test
        "${FDPSSDL_ORIGINAL_INSTALL}" "${fdps_reference_cd1}" --ai-mode11 "${mode11_reference}/fixture.sav" "${mode11_reference}/round2.SAV")
    set_tests_properties(fdps_original_field_ai_mode11 PROPERTIES LABELS "original-resources" TIMEOUT 30)
endif()
set(revival_reference "${fdps_prologue_root}/field-ai-revival")
if(EXISTS "${revival_reference}/round11.SAV" AND EXISTS "${revival_reference}/fixture.sav")
    add_test(NAME fdps_original_field_ai_revival COMMAND fdps_opening_reference_test
        "${FDPSSDL_ORIGINAL_INSTALL}" "${fdps_reference_cd2}" --ai-revival "${revival_reference}/fixture.sav" "${revival_reference}/round11.SAV")
    set_tests_properties(fdps_original_field_ai_revival PROPERTIES LABELS "original-resources" TIMEOUT 30)
endif()
if(EXISTS "${FDPSSDL_ORIGINAL_FIELD_SAVE_RECORDING}/round3.SAV")
    add_test(NAME fdps_original_field_information COMMAND fdps_opening_reference_test
        "${FDPSSDL_ORIGINAL_INSTALL}" "${fdps_reference_cd2}" --field-information "${FDPSSDL_ORIGINAL_FIELD_SAVE_RECORDING}/round3.SAV")
    set_tests_properties(fdps_original_field_information PROPERTIES LABELS "original-resources" TIMEOUT 30)
endif()
if(EXISTS "${fdps_prologue_root}/field-settings/settings.SAV" AND EXISTS "${FDPSSDL_ORIGINAL_FIELD_SAVE_RECORDING}/round3.SAV")
    add_test(NAME fdps_original_field_settings COMMAND fdps_opening_reference_test
        "${FDPSSDL_ORIGINAL_INSTALL}" "${fdps_reference_cd2}" --field-settings
        "${FDPSSDL_ORIGINAL_FIELD_SAVE_RECORDING}/round3.SAV" "${fdps_prologue_root}/field-settings/settings.SAV")
    set_tests_properties(fdps_original_field_settings PROPERTIES LABELS "original-resources" TIMEOUT 30)
endif()
foreach(command IN ITEMS equip give)
    set(reference "${fdps_prologue_root}/field-${command}")
    if(EXISTS "${reference}/AFTER-ACTORS.BIN" AND EXISTS "${FDPSSDL_ORIGINAL_FIELD_SAVE_RECORDING}/round3.SAV")
        set(option ${command})
        if(command STREQUAL "equip")
            set(option equipment)
        endif()
        add_test(NAME fdps_original_field_${option} COMMAND fdps_opening_reference_test
            "${FDPSSDL_ORIGINAL_INSTALL}" "${fdps_reference_cd2}" --field-${option}
            "${FDPSSDL_ORIGINAL_FIELD_SAVE_RECORDING}/round3.SAV" "${reference}")
        set_tests_properties(fdps_original_field_${option} PROPERTIES LABELS "original-resources" TIMEOUT 30)
    endif()
endforeach()
if(fdps_village_services_recording)
    add_test(NAME fdps_original_village_services COMMAND fdps_opening_reference_test
        "${FDPSSDL_ORIGINAL_INSTALL}" "${fdps_reference_cd1}" --village-services "${fdps_village_services_recording}")
    set_tests_properties(fdps_original_village_services PROPERTIES LABELS "original-resources" TIMEOUT 30)
endif()
if(fdps_bad_ending_recording)
    add_test(NAME fdps_original_stage26_result COMMAND fdps_opening_reference_test
        "${FDPSSDL_ORIGINAL_INSTALL}" "${fdps_reference_cd2}" --stage26-result "${fdps_bad_ending_recording}/fixture.sav")
    set_tests_properties(fdps_original_stage26_result PROPERTIES LABELS "original-resources" TIMEOUT 30)
endif()
if(fdps_player_spell_recording)
    add_test(NAME fdps_original_player_spell COMMAND fdps_opening_reference_test
        "${FDPSSDL_ORIGINAL_INSTALL}" "${fdps_reference_cd2}" --player-spell
        "${fdps_player_spell_recording}/fixture.sav" "${fdps_player_spell_recording}")
    set_tests_properties(fdps_original_player_spell PROPERTIES LABELS "original-resources" TIMEOUT 30)
endif()
if(fdps_church_recording)
    add_test(NAME fdps_original_church COMMAND fdps_opening_reference_test
        "${FDPSSDL_ORIGINAL_INSTALL}" "${fdps_reference_cd1}" --church "${fdps_church_recording}")
    set_tests_properties(fdps_original_church PROPERTIES LABELS "original-resources" TIMEOUT 30)
endif()
foreach(route IN ITEMS growth rank219 rank224 rank225 rankgap)
    set(recording "${fdps_prologue_root}/village-church-${route}")
    string(TOUPPER "${route}" fixture)
    if(EXISTS "${recording}/SHA256SUMS" AND EXISTS "${recording}/${fixture}.SAV" AND EXISTS "${recording}/${route}-slot1.SAV")
        add_test(NAME fdps_original_church_${route}_save COMMAND fdps_opening_reference_test
            "${FDPSSDL_ORIGINAL_INSTALL}" "${fdps_reference_cd2}" --church-rank
            "${recording}/${fixture}.SAV" "${recording}/${route}-slot1.SAV")
        set_tests_properties(fdps_original_church_${route}_save PROPERTIES LABELS "original-resources" TIMEOUT 30)
    endif()
endforeach()
foreach(case IN ITEMS spell_heal spell_status spell_off)
    if(fdps_${case}_recording)
        set(settlement "${fdps_${case}_recording}")
        if(case STREQUAL "spell_off" AND EXISTS "${settlement}/settlement/SHA256SUMS")
            set(settlement "${settlement}/settlement")
        endif()
        add_test(NAME fdps_original_${case} COMMAND fdps_opening_reference_test
            "${FDPSSDL_ORIGINAL_INSTALL}" "${fdps_reference_cd2}" --expanded-spell
            "${fdps_${case}_recording}/fixture.sav" "${settlement}")
        set_tests_properties(fdps_original_${case} PROPERTIES LABELS "original-resources" TIMEOUT 30)
    endif()
endforeach()
set(fdps_first_round_hud_recording "${FDPSSDL_ORIGINAL_FIRST_ROUND_HUD_RECORDING}")
if(NOT fdps_first_round_hud_recording AND FDPSSDL_ORIGINAL_FIRST_ROUND_RECORDING AND
   EXISTS "${FDPSSDL_ORIGINAL_FIRST_ROUND_RECORDING}/clocked-hud-sequence/SHA256SUMS")
    set(fdps_first_round_hud_recording "${FDPSSDL_ORIGINAL_FIRST_ROUND_RECORDING}/clocked-hud-sequence")
endif()
if(FDPSSDL_ORIGINAL_FIRST_ROUND_RECORDING AND fdps_first_round_hud_recording)
    add_test(NAME fdps_original_first_round_hud COMMAND fdps_opening_reference_test
        "${FDPSSDL_ORIGINAL_INSTALL}" "${fdps_reference_cd1}" --first-round-hud
        "${FDPSSDL_ORIGINAL_FIRST_ROUND_RECORDING}/dos/FDE.SAV" "${fdps_first_round_hud_recording}")
    set_tests_properties(fdps_original_first_round_hud PROPERTIES LABELS "original-resources" TIMEOUT 30)
endif()
if(FDPSSDL_ORIGINAL_FIRST_VICTORY_RECORDING)
    add_test(NAME fdps_original_first_target_raster COMMAND fdps_opening_reference_test
        "${FDPSSDL_ORIGINAL_INSTALL}" "${fdps_reference_cd1}" --first-target-raster
        "${FDPSSDL_ORIGINAL_FIRST_VICTORY_RECORDING}/dos/FDE.SAV")
    set_tests_properties(fdps_original_first_target_raster PROPERTIES LABELS "original-resources" TIMEOUT 30)
endif()
if(FDPSSDL_ORIGINAL_FIRST_VICTORY_RECORDING AND FDPSSDL_ORIGINAL_FIRST_VICTORY_CLOCK_RECORDING)
    add_test(NAME fdps_original_first_victory_dialogue COMMAND fdps_opening_reference_test
        "${FDPSSDL_ORIGINAL_INSTALL}" "${fdps_reference_cd1}" --first-victory-dialogue
        "${FDPSSDL_ORIGINAL_FIRST_VICTORY_RECORDING}" "${FDPSSDL_ORIGINAL_FIRST_VICTORY_CLOCK_RECORDING}")
    set_tests_properties(fdps_original_first_victory_dialogue PROPERTIES LABELS "original-resources" TIMEOUT 30)
endif()
if(FDPSSDL_ORIGINAL_DEFEAT_RECORDING)
    add_test(NAME fdps_original_defeat_presentation COMMAND fdps_opening_reference_test
        "${FDPSSDL_ORIGINAL_INSTALL}" "${fdps_reference_cd1}" --defeat-presentation
        "${FDPSSDL_ORIGINAL_DEFEAT_RECORDING}/dos/FDE.SAV" "${FDPSSDL_ORIGINAL_DEFEAT_RECORDING}")
    set_tests_properties(fdps_original_defeat_presentation PROPERTIES LABELS "original-resources" TIMEOUT 30)
endif()
if(FDPSSDL_ORIGINAL_FINAL_FIELD_RECORDING)
    add_test(NAME fdps_original_final_victory_script COMMAND fdps_opening_reference_test
        "${FDPSSDL_ORIGINAL_INSTALL}" "${fdps_reference_cd2}" --final-victory-script
        "${FDPSSDL_ORIGINAL_FINAL_FIELD_RECORDING}/dos/FDE.SAV" "${FDPSSDL_ORIGINAL_FINAL_FIELD_RECORDING}")
    set_tests_properties(fdps_original_final_victory_script PROPERTIES LABELS "original-resources" TIMEOUT 30)
endif()
if(FDPSSDL_ORIGINAL_COMPLETE_ENDING_RECORDING)
    set(recording "${FDPSSDL_ORIGINAL_COMPLETE_ENDING_RECORDING}")
    add_test(NAME fdps_original_final_victory_raster COMMAND fdps_opening_reference_test
        "${FDPSSDL_ORIGINAL_INSTALL}" "${fdps_reference_cd2}" --final-victory-raster
        "${recording}/dos/FDE.SAV" "${recording}")
    set_tests_properties(fdps_original_final_victory_raster PROPERTIES LABELS "original-resources" TIMEOUT 30)
endif()
if(FDPSSDL_ORIGINAL_FINAL_FIELD_CLOCK_RECORDING)
    set(recording "${FDPSSDL_ORIGINAL_FINAL_FIELD_CLOCK_RECORDING}")
    add_test(NAME fdps_original_final_field_clock COMMAND fdps_opening_reference_test
        "${FDPSSDL_ORIGINAL_INSTALL}" "${fdps_reference_cd2}" --final-field-clock
        "${recording}/dos/FDE.SAV" "${recording}")
    set_tests_properties(fdps_original_final_field_clock PROPERTIES LABELS "original-resources" TIMEOUT 30)
endif()
if(FDPSSDL_ORIGINAL_FINAL_TARGET_RECORDING)
    set(recording "${FDPSSDL_ORIGINAL_FINAL_TARGET_RECORDING}")
    add_test(NAME fdps_original_final_target_clock COMMAND fdps_opening_reference_test
        "${FDPSSDL_ORIGINAL_INSTALL}" "${fdps_reference_cd2}" --final-target-clock
        "${recording}/fixture.sav" "${recording}")
    set_tests_properties(fdps_original_final_target_clock PROPERTIES LABELS "original-resources" TIMEOUT 30)
endif()
if(FDPSSDL_ORIGINAL_FINAL_DIALOGUE_RECORDING)
    add_test(NAME fdps_original_final_dialogue_transition COMMAND fdps_opening_reference_test
        "${FDPSSDL_ORIGINAL_INSTALL}" "${fdps_reference_cd2}" --final-dialogue-transition
        "${FDPSSDL_ORIGINAL_FINAL_DIALOGUE_RECORDING}/dos/FDE.SAV" "${FDPSSDL_ORIGINAL_FINAL_DIALOGUE_RECORDING}")
    set_tests_properties(fdps_original_final_dialogue_transition PROPERTIES LABELS "original-resources" TIMEOUT 30)
endif()

if(FDPSSDL_ORIGINAL_FINAL_ARRIVAL_RECORDING)
    set(evidence "${FDPSSDL_ORIGINAL_FINAL_ARRIVAL_RECORDING}")
    set(arrival_args)
    if(EXISTS "${evidence}/first-hold-actor-timing/SHA256SUMS")
        list(APPEND arrival_args --with-hold)
    endif()
    if(EXISTS "${evidence}/confirmation-and-hold-clock/SHA256SUMS")
        list(APPEND arrival_args --with-first-frames)
    endif()
    add_test(NAME fdps_original_final_arrival COMMAND fdps_opening_reference_test
        "${FDPSSDL_ORIGINAL_INSTALL}" "${fdps_reference_cd2}" --final-arrival
        "${evidence}/dos/FDE.SAV" "${evidence}" ${arrival_args})
    set_tests_properties(fdps_original_final_arrival PROPERTIES LABELS "original-resources" TIMEOUT 30)
endif()

if(FDPSSDL_ORIGINAL_ARRIVAL_STRATEGY_RECORDINGS)
    foreach(variant IN ITEMS 7 7-latched 45 46)
        string(REGEX MATCH "^[0-9]+" event "${variant}")
        string(REPLACE "-" "_" suffix "${variant}")
        set(disc 1)
        if(event GREATER 7)
            set(disc 2)
        endif()
        set(evidence "${FDPSSDL_ORIGINAL_ARRIVAL_STRATEGY_RECORDINGS}/arrival-event-${variant}")
        add_test(NAME fdps_original_arrival_${suffix} COMMAND fdps_opening_reference_test
            "${FDPSSDL_ORIGINAL_INSTALL}" "${fdps_reference_cd${disc}}" --strategy-arrival
            "${evidence}/dos/FDE.SAV" "${evidence}" "${event}")
        set_tests_properties(fdps_original_arrival_${suffix} PROPERTIES LABELS "original-resources" TIMEOUT 30)
    endforeach()
endif()

if(FDPSSDL_ORIGINAL_ARRIVAL_REINFORCEMENT_RECORDINGS)
    set(fdps_reference_reinforcement_events 4 16)
    foreach(event IN ITEMS 29 30)
        if(EXISTS "${FDPSSDL_ORIGINAL_ARRIVAL_REINFORCEMENT_RECORDINGS}/arrival-event-${event}/SHA256SUMS")
            list(APPEND fdps_reference_reinforcement_events ${event})
        endif()
    endforeach()
    foreach(event IN LISTS fdps_reference_reinforcement_events)
        set(evidence "${FDPSSDL_ORIGINAL_ARRIVAL_REINFORCEMENT_RECORDINGS}/arrival-event-${event}")
        set(disc 1)
        if(event GREATER 16)
            set(disc 2)
        endif()
        add_test(NAME fdps_original_arrival_${event} COMMAND fdps_opening_reference_test
            "${FDPSSDL_ORIGINAL_INSTALL}" "${fdps_reference_cd${disc}}" --reinforcement-arrival
            "${evidence}/dos/FDE.SAV" "${evidence}" "${event}")
        set_tests_properties(fdps_original_arrival_${event} PROPERTIES LABELS "original-resources" TIMEOUT 30)
    endforeach()
    foreach(event IN ITEMS 12 13)
        set(evidence "${FDPSSDL_ORIGINAL_ARRIVAL_REINFORCEMENT_RECORDINGS}/arrival-event-${event}")
        if(NOT EXISTS "${evidence}/SHA256SUMS")
            continue()
        endif()
        list(APPEND fdps_reference_map07_arrivals ${event})
        add_test(NAME fdps_original_arrival_${event} COMMAND fdps_opening_reference_test
            "${FDPSSDL_ORIGINAL_INSTALL}" "${fdps_reference_cd1}" --map07-arrival
            "${evidence}/dos/FDE.SAV" "${evidence}" "${event}")
        set_tests_properties(fdps_original_arrival_${event} PROPERTIES LABELS "original-resources" TIMEOUT 30)
    endforeach()
    foreach(event IN ITEMS 22 27 28 35 37 38 39 41)
        set(evidence "${FDPSSDL_ORIGINAL_ARRIVAL_REINFORCEMENT_RECORDINGS}/arrival-event-${event}/native-wgc")
        if(NOT EXISTS "${evidence}/SHA256SUMS")
            continue()
        endif()
        list(APPEND fdps_reference_landings ${event})
        set(disc 2)
        if(event EQUAL 22)
            set(disc 1)
        endif()
        add_test(NAME fdps_original_arrival_${event} COMMAND fdps_opening_reference_test
            "${FDPSSDL_ORIGINAL_INSTALL}" "${fdps_reference_cd${disc}}" --landing-event
            "${evidence}/dos/FDE.SAV" "${evidence}" "${event}")
        set_tests_properties(fdps_original_arrival_${event} PROPERTIES LABELS "original-resources" TIMEOUT 30)
    endforeach()
endif()

foreach(event IN ITEMS 0 3 5 6 9 10 14 17 19 23 24 25 26 36 40 44)
    set(disc 2)
    if(event LESS_EQUAL 25)
        set(disc 1)
    endif()
    set(FDPSSDL_ORIGINAL_TURN_EVENT_${event}_RECORDING "" CACHE PATH "Local DOSBox-X recording of FDPS turn event ${event}")
    if(FDPSSDL_ORIGINAL_TURN_EVENT_${event}_RECORDING)
        set(recording "${FDPSSDL_ORIGINAL_TURN_EVENT_${event}_RECORDING}")
        set(turns main)
        if(event EQUAL 3)
            add_test(NAME fdps_original_stage1_result COMMAND fdps_opening_reference_test
                "${FDPSSDL_ORIGINAL_INSTALL}" "${fdps_reference_cd1}" --stage1-result "${recording}/dos/FDE.SAV")
            set_tests_properties(fdps_original_stage1_result PROPERTIES LABELS "original-resources" TIMEOUT 30)
        elseif(event EQUAL 6)
            set(turns 3 5)
        elseif(event EQUAL 9)
            add_test(NAME fdps_original_stage6_result COMMAND fdps_opening_reference_test
                "${FDPSSDL_ORIGINAL_INSTALL}" "${fdps_reference_cd1}" --stage6-result "${recording}/dos/FDE.SAV")
            set_tests_properties(fdps_original_stage6_result PROPERTIES LABELS "original-resources" TIMEOUT 30)
        elseif(event EQUAL 10)
            set(turns 1 3 4 10 12)
        elseif(event EQUAL 17)
            list(APPEND turns 7)
        elseif(event EQUAL 36)
            set(turns 5 7 8 10 13 15)
        elseif(event EQUAL 23)
            list(APPEND turns 15)
        elseif(event EQUAL 24)
            list(APPEND turns 9)
        elseif(event EQUAL 25)
            list(APPEND turns 13)
            add_test(NAME fdps_original_stage17_result COMMAND fdps_opening_reference_test
                "${FDPSSDL_ORIGINAL_INSTALL}" "${fdps_reference_cd1}" --stage17-result "${recording}/turn13/dos/FDE.SAV")
            set_tests_properties(fdps_original_stage17_result PROPERTIES LABELS "original-resources" TIMEOUT 30)
        endif()
        foreach(turn IN LISTS turns)
            set(test "fdps_original_turn_event_${event}")
            set(evidence "${recording}")
            if(NOT turn STREQUAL "main")
                string(APPEND test "_turn${turn}")
                string(APPEND evidence "/turn${turn}")
            endif()
            add_test(NAME ${test} COMMAND fdps_opening_reference_test
                "${FDPSSDL_ORIGINAL_INSTALL}" "${fdps_reference_cd${disc}}" --turn-event
                "${evidence}/dos/FDE.SAV" "${evidence}" "${event}")
            set_tests_properties(${test} PROPERTIES LABELS "original-resources" TIMEOUT 30)
            if(event EQUAL 5 AND EXISTS "${evidence}/render-latches/SHA256SUMS")
                add_test(NAME fdps_original_event5_loss_frame COMMAND fdps_opening_reference_test
                    "${FDPSSDL_ORIGINAL_INSTALL}" "${fdps_reference_cd1}" --turn-event
                    "${evidence}/dos/FDE.SAV" "${evidence}" 5 "${evidence}/render-latches")
                set_tests_properties(fdps_original_event5_loss_frame PROPERTIES LABELS "original-resources" TIMEOUT 30)
            endif()
            if(event EQUAL 10 AND turn EQUAL 4 AND EXISTS "${evidence}/spell-impact/SHA256SUMS")
                add_test(NAME fdps_original_event10_ally_spell_damage COMMAND fdps_opening_reference_test
                    "${FDPSSDL_ORIGINAL_INSTALL}" "${fdps_reference_cd1}" --field-ally-spell-damage
                    "${evidence}/dos/FDE.SAV" "${evidence}/spell-impact")
                set_tests_properties(fdps_original_event10_ally_spell_damage PROPERTIES LABELS "original-resources" TIMEOUT 30)
            endif()
            if(event EQUAL 10 AND turn EQUAL 12 AND EXISTS "${evidence}/render-latches/SHA256SUMS")
                add_test(NAME fdps_original_event10_first_page COMMAND fdps_opening_reference_test
                    "${FDPSSDL_ORIGINAL_INSTALL}" "${fdps_reference_cd1}" --turn-event
                    "${evidence}/dos/FDE.SAV" "${evidence}" 10 "${evidence}/render-latches")
                set_tests_properties(fdps_original_event10_first_page PROPERTIES LABELS "original-resources" TIMEOUT 30)
            endif()
        endforeach()
    endif()
    if(NOT (event EQUAL 3 OR event EQUAL 26 OR event EQUAL 44))
        continue()
    endif()
    set(FDPSSDL_ORIGINAL_AI_SPELL_${event}_RECORDING "" CACHE PATH "Local DOSBox-X spell choices in the event ${event} fixture")
    if(FDPSSDL_ORIGINAL_AI_SPELL_${event}_RECORDING)
        set(recording "${FDPSSDL_ORIGINAL_AI_SPELL_${event}_RECORDING}")
        add_test(NAME fdps_original_ai_spell_${event} COMMAND fdps_opening_reference_test
            "${FDPSSDL_ORIGINAL_INSTALL}" "${fdps_reference_cd${disc}}" --ai-spell
            "${recording}/dos/FDE.SAV" "${recording}" "${event}")
        set_tests_properties(fdps_original_ai_spell_${event} PROPERTIES LABELS "original-resources" TIMEOUT 30)
    endif()
endforeach()

foreach(event IN ITEMS 15 31 34)
    set(FDPSSDL_ORIGINAL_TURN_EVENT_${event}_RECORDING "" CACHE PATH "Local DOSBox-X recording of FDPS turn event ${event}")
    set(recording "${FDPSSDL_ORIGINAL_TURN_EVENT_${event}_RECORDING}")
    if(NOT recording)
        continue()
    endif()
    set(disc 2)
    if(event EQUAL 15)
        set(disc 1)
        set(turns 3 6 7 8 9 10 11 12 13 19)
    elseif(event EQUAL 31)
        set(turns 1 3 5 8 9)
    else()
        set(turns 1 2 3 4 5 7 15)
    endif()
    foreach(turn IN LISTS turns)
        set(evidence "${recording}/turn${turn}")
        if(EXISTS "${evidence}/EVENT-ORDER-HEADER.BIN" AND EXISTS "${evidence}/SHA256SUMS")
            set(test "fdps_original_turn_event_${event}_turn${turn}")
            add_test(NAME ${test} COMMAND fdps_opening_reference_test
                "${FDPSSDL_ORIGINAL_INSTALL}" "${fdps_reference_cd${disc}}" --ordered-turn-event
                "${evidence}/dos/FDE.SAV" "${evidence}" "${event}")
            set_tests_properties(${test} PROPERTIES LABELS "original-resources" TIMEOUT 30)
        endif()
    endforeach()
endforeach()

if(FDPSSDL_ORIGINAL_FIELD_SPELL_RECORDING)
    add_test(NAME fdps_original_field_spell_damage COMMAND fdps_opening_reference_test
        "${FDPSSDL_ORIGINAL_INSTALL}" "${fdps_reference_cd2}" --field-spell-damage
        "${FDPSSDL_ORIGINAL_FIELD_SPELL_RECORDING}/dos/FDE.SAV" "${FDPSSDL_ORIGINAL_FIELD_SPELL_RECORDING}")
    set_tests_properties(fdps_original_field_spell_damage PROPERTIES LABELS "original-resources" TIMEOUT 30)
endif()

if(FDPSSDL_ORIGINAL_FIELD_AI_ATTACK_RECORDING)
    set(recording "${FDPSSDL_ORIGINAL_FIELD_AI_ATTACK_RECORDING}")
    add_test(NAME fdps_original_field_ai_attack COMMAND fdps_opening_reference_test
        "${FDPSSDL_ORIGINAL_INSTALL}" "${fdps_reference_cd2}" --field-ai-attack
        "${recording}/dos/FDE.SAV" "${recording}")
    set_tests_properties(fdps_original_field_ai_attack PROPERTIES LABELS "original-resources" TIMEOUT 30)
endif()

if(FDPSSDL_ORIGINAL_FIELD_AI_REWARD_RECORDING)
    set(recording "${FDPSSDL_ORIGINAL_FIELD_AI_REWARD_RECORDING}")
    add_test(NAME fdps_original_field_ai_reward COMMAND fdps_opening_reference_test
        "${FDPSSDL_ORIGINAL_INSTALL}" "${fdps_reference_cd2}" --field-ai-reward
        "${recording}/seed.SAV" "${recording}")
    set_tests_properties(fdps_original_field_ai_reward PROPERTIES LABELS "original-resources" TIMEOUT 30)
endif()

if(FDPSSDL_ORIGINAL_MARCH_OPEN_RECORDING)
    set(recording "${FDPSSDL_ORIGINAL_MARCH_OPEN_RECORDING}")
    add_test(NAME fdps_original_march_open COMMAND fdps_opening_reference_test
        "${FDPSSDL_ORIGINAL_INSTALL}" "${fdps_reference_cd2}" --march-open
        "${recording}/seed.SAV" "${recording}")
    set_tests_properties(fdps_original_march_open PROPERTIES LABELS "original-resources" TIMEOUT 30)
endif()

if(FDPSSDL_ORIGINAL_MARCH_REPLY_RECORDING)
    set(recording "${FDPSSDL_ORIGINAL_MARCH_REPLY_RECORDING}")
    add_test(NAME fdps_original_march_reply COMMAND fdps_opening_reference_test
        "${FDPSSDL_ORIGINAL_INSTALL}" "${fdps_reference_cd2}" --march-reply
        "${recording}/seed.SAV" "${recording}")
    set_tests_properties(fdps_original_march_reply PROPERTIES LABELS "original-resources" TIMEOUT 30)
endif()

if(FDPSSDL_ORIGINAL_FIELD_AI_ROUND_RECORDING)
    set(recording "${FDPSSDL_ORIGINAL_FIELD_AI_ROUND_RECORDING}")
    add_test(NAME fdps_original_field_ai_round COMMAND fdps_opening_reference_test
        "${FDPSSDL_ORIGINAL_INSTALL}" "${fdps_reference_cd2}" --field-ai-round
        "${recording}/dos/FDE.SAV" "${recording}")
    set_tests_properties(fdps_original_field_ai_round PROPERTIES LABELS "original-resources" TIMEOUT 30)
endif()

if(FDPSSDL_ORIGINAL_FIELD_AI_RETURN_RECORDING)
    set(recording "${FDPSSDL_ORIGINAL_FIELD_AI_RETURN_RECORDING}")
    add_test(NAME fdps_original_field_ai_returns COMMAND fdps_opening_reference_test
        "${FDPSSDL_ORIGINAL_INSTALL}" "${fdps_reference_cd2}" --field-ai-returns
        "${recording}/dos/FDE.SAV" "${recording}")
    set_tests_properties(fdps_original_field_ai_returns PROPERTIES LABELS "original-resources" TIMEOUT 30)
endif()

if(FDPSSDL_ORIGINAL_FIELD_ROUND_REST_RECORDING)
    set(recording "${FDPSSDL_ORIGINAL_FIELD_ROUND_REST_RECORDING}")
    add_test(NAME fdps_original_field_round_rest COMMAND fdps_opening_reference_test
        "${FDPSSDL_ORIGINAL_INSTALL}" "${fdps_reference_cd2}" --field-round-rest
        "${recording}/dos/FDE.SAV" "${recording}")
    set_tests_properties(fdps_original_field_round_rest PROPERTIES LABELS "original-resources" TIMEOUT 30)
endif()

add_test(NAME fdps_original_resources COMMAND ${Python3_EXECUTABLE} -B
    "${PROJECT_SOURCE_DIR}/tests/fdps/original_resources.py"
    "${FDPSSDL_ORIGINAL_INSTALL}" "${fdps_reference_cd1}" "${fdps_reference_cd2}"
    "$<TARGET_FILE:fdps_vfs_inspect>" "$<TARGET_FILE:fdps_map_inspect>"
    "$<TARGET_FILE:fdps_cel_test>" "$<TARGET_FILE:fdps_saf_test>"
    "$<TARGET_FILE:fdps_wav_test>" "$<TARGET_FILE:fdpssdl>")
set_tests_properties(fdps_original_resources PROPERTIES
    WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}" LABELS "original-resources" TIMEOUT 420)
