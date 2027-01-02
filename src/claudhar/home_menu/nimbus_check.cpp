// Copyright 2027 Claudhar Project
// Licensed under GPLv3 or any later version
// Refer to the LICENSE.txt file included.

// See nimbus_check.h. The places and formats are those seen on a console Nimbus 2.2.0 had switched.

#include <algorithm>
#include <array>
#include "claudhar/home_menu/nimbus_check.h"
#include "common/file_util.h"
#include "common/logging/log.h"
#include "core/file_sys/archive_systemsavedata.h"

namespace Claudhar::HomeMenu {

namespace {

constexpr u8 PRETENDO_ACCOUNT = 2;

/// Takes the next line off `text`, without its end. Pure.
std::string_view TakeLine(std::string_view& text) {
    const std::size_t end = std::min(text.find('\n'), text.size());
    std::string_view line = text.substr(0, end);
    text.remove_prefix(std::min(end + 1, text.size()));
    if (line.ends_with('\r')) {
        line.remove_suffix(1);
    }
    return line;
}

/// Whether the list leads the addresses an account needs to Pretendo. Its lines go in pairs, an
/// expression and what it is replaced with. Nimbus's third one is for a Pokémon site alone, and is
/// not asked for, so that a later Nimbus may leave it out. Pure.
bool HasRules(std::string_view rules) {
    constexpr std::array<std::string_view, 2> needed{"nintendowifi\\.net", "nintendo\\.net"};
    std::array<bool, needed.size()> found{};
    while (!rules.empty()) {
        const std::string_view pattern = TakeLine(rules);
        const std::string_view replacement = TakeLine(rules);
        for (std::size_t i = 0; i < needed.size(); ++i) {
            found[i] |= pattern == needed[i] && replacement.find("pretendo") != replacement.npos;
        }
    }
    return std::ranges::all_of(found, [](bool is_found) { return is_found; });
}

/// Reads one byte of a file, 0 if it is not there. IO thread.
u8 ReadByte(const std::string& path, s64 offset) {
    FileUtil::IOFile file(path, "rb");
    u8 value{};
    if (!file.IsOpen() || !file.Seek(offset, SEEK_SET) || file.ReadBytes(&value, 1) != 1) {
        return 0;
    }
    return value;
}

} // Anonymous namespace

std::string_view FindValue(std::string_view text, std::string_view key) {
    while (!text.empty()) {
        const std::string_view line = TakeLine(text);
        if (line.size() > key.size() && line.starts_with(key) && line[key.size()] == '=') {
            return line.substr(key.size() + 1);
        }
    }
    return {};
}

NimbusState JudgeNimbus(const NimbusFiles& files) {
    if (files.friends_account != PRETENDO_ACCOUNT) {
        return NimbusState::NotSwitched;
    }
    // (The account's own server fields say the same on both sides)
    const bool finished =
        files.friends_server != 0 && FindValue(files.default_account, "FpLocalAccountId") == "2" &&
        FindValue(files.default_account, "IsCommitted") == "1" && HasRules(files.rules);
    return finished ? NimbusState::Finished : NimbusState::HalfDone;
}

NimbusState CheckNimbus() {
    const std::string saves =
        FileSys::GetSystemSaveDataContainerPath(FileUtil::GetUserPath(FileUtil::UserPath::NANDDir));
    const std::string friends = saves + "00010032/00000000/";
    const std::string accounts = saves + "00010038/00000000/";

    NimbusFiles files;
    files.friends_account = ReadByte(friends + "config", 0x10);
    files.friends_server = ReadByte(friends + "2/account", 0x54);
    std::string common;
    FileUtil::ReadFileToString(true, accounts + "common.dat", common);
    const std::string id{FindValue(common, "DefaultAccountPersistentId")};
    // (It becomes part of a path, so it has to be the number it should be)
    if (id.size() == 8 && id.find_first_not_of("0123456789abcdefABCDEF") == id.npos) {
        FileUtil::ReadFileToString(true, accounts + id + "/account.dat", files.default_account);
    }
    FileUtil::ReadFileToString(
        true, FileUtil::GetUserPath(FileUtil::UserPath::SysDataDir) + "http_hle_replace_rules.txt",
        files.rules);

    const NimbusState state = JudgeNimbus(files);
    LOG_INFO(Frontend,
             "Claudhar: Nimbus state {}: friends account {} (server type {}), network account's {} "
             "(committed {}), addresses {}",
             static_cast<int>(state), files.friends_account, files.friends_server,
             FindValue(files.default_account, "FpLocalAccountId"),
             FindValue(files.default_account, "IsCommitted"), HasRules(files.rules));
    return state;
}

bool IsConsoleRegistered() {
    const std::string account = FileSys::GetSystemSaveDataContainerPath(
                                    FileUtil::GetUserPath(FileUtil::UserPath::NANDDir)) +
                                "00010032/00000000/2/account";
    // The number is the 32 bits at 0x14 and never logged
    for (s64 offset = 0x14; offset < 0x18; ++offset) {
        if (ReadByte(account, offset) != 0) {
            return true;
        }
    }
    return false;
}

} // namespace Claudhar::HomeMenu
