// Copyright 2026 Claudhar Project
// Licensed under GPLv3 or any later version
// Refer to the LICENSE.txt file included.

// Reads and changes the files with the HOME Menu's names. See the header.

#include <algorithm>
#include <array>
#include <cstring>
#include <optional>
#include <string>
#include <utility>
#include "claudhar/home_menu/menu_names.h"
#include "common/alignment.h"
#include "core/loader/smdh.h"

namespace Claudhar::HomeMenu {

namespace {

constexpr std::u16string_view GAME_NOTES = u"Game Notes";

/// The menu's English names and the page that each button opens (PageForApplet).
constexpr std::array<std::pair<std::u16string_view, Page>, 6> MENU_NAMES{{
    {GAME_NOTES, Page::QuickSettings},
    {u"Friend List", Page::Multiplayer},
    {u"Friends List", Page::Multiplayer},
    {u"Notifications", Page::Updates},
    {u"Internet Browser", Page::GpuDrivers},
    {u"Miiverse", Page::GameList},
}};

constexpr u8 LZ10 = 0x10;
constexpr u8 LZ11 = 0x11;
constexpr std::size_t MAX_UNPACKED = 4 * 1024 * 1024;
constexpr std::size_t LZ_WINDOW = 0x1000; ///< How far back a copy may reach
constexpr std::size_t LZ_MIN_COPY = 3;

/// Reads a value at `offset`, which the caller has checked. The console and all of Claudhar's
/// hosts are little endian.
template <typename T>
T Get(std::span<const u8> data, std::size_t offset) {
    T value;
    std::memcpy(&value, data.data() + offset, sizeof(T));
    return value;
}

/// Writes a value at `offset`, which the caller has checked.
template <typename T>
void Set(std::span<u8> data, std::size_t offset, T value) {
    std::memcpy(data.data() + offset, &value, sizeof(T));
}

/// The text of a message, without the zero at its end.
std::u16string TextOf(std::span<const u8> message) {
    std::u16string text(message.size() / sizeof(char16_t), u'\0');
    std::memcpy(text.data(), message.data(), text.size() * sizeof(char16_t));
    while (!text.empty() && text.back() == u'\0') {
        text.pop_back();
    }
    return text;
}

/// Where the message section of an MSBT file is.
struct TextSection {
    std::size_t header; ///< The section's 16-byte header
    std::size_t data;   ///< What follows it: the number of messages, their offsets, their text
    std::size_t size;   ///< The size of that
};

/// Finds the message section (TXT2) of a little-endian UTF-16 MSBT file.
std::optional<TextSection> FindText(std::span<const u8> msbt) {
    constexpr std::size_t HEADER = 0x20;
    constexpr std::size_t SECTION_HEADER = 0x10;
    if (msbt.size() < HEADER || std::memcmp(msbt.data(), "MsgStdBn", 8) != 0 ||
        Get<u16>(msbt, 8) != 0xFEFF || msbt[0xC] != 1) {
        return std::nullopt;
    }
    std::size_t at = HEADER;
    while (at + SECTION_HEADER <= msbt.size()) {
        const std::size_t size = Get<u32>(msbt, at + 4);
        const std::size_t data = at + SECTION_HEADER;
        if (size > msbt.size() - data) {
            return std::nullopt;
        }
        if (std::memcmp(msbt.data() + at, "TXT2", 4) == 0) {
            return TextSection{at, data, size};
        }
        at = Common::AlignUp(data + size, 0x10);
    }
    return std::nullopt;
}

} // Anonymous namespace

std::u16string_view NameForPage(Page page) {
    switch (page) {
    case Page::QuickSettings:
        return u"Quick Settings";
    case Page::Multiplayer:
        return u"Multiplayer";
    case Page::Updates:
        return u"Updates";
    case Page::GpuDrivers:
        return u"GPU Driver";
    case Page::GameList:
        return u"Games List";
    default:
        return {};
    }
}

std::vector<u8> UnpackLz(std::span<const u8> packed) {
    if (packed.size() < 4 || (packed[0] != LZ10 && packed[0] != LZ11)) {
        return {};
    }
    const bool lz11 = packed[0] == LZ11;
    const std::size_t size = Get<u32>(packed, 0) >> 8;
    if (size > MAX_UNPACKED) {
        return {};
    }
    std::vector<u8> out;
    out.reserve(size);
    std::size_t at = 4;
    while (out.size() < size) {
        if (at >= packed.size()) {
            return {};
        }
        // Eight steps follow, each a byte (0) or a copy of what came before (1)
        const u8 flags = packed[at++];
        for (int bit = 7; bit >= 0 && out.size() < size; --bit) {
            if ((flags >> bit & 1) == 0) {
                if (at >= packed.size()) {
                    return {};
                }
                out.push_back(packed[at++]);
                continue;
            }
            // LZ11 has longer forms of a copy, told by the first four bits
            const std::size_t form = at < packed.size() ? packed[at] >> 4 : 0;
            const std::size_t bytes = !lz11 || form > 1 ? 2 : 3 + form;
            if (at + bytes > packed.size()) {
                return {};
            }
            u32 code = 0;
            for (std::size_t i = 0; i < bytes; ++i) {
                code = code << 8 | packed[at++];
            }
            const std::size_t distance = (code & 0xFFF) + 1;
            std::size_t length = code >> 12;
            if (!lz11) {
                length += 3;
            } else if (form > 1) {
                length += 1;
            } else if (form == 0) {
                length += 0x11;
            } else {
                length = (length & 0xFFFF) + 0x111;
            }
            if (distance > out.size() || length > size - out.size()) {
                return {};
            }
            for (std::size_t i = 0; i < length; ++i) {
                out.push_back(out[out.size() - distance]);
            }
        }
    }
    return out;
}

std::vector<u8> PackLz(std::span<const u8> data, u8 type) {
    // The places to look at for a longer copy: enough for text, and quick
    constexpr int MAX_TRIES = 64;
    constexpr std::size_t NOWHERE = ~std::size_t{0};
    const bool lz11 = type == LZ11;
    const std::size_t max_copy = lz11 ? 0x110 : 0x12;
    std::vector<std::size_t> newest(0x10000, NOWHERE); // by the hash of three bytes
    std::vector<std::size_t> before(data.size(), NOWHERE);

    std::vector<u8> out(4);
    Set<u32>(out, 0, static_cast<u32>(data.size() << 8) | type);
    std::size_t flags_at = 0;
    int bit = -1;
    std::size_t at = 0;
    // Enters the position into the chains, so that later copies can start there
    const auto pass = [&] {
        if (at + LZ_MIN_COPY <= data.size()) {
            const u32 bytes = data[at] | data[at + 1] << 8 | data[at + 2] << 16;
            const std::size_t hash = (bytes * 0x9E3779B1u) >> 16;
            before[at] = std::exchange(newest[hash], at);
        }
        ++at;
    };
    while (at < data.size()) {
        if (bit < 0) {
            flags_at = out.size();
            out.push_back(0);
            bit = 7;
        }
        std::size_t length = 0;
        std::size_t distance = 0;
        if (at + LZ_MIN_COPY <= data.size()) {
            const u32 bytes = data[at] | data[at + 1] << 8 | data[at + 2] << 16;
            const std::size_t limit = std::min(max_copy, data.size() - at);
            std::size_t from = newest[(bytes * 0x9E3779B1u) >> 16];
            for (int i = 0; i < MAX_TRIES && from != NOWHERE && at - from <= LZ_WINDOW; ++i) {
                std::size_t same = 0;
                while (same < limit && data[from + same] == data[at + same]) {
                    ++same;
                }
                if (same > length) {
                    length = same;
                    distance = at - from;
                }
                from = before[from];
            }
        }
        if (length < LZ_MIN_COPY) {
            out.push_back(data[at]);
            pass();
        } else {
            out[flags_at] |= static_cast<u8>(1 << bit);
            const u32 back = static_cast<u32>(distance - 1);
            if (lz11 && length > 0x10) {
                const u32 code = static_cast<u32>(length - 0x11) << 12 | back;
                out.push_back(static_cast<u8>(code >> 16));
                out.push_back(static_cast<u8>(code >> 8));
                out.push_back(static_cast<u8>(code));
            } else {
                const u32 code = static_cast<u32>(length - (lz11 ? 1 : 3)) << 12 | back;
                out.push_back(static_cast<u8>(code >> 8));
                out.push_back(static_cast<u8>(code));
            }
            for (std::size_t i = 0; i < length; ++i) {
                pass();
            }
        }
        --bit;
    }
    out.resize(Common::AlignUp(out.size(), 4));
    return out;
}

FoundNames RenameMessages(std::vector<u8>& msbt) {
    FoundNames found;
    const auto section = FindText(msbt);
    if (!section || section->size < sizeof(u32)) {
        return found;
    }
    const std::span<const u8> text{msbt.data() + section->data, section->size};
    const std::size_t count = Get<u32>(text, 0);
    if (count > (text.size() - sizeof(u32)) / sizeof(u32)) {
        return found;
    }
    const std::size_t first = sizeof(u32) * (1 + count);

    // The section is written anew, as a new name may be longer than the one before it. Messages
    // stand in the order of their offsets, and each ends where the next begins.
    std::vector<u8> renamed(first);
    Set<u32>(renamed, 0, static_cast<u32>(count));
    for (std::size_t i = 0; i < count; ++i) {
        const std::size_t begin = Get<u32>(text, sizeof(u32) * (1 + i));
        const std::size_t end = i + 1 < count ? Get<u32>(text, sizeof(u32) * (2 + i)) : text.size();
        if (begin < first || begin > end || end > text.size()) {
            return found;
        }
        const std::span<const u8> message = text.subspan(begin, end - begin);
        Set<u32>(renamed, sizeof(u32) * (1 + i), static_cast<u32>(renamed.size()));

        const std::u16string words = TextOf(message);
        const auto name = std::ranges::find(MENU_NAMES, std::u16string_view{words},
                                            &decltype(MENU_NAMES)::value_type::first);
        if (name == MENU_NAMES.end()) {
            found.names_within += std::ranges::any_of(MENU_NAMES, [&](const auto& entry) {
                return words.find(entry.first) != std::u16string::npos;
            });
            renamed.insert(renamed.end(), message.begin(), message.end());
            continue;
        }
        ++found.renamed;
        found.english |= name->first == GAME_NOTES;
        // With the zero at its end
        const std::u16string new_name{NameForPage(name->second)};
        const auto* bytes = reinterpret_cast<const u8*>(new_name.c_str());
        renamed.insert(renamed.end(), bytes, bytes + (new_name.size() + 1) * sizeof(char16_t));
    }
    found.is_messages = true;
    if (!found.english) {
        found.renamed = 0;
        return found;
    }

    // The new section, filled up to 16 bytes as in the original, and what follows the old one
    const u32 new_size = static_cast<u32>(renamed.size());
    const std::size_t old_end =
        std::min(Common::AlignUp<std::size_t>(section->data + section->size, 0x10), msbt.size());
    std::vector<u8> out(msbt.begin(), msbt.begin() + section->data);
    out.insert(out.end(), renamed.begin(), renamed.end());
    out.resize(Common::AlignUp(out.size(), 0x10), 0xAB);
    out.insert(out.end(), msbt.begin() + old_end, msbt.end());
    Set<u32>(out, section->header + 4, new_size);
    Set<u32>(out, 0x12, static_cast<u32>(out.size()));
    msbt = std::move(out);
    return found;
}

bool RenameSmdh(std::span<u8> smdh, std::u16string_view name) {
    if (!Loader::IsValidSMDH(smdh)) {
        return false;
    }
    Loader::SMDH data;
    std::memcpy(&data, smdh.data(), sizeof(data));
    auto& title = data.titles[static_cast<std::size_t>(Loader::SMDH::TitleLanguage::English)];
    title.short_title.fill(u'\0');
    title.long_title.fill(u'\0');
    name = name.substr(0, title.short_title.size() - 1);
    std::ranges::copy(name, title.short_title.begin());
    std::ranges::copy(name, title.long_title.begin());
    std::memcpy(smdh.data(), &data, sizeof(data));
    return true;
}

} // namespace Claudhar::HomeMenu
