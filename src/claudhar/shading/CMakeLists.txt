# Copyright 2026 Claudhar Project
# Licensed under GPLv3 or any later version
# Refer to the LICENSE.txt file included.

# Phase 1 zero-pause shading. The fragment ubershader and the draw counters are compiled
# into video_core, whose Vulkan renderer uses them. claudhar-ubershader-check compares it pixel for pixel
# with Azahar's specialized shaders on a Vulkan device (lavapipe in CI).
target_sources(video_core PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/draw_ledger.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/draw_ledger.h
    ${CMAKE_CURRENT_SOURCE_DIR}/fs_ubershader.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/fs_ubershader.h
)

if (NOT ANDROID)
    add_executable(claudhar-ubershader-check ubershader_check.cpp)
    target_link_libraries(claudhar-ubershader-check PRIVATE video_core citra_common vulkan-headers sirit)
    if (ENABLE_TESTS)
        # Fails when the ubershader and a specialized shader disagree on any test.
        add_test(NAME claudhar_ubershader COMMAND claudhar-ubershader-check --count 300)
    endif()

    # Regenerates a game's cached vertex shaders with this build's generator, for
    # tools/claudhar/pipeline_cost to measure on a device what they cost its driver.
    add_executable(claudhar-vs-dump vs_dump.cpp)
    target_link_libraries(claudhar-vs-dump PRIVATE video_core citra_common vulkan-headers)
endif()
