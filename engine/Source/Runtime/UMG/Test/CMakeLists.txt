# =====================================================================
# UMG named-event registry smoke test (P0 data binding).
# ---------------------------------------------------------------------
# Verifies the pure core in Core/UMGDelegates.h
# (ZUMG::UMGEventRegistry: Bind / Invoke / Unbind / UnbindEvent / Clear).
# The class is header-only, but GetUMGEventRegistry() lives in Core/UMGDelegates.cpp,
# so that .cpp is compiled WITH the test (it is dependency-free pure C++). The
# target still links only the include root, not ZRuntime.
#
# This is the P0 data-binding core: a Designer-authored asset stores an event
# NAME on a widget (e.g. UButton::OnClickEvent); the game binds a handler by
# that name at startup; the widget fires it via Invoke on click. The registry
# owns the handler lifetime (Unbind on owner teardown prevents dangling).
#
#   cmake -B build -DZENGINE_BUILD_UMG_DELEGATES_SMOKE_TEST=ON
#   cmake --build build --target UMGDelegatesSmokeTest
# =====================================================================

option(ZENGINE_BUILD_UMG_DELEGATES_SMOKE_TEST
       "Build the UMG named-event registry smoke-test executable"
       OFF)

if(ZENGINE_BUILD_UMG_DELEGATES_SMOKE_TEST)

    add_executable(UMGDelegatesSmokeTest
        UMGDelegatesSmokeTest.cpp
        ../Core/UMGDelegates.cpp   # GetUMGEventRegistry() singleton (dependency-free)
    )

    set_target_properties(UMGDelegatesSmokeTest PROPERTIES
        CXX_STANDARD 20
        FOLDER "Engine/Tests"
    )

    # Header-only include chain: only the engine/Source root is needed.
    target_include_directories(UMGDelegatesSmokeTest PRIVATE
        ${ENGINE_ROOT_DIR}/Source
    )

    if(MSVC)
        target_compile_options(UMGDelegatesSmokeTest PRIVATE /W4)
    endif()

    add_test(NAME UMGDelegatesSmokeTest COMMAND UMGDelegatesSmokeTest)

    message(STATUS "Configured UMG delegates smoke-test target: UMGDelegatesSmokeTest")
endif()

# =====================================================================
# UMG widget-tree traversal smoke test (P0 focus nav + P1 tick).
# ---------------------------------------------------------------------
# Verifies the header-only pure core in Core/UMGTree.h (TickWidgetTree /
# CollectFocusable / NextFocusIndex): depth-first tick with Collapsed-subtree
# skip, focusable collection in tree order, and the Tab wrap/clamp index
# arithmetic. Pure algorithm over UWidget's virtual child access, no engine deps,
# links only the include root.
#
#   cmake -B build -DZENGINE_BUILD_UMG_TREE_SMOKE_TEST=ON
#   cmake --build build --target UMGTreeSmokeTest
# =====================================================================

option(ZENGINE_BUILD_UMG_TREE_SMOKE_TEST
       "Build the UMG widget-tree traversal smoke-test executable"
       OFF)

if(ZENGINE_BUILD_UMG_TREE_SMOKE_TEST)

    add_executable(UMGTreeSmokeTest UMGTreeSmokeTest.cpp)

    set_target_properties(UMGTreeSmokeTest PROPERTIES
        CXX_STANDARD 20
        FOLDER "Engine/Tests"
    )

    # Header-only include chain: only the engine/Source root is needed. UMGTree.h is
    # a template over the node type, so the test drives it with a minimal stub struct
    # (no ZSlate / engine-math headers required).
    target_include_directories(UMGTreeSmokeTest PRIVATE
        ${ENGINE_ROOT_DIR}/Source
    )

    if(MSVC)
        target_compile_options(UMGTreeSmokeTest PRIVATE /W4)
    endif()

    add_test(NAME UMGTreeSmokeTest COMMAND UMGTreeSmokeTest)

    message(STATUS "Configured UMG tree smoke-test target: UMGTreeSmokeTest")
endif()

# =====================================================================
# UMG animation smoke test (P1 animation + render transform).
# ---------------------------------------------------------------------
# Verifies the header-only pure core in Animation/UMGAnimation.h (ApplyEasing /
# AnimTrack::Evaluate / RenderTransform::ApplyToSlot property-path dispatch) and
# the stateful driver in Animation/UWidgetAnimation.h (Play/Tick/loop/reverse,
# writing interpolated values into a RenderTransform). Both headers are fully
# self-contained (std headers only — the time state machine is local, not
# ZSlate::FCurveSequence), so the target links only the include root: no
# ZRuntime, no ZSlate.
#
#   cmake -B build -DZENGINE_BUILD_UMG_ANIMATION_SMOKE_TEST=ON
#   cmake --build build --target UMGAnimationSmokeTest
# =====================================================================

option(ZENGINE_BUILD_UMG_ANIMATION_SMOKE_TEST
       "Build the UMG animation smoke-test executable"
       OFF)

if(ZENGINE_BUILD_UMG_ANIMATION_SMOKE_TEST)

    add_executable(UMGAnimationSmokeTest UMGAnimationSmokeTest.cpp)

    set_target_properties(UMGAnimationSmokeTest PROPERTIES
        CXX_STANDARD 20
        FOLDER "Engine/Tests"
    )

    # Header-only include chain: only the engine/Source root is needed.
    target_include_directories(UMGAnimationSmokeTest PRIVATE
        ${ENGINE_ROOT_DIR}/Source
    )

    if(MSVC)
        target_compile_options(UMGAnimationSmokeTest PRIVATE /W4)
    endif()

    add_test(NAME UMGAnimationSmokeTest COMMAND UMGAnimationSmokeTest)

    message(STATUS "Configured UMG animation smoke-test target: UMGAnimationSmokeTest")
endif()

# =====================================================================
# UMG anchor smoke test (P1 anchor / adaptive layout).
# ---------------------------------------------------------------------
# Verifies the header-only pure core in Layout/UMGAnchor.h (Clamp01 /
# AnchorSpanOffset / AnchorSpanSize / ResolveTopLeft): point-anchor top-left
# resolution for the four corners + center, positive/negative pixel offsets,
# out-of-range anchor/pivot clamping, and non-origin parent rects. Fully
# self-contained (std headers only), so the target links only the include root.
#
#   cmake -B build -DZENGINE_BUILD_UMG_ANCHOR_SMOKE_TEST=ON
#   cmake --build build --target UMGAnchorSmokeTest
# =====================================================================

option(ZENGINE_BUILD_UMG_ANCHOR_SMOKE_TEST
       "Build the UMG anchor smoke-test executable"
       OFF)

if(ZENGINE_BUILD_UMG_ANCHOR_SMOKE_TEST)

    add_executable(UMGAnchorSmokeTest UMGAnchorSmokeTest.cpp)

    set_target_properties(UMGAnchorSmokeTest PROPERTIES
        CXX_STANDARD 20
        FOLDER "Engine/Tests"
    )

    # Header-only include chain: only the engine/Source root is needed.
    target_include_directories(UMGAnchorSmokeTest PRIVATE
        ${ENGINE_ROOT_DIR}/Source
    )

    if(MSVC)
        target_compile_options(UMGAnchorSmokeTest PRIVATE /W4)
    endif()

    add_test(NAME UMGAnchorSmokeTest COMMAND UMGAnchorSmokeTest)

    message(STATUS "Configured UMG anchor smoke-test target: UMGAnchorSmokeTest")
endif()

# =====================================================================
# UMG widget data-binding chain smoke test (M0 vertical-slice gate).
# ---------------------------------------------------------------------
# Verifies the widget SEMANTICS layer (unlike the four header-only cores
# above): UButton named-event wiring (OnClickEvent -> registry -> game
# handler), UTextBlock::SetText sync, UScrollBox child build + layout +
# scroll clamping, UProgressBar value sync, and property-bag round-trip.
# Links ZRuntime (GetUMGEventRegistry singleton + the ZSlate library both
# live in ZRuntime); headless, no RHI/window involved.
#
#   cmake -B build -DZENGINE_BUILD_UMG_WIDGET_BINDING_SMOKE_TEST=ON
#   cmake --build build --target UMGWidgetBindingSmokeTest --config Release
# =====================================================================

option(ZENGINE_BUILD_UMG_WIDGET_BINDING_SMOKE_TEST
       "Build the UMG widget data-binding chain smoke-test executable"
       OFF)

if(ZENGINE_BUILD_UMG_WIDGET_BINDING_SMOKE_TEST)

    add_executable(UMGWidgetBindingSmokeTest UMGWidgetBindingSmokeTest.cpp)

    set_target_properties(UMGWidgetBindingSmokeTest PROPERTIES
        CXX_STANDARD 23
        FOLDER "Engine/Tests"
    )

    # Links ZRuntime for the UMG/ZSlate implementation (registry singleton
    # in UMGDelegates.cpp, Slate widget classes, engine math). Same pattern
    # as the AI layer smoke tests. ZSlate headers live in the standalone
    # submodule, so its include root is added explicitly.
    target_link_libraries(UMGWidgetBindingSmokeTest PRIVATE ZRuntime)
    target_include_directories(UMGWidgetBindingSmokeTest PRIVATE
        ${ENGINE_ROOT_DIR}/Source
        ${ENGINE_ROOT_DIR}/Libraries/ZSlate/include
    )

    if(TARGET ZEnginePCH)
        target_link_libraries(UMGWidgetBindingSmokeTest PRIVATE ZEnginePCH)
        target_include_directories(UMGWidgetBindingSmokeTest PRIVATE ${ENGINE_ROOT_DIR}/Source/CommonPCH)
        add_dependencies(UMGWidgetBindingSmokeTest ZEnginePCH)
        target_precompile_headers(UMGWidgetBindingSmokeTest REUSE_FROM ZEnginePCH)
    endif()

    if(MSVC)
        target_compile_options(UMGWidgetBindingSmokeTest PRIVATE /W4)
    endif()

    add_test(NAME UMGWidgetBindingSmokeTest COMMAND UMGWidgetBindingSmokeTest)

    message(STATUS "Configured UMG widget binding smoke-test target: UMGWidgetBindingSmokeTest")
endif()
