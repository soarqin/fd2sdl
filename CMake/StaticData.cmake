# 两款游戏共用生成步骤；编辑、依赖和生成物各自位于本作目录。
function(fd_generate_static_data game)
    set(definitions "${PROJECT_SOURCE_DIR}/data/static/${game}")
    set(generator_dir "${PROJECT_SOURCE_DIR}/tools/static_data")
    set(output "${CMAKE_CURRENT_BINARY_DIR}/generated/${game}/static_data")
    file(GLOB tables CONFIGURE_DEPENDS "${definitions}/tables/*.json")
    file(GLOB flows CONFIGURE_DEPENDS "${definitions}/flows/*.json")
    set(outputs)
    foreach(input IN LISTS tables)
        get_filename_component(stem "${input}" NAME_WE)
        list(APPEND outputs "${output}/${stem}.inc")
    endforeach()
    foreach(input IN LISTS flows)
        get_filename_component(stem "${input}" NAME_WE)
        list(APPEND outputs "${output}/${stem}_flows.inc")
    endforeach()
    set(options)
    set(scripts "${generator_dir}/generate.py" "${generator_dir}/table_schema.py")
    if(game STREQUAL "fdps")
        list(APPEND options --fdps-only)
        list(APPEND scripts "${generator_dir}/fdps_layouts.py")
    endif()
    add_custom_command(OUTPUT ${outputs}
        COMMAND ${Python3_EXECUTABLE} -B "${generator_dir}/generate.py"
            --root "${PROJECT_SOURCE_DIR}" --output "${output}" ${options}
        COMMAND ${CMAKE_COMMAND} -E touch_nocreate ${outputs}
        DEPENDS ${scripts} "${definitions}/manifest.json" ${tables} ${flows}
        VERBATIM)
    add_custom_target(${game}_static_data DEPENDS ${outputs})
    set(${game}_data_dir "${output}" PARENT_SCOPE)
endfunction()
