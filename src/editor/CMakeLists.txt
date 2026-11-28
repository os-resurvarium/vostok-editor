# Every .cpp but main.cpp as one object library, shared by VostokEditor.exe and the unit tests (tests/cpp).
file(GLOB_RECURSE editor_sources CONFIGURE_DEPENDS "${VOSTOK_EDITOR_SRC}/*.cpp")
list(REMOVE_ITEM editor_sources "${VOSTOK_EDITOR_SRC}/main.cpp")
add_library(editor_modules OBJECT ${editor_sources})
target_compile_options(editor_modules PRIVATE ${VOSTOK_WARNINGS})
target_include_directories(editor_modules PUBLIC "${VOSTOK_EDITOR_SRC}")
target_link_libraries(editor_modules PUBLIC imgui icon_font_headers d3d11 dxgi dxguid d3dcompiler user32 gdi32 shell32 dwmapi dbghelp ole32
                      advapi32 winmm)
if(VOSTOK_VORBIS)
    target_link_libraries(editor_modules PUBLIC stb_vorbis)
    target_compile_definitions(editor_modules PUBLIC WITH_VORBIS)
endif()

# The manifest is a resource (resources/vostok.manifest), so the linker writes none of its own.
add_executable(VostokEditor WIN32 "${VOSTOK_EDITOR_SRC}/main.cpp" "${VOSTOK_EDITOR_SRC}/resources/vostok.rc")
target_link_options(VostokEditor PRIVATE /MANIFEST:NO)
target_compile_options(VostokEditor PRIVATE ${VOSTOK_WARNINGS})
target_link_libraries(VostokEditor PRIVATE editor_modules)
# The editor reads the theme and the fonts from next to the exe.
add_custom_command(TARGET VostokEditor POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory "${PROJECT_SOURCE_DIR}/data/themes" "$<TARGET_FILE_DIR:VostokEditor>/themes"
    COMMAND ${CMAKE_COMMAND} -E copy_directory "${PROJECT_SOURCE_DIR}/external/fonts" "$<TARGET_FILE_DIR:VostokEditor>/fonts")
