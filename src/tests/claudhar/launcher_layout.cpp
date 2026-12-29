// Copyright 2026 Claudhar Project
// Licensed under GPLv3 or any later version
// Refer to the LICENSE.txt file included.

// Tests of the folder that Claudhar adds to the HOME Menu's layout, on layouts made here.

#include <cstring>
#include <vector>
#include <catch2/catch_test_macros.hpp>
#include "claudhar/home_menu/launcher_layout.h"

using namespace Claudhar::HomeMenu;

namespace {

constexpr u64 CAMERA = 0x0004001000021400;
constexpr u64 SOUND = 0x0004001000021500;
constexpr u64 SETTINGS = 0x0004001000021000;

/// Writes entry `index` of an array of T at `offset`.
template <typename T>
void Put(std::vector<u8>& data, std::size_t offset, std::size_t index, T value) {
    std::memcpy(data.data() + offset + index * sizeof(T), &value, sizeof(T));
}

/// Reads entry `index` of an array of T at `offset`.
template <typename T>
T Read(const std::vector<u8>& data, std::size_t offset, std::size_t index = 0) {
    T value;
    std::memcpy(&value, data.data() + offset + index * sizeof(T), sizeof(T));
    return value;
}

/// A layout with Settings, Sound and Camera at places 0, 4 and 7 and no folder.
std::vector<u8> MakeLayout() {
    std::vector<u8> data(0x1E48);
    std::memset(data.data() + 0x8, 0xFF, 360 * 8);
    std::memset(data.data() + 0xD9A, 0xFF, 360 * 3);
    std::memset(data.data() + 0x11DC, 0xFF, 60 * 2);
    Put<u16>(data, 0xD80, 0, 1);
    const u64 titles[] = {SETTINGS, SOUND, CAMERA};
    const s16 places[] = {0, 4, 7};
    for (std::size_t i = 0; i < 3; ++i) {
        Put(data, 0x8, i, titles[i]);
        Put(data, 0xD9A, i, places[i]);
    }
    return data;
}

} // Anonymous namespace

TEST_CASE("HOME Menu layout: a folder takes the first application's place", "[core][home_menu]") {
    auto data = MakeLayout();
    const std::vector<u64> titles{CAMERA, SOUND, 0x0004001000021B00};
    REQUIRE(AddFolder(data, u"Default Apps", titles) == FolderResult::Added);
    REQUIRE(Read<s16>(data, 0x11DC) == 4);
    REQUIRE(Read<char16_t>(data, 0x1560) == u'D');
    REQUIRE(Read<char16_t>(data, 0x1560, 12) == 0);
    REQUIRE(Read<u32>(data, 0x1D58) == 1);
    REQUIRE(Read<u16>(data, 0xD80) == 2);
    // Camera is first in it, then Sound; Settings stays
    REQUIRE(Read<s16>(data, 0xD9A, 2) == 0);
    REQUIRE(Read<s8>(data, 0x106A, 2) == 0);
    REQUIRE(Read<s16>(data, 0xD9A, 1) == 1);
    REQUIRE(Read<s8>(data, 0x106A, 1) == 0);
    REQUIRE(Read<s16>(data, 0xD9A, 0) == 0);
    REQUIRE(Read<s8>(data, 0x106A, 0) == -1);
    // All of them are in a folder now
    REQUIRE(AddFolder(data, u"Default Apps", titles) == FolderResult::NotYet);
}

TEST_CASE("HOME Menu layout: a file that looks wrong is left alone", "[core][home_menu]") {
    const std::vector<u64> titles{CAMERA};
    auto data = MakeLayout();
    Put<s16>(data, 0xD9A, 2, 4); // Two icons in one place
    const auto before = data;
    REQUIRE(AddFolder(data, u"Default Apps", titles) == FolderResult::Unexpected);
    REQUIRE(data == before);

    data.resize(0x1000);
    REQUIRE(AddFolder(data, u"Default Apps", titles) == FolderResult::Unexpected);
}
