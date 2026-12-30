// Copyright 2026 Claudhar Project
// Licensed under GPLv3 or any later version
// Refer to the LICENSE.txt file included.

// Claudhar's names for the HOME Menu's buttons that open Claudhar's pages. The menu's own names
// ("Game Notes") are in its message files and in the SMDH of each applet; both are changed in
// memory as the menu reads them, never in the user's files. This part works on the bytes of
// these files alone: the LZ compression, the MSBT message format and the SMDH. Pure; any thread.
// MenuRomFS puts the changed messages into what the menu reads.

#pragma once

#include <span>
#include <string_view>
#include <vector>
#include "claudhar/home_menu/home_menu_session.h"
#include "common/common_types.h"

namespace Claudhar::HomeMenu {

/// Claudhar's name for a page that one of the menu's applet buttons opens, empty for others.
std::u16string_view NameForPage(Page page);

/// Unpacks LZ10 or LZ11 data, with the 4-byte header that both begin with. Returns nothing for
/// anything else, or where the data is damaged or would unpack to more than 4 MiB.
std::vector<u8> UnpackLz(std::span<const u8> packed);

/// Packs data as LZ10 (`type` 0x10) or LZ11 (0x11), padded to 4 bytes.
std::vector<u8> PackLz(std::span<const u8> data, u8 type);

/// What RenameMessages found in a message file.
struct FoundNames {
    bool is_messages{}; ///< The file is an MSBT file that can be read
    u32 renamed{};      ///< Messages that were one of the names, and got Claudhar's
    u32 names_within{}; ///< Longer messages with one of the names in them, left as they are
    bool english{};     ///< "Game Notes" is among them; nothing is changed without it
};

/// Gives Claudhar's names to the messages of an MSBT file that are one of the menu's English
/// names and nothing else. Files of other languages are left alone, though a few names are the
/// same in them ("Notifications").
FoundNames RenameMessages(std::vector<u8>& msbt);

/// Sets the English titles of an SMDH to `name`. Returns false if the data is no SMDH.
bool RenameSmdh(std::span<u8> smdh, std::u16string_view name);

} // namespace Claudhar::HomeMenu
