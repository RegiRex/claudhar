// Copyright 2026 Claudhar Project
// Licensed under GPLv3 or any later version
// Refer to the LICENSE.txt file included.

// The 3DS HOME Menu as Claudhar's main menu. While the frontend runs the console's own HOME Menu,
// one session holds the games of Claudhar's library, which the menu is shown as installed titles,
// and follows what the menu opens: a game goes to the frontend, which starts it the normal way
// with its settings and GPU driver, and some of the menu's buttons open Claudhar's pages instead
// of the console's programs. The services (AM, APT, GSP) ask the session and carry out what it
// answers; the session knows nothing of them. No session is active for any other program, and
// then every question here is one read of a flag.

#pragma once

#include <atomic>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <vector>
#include "common/common_types.h"

namespace Claudhar::HomeMenu {

/// What the frontend is asked to open. The values are shared with HomeMenu.kt.
enum class Page : int {
    None = 0,
    Game = 1,
    Settings = 2,
    QuickSettings = 3,
    Multiplayer = 4,
    Updates = 5,
    GpuDrivers = 6,
    GameList = 7,
    AddGames = 8,
    Brightness = 9,   ///< No page: the brightness was set, to the level in the title ID's place
    Ready = 10,       ///< No page: the menu has started and is on screen
    GameOptions = 11, ///< The pop-up menu of a library game, over the menu
};

/// Returns the page a system application's title ID opens: System Settings opens Claudhar's
/// settings and the eShop its Add Games page, in every region. None for all other titles, which
/// the menu starts itself. Pure; any thread.
Page PageForTitle(u64 title_id);

/// Returns the page a system applet opens, by its APT applet ID (0x112 is the Friends List). None
/// for an applet the menu starts itself. Pure; any thread.
Page PageForApplet(u32 applet_id);

/// Takes the system applications of the other console out of a title list, where the list has the
/// emulated console's version of them too: with New 3DS emulated, Face Raiders and Health and
/// Safety Information of the old 3DS. Pure; any thread.
void HideOtherConsole(std::vector<u64>& titles, bool is_new_3ds);

/// What the applet manager does next, told once per tick (16.7 ms of emulated time).
enum class Action {
    None,
    HandOver,            ///< The menu took too long to wake the program: hand it over now
    WakeFromApplication, ///< Tell the menu that the program it started has ended
    WakeFromApplet,      ///< Tell the menu that the applet it started has ended
    Restart,             ///< The menu did not come back: start it again
    ShutDown,            ///< Tell the menu that the console shuts down, so that it saves
};

class Session {
public:
    /// Called on the emulation thread with the page, the title ID and the program's file. Must
    /// not call back into the session.
    using OpenCallback = std::function<void(Page, u64 title_id, const std::string& path)>;

    /// The HOME Menu lists no more titles than this.
    static constexpr std::size_t MAX_TITLES = 300;
    /// Ticks after which a program is handed over though the menu has not woken it (4 s).
    static constexpr u32 HAND_OVER_TICKS = 240;
    /// Ticks the menu gets to put itself to sleep before it is woken again (0.5 s).
    static constexpr u32 SLEEP_TICKS = 30;
    /// Ticks the woken menu has to draw something before it is started again (4 s).
    static constexpr u32 WAKE_TICKS = 240;
    /// Ticks the menu loads without the speed limit (5.5 s). On an AYN Thor it was seen to load
    /// for about 6 s of emulated time, 2.6 s of them a wait for the system modules.
    static constexpr u32 FAST_START_TICKS = 330;
    /// Ticks after a game's picture was read, or its pop-up menu opened, in which its save data
    /// being opened says nothing (1 s).
    static constexpr u32 SAVE_DATA_TICKS = 60;

    /// Begins a session for the HOME Menu with the library's games, title ID to file. Titles
    /// beyond MAX_TITLES are left out. Called by the frontend before the menu is loaded.
    void Start(std::map<u64, std::string> titles, OpenCallback callback);

    /// Ends the session, before any other program is loaded. Any thread.
    void Stop();

    /// Whether the HOME Menu runs as Claudhar's menu. Any thread.
    bool IsActive() const {
        return active.load(std::memory_order_acquire);
    }

    /// The file of a library game, or nothing where the library has none by this title ID. Any
    /// thread: AM lists the titles on a thread of its own.
    std::optional<std::string> FindTitle(u64 title_id) const;

    /// The title IDs of all library games. Any thread.
    std::vector<u64> ListTitles() const;

    /// The menu starts a program that the frontend takes over: remembers it until HandOver.
    /// Emulation thread.
    void BeginProgram(u64 title_id, std::string path);

    /// Whether a program is with the frontend, or on its way there. The menu is told that it is
    /// registered, as it waits for that. Emulation thread.
    bool HasProgram() const;

    /// The menu is done with the program it started: opens it in the frontend. Returns false if
    /// there is none to hand over. Emulation thread.
    bool HandOver();

    /// The menu starts a system applet. Returns false for one it starts itself; otherwise its
    /// page is opened in the frontend. Emulation thread.
    bool OpenApplet(u32 applet_id);

    /// The menu set the screens' brightness, to a level from 1 to 5: the frontend is told, except
    /// while the menu starts, when it only restores what was set before. Emulation thread.
    void SetBrightness(u32 level);

    /// The menu read a library game's name or picture, as it does when the game is selected. Any
    /// thread.
    void NoteRead(u64 title_id);

    /// The menu opened a title's save data. For a library game that was not just selected this is
    /// taken for its Save-Data Backup button, and the frontend shows the game's pop-up menu. (What
    /// the button does first was not seen on a device yet, hence the log lines.) Any thread.
    void OpenSaveData(u64 title_id);

    /// The menu sent the undocumented file command 0x0870 for a title's save data. It is only
    /// logged: whether it comes from the Save-Data Backup button or from selecting a game is not
    /// known, and a pop-up menu at each selection would be worse than none. Emulation thread.
    void NoteSaveDataCommand(u64 title_id) const;

    /// The applet ID of the page that was opened last by OpenApplet. Emulation thread.
    u32 AppletId() const;

    /// The user closed the page that was opened. Any thread; Tick wakes the menu.
    void PageClosed();

    /// The frontend is about to stop the menu: it is told to shut down first. Any thread.
    void RequestShutDown();

    /// The menu sent work to the GPU, so it is awake. Called for every GSP command batch;
    /// costs one read of a flag unless the menu was just woken. Emulation thread.
    void NoteDrawing() {
        if (waking.load(std::memory_order_relaxed)) {
            waking.store(false, std::memory_order_relaxed);
        }
    }

    /// Moves on by one tick and returns what is due. Emulation thread.
    Action Tick();

private:
    enum class State {
        Menu,     ///< The menu itself is in use
        Starting, ///< The menu starts a program that the frontend will take over
        Program,  ///< The frontend has the program
        Applet,   ///< The frontend shows the page of an applet
        Waking,   ///< The menu was woken and has not drawn yet
    };

    /// Back to a menu that has just started, with a new fast start. Needs the mutex.
    void Reset();

    std::atomic_bool active{};
    std::atomic_bool waking{};
    mutable std::mutex mutex;
    std::map<u64, std::string> library;
    OpenCallback open;
    State state{State::Menu};
    u32 state_ticks{};
    u32 fast_start_ticks{};
    u32 quiet_ticks{}; ///< What is left of SAVE_DATA_TICKS
    bool page_closed{};
    bool shut_down{};
    u32 applet_id{};
    u64 program_title{};
    std::string program_path;
};

/// The session of the running program, one for the process as only one program runs at a time.
Session& GetSession();

} // namespace Claudhar::HomeMenu
