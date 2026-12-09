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

macro(fd_configure_ios_picker target)
    enable_language(OBJC)
    target_compile_definitions(${target} PRIVATE FD2_IOS_LAUNCHER)
    target_sources(${target} PRIVATE src/platform/ios/folder.m)
    set_source_files_properties(src/platform/ios/folder.m PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
    target_link_libraries(${target} PRIVATE "-framework UIKit" "-framework UniformTypeIdentifiers")
endmacro()

function(fd_configure_apple_bundle target identifier bundle_name version)
    set_target_properties(${target} PROPERTIES
        MACOSX_BUNDLE TRUE
        MACOSX_BUNDLE_GUI_IDENTIFIER ${identifier}
        MACOSX_BUNDLE_BUNDLE_NAME ${bundle_name}
        MACOSX_BUNDLE_BUNDLE_VERSION ${version}
        MACOSX_BUNDLE_SHORT_VERSION_STRING ${version}
        XCODE_ATTRIBUTE_PRODUCT_BUNDLE_IDENTIFIER ${identifier})
    if(CMAKE_SYSTEM_NAME STREQUAL "iOS")
        set_target_properties(${target} PROPERTIES
            MACOSX_BUNDLE_INFO_PLIST "${FD2_SRC}/platform/ios/Info.plist.in"
            XCODE_ATTRIBUTE_TARGETED_DEVICE_FAMILY "1,2")
    endif()
endfunction()
