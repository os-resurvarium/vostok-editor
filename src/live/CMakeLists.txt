# vostok_live.dll: the live link, an in-game editor the editor loads into a running test copy.
add_library(vostok_live SHARED live.cpp layout.h)
target_compile_options(vostok_live PRIVATE ${VOSTOK_WARNINGS})
target_link_libraries(vostok_live PRIVATE imgui d3d11 dxgi user32 gdi32 dwmapi dinput8 dxguid)
