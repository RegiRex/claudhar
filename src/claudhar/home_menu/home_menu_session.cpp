// Copyright 2026 Claudhar Project
// Licensed under GPLv3 or any later version
// Refer to the LICENSE.txt file included.

// The state of the 3DS HOME Menu while it is Claudhar's main menu; see the header.

#include <algorithm>
#include <array>
#include <iterator>
#include <utility>
#include "claudhar/home_menu/home_menu_session.h"
#include "common/logging/log.h"
#include "common/settings.h"

namespace Claudhar::HomeMenu {

Page PageForTitle(u64 title_id) {
    // In the order Japan, USA, Europe, China, Korea, Taiwan; the Chinese console has no eShop
    static constexpr std::array<u64, 6> system_settings{
        0x0004001000020000, 0x0004001000021000, 0x0004001000022000,
        0x0004001000026000, 0x0004001000027000, 0x0004001000028000,
    };
    static constexpr std::array<u64, 5> eshop{
        0x0004001000020900, 0x0004001000021900, 0x0004001000022900,
        0x0004001000027900, 0x0004001000028900,
    };
    if (std::ranges::find(system_settings, title_id) != system_settings.end()) {
        return Page::Settings;
    }
    if (std::ranges::find(eshop, title_id) != eshop.end()) {
        return Page::GameList;
    }
    return Page::None;
}

Page PageForApplet(u32 applet_id) {
    switch (applet_id) {
    case 0x112: // Friends List
        return Page::Multiplayer;
    case 0x113: // Game Notes
        return Page::QuickSettings;
    case 0x114: // Internet Browser
        return Page::GpuDrivers;
    case 0x116: // Notifications
        return Page::Updates;
    default:
        return Page::None;
    }
}

void HideOtherConsole(std::vector<u64>& titles, bool is_new_3ds) {
    constexpr u64 SYSTEM_APPLICATION = 0x00040010;
    // Set in the title ID of a version for the new 3DS, which is otherwise the old one's
    constexpr u64 NEW_3DS = 0x20000000;
    const std::vector<u64> all = titles;
    std::erase_if(titles, [&](u64 title) {
        const bool for_new_3ds = (title & NEW_3DS) != 0;
        return (title >> 32) == SYSTEM_APPLICATION && for_new_3ds != is_new_3ds &&
               std::ranges::find(all, title ^ NEW_3DS) != all.end();
    });
}

void Session::Reset() {
    state = State::Menu;
    state_ticks = 0;
    fast_start_ticks = FAST_START_TICKS;
    save_ticks = 0;
    page_closed = false;
    shut_down = false;
    waking = false;
    file_log_left = FILE_LOG_LINES;
    Settings::claudhar_fast_start = true;
}

void Session::Start(std::map<u64, std::string> titles, OpenCallback callback) {
    std::scoped_lock lock{mutex};
    library = std::move(titles);
    if (library.size() > MAX_TITLES) {
        LOG_WARNING(Frontend, "Claudhar: HOME Menu shows {} of the library's {} games", MAX_TITLES,
                    library.size());
        library.erase(std::next(library.begin(), MAX_TITLES), library.end());
    }
    open = std::move(callback);
    Reset();
    beside_game = false;
    has_game = false;
    pause_requested = false;
    active.store(true, std::memory_order_release);
    LOG_INFO(Frontend, "Claudhar: HOME Menu started with {} library games", library.size());
}

void Session::PrepareForGame(std::map<u64, std::string> titles, OpenCallback callback) {
    Stop();
    std::scoped_lock lock{mutex};
    library = std::move(titles);
    if (library.size() > MAX_TITLES) {
        library.erase(std::next(library.begin(), MAX_TITLES), library.end());
    }
    open = std::move(callback);
    beside_game = true;
    has_game = true;
}

void Session::RequestPause() {
    std::scoped_lock lock{mutex};
    if (has_game && !active) {
        pause_requested = true;
    }
}

void Session::GameLeft(bool loaded_now) {
    OpenCallback callback;
    {
        std::scoped_lock lock{mutex};
        if (!has_game) {
            return;
        }
        active = true;
        pause_requested = false;
        state = State::Opening;
        state_ticks = 0;
        waking = true;
        if (loaded_now) {
            // As when the menu is started alone, its loading runs without the speed limit
            fast_start_ticks = FAST_START_TICKS;
            file_log_left = FILE_LOG_LINES;
            Settings::claudhar_fast_start = true;
        }
        callback = open;
    }
    LOG_INFO(Frontend, "Claudhar: game paused, HOME Menu {} beside it",
             loaded_now ? "loads" : "comes back");
    if (callback) {
        callback(Page::GamePaused, 0, {});
    }
}

void Session::LeaveToGame(std::unique_lock<std::mutex>& lock, Page page) {
    active = false;
    waking = false;
    page_closed = false;
    state = State::Menu;
    fast_start_ticks = 0;
    Settings::claudhar_fast_start = false;
    const OpenCallback callback = open;
    lock.unlock();
    LOG_INFO(Frontend, "Claudhar: HOME Menu beside the game ends as page {}",
             static_cast<int>(page));
    if (callback) {
        callback(page, 0, {});
    }
}

void Session::ReturnToGame() {
    std::unique_lock lock{mutex};
    if (has_game && active) {
        LeaveToGame(lock, Page::GameResumed);
    }
}

void Session::GameEnded() {
    OpenCallback callback;
    {
        std::scoped_lock lock{mutex};
        if (!has_game) {
            return;
        }
        has_game = false;
        pause_requested = false;
        if (!active) { // It ended by itself, with the menu asleep since an earlier pause
            active = true;
            state = State::Waking;
            state_ticks = 0;
            waking = true;
        }
        callback = open;
    }
    LOG_INFO(Frontend, "Claudhar: the game beside the HOME Menu has ended");
    if (callback) {
        callback(Page::GameClosed, 0, {});
    }
}

bool Session::ConsoleReset() {
    OpenCallback callback;
    {
        std::scoped_lock lock{mutex};
        if (!beside_game || !open) {
            return false;
        }
        callback = open;
    }
    LOG_INFO(Frontend, "Claudhar: the program restarts the console, back to the HOME Menu");
    callback(Page::ConsoleReset, 0, {});
    return true;
}

void Session::NoteWritten(const std::string& path) {
    if (!IsActive()) {
        return;
    }
    LOG_INFO(Frontend, "Claudhar: HOME Menu writes \"{}\"", path);
    // Beside each JPEG the menu writes 32 bytes of its own as .BIN, and for both screens at once
    // an .MPO with the same picture in 3D
    if (path.find("/DCIM/") == std::string::npos || !path.ends_with(".JPG")) {
        return;
    }
    std::unique_lock lock{mutex};
    // The one before, if the next comes at once: both screens may be saved one by one
    const std::string before = path == picture ? std::string{} : std::exchange(picture, path);
    picture_ticks = PICTURE_TICKS;
    if (const OpenCallback callback = open; callback && !before.empty()) {
        lock.unlock();
        callback(Page::Picture, 0, before);
    }
}

void Session::Stop() {
    std::scoped_lock lock{mutex};
    active = false;
    waking = false;
    file_log_left = 0;
    pause_requested = false;
    beside_game = false;
    has_game = false;
    picture.clear();
    library.clear();
    open = nullptr;
    state = State::Menu;
    Settings::claudhar_fast_start = false;
}

std::optional<std::string> Session::FindTitle(u64 title_id) const {
    if (!IsActive()) {
        return std::nullopt;
    }
    std::scoped_lock lock{mutex};
    const auto it = library.find(title_id);
    return it == library.end() ? std::nullopt : std::make_optional(it->second);
}

std::vector<u64> Session::ListTitles() const {
    std::vector<u64> titles;
    if (IsActive()) {
        std::scoped_lock lock{mutex};
        titles.reserve(library.size());
        for (const auto& entry : library) {
            titles.push_back(entry.first);
        }
    }
    return titles;
}

void Session::BeginProgram(u64 title_id, std::string path) {
    std::scoped_lock lock{mutex};
    state = State::Starting;
    state_ticks = 0;
    page_closed = false;
    program_title = title_id;
    program_path = std::move(path);
}

bool Session::HasProgram() const {
    if (!IsActive()) {
        return false;
    }
    std::scoped_lock lock{mutex};
    return state == State::Starting || state == State::Program;
}

bool Session::HandOver() {
    if (!IsActive()) {
        return false;
    }
    OpenCallback callback;
    {
        std::scoped_lock lock{mutex};
        if (state != State::Starting) {
            // Already with the frontend: the menu's second call for it has nothing to do
            return state == State::Program;
        }
        state = State::Program;
        state_ticks = 0;
        callback = open;
    }
    // (Only the emulation thread changes the program, so it is read without the lock here)
    Page page = PageForTitle(program_title);
    if (page == Page::None) {
        page = Page::Game;
    }
    LOG_INFO(Frontend, "Claudhar: HOME Menu opens title {:016X} as page {}", program_title,
             static_cast<int>(page));
    if (callback) {
        callback(page, program_title, program_path);
    }
    return true;
}

bool Session::OpenApplet(u32 applet_id_, bool patched) {
    const Page page = patched ? PageForApplet(applet_id_) : Page::MiiverseSetup;
    if (!IsActive() || page == Page::None) {
        return false;
    }
    OpenAppletPage(applet_id_, page);
    return true;
}

bool Session::HoldMiiverse(u32 applet_id_) {
    if (!IsActive()) {
        return false;
    }
    OpenAppletPage(applet_id_, Page::MiiverseCheck);
    return true;
}

void Session::ContinueApplet() {
    std::scoped_lock lock{mutex};
    applet_continues = true;
}

void Session::OpenAppletPage(u32 applet_id_, Page page) {
    OpenCallback callback;
    {
        std::scoped_lock lock{mutex};
        state = State::Applet;
        state_ticks = 0;
        page_closed = false;
        applet_continues = false;
        applet_id = applet_id_;
        callback = open;
    }
    LOG_INFO(Frontend, "Claudhar: HOME Menu opens applet {:03X} as page {}", applet_id_,
             static_cast<int>(page));
    if (callback) {
        callback(page, 0, {});
    }
}

void Session::SetBrightness(u32 level) {
    if (!IsActive()) {
        return;
    }
    OpenCallback callback;
    {
        std::scoped_lock lock{mutex};
        LOG_INFO(Frontend, "Claudhar: HOME Menu sets brightness level {}{}", level,
                 fast_start_ticks != 0 ? ", as it starts" : "");
        if (fast_start_ticks != 0 || state != State::Menu) {
            return;
        }
        callback = open;
    }
    if (callback) {
        callback(Page::Brightness, level, {});
    }
}

void Session::NoteSaveData(u64 title_id) {
    if (!FindTitle(title_id)) {
        return;
    }
    LOG_INFO(Frontend, "Claudhar: HOME Menu sends 0x0870 for library game {:016X}", title_id);
    std::scoped_lock lock{mutex};
    save_title = title_id;
    save_ticks = SAVE_DATA_TICKS;
}

void Session::OpenSaveData() {
    OpenCallback callback;
    u64 title_id{};
    std::string path;
    {
        std::scoped_lock lock{mutex};
        if (!active || state != State::Menu || std::exchange(save_ticks, 0) == 0) {
            return;
        }
        title_id = save_title;
        const auto found = library.find(title_id);
        if (found == library.end()) {
            return;
        }
        path = found->second;
        callback = open;
    }
    LOG_INFO(Frontend, "Claudhar: HOME Menu's Save-Data Backup shows the pop-up menu of {:016X}",
             title_id);
    if (callback) {
        callback(Page::GameOptions, title_id, path);
    }
}

u32 Session::AppletId() const {
    std::scoped_lock lock{mutex};
    return applet_id;
}

void Session::PageClosed() {
    std::scoped_lock lock{mutex};
    page_closed = true;
}

void Session::RequestShutDown() {
    std::scoped_lock lock{mutex};
    shut_down = true;
}

Action Session::Tick(bool saving) {
    if (!NeedsTick()) {
        return Action::None;
    }
    std::unique_lock lock{mutex};
    if (!active) {
        if (saving || !pause_requested) {
            return Action::None;
        }
        pause_requested = false;
        active = true;
        state = State::Pausing;
        state_ticks = 0;
        return Action::PauseGame;
    }
    if (fast_start_ticks != 0 && --fast_start_ticks == 0) {
        Settings::claudhar_fast_start = false;
        LOG_INFO(Frontend, "Claudhar: HOME Menu back at the normal speed");
        if (const OpenCallback callback = open; callback && state == State::Menu && !beside_game) {
            lock.unlock();
            callback(Page::Ready, 0, {});
            lock.lock();
        }
    }
    if (save_ticks != 0) {
        --save_ticks;
    }
    if (std::exchange(shut_down, false)) {
        return Action::ShutDown;
    }
    if (!picture.empty() && --picture_ticks == 0) {
        const std::string path = std::exchange(picture, {});
        if (const OpenCallback callback = open) {
            lock.unlock();
            callback(Page::Picture, 0, path);
            lock.lock();
        }
    }
    ++state_ticks;
    switch (state) {
    case State::Pausing:
        if (state_ticks == PAUSE_TICKS) {
            LOG_WARNING(Frontend, "Claudhar: the game does not let itself be paused");
            LeaveToGame(lock, Page::GameKept);
        }
        return Action::None;
    case State::Opening:
        if (!waking) {
            state = State::Menu;
        } else if (state_ticks == LOAD_TICKS) {
            LOG_WARNING(Frontend, "Claudhar: HOME Menu did not open beside the game");
            LeaveToGame(lock, Page::MenuFailed);
        }
        return Action::None;
    case State::Starting:
        return state_ticks == HAND_OVER_TICKS ? Action::HandOver : Action::None;
    case State::Program:
    case State::Applet: {
        if (std::exchange(applet_continues, false)) {
            state = State::Menu; // As for an applet the menu starts itself
            return Action::StartApplet;
        }
        if (!page_closed || state_ticks < SLEEP_TICKS) {
            return Action::None;
        }
        const Action action =
            state == State::Program ? Action::WakeFromApplication : Action::WakeFromApplet;
        page_closed = false;
        state = State::Waking;
        state_ticks = 0;
        waking = true;
        return action;
    }
    case State::Waking:
        if (!waking) {
            state = State::Menu;
        } else if (state_ticks == WAKE_TICKS) {
            LOG_WARNING(Frontend, "Claudhar: HOME Menu did not come back, starting it again");
            if (beside_game) { // The core would start the game again, so the frontend does it
                LeaveToGame(lock, Page::MenuFailed);
                return Action::None;
            }
            Reset();
            return Action::Restart;
        }
        return Action::None;
    case State::Menu:
        return Action::None;
    }
    return Action::None;
}

Session& GetSession() {
    static Session session;
    return session;
}

} // namespace Claudhar::HomeMenu
