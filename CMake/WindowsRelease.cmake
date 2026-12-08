# 发布记录绑定实际 App 与 SDL 目标。
get_target_property(fd_release_sdl ${FD2SDL_SDL3_TARGET} ALIASED_TARGET)
if(NOT fd_release_sdl)
    set(fd_release_sdl ${FD2SDL_SDL3_TARGET})
endif()
get_target_property(fd_release_sdl_type ${fd_release_sdl} TYPE)
file(TO_CMAKE_PATH "${SDL3_DIR}" fd_release_sdl_package)
file(TO_CMAKE_PATH "${PROJECT_SOURCE_DIR}" fd_release_source_root)

function(fd_windows_release_record target language filename)
    file(TO_CMAKE_PATH "${CMAKE_${language}_COMPILER}" fd_release_compiler)
    file(GENERATE OUTPUT "${CMAKE_BINARY_DIR}/${filename}-$<CONFIG>.json" CONTENT
"{
  \"schema\": \"fd2-release-cmake-target-v1\",
  \"app_target\": \"${target}\",
  \"configuration\": \"$<CONFIG>\",
  \"architecture\": \"${CMAKE_GENERATOR_PLATFORM}\",
  \"pointer_size\": ${CMAKE_SIZEOF_VOID_P},
  \"executable\": \"$<TARGET_FILE:${target}>\",
  \"source_root\": \"${fd_release_source_root}\",
  \"sdl_target\": \"${fd_release_sdl}\",
  \"sdl_type\": \"${fd_release_sdl_type}\",
  \"sdl_target_file\": \"$<TARGET_FILE:${fd_release_sdl}>\",
  \"sdl_link_file\": \"$<TARGET_LINKER_FILE:${fd_release_sdl}>\",
  \"sdl_package\": \"${fd_release_sdl_package}\",
  \"compiler\": \"${fd_release_compiler}\",
  \"compiler_version\": \"${CMAKE_${language}_COMPILER_VERSION}\",
  \"generator\": \"${CMAKE_GENERATOR}\"
}
")
endfunction()

if(fd_release_sdl_type STREQUAL "STATIC_LIBRARY" OR fd_release_sdl_type STREQUAL "SHARED_LIBRARY")
    if(TARGET fd2sdl)
        fd_windows_release_record(fd2sdl CXX release-target)
    endif()
    if(TARGET fdpssdl)
        fd_windows_release_record(fdpssdl C release-target-fdpssdl)
    endif()
endif()
