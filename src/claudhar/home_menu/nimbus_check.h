// Copyright 2027 Claudhar Project
// Licensed under GPLv3 or any later version
// Refer to the LICENSE.txt file included.

// Whether Nimbus has finished moving the emulated console to Pretendo Network, told from the files
// it leaves. Nimbus itself goes by the friends account alone, so that a switch that stopped
// half-way shows as done there; an account created then is made on the wrong side and its linking
// fails. Looked at before the console's Nintendo Network ID Settings open. Only what is named here
// is read: the rest of these saves belongs to the console and is neither kept nor logged.

#pragma once

#include <string>
#include <string_view>
#include "common/common_types.h"

namespace Claudhar::HomeMenu {

/// The values are shared with HomeMenu.kt.
enum class NimbusState {
    Finished = 0,    ///< The console is on Pretendo's side in full
    NotSwitched = 1, ///< It is on Nintendo's, or has no accounts yet
    HalfDone = 2,    ///< Pretendo's friends account is in use, and something else is missing
};

/// What the files say, each as far as it is there.
struct NimbusFiles {
    u8 friends_account{};        ///< The local friends account in use: 1 Nintendo's, 2 Pretendo's
    u8 friends_server{};         ///< The server type of account 2; not 0 for Pretendo's
    std::string default_account; ///< account.dat of the network account in use
    std::string rules;           ///< The list that leads Nintendo's addresses to others
};

/// Returns the value of `key` in the network account module's text, lines of "Key=Value"; empty if
/// it is not there. Any thread; pure.
std::string_view FindValue(std::string_view text, std::string_view key);

/// Judges what was read. Any thread; pure.
NimbusState JudgeNimbus(const NimbusFiles& files);

/// Reads the files of the user folder and judges them. An IO thread of the app.
NimbusState CheckNimbus();

/// Whether the friends account Nimbus made has its number from Pretendo's server, which a console
/// gets when it first goes online. An IO thread.
bool IsConsoleRegistered();

} // namespace Claudhar::HomeMenu
