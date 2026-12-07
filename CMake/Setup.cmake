function(fd_setup_font target)
    set(atlas "${PROJECT_BINARY_DIR}/generated/${target}")
    set(glyphs src/third_party/setup-glyphs.hex)
    set(generator tools/static_data/setup_font.py)
    add_custom_command(OUTPUT "${atlas}/setup_font.inc"
        COMMAND ${Python3_EXECUTABLE} -B ${generator} ${glyphs} "${atlas}/setup_font.inc" ${ARGN}
        DEPENDS ${generator} ${glyphs} ${ARGN}
        WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}"
        VERBATIM)
    target_sources(${target} PRIVATE src/launcher/setup_font.c "${atlas}/setup_font.inc")
    target_include_directories(${target} BEFORE PRIVATE "${atlas}")
endfunction()

if(fd_desktop)
    add_library(fd_desktop_picker STATIC src/launcher/folder.c src/launcher/desktop_folder.c)
    target_link_libraries(fd_desktop_picker PRIVATE ${FD2SDL_SDL3_TARGET})
endif()
