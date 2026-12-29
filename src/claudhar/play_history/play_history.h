// Copyright 2026 Claudhar Project
// Licensed under GPLv3 or any later version
// Refer to the LICENSE.txt file included.

// The play history of the emulated console. A 3DS notes the minute at which each program starts,
// pauses, goes on and ends, and the Activity Log on its HOME Menu adds the times up. An emulated
// console has nobody to note them, as Claudhar runs a game apart from the menu. This module notes
// the games Claudhar runs, keeps them in a small file across sessions and hands them to the
// Activity Log through the ptm service in the console's own form.

#pragma once

#include <mutex>
#include <string>
#include <vector>
#include "common/common_types.h"
#include "common/file_util.h"

namespace Claudhar::PlayHistory {

/// One line of the history, in the console's own layout.
struct Entry {
    u32 title_high; ///< The title ID's upper half comes first
    u32 title_low;
    u32 info; ///< What happened in the low 4 bits, above them the minutes since 2000
};
static_assert(sizeof(Entry) == 12);

/// What happened to a program, as the console writes it.
enum Event : u32 {
    Launched = 0,
    Closed = 1,
    Resumed = 4,
    Suspended = 5,
    MenuLaunched = 2, ///< The HOME Menu started: the console was turned on
    PoweredOff = 10,  ///< Belongs to no title: every running program has ended
};

/// The minutes since the start of 2000 by the clock on the wall, which is the console's too.
u32 MinutesNow();

/// The history, a ring of entries: beyond the capacity a new one takes the oldest one's place.
/// Every function may be called on any thread; they are used on the emulation thread. `now` is
/// always MinutesNow().
class Log {
public:
    /// As many entries as the console keeps.
    static constexpr u32 CAPACITY = 0x11D28;

    /// Uses the history in this file, which is made at the first entry. A program still running
    /// at its end, because the app was killed, is ended at the last minute it was seen alive.
    /// Nothing if the file is in use already.
    void Open(const std::string& path);

    /// A program starts: the 3DS HOME Menu, or a game. Ends what still ran.
    void Start(u64 title_id, bool is_home_menu, u32 now);
    /// The game was paused for the HOME Menu.
    void Suspend(u32 now);
    /// The paused game goes on.
    void Resume(u32 now);
    /// The game has ended while the HOME Menu goes on.
    void Close(u32 now);
    /// The emulated console was turned off.
    void PowerOff(u32 now);
    /// Called about once a second while a program runs: remembers the minute, for Open.
    void Alive(u32 now);

    /// Where in the ring the oldest entry is.
    u32 First() const;
    /// The number of entries.
    u32 Length() const;
    /// Up to `count` entries from this place in the ring on, which are fewer at its end.
    std::vector<Entry> Read(u32 place, u32 count) const;
    /// Forgets everything.
    void Clear();

private:
    /// The start of the file; the entries follow it.
    struct Header {
        u32 magic;
        u32 first;
        u32 length;
        u32 alive; ///< The last minute at which a program was seen running
    };
    static constexpr u32 MAGIC = 0x31484C43; // "CLH1"

    void Add(u64 title_id, u32 event, u32 now);
    void EndRun(u32 now);
    void MakeFile();
    void Save(u32 place, u32 count);

    mutable std::mutex mutex;
    std::string path;      ///< Of the file; empty until Open
    FileUtil::IOFile file; ///< Stays open: opening a file can take Android long enough to feel
    Header header{MAGIC, 0, 0, 0};
    std::vector<Entry> entries; ///< By place in the ring
    u64 game{};                 ///< The game that runs, 0 for none
    bool suspended{};           ///< The game is paused
    bool running{};             ///< Anything runs, the HOME Menu included
};

/// The one history of the emulated console.
Log& GetLog();

} // namespace Claudhar::PlayHistory
