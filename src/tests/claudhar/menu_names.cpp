// Copyright 2026 Claudhar Project
// Licensed under GPLv3 or any later version
// Refer to the LICENSE.txt file included.

// Tests of Claudhar's names for the HOME Menu's buttons, on message files and a RomFS made here.

#include <cstring>
#include <memory>
#include <string>
#include <vector>
#include <catch2/catch_test_macros.hpp>
#include "claudhar/home_menu/menu_names.h"
#include "claudhar/home_menu/menu_romfs.h"
#include "common/alignment.h"
#include "core/file_sys/layered_fs.h"
#include "core/loader/smdh.h"

using namespace Claudhar::HomeMenu;

namespace {

/// Adds a value to the end.
template <typename T>
void Add(std::vector<u8>& data, T value) {
    const auto* bytes = reinterpret_cast<const u8*>(&value);
    data.insert(data.end(), bytes, bytes + sizeof(T));
}

/// Adds UTF-16 text to the end, without a zero.
void AddText(std::vector<u8>& data, std::u16string_view text) {
    for (const char16_t c : text) {
        Add(data, c);
    }
}

template <typename T>
T Read(const std::vector<u8>& data, std::size_t offset) {
    T value;
    std::memcpy(&value, data.data() + offset, sizeof(T));
    return value;
}

/// Adds an MSBT section: header, data, and 0xAB up to 16 bytes.
void AddSection(std::vector<u8>& msbt, const char* name, const std::vector<u8>& data) {
    msbt.insert(msbt.end(), name, name + 4);
    Add<u32>(msbt, static_cast<u32>(data.size()));
    Add<u64>(msbt, 0);
    msbt.insert(msbt.end(), data.begin(), data.end());
    msbt.resize(Common::AlignUp(msbt.size(), 0x10), 0xAB);
}

/// An MSBT file with these messages between two other sections.
std::vector<u8> MakeMessages(const std::vector<std::u16string>& messages) {
    std::vector<u8> msbt;
    for (const char c : {'M', 's', 'g', 'S', 't', 'd', 'B', 'n'}) {
        msbt.push_back(static_cast<u8>(c));
    }
    Add<u16>(msbt, 0xFEFF);
    Add<u16>(msbt, 0);
    Add<u16>(msbt, 0x0301);
    Add<u16>(msbt, 3);
    msbt.resize(0x20);

    std::vector<u8> text;
    Add<u32>(text, static_cast<u32>(messages.size()));
    std::size_t offset = 4 + 4 * messages.size();
    for (const auto& message : messages) {
        Add<u32>(text, static_cast<u32>(offset));
        offset += 2 * (message.size() + 1);
    }
    for (const auto& message : messages) {
        AddText(text, message);
        Add<u16>(text, 0);
    }
    AddSection(msbt, "LBL1", {1, 2, 3, 4, 5});
    AddSection(msbt, "TXT2", text);
    AddSection(msbt, "XXX1", {6, 7, 8});
    const u32 size = static_cast<u32>(msbt.size());
    std::memcpy(msbt.data() + 0x12, &size, sizeof(size));
    return msbt;
}

const std::vector<std::u16string> ENGLISH{
    u"Settings", u"Game Notes", u"Friend List",           u"Notifications", u"Internet Browser",
    u"Miiverse", u"",           u"Start Game Notes now?", u"Last"};
const std::vector<std::u16string> RENAMED{
    u"Settings", u"Quick Settings",        u"Multiplayer", u"Updates", u"GPU Driver", u"Games List",
    u"",         u"Start Game Notes now?", u"Last"};

/// A RomFS in memory.
class TestRomFS final : public FileSys::RomFSReader {
public:
    explicit TestRomFS(std::vector<u8> data_) : data(std::move(data_)) {}
    std::size_t GetSize() const override {
        return data.size();
    }
    std::size_t ReadFile(std::size_t offset, std::size_t length, u8* buffer) override {
        REQUIRE(offset + length <= data.size());
        std::memcpy(buffer, data.data() + offset, length);
        return length;
    }
    bool AllowsCachedReads() const override {
        return true;
    }
    bool CacheReady(std::size_t offset, std::size_t length) override {
        return false;
    }

private:
    std::vector<u8> data;
};

/// Adds a table entry's name, filled up to 4 bytes.
void AddName(std::vector<u8>& table, std::u16string_view name) {
    Add<u32>(table, static_cast<u32>(name.size() * 2));
    AddText(table, name);
    table.resize(Common::AlignUp(table.size(), 4));
}

/// A RomFS with /message/US/menu.LZ (`messages`) and then /other.bin (`other`).
std::vector<u8> MakeRomFS(const std::vector<u8>& messages, const std::vector<u8>& other) {
    constexpr u32 NONE = 0xFFFFFFFF;
    std::vector<u8> directories;
    const auto add_directory = [&](u32 parent, u32 child, u32 file, std::u16string_view name) {
        const u32 at = static_cast<u32>(directories.size());
        for (const u32 value : {parent, NONE, child, file, NONE}) {
            Add(directories, value);
        }
        AddName(directories, name);
        return at;
    };
    add_directory(0, 0x18, 0, u"");
    const u32 message = add_directory(0, 0x18 + 0x18 + 16, NONE, u"message");
    const u32 us = add_directory(message, NONE, 0, u"US");

    std::vector<u8> files;
    const u64 other_at = Common::AlignUp<u64>(messages.size(), 16);
    const auto add_file = [&](u32 parent, u64 offset, u64 size, std::u16string_view name) {
        Add(files, parent);
        Add(files, NONE);
        Add(files, offset);
        Add(files, size);
        Add(files, NONE);
        AddName(files, name);
    };
    add_file(us, 0, messages.size(), u"menu.LZ");
    add_file(0, other_at, other.size(), u"other.bin");

    FileSys::RomFSHeader header{};
    header.header_length = sizeof(header);
    header.directory_metadata_table = {static_cast<u32>(sizeof(header)),
                                       static_cast<u32>(directories.size())};
    header.file_metadata_table = {static_cast<u32>(sizeof(header) + directories.size()),
                                  static_cast<u32>(files.size())};
    header.file_data_offset =
        static_cast<u32>(Common::AlignUp(sizeof(header) + directories.size() + files.size(), 16));

    std::vector<u8> romfs;
    Add(romfs, header);
    romfs.insert(romfs.end(), directories.begin(), directories.end());
    romfs.insert(romfs.end(), files.begin(), files.end());
    romfs.resize(header.file_data_offset);
    romfs.insert(romfs.end(), messages.begin(), messages.end());
    romfs.resize(header.file_data_offset + other_at);
    romfs.insert(romfs.end(), other.begin(), other.end());
    return romfs;
}

} // Anonymous namespace

TEST_CASE("HOME Menu names replace whole messages only", "[claudhar]") {
    std::vector<u8> msbt = MakeMessages(ENGLISH);
    const FoundNames found = RenameMessages(msbt);
    CHECK(found.is_messages);
    CHECK(found.english);
    CHECK(found.renamed == 5);
    CHECK(found.names_within == 1);
    // The same as a file that had the new names from the start: offsets, sizes and padding
    CHECK(msbt == MakeMessages(RENAMED));
}

TEST_CASE("HOME Menu names leave other files alone", "[claudhar]") {
    const std::vector<u8> french = MakeMessages({u"Notes", u"Notifications", u"Miiverse"});
    std::vector<u8> msbt = french;
    const FoundNames found = RenameMessages(msbt);
    CHECK(found.is_messages);
    CHECK(found.renamed == 0);
    CHECK(msbt == french);

    // Cut short anywhere, or no messages at all: never read beyond the end
    const std::vector<u8> whole = MakeMessages(ENGLISH);
    for (std::size_t size = 0; size < whole.size(); ++size) {
        std::vector<u8> cut(whole.begin(), whole.begin() + size);
        cut.shrink_to_fit();
        RenameMessages(cut);
    }
    std::vector<u8> damaged = whole;
    std::memset(damaged.data() + 0x54, 0xFF, 8); // the first two offsets
    const std::vector<u8> before = damaged;
    CHECK_FALSE(RenameMessages(damaged).is_messages);
    CHECK(damaged == before);
}

TEST_CASE("HOME Menu files are packed and unpacked", "[claudhar]") {
    std::vector<u8> data = MakeMessages(ENGLISH);
    data.insert(data.end(), 1000, 7);           // the longest copies
    for (u32 i = 0, value = 1; i < 9000; ++i) { // more than the window, nothing alike
        value = value * 1664525 + 1013904223;
        data.push_back(static_cast<u8>(value >> 24));
    }
    const std::vector<u8> messages = MakeMessages(ENGLISH);
    data.insert(data.end(), messages.begin(), messages.end());
    data.insert(data.end(), messages.begin(), messages.end());
    for (const u8 type : {0x10, 0x11}) {
        const std::vector<u8> packed = PackLz(data, type);
        CHECK(packed[0] == type);
        CHECK(packed.size() % 4 == 0);
        CHECK(packed.size() < data.size());
        CHECK(UnpackLz(packed) == data);
        CHECK(UnpackLz(std::span{packed}.first(packed.size() / 2)).empty());
    }
    // Written by hand: "ab", then a copy of 9 from 2 back; and LZ11's longest form, 0x111 from 1
    CHECK(UnpackLz(std::vector<u8>{0x10, 11, 0, 0, 0x20, 'a', 'b', 0x60, 0x01}) ==
          std::vector<u8>{'a', 'b', 'a', 'b', 'a', 'b', 'a', 'b', 'a', 'b', 'a'});
    CHECK(UnpackLz(std::vector<u8>{0x11, 0x12, 1, 0, 0x40, 'a', 0x10, 0, 0, 0}) ==
          std::vector<u8>(0x112, 'a'));
    // A copy from before the beginning
    CHECK(UnpackLz(std::vector<u8>{0x10, 4, 0, 0, 0x40, 'a', 0x00, 0x05}).empty());
}

TEST_CASE("HOME Menu reads the new names from its RomFS", "[claudhar]") {
    const std::vector<u8> other{1, 2, 3, 4, 5, 6, 7};
    const std::vector<u8> original = MakeRomFS(PackLz(MakeMessages(ENGLISH), 0x11), other);
    const auto romfs = WithClaudharNames(std::make_shared<TestRomFS>(original));
    REQUIRE(romfs->GetSize() > original.size());

    std::vector<u8> all(romfs->GetSize());
    REQUIRE(romfs->ReadFile(0, all.size(), all.data()) == all.size());
    FileSys::RomFSHeader header;
    std::memcpy(&header, all.data(), sizeof(header));
    // Reads the file whose entry is at `entry` of the table, as the menu does
    const auto file = [&](std::size_t entry) {
        const std::size_t at = header.file_metadata_table.offset + entry;
        const std::size_t begin = header.file_data_offset + Read<u64>(all, at + 8);
        const std::size_t size = Read<u64>(all, at + 16);
        REQUIRE(begin + size <= all.size());
        std::vector<u8> data(size);
        REQUIRE(romfs->ReadFile(begin, size, data.data()) == size);
        return data;
    };
    CHECK(UnpackLz(file(0)) == MakeMessages(RENAMED));
    CHECK(file(0x20 + 16) == other);

    // In pieces it reads the same, and nothing beyond its end
    std::vector<u8> pieces(all.size());
    for (std::size_t at = 0; at < pieces.size(); at += 13) {
        const std::size_t size = std::min<std::size_t>(13, pieces.size() - at);
        REQUIRE(romfs->ReadFile(at, 13, pieces.data() + at) == size);
    }
    CHECK(pieces == all);
    CHECK(romfs->ReadFile(all.size(), 1, all.data()) == 0);

    // Without the names it stays the RomFS it was
    const auto plain = std::make_shared<TestRomFS>(MakeRomFS(MakeMessages({u"Notes"}), other));
    CHECK(WithClaudharNames(plain) == plain);
}

TEST_CASE("HOME Menu applets get their page's name", "[claudhar]") {
    Loader::SMDH smdh{};
    std::memcpy(&smdh, "SMDH", 4);
    smdh.titles[1].short_title.fill(u'x');
    smdh.titles[2].short_title[0] = u'y';
    std::vector<u8> data(sizeof(smdh));
    std::memcpy(data.data(), &smdh, sizeof(smdh));
    REQUIRE(RenameSmdh(data, NameForPage(PageForApplet(0x113))));
    std::memcpy(&smdh, data.data(), sizeof(smdh));
    CHECK(std::u16string{smdh.titles[1].short_title.data()} == u"Quick Settings");
    CHECK(std::u16string{smdh.titles[1].long_title.data()} == u"Quick Settings");
    CHECK(smdh.titles[2].short_title[0] == u'y');

    CHECK(NameForPage(PageForApplet(0x110)).empty());
    std::vector<u8> small(16);
    CHECK_FALSE(RenameSmdh(small, u"x"));
}
