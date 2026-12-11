cmake_minimum_required(VERSION 3.21)

project(
    StockingOil
    VERSION 2.0.0
    LANGUAGES C CXX
)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(COMMONLIB_PREBUILT ON CACHE BOOL "" FORCE)
set(ENABLE_SKYRIM_SE ON CACHE BOOL "" FORCE)
set(ENABLE_SKYRIM_AE ON CACHE BOOL "" FORCE)
set(ENABLE_SKYRIM_VR OFF CACHE BOOL "" FORCE)

add_subdirectory(external/CommonLibSSE-NG EXCLUDE_FROM_ALL)

# MinHook static library
add_library(minhook STATIC
    external/minhook/src/buffer.c
    external/minhook/src/hook.c
    external/minhook/src/trampoline.c
    external/minhook/src/hde/hde64.c
)
target_include_directories(minhook PUBLIC
    external/minhook/include
    external/minhook/src
)

# Dear ImGui static library
add_library(imgui STATIC
    external/imgui/imgui.cpp
    external/imgui/imgui_draw.cpp
    external/imgui/imgui_tables.cpp
    external/imgui/imgui_widgets.cpp
    external/imgui/backends/imgui_impl_win32.cpp
    external/imgui/backends/imgui_impl_dx11.cpp
)
target_include_directories(imgui PUBLIC
    external/imgui
    external/imgui/backends
)
target_compile_options(imgui PRIVATE /utf-8)

# StockingOil SKSE Plugin DLL
add_library(StockingOil SHARED
    src/config_store.cpp
    src/ui_menu.cpp
    src/smf_bridge.cpp
    src/hooks.cpp
    src/main.cpp
)

target_include_directories(StockingOil PRIVATE
    src
    external/json
)

target_compile_definitions(StockingOil PRIVATE
    WIN32_LEAN_AND_MEAN
    NOMINMAX
    _CRT_SECURE_NO_WARNINGS
)

target_compile_options(StockingOil PRIVATE
    /utf-8
    /EHsc
    /Zc:preprocessor
    /W3
)

target_link_libraries(StockingOil PRIVATE
    CommonLibSSE::CommonLibSSE
    minhook
    imgui
    d3d11.lib
    dxgi.lib
    dinput8.lib
    dxguid.lib
    user32.lib
    gdi32.lib
)
