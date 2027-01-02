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
//
// A game started from the menu has a session too, which waits: once HOME is pressed the game is
// paused, as on the console, and the menu is loaded beside it into the same emulated system. The
// session is active from then until the game goes on.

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
    // (8 was the Options page, which the games list leads to)
    Brightness = 9,     ///< No page: the brightness was set, to the level in the title ID's place
    Ready = 10,         ///< No page: the menu has started and is on screen
    GameOptions = 11,   ///< The pop-up menu of a library game, over the menu
    GamePaused = 12,    ///< No page: the game is paused and the menu opens beside it
    GameResumed = 13,   ///< No page: the paused game is in use again
    GameKept = 14,      ///< No page: the game did not let itself be paused and runs on
    GameClosed = 15,    ///< No page: the game beside the menu has ended, the menu is in use
    MenuFailed = 16,    ///< No page: the menu beside the game did not come, or not back
    Picture = 17,       ///< No page: the menu saved a picture, the file given as the path
    ConsoleReset = 18,  ///< No page: the program restarts the console, which ends in the menu
    MiiverseSetup = 19, ///< Miiverse lacks Nimbus's patch, without which it reaches no server
    MiiverseCheck = 20, ///< Miiverse waits: something is in the way of Pretendo Network
};

/// Returns the page a system application's title ID opens: System Settings opens Claudhar's
/// settings and the eShop its games list, in every region. None for all other titles, which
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
    StartApplet,         ///< Start the applet that waited, see HoldMiiverse
    Restart,             ///< The menu did not come back: start it again
    ShutDown,            ///< Tell the menu that the console shuts down, so that it saves
    PauseGame,           ///< Tell the running game that HOME was pressed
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
    /// Ticks in which the Save-Data Backup button's second request follows its first (0.5 s).
    static constexpr u32 SAVE_DATA_TICKS = 30;
    /// Ticks a game has to let itself be paused after HOME (3 s).
    static constexpr u32 PAUSE_TICKS = 180;
    /// Ticks the menu has to draw something when it is loaded beside a game (20 s).
    static constexpr u32 LOAD_TICKS = 1200;
    /// Ticks after the last write to a picture's file in which it is taken for finished (1 s).
    static constexpr u32 PICTURE_TICKS = 60;
    /// Enough for all the menu opens before its first picture, without filling the log.
    static constexpr s32 FILE_LOG_LINES = 400;

    /// Begins a session for the HOME Menu with the library's games, title ID to file. Titles
    /// beyond MAX_TITLES are left out. Called by the frontend before the menu is loaded.
    void Start(std::map<u64, std::string> titles, OpenCallback callback);

    /// Prepares the session of a game that was started from the menu: with these titles and this
    /// callback the menu opens beside it when RequestPause is called. Until then no session is
    /// active and the game sees none of it. Called by the frontend before the game is loaded.
    void PrepareForGame(std::map<u64, std::string> titles, OpenCallback callback);

    /// HOME was pressed in the game. Any thread; Tick begins the pause.
    void RequestPause();

    /// Whether Tick has anything to do. Any thread.
    bool NeedsTick() const {
        return IsActive() || pause_requested.load(std::memory_order_acquire);
    }

    /// The game is paused, and the menu comes to the front; `loaded_now` if it is only starting.
    /// Emulation thread.
    void GameLeft(bool loaded_now);

    /// The menu went back to the paused game, or a state of the game was loaded. Nothing for a
    /// session without one. Emulation thread.
    void ReturnToGame();

    /// The game has ended while the menu is loaded, which is in use now. Nothing for a session
    /// without one. Emulation thread.
    void GameEnded();

    /// The program restarts the console. With a game that was started from the menu, or the menu
    /// open beside it, the frontend starts the menu, as a console does; the core would start the
    /// game again. Returns false for the core to do so. Emulation thread.
    bool ConsoleReset();

    /// The menu opened this file on the SD card for writing; one of its pictures, a .JPG in
    /// DCIM, is shown to the frontend once it is finished. Emulation thread.
    void NoteWritten(const std::string& path);

    /// Whether an archive or file that is opened now goes to the log: the first FILE_LOG_LINES
    /// after the menu is loaded do, to see what it reads of its theme. Costs one read of a flag
    /// otherwise. Any thread.
    bool LogsFiles() {
        return file_log_left.load(std::memory_order_relaxed) > 0 &&
               file_log_left.fetch_sub(1, std::memory_order_relaxed) > 0;
    }

    /// Whether a newer Claudhar is out that the user has not looked at, for the dot on the menu's
    /// Notifications (NewsView). Told by the frontend; outlives sessions. Any thread.
    void SetUpdateUnseen(bool unseen) {
        update_unseen.store(unseen, std::memory_order_relaxed);
    }
    bool HasUnseenUpdate() const {
        return update_unseen.load(std::memory_order_relaxed);
    }

    /// Ends the session, before any other program is loaded. Any thread.
    void Stop();

    /// Whether the HOME Menu runs as Claudhar's menu. Any thread.
    bool IsActive() const {
        return active.load(std::memory_order_acquire);
    }

    /// Whether the HOME Menu, if it is loaded now, is Claudhar's: it is the program itself, or it
    /// opens beside a game started from it, and then no session is active until it has loaded.
    /// Any thread.
    bool OwnsMenu() const {
        std::scoped_lock lock{mutex};
        return open != nullptr;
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
    /// page is opened in the frontend. Miiverse starts if it is `patched` for Pretendo's server,
    /// Nintendo's having closed; if not, the frontend tells the user what it needs. Emulation
    /// thread.
    bool OpenApplet(u32 applet_id, bool patched = true);

    /// The menu starts Miiverse, and something may be in the way of Pretendo Network: the frontend
    /// tells the user while Miiverse waits, and then calls ContinueApplet or PageClosed. Returns
    /// false without a session. Emulation thread.
    bool HoldMiiverse(u32 applet_id);

    /// The applet that waits is to start after all. Any thread; Tick says so.
    void ContinueApplet();

    /// Whether a setting is in the way of Pretendo Network, which the user is told when Miiverse
    /// opens. Told by the frontend before the menu is loaded; outlives sessions. Any thread.
    void SetMiiverseWarning(bool warns) {
        miiverse_warning.store(warns, std::memory_order_relaxed);
    }
    bool HasMiiverseWarning() const {
        return miiverse_warning.load(std::memory_order_relaxed);
    }

    /// The menu set the screens' brightness, to a level from 1 to 5: the frontend is told, except
    /// while the menu starts, when it only restores what was set before. Emulation thread.
    void SetBrightness(u32 level);

    /// The menu sent the undocumented file command 0x0870 for a title's save data, the first
    /// thing its Save-Data Backup button does. Emulation thread.
    void NoteSaveData(u64 title_id);

    /// The menu asks where backups are kept, which the Save-Data Backup button does about 0.15 s
    /// after NoteSaveData (seen on an AYN Thor). For a library game the frontend shows the game's
    /// pop-up menu. Emulation thread.
    void OpenSaveData();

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

    /// Moves on by one tick and returns what is due. A pause waits while `saving`, so that the
    /// state saved with it is the game's alone. Emulation thread.
    Action Tick(bool saving = false);

private:
    enum class State {
        Menu,     ///< The menu itself is in use
        Starting, ///< The menu starts a program that the frontend will take over
        Program,  ///< The frontend has the program
        Applet,   ///< The frontend shows the page of an applet
        Waking,   ///< The menu was woken and has not drawn yet
        Pausing,  ///< The game was told of HOME and has not stopped yet
        Opening,  ///< The game is paused; the menu beside it has not drawn yet
    };

    /// Back to a menu that has just started, with a new fast start. Needs the mutex.
    void Reset();

    /// The menu waits behind a page of the frontend's for an applet it started. Takes the mutex.
    void OpenAppletPage(u32 applet_id, Page page);

    /// Leaves the paused or running game to itself and tells the frontend `page`. Takes the lock
    /// of the mutex, which is not held afterwards.
    void LeaveToGame(std::unique_lock<std::mutex>& lock, Page page);

    std::atomic_bool active{};
    std::atomic_bool pause_requested{};
    std::atomic_bool waking{};
    std::atomic_bool update_unseen{};
    std::atomic_bool miiverse_warning{};
    std::atomic<s32> file_log_left{}; ///< What is left of FILE_LOG_LINES
    mutable std::mutex mutex;
    std::map<u64, std::string> library;
    OpenCallback open;
    State state{State::Menu};
    u32 state_ticks{};
    u32 fast_start_ticks{};
    u64 save_title{};    ///< The library game of NoteSaveData
    u32 save_ticks{};    ///< What is left of SAVE_DATA_TICKS
    bool beside_game{};  ///< The program that runs is a game, not the menu
    bool has_game{};     ///< That game has not ended
    std::string picture; ///< The picture the menu wrote last, until the frontend has it
    u32 picture_ticks{}; ///< What is left of PICTURE_TICKS
    bool page_closed{};
    bool applet_continues{}; ///< ContinueApplet was called
    bool shut_down{};
    u32 applet_id{};
    u64 program_title{};
    std::string program_path;
};

/// The session of the running program, one for the process as only one program runs at a time.
Session& GetSession();

} // namespace Claudhar::HomeMenu
