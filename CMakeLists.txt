cmake_minimum_required(VERSION 3.25)
project(RealisticRain VERSION 0.3.0 LANGUAGES C CXX)

if(NOT WIN32 OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "RealisticRain targets 64-bit Windows only (Euro Truck Simulator 2 and American Truck Simulator, win_x64).")
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
# Static CRT: the DLL must not depend on a VC++ redistributable being installed next to the game.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

set(RR_WARNINGS /W4 /permissive- /Zc:__cplusplus /utf-8 /wd4100 /wd4201)
add_compile_definitions(NOMINMAX WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS UNICODE _UNICODE)
add_compile_options(/MP /Zi)
add_link_options(/DEBUG:FULL /OPT:REF /OPT:ICF)

# ---------------------------------------------------------------- third party
add_library(rr_minhook STATIC
    external/minhook/src/buffer.c
    external/minhook/src/hook.c
    external/minhook/src/trampoline.c
    external/minhook/src/hde/hde64.c)
target_include_directories(rr_minhook PUBLIC external/minhook/include)

add_library(rr_imgui STATIC
    external/imgui/imgui.cpp
    external/imgui/imgui_draw.cpp
    external/imgui/imgui_tables.cpp
    external/imgui/imgui_widgets.cpp
    external/imgui/backends/imgui_impl_dx11.cpp
    external/imgui/backends/imgui_impl_win32.cpp)
target_include_directories(rr_imgui PUBLIC external/imgui external/imgui/backends)
target_compile_definitions(rr_imgui PUBLIC IMGUI_DISABLE_OBSOLETE_FUNCTIONS IMGUI_DISABLE_DEFAULT_SHELL_FUNCTIONS)

# ---------------------------------------------------------------- testable core (no D3D, no game)
file(GLOB RR_CORE_SOURCES CONFIGURE_DEPENDS
    src/utils/*.cpp
    src/config/*.cpp
    src/simulation/*.cpp
    src/game/*.cpp)
add_library(rr_core STATIC ${RR_CORE_SOURCES})
target_include_directories(rr_core PUBLIC src shaders external/scs_sdk/include)
target_compile_options(rr_core PRIVATE ${RR_WARNINGS})

# ---------------------------------------------------------------- plugin DLL
if(EXISTS "${CMAKE_SOURCE_DIR}/src/core/plugin_main.cpp")
    include(cmake/CompileShaders.cmake)
    include(cmake/Shaders.cmake)

    # Everything except the SDK entry points, so tools (rain_lab) can drive the real renderer outside the game.
    file(GLOB RR_PLUGIN_SOURCES CONFIGURE_DEPENDS
        src/core/*.cpp
        src/telemetry/*.cpp
        src/hooks/*.cpp
        src/graphics/*.cpp
        src/weather/*.cpp
        src/ui/*.cpp
        src/debug/*.cpp
        src/audio/*.cpp)
    list(REMOVE_ITEM RR_PLUGIN_SOURCES "${CMAKE_SOURCE_DIR}/src/core/plugin_main.cpp")
    add_library(rr_plugin STATIC ${RR_PLUGIN_SOURCES} ${RR_SHADER_HEADERS})
    target_include_directories(rr_plugin PUBLIC src shaders "${CMAKE_BINARY_DIR}/generated")
    # ReShade's add-on API headers (BSD-3, external/reshade/LICENSE.md): the game's frames through a ReShade in the process (hooks/dxgi_hooks.cpp)
    target_include_directories(rr_plugin SYSTEM PRIVATE external/reshade/include)
    target_compile_options(rr_plugin PRIVATE ${RR_WARNINGS})
    target_link_libraries(rr_plugin PUBLIC rr_core rr_imgui rr_minhook
        d3d11 dxgi dxguid dinput8 windowscodecs shlwapi ole32 version winmm bcrypt)
    # The sources' identity for the log's first line (cmake/BuildId.cmake, src/core/diagnostics.cpp): at every build.
    add_custom_target(rr_build_id
        COMMAND "${CMAKE_COMMAND}" -DSRC="${CMAKE_SOURCE_DIR}" -DOUT="${CMAKE_BINARY_DIR}/generated/build_id.h" -P "${CMAKE_SOURCE_DIR}/cmake/BuildId.cmake"
        BYPRODUCTS "${CMAKE_BINARY_DIR}/generated/build_id.h"
        COMMENT "Source identity for the log")
    add_dependencies(rr_plugin rr_build_id)
    target_compile_definitions(rr_plugin PUBLIC
        RR_VERSION_STRING="${PROJECT_VERSION}"
        RR_VERSION_MAJOR=${PROJECT_VERSION_MAJOR} RR_VERSION_MINOR=${PROJECT_VERSION_MINOR} RR_VERSION_PATCH=${PROJECT_VERSION_PATCH})

    add_library(RealisticRainPlugin SHARED src/core/plugin_main.cpp src/core/version.rc src/core/RealisticRainPlugin.def)
    target_compile_options(RealisticRainPlugin PRIVATE ${RR_WARNINGS})
    target_link_libraries(RealisticRainPlugin PRIVATE rr_plugin)

    # Developer tools (src/core/dev_api.h): RealisticRainDev.dll, for the developer's machine only - never in a release. The
    # player's plugin attaches it when it lies in the same plugins folder: the truck test window, the game's 'cheat' command,
    # mouse input for the test scripts.
    add_library(RealisticRainDev SHARED src/dev/dev_main.cpp src/dev/cheat_command.cpp src/dev/mouse_input.cpp src/dev/truck_window.cpp
        src/dev/truck_catalog.cpp src/dev/mod_catalog.cpp src/dev/game_catalog.cpp src/dev/vr_head.cpp src/dev/RealisticRainDev.def)
    target_include_directories(RealisticRainDev PRIVATE src external/scs_sdk/include)
    target_compile_options(RealisticRainDev PRIVATE ${RR_WARNINGS})
    target_link_libraries(RealisticRainDev PRIVATE rr_core rr_imgui dxguid shell32 ole32)

    # Offline test bench: runs the GPU rain system on screenshots with scripted driving scenarios.
    add_executable(rain_lab tools/rain_lab/main.cpp)
    target_compile_options(rain_lab PRIVATE ${RR_WARNINGS})
    target_link_libraries(rain_lab PRIVATE rr_plugin)

    # Offline preview of the Alt+R panel: renders the real overlay and panel code over a screenshot to PNG files.
    add_executable(panel_preview tools/panel_preview/main.cpp)
    target_compile_options(panel_preview PRIVATE ${RR_WARNINGS})
    target_link_libraries(panel_preview PRIVATE rr_plugin)

    # The plugin's context hooks on a device of its own, through the modes Direct3D 11 switches a context's methods between.
    add_executable(hook_probe tools/hook_probe/main.cpp)
    target_compile_options(hook_probe PRIVATE ${RR_WARNINGS})
    target_link_libraries(hook_probe PRIVATE rr_plugin)
endif()

# ---------------------------------------------------------------- unit tests
enable_testing()
file(GLOB RR_TEST_SOURCES CONFIGURE_DEPENDS tests/*.cpp)
# The panel's descriptors, language and number formatting have no ImGui: tested with the core.
add_executable(rr_tests ${RR_TEST_SOURCES} src/ui/panel_fields.cpp src/ui/i18n.cpp src/ui/i18n_table.cpp src/ui/number_format.cpp)
target_link_libraries(rr_tests PRIVATE rr_core)
target_include_directories(rr_tests PRIVATE tests)
target_compile_options(rr_tests PRIVATE ${RR_WARNINGS})
add_test(NAME unit_tests COMMAND rr_tests)
