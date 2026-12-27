add_executable(fd2_bgm_test
    tests/fd2/bgm_test.c
    src/fd2/bgm.cpp
    src/fd2/archive.c
    src/third_party/nukedopl3.c
    src/third_party/model_ail.c
)
target_link_libraries(fd2_bgm_test PRIVATE ${FD2SDL_SDL3_TARGET})
add_test(NAME bgm COMMAND fd2_bgm_test)

add_executable(fd2_field_game_attack_test
    tests/fd2/field_game_attack_test.c
    $<TARGET_OBJECTS:fd2sdl_core>
)
target_link_libraries(fd2_field_game_attack_test PRIVATE
    ${FD2SDL_SDL3_TARGET}
)
add_test(NAME field_game_attack COMMAND fd2_field_game_attack_test)

# 由 tools/verify_fd2_*.py 与本地验证过的 LE 镜像配对，常规测试不需要 Unicorn。
foreach(probe IN ITEMS growth strike result ending prepare event bgm visual)
    add_executable(fd2_${probe}_probe EXCLUDE_FROM_ALL
        tests/fd2/${probe}_probe.c
        $<TARGET_OBJECTS:fd2sdl_core>)
    target_link_libraries(fd2_${probe}_probe PRIVATE ${FD2SDL_SDL3_TARGET})
endforeach()
foreach(probe IN ITEMS preparation common_event)
    add_executable(fd2_${probe}_domain_probe EXCLUDE_FROM_ALL
        tools/ida/${probe}_domain_probe.c $<TARGET_OBJECTS:fd2sdl_core>)
    target_link_libraries(fd2_${probe}_domain_probe PRIVATE ${FD2SDL_SDL3_TARGET})
endforeach()

add_executable(fd2_field_magic_commit_test
    tests/fd2/field_magic_commit_test.c
    $<TARGET_OBJECTS:fd2sdl_core>)
target_link_libraries(fd2_field_magic_commit_test PRIVATE ${FD2SDL_SDL3_TARGET})
add_test(NAME field_magic_commit COMMAND fd2_field_magic_commit_test)
add_test(NAME field_ai_magic_matrix COMMAND fd2_field_magic_commit_test --ai-matrix)
add_test(NAME field_ai_magic_immunity COMMAND fd2_field_magic_commit_test --ai-immunity)

add_executable(fd2_field_turn_test
    tests/fd2/field_turn_test.c
    $<TARGET_OBJECTS:fd2sdl_core>
)
target_link_libraries(fd2_field_turn_test PRIVATE ${FD2SDL_SDL3_TARGET})
add_test(NAME field_turn COMMAND fd2_field_turn_test)

add_executable(fd2_field_save_test
    tests/fd2/field_save_test.c
    $<TARGET_OBJECTS:fd2sdl_core>
)
target_link_libraries(fd2_field_save_test PRIVATE
    ${FD2SDL_SDL3_TARGET}
)
add_test(NAME field_save COMMAND fd2_field_save_test)
add_test(NAME field_active_rejection COMMAND fd2_field_save_test --active-rejection)
if(WIN32)
    add_test(NAME field_locked_recovery COMMAND fd2_field_save_test --locked-recovery)
endif()

add_executable(fd2_field_chest_test tests/fd2/field_chest_test.c $<TARGET_OBJECTS:fd2sdl_core>)
target_link_libraries(fd2_field_chest_test PRIVATE ${FD2SDL_SDL3_TARGET})
add_test(NAME field_chest COMMAND fd2_field_chest_test)

add_executable(fd2_battle_animation_test
    tests/fd2/battle_animation_test.c
    src/fd2/figani.c src/fd2/magic_fx.c src/fd2/tile.c src/fd2/field_page.c src/fd2/field_info.c src/fd2/field_visual.c src/fd2/field_item.c src/fd2/field_magic.c src/fd2/field_unit.c src/fd2/field_unit_base.c
    src/fd2/field_unit_stats.c src/fd2/field_attack.c src/fd2/field_path.c src/fd2/field_move_profile.c
    src/fd2/map_sprite.c src/fd2/image.c src/fd2/archive.c src/fd2/portrait.c src/fd2/text.c src/fd2/font.c src/fd2/field.c src/fd2/shape.c
    src/common/font/glyph16.c
    src/fd2/audio_pcm.c src/fd2/field_effect.c src/fd2/field_audio.c)
target_link_libraries(fd2_battle_animation_test PRIVATE ${FD2SDL_SDL3_TARGET})
add_test(NAME battle_animation COMMAND fd2_battle_animation_test)

add_executable(fd2_field_prepare_play_test
    tests/fd2/field_prepare_play_test.c
    $<TARGET_OBJECTS:fd2sdl_core>)
target_link_libraries(fd2_field_prepare_play_test PRIVATE ${FD2SDL_SDL3_TARGET})
add_test(NAME field_prepare_play COMMAND fd2_field_prepare_play_test)
add_test(NAME field_prepare_changed_slot COMMAND fd2_field_prepare_play_test --changed-slot)
add_test(NAME field_prepare_notown_slots COMMAND fd2_field_prepare_play_test --notown-slots)
set_tests_properties(field_prepare_play field_prepare_changed_slot field_prepare_notown_slots PROPERTIES TIMEOUT 30)

add_executable(fd2_scene_handoff_test
    tests/fd2/scene_handoff_test.c
    $<TARGET_OBJECTS:fd2sdl_core>)
target_link_libraries(fd2_scene_handoff_test PRIVATE ${FD2SDL_SDL3_TARGET})
add_test(NAME scene_handoff COMMAND fd2_scene_handoff_test)
add_test(NAME scene_transition COMMAND fd2_scene_handoff_test --b5)
set_tests_properties(scene_handoff scene_transition PROPERTIES TIMEOUT 30)

add_executable(fd2_scene_cinematic_test tests/fd2/scene_cinematic_test.c $<TARGET_OBJECTS:fd2sdl_core>)
target_link_libraries(fd2_scene_cinematic_test PRIVATE ${FD2SDL_SDL3_TARGET})
add_test(NAME scene_cinematic COMMAND fd2_scene_cinematic_test)
set_tests_properties(scene_cinematic PROPERTIES TIMEOUT 30)

# 正式快速入口：无效音频后端不得使玩法初始化失败；dummy video不算窗口验收。
add_test(NAME audio_unavailable_field_quick_entry
    COMMAND ${CMAKE_COMMAND} -DAPP=$<TARGET_FILE:fd2sdl>
        -DROOT=${PROJECT_SOURCE_DIR}
        -P ${PROJECT_SOURCE_DIR}/tests/fd2/audio_unavailable_field_once.cmake)
set_tests_properties(audio_unavailable_field_quick_entry PROPERTIES
    TIMEOUT 60 LABELS "audio;integration;headless")

add_test(NAME title_animation_owner COMMAND fd2_main_title_resource_test --animation-owner)
add_test(NAME resource COMMAND fd2_resource_test)
add_test(NAME save COMMAND fd2_save_test)
set_tests_properties(resource save battle_animation PROPERTIES TIMEOUT 30)

# 仅该测试重新编译正式循环并替换依赖，兼容 MSVC，不给生产代码增加钩子。
add_executable(fd2_field_play_result_test
    tests/fd2/field_play_result_test.c
    src/fd2/field_play.c
    $<TARGET_OBJECTS:fd2sdl_core>
)
target_link_libraries(fd2_field_play_result_test PRIVATE ${FD2SDL_SDL3_TARGET})
target_compile_definitions(fd2_field_play_result_test PRIVATE
    fd2_delay_ms=__wrap_fd2_delay_ms
    fd2_wait_ticks=__wrap_fd2_wait_ticks
    fd2_vga_delay_ms=__wrap_fd2_vga_delay_ms
    fd2_vga_wait_ticks=__wrap_fd2_vga_wait_ticks
    fd2_bios_tick_low_ns=__wrap_fd2_bios_tick_low_ns
    fd2_bios_tick_signed_ns=__wrap_fd2_bios_tick_signed_ns
    fd2_field_water_tick_live=__wrap_fd2_field_water_tick_live
    fd2_input_clear_keys=__wrap_fd2_input_clear_keys
    fd2_input_take_key=__wrap_fd2_input_take_key
    fd2_input_has_any_key=__wrap_fd2_input_has_any_key
    fd2_field_game_render=__wrap_fd2_field_game_render
    fd2_field_game_runtime_refresh=__wrap_fd2_field_game_runtime_refresh
    fd2_field_game_runtime_menu_refresh=__wrap_fd2_field_game_runtime_menu_refresh
    fd2_field_round_play=__wrap_fd2_field_round_play
    fd2_field_phase_play=__wrap_fd2_field_phase_play
    fd2_field_round_is_ready=__wrap_fd2_field_round_is_ready
    fd2_field_phase_is_ready=__wrap_fd2_field_phase_is_ready
    fd2_field_game_close=__wrap_fd2_field_game_close
    fd2_field_game_animate_command=__wrap_fd2_field_game_animate_command
    fd2_field_game_open=__wrap_fd2_field_game_open
    fd2_field_game_open_from_roster=__wrap_fd2_field_game_open_from_roster
    fd2_field_game_process_automatic_action_visual=__wrap_fd2_field_game_process_automatic_action_visual
    fd2_scene_play_common_step=__wrap_fd2_scene_play_common_step
    fd2_field_game_set_loot_preflight=__wrap_fd2_field_game_set_loot_preflight
    fd2_field_game_settlement_prepare=__wrap_fd2_field_game_settlement_prepare
    fd2_field_game_settlement_commit=__wrap_fd2_field_game_settlement_commit
    fd2_scene_play_stage_victory=__wrap_fd2_scene_play_stage_victory
    fd2_scene_play_game_over=__wrap_fd2_scene_play_game_over
    fd2_vga_present=__wrap_fd2_vga_present
    fd2_vga_upload_current_frame=__wrap_fd2_vga_upload_current_frame
    fd2_vga_present_timed=__wrap_fd2_vga_present_timed
    fd2_input_take_action=__wrap_fd2_input_take_action
    fd2_field_game_open_detail=__wrap_fd2_field_game_open_detail
    fd2_field_game_close_detail=__wrap_fd2_field_game_close_detail
    fd2_field_game_animate_detail=__wrap_fd2_field_game_animate_detail
    fd2_field_game_confirm_cursor=__wrap_fd2_field_game_confirm_cursor
    fd2_field_game_execute_move=__wrap_fd2_field_game_execute_move
    fd2_field_game_animate_system_menu=__wrap_fd2_field_game_animate_system_menu
    fd2_field_game_execute_storage_action=__wrap_fd2_field_game_execute_storage_action
    fd2_field_game_runtime_summary_refresh=__wrap_fd2_field_game_runtime_summary_refresh
    fd2_field_game_march=__wrap_fd2_field_game_march
    fd2_bgm_play=__wrap_fd2_bgm_play
    fd2_bgm_stop=__wrap_fd2_bgm_stop
    fd2_bgm_current_track=__wrap_fd2_bgm_current_track
    fd2_bgm_set_music_enabled=__wrap_fd2_bgm_set_music_enabled)
add_test(NAME field_play_result COMMAND fd2_field_play_result_test)
set_tests_properties(field_play_result PROPERTIES TIMEOUT 10)

add_executable(fd2_bgm_native_sequence_test tests/fd2/bgm_native_sequence_test.cpp
    src/fd2/archive.c src/third_party/nukedopl3.c src/third_party/model_ail.c)
target_link_libraries(fd2_bgm_native_sequence_test PRIVATE ${FD2SDL_SDL3_TARGET})
add_test(NAME bgm_native_sequence COMMAND fd2_bgm_native_sequence_test)

add_executable(fd2_bgm_bank_resource_failure_test tests/fd2/bgm_bank_resource_failure_test.cpp
    src/fd2/archive.c src/third_party/nukedopl3.c src/third_party/model_ail.c)
target_link_libraries(fd2_bgm_bank_resource_failure_test PRIVATE ${FD2SDL_SDL3_TARGET})
add_test(NAME bgm_bank_resource_failure COMMAND fd2_bgm_bank_resource_failure_test)

# 用显式缺失状态区分没有原资源与断言失败，不让 CTest 报成通过。
set(FD2SDL_REPLAY_ORIGINAL "${PROJECT_SOURCE_DIR}/original_game" CACHE PATH "FD2 data directory for offscreen replays")
set(fd2_original_files)
set(fd2_replay_files)
foreach(file IN ITEMS ANI.DAT BG.DAT DATO.DAT FDFIELD.DAT FDICON.B24 FDMUS.DAT
    FDOTHER.DAT FDSHAP.DAT FDTXT.DAT FIGANI.DAT SAMPLE.AD START.SAV TAI.DAT)
    list(APPEND fd2_original_files "${PROJECT_SOURCE_DIR}/original_game/${file}")
    list(APPEND fd2_replay_files "${FD2SDL_REPLAY_ORIGINAL}/${file}")
endforeach()
set(fd2_save_tests field_save field_active_rejection field_prepare_play field_prepare_changed_slot field_prepare_notown_slots)
if(WIN32)
    list(APPEND fd2_save_tests field_locked_recovery)
endif()
set(fd2_original_tests bgm bgm_native_sequence bgm_bank_resource_failure field_game_attack field_magic_commit
    field_ai_magic_matrix field_ai_magic_immunity field_turn
    ${fd2_save_tests} field_chest battle_animation scene_handoff scene_transition scene_cinematic
    audio_unavailable_field_quick_entry resource save field_play_result title_animation_owner)
set_tests_properties(${fd2_original_tests} PROPERTIES
    WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}"
    REQUIRED_FILES "${fd2_original_files}")
set_property(TEST ${fd2_original_tests} APPEND PROPERTY LABELS original-resources)

# 读钟和等待须使用同一时间源，单独编译游戏与 VGA。交付程序不含回放入口。
add_executable(fd2_replay_test tests/fd2/replay_test.c src/fd2/field_play.c
    src/fd2/field_prepare_play.c src/common/video/vga_core.c ${FD2SDL_CORE_SOURCES})
target_compile_definitions(fd2_replay_test PRIVATE FD2SDL_TEST_REPLAY
    SDL_RenderPresent=fd_replay_present
    SDL_GetTicksNS=fd_replay_ticks_ns SDL_GetTicks=fd_replay_ticks
    SDL_Delay=fd_replay_delay SDL_DelayPrecise=fd_replay_delay_ns)
if(FD2SDL_TEST_FLOW_TRACE)
    target_compile_definitions(fd2_replay_test PRIVATE FD2SDL_TEST_FLOW_TRACE)
    target_sources(fd2_replay_test PRIVATE tests/fd2/flow_trace.c)
endif()
target_link_libraries(fd2_replay_test PRIVATE fd_replay fd2_launcher)
foreach(scenario IN ITEMS title wait attack lethal cancel)
    fd_add_replay(fd2_${scenario}_replay fd2_replay_test fd2 ${scenario} "${FD2SDL_REPLAY_ORIGINAL}")
    set_tests_properties(fd2_${scenario}_replay PROPERTIES REQUIRED_FILES "${fd2_replay_files}")
endforeach()
set(FD2SDL_TITLE_REFERENCE "" CACHE PATH "DOSBox-X title-menu recording for offscreen replay")
if(FD2SDL_TITLE_REFERENCE)
    fd_add_replay(fd2_title_reference_replay fd2_replay_test fd2 title "${FD2SDL_REPLAY_ORIGINAL}"
        --reference "${FD2SDL_TITLE_REFERENCE}")
else()
    message(STATUS "fd2_title_reference_replay not registered: set FD2SDL_TITLE_REFERENCE")
endif()
