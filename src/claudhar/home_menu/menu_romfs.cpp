// Copyright 2026 Claudhar Project
// Licensed under GPLv3 or any later version
// Refer to the LICENSE.txt file included.

// Puts Claudhar's names into what the HOME Menu reads of its own files. See the header.

#include <algorithm>
#include <cstring>
#include <span>
#include <string>
#include <utility>
#include "claudhar/home_menu/menu_names.h"
#include "claudhar/home_menu/menu_romfs.h"
#include "common/alignment.h"
#include "common/archives.h"
#include "common/logging/log.h"
#include "common/string_util.h"
#include "core/file_sys/layered_fs.h"

SERIALIZE_EXPORT_IMPL(Claudhar::HomeMenu::MenuRomFS)

namespace Claudhar::HomeMenu {

namespace {

/// No message file or table of the menu's is near this size; anything above is left alone.
constexpr std::size_t MAX_READ = 4 * 1024 * 1024;

// Where things are in the entries of the RomFS's tables (3dbrew, "RomFS")
constexpr std::size_t DIRECTORY_NAME_LENGTH = 0x14;
constexpr std::size_t DIRECTORY_ENTRY = 0x18; // and the name after it
constexpr std::size_t FILE_OFFSET = 0x08;
constexpr std::size_t FILE_LENGTH = 0x10;
constexpr std::size_t FILE_NAME_LENGTH = 0x1C;
constexpr std::size_t FILE_ENTRY = 0x20; // and the name after it

/// Reads a value of a table, 0 beyond its end.
template <typename T>
T Get(std::span<const u8> table, std::size_t offset) {
    T value{};
    if (offset <= table.size() && table.size() - offset >= sizeof(T)) {
        std::memcpy(&value, table.data() + offset, sizeof(T));
    }
    return value;
}

/// The name of `length` bytes at `offset` of a table, empty beyond its end.
std::string NameAt(std::span<const u8> table, std::size_t offset, std::size_t length) {
    if (offset > table.size() || table.size() - offset < length) {
        return {};
    }
    std::u16string name(length / sizeof(char16_t), u'\0');
    std::memcpy(name.data(), table.data() + offset, name.size() * sizeof(char16_t));
    return Common::UTF16ToUTF8(name);
}

/// Reads a part of the RomFS, or nothing if it is not all there.
std::vector<u8> ReadPart(FileSys::RomFSReader& romfs, u64 offset, u64 length) {
    const u64 size = romfs.GetSize();
    if (length > MAX_READ || offset > size || size - offset < length) {
        return {};
    }
    std::vector<u8> data(length);
    if (romfs.ReadFile(offset, length, data.data()) != length) {
        return {};
    }
    return data;
}

/// The path of a directory, "/" for the root, whose entry is its own parent.
std::string PathOf(std::span<const u8> directories, u32 entry) {
    std::string path = "/";
    // (The limit is for a damaged table, which could lead in a circle)
    for (int depth = 0; entry != 0 && depth < 16; ++depth) {
        const u32 length = Get<u32>(directories, entry + DIRECTORY_NAME_LENGTH);
        path = "/" + NameAt(directories, entry + DIRECTORY_ENTRY, length) + path;
        entry = Get<u32>(directories, entry);
    }
    return path;
}

} // Anonymous namespace

MenuRomFS::MenuRomFS(std::shared_ptr<FileSys::RomFSReader> romfs_, Changes changes_)
    : romfs(std::move(romfs_)), changes(std::move(changes_)) {}

std::size_t MenuRomFS::GetSize() const {
    const std::size_t size = romfs->GetSize();
    if (changes.empty()) {
        return size;
    }
    const auto& [offset, bytes] = *changes.rbegin();
    return std::max<std::size_t>(size, offset + bytes.size());
}

std::size_t MenuRomFS::ReadFile(std::size_t offset, std::size_t length, u8* buffer) {
    const std::size_t size = GetSize();
    if (offset >= size) {
        return 0;
    }
    length = std::min(length, size - offset);
    const std::size_t own_size = romfs->GetSize();
    const std::size_t own = offset < own_size ? std::min(length, own_size - offset) : 0;
    if (own != 0 && romfs->ReadFile(offset, own, buffer) != own) {
        return 0;
    }
    std::memset(buffer + own, 0, length - own);
    for (const auto& [start, bytes] : changes) {
        const std::size_t from = std::max<std::size_t>(offset, start);
        const std::size_t to = std::min<std::size_t>(offset + length, start + bytes.size());
        if (from < to) {
            std::memcpy(buffer + (from - offset), bytes.data() + (from - start), to - from);
        }
    }
    return length;
}

bool MenuRomFS::AllowsCachedReads() const {
    return romfs->AllowsCachedReads();
}

bool MenuRomFS::CacheReady(std::size_t file_offset, std::size_t length) {
    // What lies behind the RomFS is in memory
    return file_offset >= romfs->GetSize() || romfs->CacheReady(file_offset, length);
}

std::shared_ptr<FileSys::RomFSReader> WithClaudharNames(
    std::shared_ptr<FileSys::RomFSReader> romfs) {
    const std::vector<u8> start = ReadPart(*romfs, 0, sizeof(FileSys::RomFSHeader));
    if (start.empty()) {
        return romfs;
    }
    FileSys::RomFSHeader header;
    std::memcpy(&header, start.data(), sizeof(header));
    const std::vector<u8> directories = ReadPart(*romfs, header.directory_metadata_table.offset,
                                                 header.directory_metadata_table.length);
    const std::vector<u8> files =
        ReadPart(*romfs, header.file_metadata_table.offset, header.file_metadata_table.length);

    MenuRomFS::Changes changes;
    u64 end = Common::AlignUp<u64>(romfs->GetSize(), 16);
    // The entries stand one after another, each with its name, filled up to 4 bytes
    for (std::size_t entry = 0; entry + FILE_ENTRY <= files.size();) {
        const u32 name_length = Get<u32>(files, entry + FILE_NAME_LENGTH);
        const std::string path = PathOf(directories, Get<u32>(files, entry)) +
                                 NameAt(files, entry + FILE_ENTRY, name_length);
        const std::size_t place =
            std::exchange(entry, entry + FILE_ENTRY + Common::AlignUp<std::size_t>(name_length, 4));
        if (!path.starts_with("/message/")) {
            continue;
        }

        const std::vector<u8> file =
            ReadPart(*romfs, header.file_data_offset + Get<u64>(files, place + FILE_OFFSET),
                     Get<u64>(files, place + FILE_LENGTH));
        std::vector<u8> messages = UnpackLz(file);
        const bool packed = !messages.empty();
        if (!packed) {
            messages = file;
        }
        const FoundNames found = RenameMessages(messages);
        LOG_INFO(Frontend,
                 "Claudhar: HOME Menu messages {}: {} bytes, begins with {:08X}, {} unpacked, "
                 "readable={}, renamed={}, names within longer messages={}",
                 path, file.size(), Get<u32>(file, 0), messages.size(), found.is_messages,
                 found.renamed, found.names_within);
        if (found.renamed == 0) {
            continue;
        }
        if (packed) {
            messages = PackLz(messages, file[0]);
        }
        // The file's entry: its new place, counted from where the files begin, and its size
        std::vector<u8> where(2 * sizeof(u64));
        const u64 offset = end - header.file_data_offset;
        const u64 length = messages.size();
        std::memcpy(where.data(), &offset, sizeof(u64));
        std::memcpy(where.data() + sizeof(u64), &length, sizeof(u64));
        changes.emplace(header.file_metadata_table.offset + place + FILE_OFFSET, std::move(where));
        changes.emplace(end, std::move(messages));
        end = Common::AlignUp<u64>(end + length, 16);
    }
    if (changes.empty()) {
        LOG_WARNING(Frontend, "Claudhar: no messages with the HOME Menu's names were found, "
                              "they stay as they are");
        return romfs;
    }
    return std::make_shared<MenuRomFS>(std::move(romfs), std::move(changes));
}

} // namespace Claudhar::HomeMenu
