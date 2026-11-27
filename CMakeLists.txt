# Build with build.bat. RelWithDebInfo = the developer build; Release = the package build (VOSTOK_RELEASE: no debug
# information, no developer features, no ImGui demo window).
cmake_minimum_required(VERSION 3.25)
project(VostokEditor LANGUAGES C CXX RC)

if(NOT MSVC)
    message(FATAL_ERROR "Vostok Editor builds with MSVC (Direct3D 11, Win32)")
endif()

option(VOSTOK_VORBIS "Compile in the Ogg Vorbis decoder (stb_vorbis) for sound playback" ON)
# package.py points this at its copy of the sources (embedded shader texts without comments).
set(VOSTOK_EDITOR_SRC "${CMAKE_CURRENT_SOURCE_DIR}/src/editor" CACHE PATH "Folder of the editor's C++ sources")

# None of CMake's default flags (/DWIN32, /Ob1, /GR, ...): only the ones set below.
foreach(language C CXX)
    set(CMAKE_${language}_FLAGS "")
    set(CMAKE_${language}_STANDARD_LIBRARIES "")
    foreach(config DEBUG RELEASE RELWITHDEBINFO MINSIZEREL)
        set(CMAKE_${language}_FLAGS_${config} "")
    endforeach()
endforeach()
foreach(kind EXE SHARED)
    set(CMAKE_${kind}_LINKER_FLAGS "")
    foreach(config DEBUG RELEASE RELWITHDEBINFO MINSIZEREL)
        set(CMAKE_${kind}_LINKER_FLAGS_${config} "")
    endforeach()
endforeach()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_MSVC_RUNTIME_LIBRARY MultiThreaded)  # /MT: no runtime DLLs to ship
set(CMAKE_MSVC_DEBUG_INFORMATION_FORMAT "$<$<NOT:$<CONFIG:Release>>:ProgramDatabase>")  # /Zi
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")  # exe and dll side by side

add_compile_options(/O2 /EHsc)
add_compile_definitions(UNICODE _UNICODE _CRT_SECURE_NO_WARNINGS
                        $<$<CONFIG:Release>:VOSTOK_RELEASE> $<$<CONFIG:Release>:NDEBUG>
                        $<$<CONFIG:Release>:IMGUI_DISABLE_DEMO_WINDOWS>)
add_link_options($<$<NOT:$<CONFIG:Release>>:/DEBUG> /OPT:REF /OPT:ICF)
# Control Flow Guard: the compiler flag is needed for the table the linker option uses.
add_compile_options($<$<CONFIG:Release>:/guard:cf>)
add_link_options($<$<CONFIG:Release>:/GUARD:CF>)

# /W4 for the editor's own targets (external/ keeps /W3); the check preset makes them errors.
option(VOSTOK_WARNINGS_AS_ERRORS "Treat warnings in the editor's own code as errors" OFF)
set(VOSTOK_WARNINGS /W4 $<$<BOOL:${VOSTOK_WARNINGS_AS_ERRORS}>:/WX>)

add_subdirectory(external)
add_subdirectory(src/editor)
add_subdirectory(src/live)
add_subdirectory(tests/cpp)
