// Copyright 2026 Claudhar Project
// Licensed under GPLv3 or any later version
// Refer to the LICENSE.txt file included.

// The play history's ring of entries and its file. The file holds only as many entries as there
// are, and each event writes one of them with the header, so that nothing is lost when Android
// ends the app.

#include <algorithm>
#include <cstdio>
#include "claudhar/play_history/play_history.h"
#include "common/logging/log.h"
#include "common/timer.h"

namespace Claudhar::PlayHistory {

namespace {

/// The title ID of entries that concern the whole console.
constexpr u64 NO_TITLE = ~0ULL;
/// Seconds from 1970 to 2000.
constexpr s64 SECONDS_TO_2000 = 946684800;

} // namespace

// Any thread.
u32 MinutesNow() {
    return static_cast<u32>((Common::Timer::GetLocalTimeSinceJan1970().count() - SECONDS_TO_2000) /
                            60);
}

Log& GetLog() {
    static Log log;
    return log;
}

void Log::Open(const std::string& new_path) {
    std::scoped_lock lock{mutex};
    if (path == new_path) {
        return;
    }
    path = new_path;
    header = {MAGIC, 0, 0, 0};
    entries.clear();
    game = 0;
    suspended = running = false;

    file = FileUtil::IOFile(path, "r+b");
    if (!file.IsOpen()) {
        MakeFile();
        return;
    }
    Header read{};
    if (file.ReadBytes(&read, sizeof(read)) != sizeof(read) || read.magic != MAGIC ||
        read.length > CAPACITY || read.first >= CAPACITY ||
        (read.first != 0 && read.length != CAPACITY)) {
        LOG_ERROR(Service_PTM, "Claudhar: the play history's file is damaged, a new one is begun");
        MakeFile();
        return;
    }
    entries.resize(read.length);
    if (const std::size_t size = entries.size() * sizeof(Entry);
        file.ReadBytes(entries.data(), size) != size) {
        LOG_ERROR(Service_PTM, "Claudhar: the play history's file is cut off, a new one is begun");
        entries.clear();
        MakeFile();
        return;
    }
    header = read;

    if (header.length != 0) {
        const Entry last = entries[(header.first + header.length - 1) % CAPACITY];
        if ((last.info & 0xF) != PoweredOff) {
            Add(NO_TITLE, PoweredOff, std::max(header.alive, last.info >> 4));
        }
    }
}

void Log::Start(u64 title_id, bool is_home_menu, u32 now) {
    std::scoped_lock lock{mutex};
    EndRun(now);
    running = true;
    if (!is_home_menu) {
        game = title_id;
    }
    Add(title_id, is_home_menu ? MenuLaunched : Launched, now);
}

void Log::Suspend(u32 now) {
    std::scoped_lock lock{mutex};
    if (game != 0 && !suspended) {
        suspended = true;
        Add(game, Suspended, now);
    }
}

void Log::Resume(u32 now) {
    std::scoped_lock lock{mutex};
    if (game != 0 && suspended) {
        suspended = false;
        Add(game, Resumed, now);
    }
}

void Log::Close(u32 now) {
    std::scoped_lock lock{mutex};
    if (game != 0) {
        Add(game, Closed, now);
        game = 0;
        suspended = false;
    }
}

void Log::PowerOff(u32 now) {
    std::scoped_lock lock{mutex};
    EndRun(now);
}

void Log::Alive(u32 now) {
    std::scoped_lock lock{mutex};
    if (running && header.alive != now) {
        header.alive = now;
        Save(0, 0);
    }
}

u32 Log::First() const {
    std::scoped_lock lock{mutex};
    return header.first;
}

u32 Log::Length() const {
    std::scoped_lock lock{mutex};
    return header.length;
}

std::vector<Entry> Log::Read(u32 place, u32 count) const {
    std::scoped_lock lock{mutex};
    if (place >= entries.size()) {
        return {};
    }
    const auto from = entries.begin() + place;
    return {from, from + std::min<std::size_t>(count, entries.size() - place)};
}

void Log::Clear() {
    std::scoped_lock lock{mutex};
    header.first = header.length = 0;
    entries.clear();
    Save(0, 0);
}

// Notes one event. The caller holds the lock.
void Log::Add(u64 title_id, u32 event, u32 now) {
    const Entry entry{static_cast<u32>(title_id >> 32), static_cast<u32>(title_id),
                      now << 4 | event};
    const u32 place = (header.first + header.length) % CAPACITY;
    if (header.length == CAPACITY) {
        entries[place] = entry;
        header.first = (header.first + 1) % CAPACITY;
    } else {
        entries.push_back(entry);
        ++header.length;
    }
    header.alive = now;
    Save(place, 1);
}

// Ends everything that runs, as turning the console off does. The caller holds the lock.
void Log::EndRun(u32 now) {
    if (!running) {
        return;
    }
    if (game != 0) {
        Add(game, Closed, now);
    }
    Add(NO_TITLE, PoweredOff, now);
    game = 0;
    suspended = running = false;
}

// Makes an empty file in place of what is there. ("r+b" writes into a file but makes none.) The
// caller holds the lock.
void Log::MakeFile() {
    file.Close();
    FileUtil::CreateFullPath(path);
    FileUtil::IOFile(path, "wb").WriteBytes(&header, sizeof(header));
    file = FileUtil::IOFile(path, "r+b");
    if (!file.IsOpen()) {
        LOG_ERROR(Service_PTM, "Claudhar: the play history cannot be written");
    }
}

// Writes the header and these entries to the file. The caller holds the lock.
void Log::Save(u32 place, u32 count) {
    if (!file.IsOpen()) {
        return;
    }
    if (count != 0) {
        file.Seek(static_cast<s64>(sizeof(header) + place * sizeof(Entry)), SEEK_SET);
        file.WriteBytes(entries.data() + place, count * sizeof(Entry));
    }
    file.Seek(0, SEEK_SET);
    file.WriteBytes(&header, sizeof(header));
    file.Flush();
}

} // namespace Claudhar::PlayHistory
