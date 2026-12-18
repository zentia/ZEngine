# =====================================================================
# EditorScriptWindowTests -- headless runtime EditorWindow regression (#1)
# ---------------------------------------------------------------------
# Compiles the REAL EditorScriptWindowRegistry.cpp plus ScriptWindowContent.h
# (the same header ZSlateScriptPanelWindow.cpp builds its panel from), paints
# the widget tree with FSlateRecordingRenderer and injects real mouse
# press/release through SlateInputRouter.  No EditorUI, no ScriptEnv, no GPU:
# this target links only ZSlate.
#
#   cmake -S . -B build -DZENGINE_BUILD_EDITOR_SCRIPT_WINDOW_TESTS=ON
#   cmake --build build --target EditorScriptWindowTests --config Debug
#   ctest --test-dir build -R EditorScriptWindowTests -C Debug --output-on-failure
#
# scripts/verify_editor_script_window_e2e.py drives it plus three source
# mutations that prove the checks are not a false green.
# =====================================================================

option(ZENGINE_BUILD_EDITOR_SCRIPT_WINDOW_TESTS
       "Build the headless runtime script EditorWindow paint + mouse-injection regression"
       OFF)

if(NOT ZENGINE_BUILD_EDITOR_SCRIPT_WINDOW_TESTS)
    return()
endif()

if(NOT TARGET ZSlate)
    message(WARNING "EditorScriptWindowTests needs the ZSlate target; skipping")
    return()
endif()

add_executable(EditorScriptWindowTests
    EditorScriptWindowTests.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../EditorScriptWindowRegistry.cpp
)

set_target_properties(EditorScriptWindowTests PROPERTIES
    CXX_STANDARD 20
    FOLDER "Engine/Tests"
)

target_include_directories(EditorScriptWindowTests PRIVATE
    ${ENGINE_ROOT_DIR}/Source
)
target_link_libraries(EditorScriptWindowTests PRIVATE ZSlate)
target_compile_features(EditorScriptWindowTests PRIVATE cxx_std_20)

if(MSVC)
    target_compile_options(EditorScriptWindowTests PRIVATE /utf-8)
    target_compile_definitions(EditorScriptWindowTests PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
endif()

add_test(NAME EditorScriptWindowTests COMMAND EditorScriptWindowTests)
message(STATUS "Configured runtime EditorWindow headless test: EditorScriptWindowTests")
