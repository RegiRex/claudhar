// Copyright 2026 Claudhar Project
// Licensed under GPLv3 or any later version
// Refer to the LICENSE.txt file included.

// The 3DS HOME Menu's own record of where its icons are, Launcher.dat in its system save. Claudhar
// changes it for one thing: a folder with the console's own applications, made once, as the user
// could make it by hand. The format is the one the 3dbrew wiki describes. A file that does not
// look like it is left as it is.

#pragma once

#include <span>
#include <string>
#include <string_view>
#include "common/common_types.h"

namespace Claudhar::HomeMenu {

/// What came of adding the folder. The values are shared with HomeMenu.kt.
enum class FolderResult : int {
    Added = 0,
    NotYet = 1,     ///< The menu has not saved a layout with these applications yet
    Unexpected = 2, ///< The file is not one Claudhar knows; nothing was changed
    Failed = 3,     ///< The file could not be written; the old one is still there
};

/// Moves those of `titles` that lie on the main page of the layout into a new folder `name`, in
/// their order in `titles`. The folder takes the place of the first of them. Applications already
/// in a folder stay there. Pure; changes `layout` only when it returns Added.
FolderResult AddFolder(std::span<u8> layout, std::u16string_view name, std::span<const u64> titles);

/// Adds the folder to the layout file at `path`, which is kept beside it as Launcher.dat.claudhar
/// first. For the time before the menu runs, on the thread that will run it.
FolderResult AddFolderToFile(const std::string& path, std::u16string_view name,
                             std::span<const u64> titles);

} // namespace Claudhar::HomeMenu
