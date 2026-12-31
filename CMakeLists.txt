cmake_minimum_required(VERSION 3.24)
project(Hoodwink VERSION 0.1.0 LANGUAGES CXX)

set(VISE_SDK_INCLUDE_DIR "" CACHE PATH
    "Optional path to external VISE sdk/include (defaults to vendored third_party/vise/include)")

if(NOT TARGET vise::sdk_cpp)
    find_package(VISE 0.1 CONFIG QUIET)
endif()

if(NOT TARGET vise::sdk_cpp)
    if(VISE_SDK_INCLUDE_DIR STREQUAL "")
        set(VISE_SDK_INCLUDE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/vise/include")
    endif()
    if(NOT EXISTS "${VISE_SDK_INCLUDE_DIR}/vise.hpp" OR NOT EXISTS "${VISE_SDK_INCLUDE_DIR}/vise_game.hpp")
        message(FATAL_ERROR
            "Could not locate VISE SDK headers in '${VISE_SDK_INCLUDE_DIR}'. "
            "Pass -DVISE_SDK_INCLUDE_DIR=<path/to/VISE/sdk/include>.")
    endif()
    add_library(vise_sdk_local INTERFACE)
    target_include_directories(vise_sdk_local INTERFACE "${VISE_SDK_INCLUDE_DIR}")
    target_compile_features(vise_sdk_local INTERFACE cxx_std_20)
    add_library(vise::sdk_cpp ALIAS vise_sdk_local)
endif()

# ---------------------------------------------------------------------------
# hoodwink_core: Pure C++20 engine (zero GTA/Windows runtime dependencies)
#   - Strict JSON parser/serializer
#   - Hot-reloadable config & market/catalyst catalog
#   - Black-Scholes-Merton options math + Greeks + IV smile + liquidity slippage
#   - Multi-factor regime market simulator + supply-chain DAG + dip/rebound model
#   - Portfolio & options lifecycle (Long Calls/Puts, Phase-2 Covered/CSP ready)
#   - World-event catalyst detector + Insider attribution + FIB Heat + X Feed
#   - Atomic persistence + Thread-safe UI Snapshot/Command bridge
# ---------------------------------------------------------------------------
add_library(hoodwink_core STATIC
    src/json_lite.cpp
    src/config.cpp
    src/event_thumbnails.cpp
    src/options_math.cpp
    src/market_engine.cpp
    src/portfolio_engine.cpp
    src/insider_engine.cpp
    src/world_events.cpp
    src/persistence.cpp
    src/ui_bridge.cpp
    src/engine.cpp
)
target_include_directories(hoodwink_core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_compile_features(hoodwink_core PUBLIC cxx_std_20)
set_target_properties(hoodwink_core PROPERTIES
    POSITION_INDEPENDENT_CODE ON
    CXX_EXTENSIONS OFF
)

# ---------------------------------------------------------------------------
# hoodwink_game: Live GTA VI 1.0.2.1 VISE adapter (natives, entity pools, BuckMe)
# ---------------------------------------------------------------------------
add_library(hoodwink_game STATIC
    src/game_bridge.cpp
    src/d3d12_phone_probe.cpp
)
target_include_directories(hoodwink_game PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(hoodwink_game PUBLIC hoodwink_core vise::sdk_cpp)
target_compile_features(hoodwink_game PUBLIC cxx_std_20)
set_target_properties(hoodwink_game PROPERTIES
    POSITION_INDEPENDENT_CODE ON
    CXX_EXTENSIONS OFF
)

# ---------------------------------------------------------------------------
# hoodwink_ui: Pure C++20 DX12 Overlay UI (Phone V2 "After" + F7 + Live HUD)
#   - WIC PNG logo atlas (28 GTA/Leonida brands + Hoodwink mark)
#   - Zero GTA native calls; renders strictly through vise_draw_api_v1
# ---------------------------------------------------------------------------
add_library(hoodwink_ui STATIC
    src/logo_atlas.cpp
    src/phone_d2d_rasterizer.cpp
    src/ui_overlay_phone.cpp
    src/ui_overlay_f7.cpp
)
target_include_directories(hoodwink_ui PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(hoodwink_ui PUBLIC hoodwink_core vise::sdk_cpp)
if(WIN32)
    target_link_libraries(hoodwink_ui PRIVATE windowscodecs ole32 user32 d2d1 dwrite)
endif()
target_compile_features(hoodwink_ui PUBLIC cxx_std_20)
set_target_properties(hoodwink_ui PROPERTIES
    POSITION_INDEPENDENT_CODE ON
    CXX_EXTENSIONS OFF
)

# ---------------------------------------------------------------------------
# hoodwink (.asi on Windows x64, .so on Linux x64): Pure C++20 VISE plugin
# ---------------------------------------------------------------------------
add_library(hoodwink MODULE
    src/plugin.cpp
)
target_link_libraries(hoodwink PRIVATE hoodwink_game hoodwink_ui)
target_compile_features(hoodwink PRIVATE cxx_std_20)

if(WIN32)
    set(_plugin_suffix ".asi")
else()
    set(_plugin_suffix ".so")
endif()

set_target_properties(hoodwink PROPERTIES
    CXX_EXTENSIONS OFF
    PREFIX ""
    SUFFIX "${_plugin_suffix}"
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/package/plugins"
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/package/plugins"
)

# Auto-stage built .asi, config JSONs, scripts, and assets into both build/package/ and packages/hoodwink/
add_custom_command(TARGET hoodwink POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/package/config"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/package/assets"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/package/scripts"
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${CMAKE_CURRENT_SOURCE_DIR}/config"
        "${CMAKE_CURRENT_BINARY_DIR}/package/config"
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${CMAKE_CURRENT_SOURCE_DIR}/assets"
        "${CMAKE_CURRENT_BINARY_DIR}/package/assets"
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${CMAKE_CURRENT_SOURCE_DIR}/scripts"
        "${CMAKE_CURRENT_BINARY_DIR}/package/scripts"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_CURRENT_SOURCE_DIR}/packages/hoodwink/plugins"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_CURRENT_SOURCE_DIR}/packages/hoodwink/config"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_CURRENT_SOURCE_DIR}/packages/hoodwink/assets"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_CURRENT_SOURCE_DIR}/packages/hoodwink/scripts"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "$<TARGET_FILE:hoodwink>"
        "${CMAKE_CURRENT_SOURCE_DIR}/packages/hoodwink/plugins/$<TARGET_FILE_NAME:hoodwink>"
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${CMAKE_CURRENT_SOURCE_DIR}/config"
        "${CMAKE_CURRENT_SOURCE_DIR}/packages/hoodwink/config"
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${CMAKE_CURRENT_SOURCE_DIR}/assets"
        "${CMAKE_CURRENT_SOURCE_DIR}/packages/hoodwink/assets"
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${CMAKE_CURRENT_SOURCE_DIR}/scripts"
        "${CMAKE_CURRENT_SOURCE_DIR}/packages/hoodwink/scripts"
    COMMENT "Staging hoodwink plugin, hot-reloadable JSON configs, phone script, and assets"
)

function(hoodwink_apply_warnings tgt)
    if(MSVC)
        target_compile_options(${tgt} PRIVATE /W4 /WX /permissive- /utf-8)
        set_property(TARGET ${tgt} PROPERTY
            MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    else()
        target_compile_options(${tgt} PRIVATE -Wall -Wextra -Wpedantic -Werror)
    endif()
endfunction()

hoodwink_apply_warnings(hoodwink_core)
hoodwink_apply_warnings(hoodwink_game)
hoodwink_apply_warnings(hoodwink_ui)
hoodwink_apply_warnings(hoodwink)

# ---------------------------------------------------------------------------
# Offline Unit & Integration Test Suite (CTest)
# ---------------------------------------------------------------------------
include(CTest)
if(BUILD_TESTING)
    function(hoodwink_add_test name src)
        add_executable(${name} ${src})
        target_link_libraries(${name} PRIVATE hoodwink_core)
        target_compile_features(${name} PRIVATE cxx_std_20)
        target_compile_definitions(${name} PRIVATE
            HOODWINK_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
        hoodwink_apply_warnings(${name})
        add_test(NAME ${name} COMMAND ${name})
    endfunction()

    hoodwink_add_test(options_math_tests tests/options_math_tests.cpp)
    hoodwink_add_test(market_rebound_tests tests/market_rebound_tests.cpp)
    hoodwink_add_test(insider_loop_tests tests/insider_loop_tests.cpp)
    hoodwink_add_test(world_events_tests tests/world_events_tests.cpp)
    hoodwink_add_test(persistence_ui_tests tests/persistence_ui_tests.cpp)
    hoodwink_add_test(phase2_options_tests tests/phase2_options_tests.cpp)
    hoodwink_add_test(audit_regression_tests tests/audit_regression_tests.cpp)

    add_executable(notification_bridge_tests tests/notification_bridge_tests.cpp)
    target_link_libraries(notification_bridge_tests PRIVATE hoodwink_game)
    target_compile_features(notification_bridge_tests PRIVATE cxx_std_20)
    target_compile_definitions(notification_bridge_tests PRIVATE
        HOODWINK_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
    hoodwink_apply_warnings(notification_bridge_tests)
    add_test(NAME notification_bridge_tests COMMAND notification_bridge_tests)

    add_executable(ui_overlay_tests tests/ui_overlay_tests.cpp)
    target_link_libraries(ui_overlay_tests PRIVATE hoodwink_ui)
    target_compile_features(ui_overlay_tests PRIVATE cxx_std_20)
    target_compile_definitions(ui_overlay_tests PRIVATE
        HOODWINK_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
    hoodwink_apply_warnings(ui_overlay_tests)
    add_test(NAME ui_overlay_tests COMMAND ui_overlay_tests)

    add_executable(track123_regression_tests tests/track123_regression_tests.cpp)
    target_link_libraries(track123_regression_tests PRIVATE hoodwink_ui)
    target_compile_features(track123_regression_tests PRIVATE cxx_std_20)
    target_compile_definitions(track123_regression_tests PRIVATE
        HOODWINK_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
    hoodwink_apply_warnings(track123_regression_tests)
    add_test(NAME track123_regression_tests COMMAND track123_regression_tests)

    if(WIN32)
        add_executable(ui_preview_render tools/ui_preview_render.cpp)
        target_link_libraries(ui_preview_render PRIVATE hoodwink_ui gdiplus)
        target_compile_features(ui_preview_render PRIVATE cxx_std_20)
        target_compile_definitions(ui_preview_render PRIVATE
            HOODWINK_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
        hoodwink_apply_warnings(ui_preview_render)

        add_executable(plugin_abi_smoke_tests tests/plugin_abi_smoke_tests.cpp)
        target_link_libraries(plugin_abi_smoke_tests PRIVATE vise::sdk_cpp)
        target_compile_features(plugin_abi_smoke_tests PRIVATE cxx_std_20)
        hoodwink_apply_warnings(plugin_abi_smoke_tests)
        add_dependencies(plugin_abi_smoke_tests hoodwink)
        add_test(NAME plugin_abi_smoke_tests
            COMMAND plugin_abi_smoke_tests "$<TARGET_FILE:hoodwink>")
    endif()
endif()
