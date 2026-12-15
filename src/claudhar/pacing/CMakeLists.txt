# Copyright 2026 Claudhar Project
# Licensed under GPLv3 or any later version
# Refer to the LICENSE.txt file included.

# When the game is told its drawing is done and what reaches the screen: the rule that keeps
# the model of the console's GPU time from costing the game frames on a host with room, and
# the record of the game's frames and of the images presented that the log reports.
# Compiled into video_core, whose GPU and renderer use them.
target_sources(video_core PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/completion_pace.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/completion_pace.h
    ${CMAKE_CURRENT_SOURCE_DIR}/display_pace.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/display_pace.h
    ${CMAKE_CURRENT_SOURCE_DIR}/screen_record.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/screen_record.h
)
