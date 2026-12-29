// Copyright 2026 Claudhar Project
// Licensed under GPLv3 or any later version
// Refer to the LICENSE.txt file included.

// Reads and changes the HOME Menu's Launcher.dat. See the header.

#include <algorithm>
#include <array>
#include <cstring>
#include <set>
#include <vector>
#include "claudhar/home_menu/launcher_layout.h"
#include "common/file_util.h"
#include "common/logging/log.h"

namespace Claudhar::HomeMenu {

namespace {

constexpr std::size_t SLOTS = 360;
constexpr std::size_t FOLDERS = 60;
constexpr std::size_t NAME_LENGTH = 17;
constexpr u64 NO_TITLE = ~u64{0};

// Where things are in the file
constexpr std::size_t TITLES = 0x8;            // u64 for each slot
constexpr std::size_t NEXT_NUMBER = 0xD80;     // u16, the number the next new folder gets
constexpr std::size_t POSITIONS = 0xD9A;       // s16 for each slot, on the main page or in a folder
constexpr std::size_t SLOT_FOLDERS = 0x106A;   // s8 for each slot, -1 on the main page
constexpr std::size_t FOLDER_PLACES = 0x11DC;  // s16 for each folder, -1 where there is none
constexpr std::size_t FOLDER_ROWS = 0x1434;    // u8 for each folder
constexpr std::size_t FOLDER_CURSORS = 0x1470; // s16 for each folder
constexpr std::size_t FOLDER_SCROLLS = 0x14E8; // s16 for each folder
constexpr std::size_t FOLDER_NAMES = 0x1560;   // 17 UTF-16 units for each folder
constexpr std::size_t FOLDER_NUMBERS = 0x1D58; // u32 for each folder
constexpr std::size_t END = FOLDER_NUMBERS + FOLDERS * sizeof(u32);

/// Entry `index` of the array at `offset` (the console and all of Claudhar's are little endian).
template <typename T>
T Get(std::span<const u8> layout, std::size_t offset, std::size_t index = 0) {
    T value;
    std::memcpy(&value, layout.data() + offset + index * sizeof(T), sizeof(T));
    return value;
}

/// Sets entry `index` of the array at `offset`.
template <typename T>
void Set(std::span<u8> layout, std::size_t offset, std::size_t index, T value) {
    std::memcpy(layout.data() + offset + index * sizeof(T), &value, sizeof(T));
}

/// Whether the file has the parts above where they are expected: every icon has a place of its
/// own, in a folder that exists or on the main page.
bool LooksRight(std::span<const u8> layout) {
    if (layout.size() < END) {
        return false;
    }
    std::set<std::pair<int, int>> used;
    for (std::size_t i = 0; i < FOLDERS; ++i) {
        const s16 place = Get<s16>(layout, FOLDER_PLACES, i);
        if (place < -1 || place >= static_cast<int>(SLOTS) ||
            (place >= 0 && !used.emplace(-1, place).second)) {
            return false;
        }
    }
    for (std::size_t i = 0; i < SLOTS; ++i) {
        if (Get<u64>(layout, TITLES, i) == NO_TITLE) {
            continue;
        }
        const s16 place = Get<s16>(layout, POSITIONS, i);
        const s8 folder = Get<s8>(layout, SLOT_FOLDERS, i);
        if (place < 0 || place >= static_cast<int>(SLOTS) || folder < -1 ||
            folder >= static_cast<int>(FOLDERS) ||
            (folder >= 0 && Get<s16>(layout, FOLDER_PLACES, folder) < 0) ||
            !used.emplace(folder, place).second) {
            return false;
        }
    }
    return true;
}

} // Anonymous namespace

FolderResult AddFolder(std::span<u8> layout, std::u16string_view name,
                       std::span<const u64> titles) {
    if (!LooksRight(layout)) {
        return FolderResult::Unexpected;
    }
    std::vector<std::size_t> slots;
    s16 folder_place = SLOTS;
    for (const u64 title : titles) {
        for (std::size_t i = 0; i < SLOTS; ++i) {
            if (Get<u64>(layout, TITLES, i) == title && Get<s8>(layout, SLOT_FOLDERS, i) == -1) {
                slots.push_back(i);
                folder_place = std::min(folder_place, Get<s16>(layout, POSITIONS, i));
                break;
            }
        }
    }
    if (slots.empty()) {
        return FolderResult::NotYet;
    }
    std::size_t folder = 0;
    while (folder < FOLDERS && Get<s16>(layout, FOLDER_PLACES, folder) != -1) {
        ++folder;
    }
    if (folder == FOLDERS) {
        return FolderResult::Unexpected;
    }

    for (std::size_t i = 0; i < slots.size(); ++i) {
        Set(layout, POSITIONS, slots[i], static_cast<s16>(i));
        Set(layout, SLOT_FOLDERS, slots[i], static_cast<s8>(folder));
    }
    std::array<char16_t, NAME_LENGTH> text{};
    // The last unit stays empty, as the menu takes 16 at most from the user
    std::copy_n(name.begin(), std::min(name.size(), NAME_LENGTH - 1), text.begin());
    Set(layout, FOLDER_NAMES, folder, text);
    Set(layout, FOLDER_PLACES, folder, folder_place);
    Set(layout, FOLDER_ROWS, folder, u8{2});
    Set(layout, FOLDER_CURSORS, folder, s16{0});
    Set(layout, FOLDER_SCROLLS, folder, s16{0});
    const u16 number = std::max<u16>(Get<u16>(layout, NEXT_NUMBER), 1);
    Set(layout, FOLDER_NUMBERS, folder, u32{number});
    Set(layout, NEXT_NUMBER, 0, static_cast<u16>(number + 1));
    return FolderResult::Added;
}

FolderResult AddFolderToFile(const std::string& path, std::u16string_view name,
                             std::span<const u64> titles) {
    std::vector<u8> layout;
    {
        FileUtil::IOFile file(path, "rb");
        if (!file.IsOpen()) {
            return FolderResult::NotYet;
        }
        layout.resize(file.GetSize());
        if (file.ReadBytes(layout.data(), layout.size()) != layout.size()) {
            return FolderResult::Failed;
        }
    }
    const std::vector<u8> old = layout;
    const FolderResult result = AddFolder(layout, name, titles);
    if (result != FolderResult::Added) {
        LOG_INFO(Frontend, "Claudhar: HOME Menu folder not added ({}), layout of {:#x} bytes",
                 static_cast<int>(result), layout.size());
        return result;
    }
    const auto write = [](const std::string& target, const std::vector<u8>& data) {
        FileUtil::IOFile file(target, "wb");
        return file.IsOpen() && file.WriteBytes(data.data(), data.size()) == data.size() &&
               file.Close();
    };
    if (!write(path + ".claudhar", old)) {
        return FolderResult::Failed;
    }
    if (!write(path, layout)) {
        LOG_ERROR(Frontend, "Claudhar: HOME Menu layout not written, putting the old one back");
        write(path, old);
        return FolderResult::Failed;
    }
    LOG_INFO(Frontend, "Claudhar: HOME Menu folder added");
    return result;
}

} // namespace Claudhar::HomeMenu
