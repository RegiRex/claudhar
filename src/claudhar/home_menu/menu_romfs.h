// Copyright 2026 Claudhar Project
// Licensed under GPLv3 or any later version
// Refer to the LICENSE.txt file included.

// The HOME Menu's own files (its RomFS) with Claudhar's names in its messages. The files of the
// user's console stay as they are: the changed message file is held in memory, behind the end of
// the RomFS, and the entry of that file in the RomFS's table points there. All else is read from
// the RomFS itself.

#pragma once

#include <map>
#include <memory>
#include <vector>
#include <boost/serialization/base_object.hpp>
#include <boost/serialization/export.hpp>
#include <boost/serialization/map.hpp>
#include <boost/serialization/shared_ptr.hpp>
#include <boost/serialization/vector.hpp>
#include "common/common_types.h"
#include "core/file_sys/romfs_reader.h"

namespace Claudhar::HomeMenu {

/// A RomFS with some of its bytes replaced, or more of them at its end.
class MenuRomFS final : public FileSys::RomFSReader {
public:
    /// Offset to bytes: they lie over what `romfs` has there.
    using Changes = std::map<u64, std::vector<u8>>;

    MenuRomFS(std::shared_ptr<FileSys::RomFSReader> romfs, Changes changes);

    std::size_t GetSize() const override;

    /// Called on the emulation thread or a file reading thread; changes nothing.
    std::size_t ReadFile(std::size_t offset, std::size_t length, u8* buffer) override;

    bool AllowsCachedReads() const override;

    bool CacheReady(std::size_t file_offset, std::size_t length) override;

private:
    MenuRomFS() = default; ///< For a saved state that is loaded

    std::shared_ptr<FileSys::RomFSReader> romfs;
    Changes changes;

    template <class Archive>
    void serialize(Archive& ar, const unsigned int) {
        ar& boost::serialization::base_object<FileSys::RomFSReader>(*this);
        ar & romfs;
        ar & changes;
    }
    friend class boost::serialization::access;
};

/// Returns the menu's RomFS with Claudhar's names, or `romfs` itself if no message file with the
/// menu's English names is found. What was found goes to the log. Called on the emulation thread
/// when the menu is loaded; reads all files in the RomFS's message folder once.
std::shared_ptr<FileSys::RomFSReader> WithClaudharNames(
    std::shared_ptr<FileSys::RomFSReader> romfs);

} // namespace Claudhar::HomeMenu

BOOST_CLASS_EXPORT_KEY(Claudhar::HomeMenu::MenuRomFS)
