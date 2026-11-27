# Third-party code and files, unchanged. Fonts are taken whole, never subset (the OFL counts that as a modified font).
# - imgui/: Dear ImGui 1.91.5 docking (tag v1.91.5-docking, github.com/ocornut/imgui), MIT (imgui/LICENSE.txt): the
#   library, backends/imgui_impl_dx11 and _win32, misc/cpp/imgui_stdlib, as released.
# - stb/stb_vorbis.c: public domain / MIT.
# - fonts/play, fonts/russoone, fonts/ptmono: SIL OFL 1.1 (OFL.txt in each), github.com/google/fonts at commit
#   5026800714d07231937d92eb4cceabf06e05d74e (ofl/play, ofl/russoone, ofl/ptmono).
# - fonts/lucide: lucide.ttf and LICENSE (ISC, Feather-derived icons MIT) of Lucide 1.17.0
#   (github.com/lucide-icons/lucide/releases/download/1.17.0/lucide-font-1.17.0.zip).
# - IconFontCppHeaders/IconsLucide.h (made from Lucide 1.17.0), zlib (licence.txt):
#   github.com/juliettef/IconFontCppHeaders at commit 780f04406084230c1b034c2c34c0c0b8b9b1829b.
# Their code keeps /W3; SYSTEM includes keep their warnings out of the editor's /W4 build.
add_library(imgui STATIC
    imgui/imgui.cpp
    imgui/imgui_draw.cpp
    imgui/imgui_tables.cpp
    imgui/imgui_widgets.cpp
    imgui/imgui_demo.cpp
    imgui/imgui_impl_dx11.cpp
    imgui/imgui_impl_win32.cpp
    imgui/imgui_stdlib.cpp)
target_include_directories(imgui SYSTEM PUBLIC imgui)
target_compile_options(imgui PRIVATE /W3)
add_library(icon_font_headers INTERFACE)
target_include_directories(icon_font_headers SYSTEM INTERFACE IconFontCppHeaders)
add_library(stb_vorbis STATIC stb/stb_vorbis.c)
target_compile_options(stb_vorbis PRIVATE /W3)
# The editor includes stb_vorbis.c with STB_VORBIS_HEADER_ONLY for its streaming decoder.
target_include_directories(stb_vorbis SYSTEM PUBLIC stb)
