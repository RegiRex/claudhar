// Copyright 2026 Claudhar Project
// Licensed under GPLv3 or any later version
// Refer to the LICENSE.txt file included.

// The session of the 3DS HOME Menu as Claudhar's main menu: what the menu opens reaches the
// frontend once, the menu is woken when the page is closed, and it is started again if it does
// not come back. The HOME Menu itself cannot run here, as its files belong to a console.

#include <vector>
#include <catch2/catch_test_macros.hpp>
#include "claudhar/home_menu/home_menu_session.h"
#include "common/settings.h"
#include "core/file_sys/title_metadata.h"
#include "core/hle/service/am/am.h"
#include "core/hle/service/fs/archive.h"

using namespace Claudhar::HomeMenu;

namespace {

/// One page opened in the frontend
struct Opened {
    Page page;
    u64 title_id;
    std::string path;
    bool operator==(const Opened&) const = default;
};

/// Ticks until something is due, at most `limit` times; returns it and counts the ticks.
Action TickUntilDue(Session& session, u32 limit, u32& ticks) {
    for (ticks = 1; ticks <= limit; ++ticks) {
        if (const Action action = session.Tick(); action != Action::None) {
            return action;
        }
    }
    return Action::None;
}

constexpr u64 GAME = 0x0004000000055D00;

} // Anonymous namespace

TEST_CASE("HOME Menu session hands a game to the frontend once", "[core][home_menu]") {
    Session session;
    std::vector<Opened> opened;
    REQUIRE_FALSE(session.HasProgram());
    REQUIRE_FALSE(session.HandOver());

    session.Start({{GAME, "/games/game.cci"}},
                  [&](Page page, u64 title, const std::string& path) {
                      opened.push_back({page, title, path});
                  });
    REQUIRE(session.FindTitle(GAME) == "/games/game.cci");
    REQUIRE_FALSE(session.FindTitle(GAME + 0x100));
    REQUIRE(session.ListTitles() == std::vector<u64>{GAME});

    // The menu starts the game, sees it registered, and wakes it
    session.BeginProgram(GAME, "/games/game.cci");
    REQUIRE(session.HasProgram());
    REQUIRE(opened.empty());
    REQUIRE(session.HandOver());
    REQUIRE(session.HandOver());
    REQUIRE(opened == std::vector<Opened>{{Page::Game, GAME, "/games/game.cci"}});

    session.Stop();
    REQUIRE_FALSE(session.IsActive());
    REQUIRE_FALSE(session.FindTitle(GAME));
    REQUIRE_FALSE(session.HasProgram());
}

TEST_CASE("HOME Menu session hands over a program the menu never wakes", "[core][home_menu]") {
    Session session;
    session.Start({}, {});
    session.BeginProgram(GAME, "");
    u32 ticks{};
    REQUIRE(TickUntilDue(session, 1000, ticks) == Action::HandOver);
    REQUIRE(ticks == Session::HAND_OVER_TICKS);
    session.Stop();
}

TEST_CASE("HOME Menu session wakes the menu when a page is closed", "[core][home_menu]") {
    Session session;
    std::vector<Opened> opened;
    session.Start({}, [&](Page page, u64 title, const std::string& path) {
        opened.push_back({page, title, path});
    });
    u32 ticks{};

    SECTION("an applet's page") {
        REQUIRE_FALSE(session.OpenApplet(0x110)); // The camera is the menu's own
        REQUIRE(session.OpenApplet(0x112));
        REQUIRE(opened == std::vector<Opened>{{Page::Multiplayer, 0, ""}});
        REQUIRE_FALSE(session.HasProgram());
        REQUIRE(TickUntilDue(session, 1000, ticks) == Action::None);
        session.PageClosed();
        REQUIRE(session.Tick() == Action::WakeFromApplet);
        REQUIRE(session.AppletId() == 0x112);
    }
    SECTION("Miiverse, with and without Nimbus's patch") {
        REQUIRE_FALSE(session.OpenApplet(0x117, true));
        REQUIRE(opened.empty());
        REQUIRE(session.OpenApplet(0x117, false));
        REQUIRE(opened == std::vector<Opened>{{Page::MiiverseSetup, 0, ""}});
        session.PageClosed();
        REQUIRE(TickUntilDue(session, 1000, ticks) == Action::WakeFromApplet);
        REQUIRE(session.AppletId() == 0x117);
    }
    SECTION("Miiverse waits for the user, who goes on") {
        REQUIRE(session.HoldMiiverse(0x117));
        REQUIRE(opened == std::vector<Opened>{{Page::MiiverseCheck, 0, ""}});
        REQUIRE(TickUntilDue(session, 1000, ticks) == Action::None);
        session.ContinueApplet();
        REQUIRE(session.Tick() == Action::StartApplet);
        REQUIRE(session.AppletId() == 0x117);
        REQUIRE(TickUntilDue(session, 1000, ticks) == Action::None);
    }
    SECTION("Miiverse waits for the user, who goes back") {
        REQUIRE(session.HoldMiiverse(0x117));
        session.PageClosed();
        REQUIRE(TickUntilDue(session, 1000, ticks) == Action::WakeFromApplet);
        REQUIRE(session.AppletId() == 0x117);
    }
    SECTION("System Settings, closed at once") {
        session.BeginProgram(0x0004001000021000, "");
        REQUIRE(session.HandOver());
        REQUIRE(opened == std::vector<Opened>{{Page::Settings, 0x0004001000021000, ""}});
        session.PageClosed();
        REQUIRE(TickUntilDue(session, 1000, ticks) == Action::WakeFromApplication);
        REQUIRE(ticks == Session::SLEEP_TICKS);
        REQUIRE_FALSE(session.HasProgram());
    }

    // It draws again: all is well
    SECTION("the menu comes back") {
        REQUIRE(session.OpenApplet(0x113));
        session.PageClosed();
        REQUIRE(TickUntilDue(session, 1000, ticks) == Action::WakeFromApplet);
        session.NoteDrawing();
        REQUIRE(TickUntilDue(session, 1000, ticks) == Action::None);
    }
    SECTION("the menu does not come back") {
        REQUIRE(session.OpenApplet(0x113));
        session.PageClosed();
        REQUIRE(TickUntilDue(session, 1000, ticks) == Action::WakeFromApplet);
        REQUIRE(TickUntilDue(session, 1000, ticks) == Action::Restart);
        REQUIRE(ticks == Session::WAKE_TICKS);
        REQUIRE(TickUntilDue(session, 1000, ticks) == Action::None);
    }
    session.Stop();
}

TEST_CASE("HOME Menu session lifts the speed limit only while loading", "[core][home_menu]") {
    Session session;
    Settings::ResetTemporaryFrameLimit();
    const double normal = Settings::GetFrameLimit();
    session.Start({}, {});
    REQUIRE(Settings::GetFrameLimit() == 1000.0);
    for (u32 i = 0; i < Session::FAST_START_TICKS; ++i) {
        session.Tick();
    }
    REQUIRE(Settings::GetFrameLimit() == normal);

    session.RequestShutDown();
    REQUIRE(session.Tick() == Action::ShutDown);
    REQUIRE(session.Tick() == Action::None);

    // Stopped while still loading: the next program must not run without the limit
    session.Start({}, {});
    session.Stop();
    REQUIRE(Settings::GetFrameLimit() == normal);
}

TEST_CASE("HOME Menu buttons map to Claudhar's pages in every region", "[core][home_menu]") {
    for (const u64 title : {0x0004001000020000, 0x0004001000021000, 0x0004001000022000,
                            0x0004001000026000, 0x0004001000027000, 0x0004001000028000}) {
        REQUIRE(PageForTitle(title) == Page::Settings);
    }
    REQUIRE(PageForTitle(0x0004001000021900) == Page::GameList);
    REQUIRE(PageForTitle(GAME) == Page::None);
    REQUIRE(PageForApplet(0x114) == Page::GpuDrivers);
    REQUIRE(PageForApplet(0x116) == Page::Updates);
    REQUIRE(PageForApplet(0x117) == Page::None);
    REQUIRE(PageForApplet(0x101) == Page::None);
}

TEST_CASE("HOME Menu session caps the titles it lists", "[core][home_menu]") {
    std::map<u64, std::string> titles;
    for (u64 i = 0; i < Session::MAX_TITLES + 20; ++i) {
        titles.emplace(GAME + i * 0x100, "");
    }
    Session session;
    session.Start(std::move(titles), {});
    REQUIRE(session.ListTitles().size() == Session::MAX_TITLES);
    session.Stop();
}

TEST_CASE("AM shows a library game as an installed title", "[core][home_menu]") {
    using Service::FS::MediaType;
    auto& session = GetSession();
    session.Start({{GAME, "/games/game.cci"}}, {});
    REQUIRE(Service::AM::GetTitleContentPath(MediaType::SDMC, GAME) == "/games/game.cci");
    REQUIRE(Service::AM::GetTitleContentPath(MediaType::NAND, GAME) != "/games/game.cci");
    const auto tmd = Service::AM::GetTitleMetadata(MediaType::SDMC, GAME);
    REQUIRE(tmd.LoadResult() == Loader::ResultStatus::Success);
    REQUIRE(tmd.GetTitleID() == GAME);
    REQUIRE(tmd.GetContentCount() == 1);
    session.Stop();
    REQUIRE(Service::AM::GetTitleContentPath(MediaType::SDMC, GAME) != "/games/game.cci");
}

TEST_CASE("HOME Menu: only the emulated console's version of an application", "[core][home_menu]") {
    constexpr u64 FACE_RAIDERS = 0x0004001000021D00;
    constexpr u64 NEW_FACE_RAIDERS = 0x0004001020021D00;
    constexpr u64 ONLY_OLD = 0x0004001000021300;
    constexpr u64 SETTINGS = 0x0004001000021000;
    // Not a system application, so left alone though its new version is there
    constexpr u64 APPLET = 0x0004003000008802;
    constexpr u64 NEW_APPLET = 0x0004003020008802;
    const std::vector<u64> all{FACE_RAIDERS, NEW_FACE_RAIDERS, ONLY_OLD,
                               SETTINGS,     APPLET,           NEW_APPLET};

    std::vector<u64> titles = all;
    HideOtherConsole(titles, true);
    REQUIRE(titles == std::vector<u64>{NEW_FACE_RAIDERS, ONLY_OLD, SETTINGS, APPLET, NEW_APPLET});

    titles = all;
    HideOtherConsole(titles, false);
    REQUIRE(titles == std::vector<u64>{FACE_RAIDERS, ONLY_OLD, SETTINGS, APPLET, NEW_APPLET});
}

TEST_CASE("HOME Menu tells the brightness that is set, but not as it starts", "[core][home_menu]") {
    std::vector<u64> levels;
    u32 ready = 0;
    Session session;
    const auto on_open = [&](Page page, u64 level, const std::string&) {
        if (page == Page::Ready) {
            ++ready;
            return;
        }
        REQUIRE(page == Page::Brightness);
        levels.push_back(level);
    };
    session.SetBrightness(1); // Not running: a game's or nobody's
    session.Start({}, on_open);
    session.SetBrightness(2);
    REQUIRE(levels.empty());
    for (u32 i = 0; i < Session::FAST_START_TICKS; ++i) {
        session.Tick();
    }
    REQUIRE(ready == 1);
    session.SetBrightness(5);
    session.SetBrightness(5); // The same level again counts too
    REQUIRE(levels == std::vector<u64>{5, 5});
    // Behind a page the menu is not in use
    session.BeginProgram(GAME, "");
    session.SetBrightness(3);
    REQUIRE(levels.size() == 2);
    session.Stop();
}

TEST_CASE("HOME Menu: a game's save data opened by its button shows its pop-up menu",
          "[core][home_menu]") {
    std::vector<Opened> opened;
    Session session;
    session.Start({{GAME, "/games/game.cci"}}, [&](Page page, u64 title, const std::string& path) {
        if (page != Page::Ready) {
            opened.push_back({page, title, path});
        }
    });
    const auto tick = [&session](u32 ticks) {
        for (u32 i = 0; i < ticks; ++i) {
            session.Tick();
        }
    };
    tick(Session::FAST_START_TICKS);
    session.OpenSaveData();             // Without the button's first request
    session.NoteSaveData(GAME + 0x100); // Not of the library
    session.OpenSaveData();
    session.NoteSaveData(GAME); // The second request came too late to belong to it
    tick(Session::SAVE_DATA_TICKS);
    session.OpenSaveData();
    REQUIRE(opened.empty());

    session.NoteSaveData(GAME);
    tick(Session::SAVE_DATA_TICKS / 2);
    session.OpenSaveData();
    session.OpenSaveData(); // Once for each press
    REQUIRE(opened == std::vector<Opened>{{Page::GameOptions, GAME, "/games/game.cci"}});
    session.Stop();
}

TEST_CASE("HOME Menu opens beside a game that HOME pauses", "[core][home_menu]") {
    std::vector<Opened> opened;
    Session session;
    session.PrepareForGame({{GAME, "/games/game.cci"}},
                           [&](Page page, u64 title, const std::string& path) {
                               opened.push_back({page, title, path});
                           });
    const auto last = [&opened] { return opened.empty() ? Page::None : opened.back().page; };
    u32 ticks{};

    // The game sees nothing of it, and its own starts are not taken over
    REQUIRE_FALSE(session.IsActive());
    REQUIRE_FALSE(session.NeedsTick());
    REQUIRE_FALSE(session.FindTitle(GAME));

    // HOME waits for the state that is saved first
    session.RequestPause();
    REQUIRE(session.Tick(true) == Action::None);
    REQUIRE(session.Tick() == Action::PauseGame);
    REQUIRE(session.FindTitle(GAME));

    SECTION("the game does not stop") {
        REQUIRE(TickUntilDue(session, 1000, ticks) == Action::None);
        REQUIRE(opened == std::vector<Opened>{{Page::GameKept, 0, ""}});
        REQUIRE_FALSE(session.IsActive());
        session.RequestPause();
        REQUIRE(session.Tick() == Action::PauseGame);
    }
    SECTION("the menu never draws") {
        session.GameLeft(true);
        REQUIRE(Settings::claudhar_fast_start);
        REQUIRE(TickUntilDue(session, 5000, ticks) == Action::None);
        REQUIRE(last() == Page::MenuFailed);
        REQUIRE_FALSE(session.IsActive());
        REQUIRE_FALSE(Settings::claudhar_fast_start);
    }
    SECTION("the menu goes back to the game, and is opened again") {
        session.GameLeft(true);
        session.NoteDrawing();
        REQUIRE(TickUntilDue(session, 5000, ticks) == Action::None);
        REQUIRE(opened == std::vector<Opened>{{Page::GamePaused, 0, ""}}); // And no Page::Ready
        session.RequestPause();                                            // Not in the menu
        session.ReturnToGame();
        REQUIRE(last() == Page::GameResumed);
        REQUIRE_FALSE(session.NeedsTick());
        session.RequestPause();
        REQUIRE(session.Tick() == Action::PauseGame);
        session.GameLeft(false);
        REQUIRE_FALSE(Settings::claudhar_fast_start);
        REQUIRE(last() == Page::GamePaused);
    }
    SECTION("the game is closed and another one started") {
        session.GameLeft(true);
        session.NoteDrawing();
        session.Tick();
        session.GameEnded();
        REQUIRE(last() == Page::GameClosed);
        REQUIRE(session.IsActive());
        session.ReturnToGame(); // There is none
        REQUIRE(last() == Page::GameClosed);
        session.BeginProgram(GAME, "/games/game.cci");
        REQUIRE(session.HandOver());
        REQUIRE(opened.back() == Opened{Page::Game, GAME, "/games/game.cci"});
    }
    SECTION("the menu's screenshots reach the frontend when they are finished") {
        session.GameLeft(true);
        session.NoteDrawing();
        session.NoteWritten("/sdmc/Nintendo 3DS/a.JPG");
        session.NoteWritten("/sdmc/DCIM/100NIN03/HNI_0001.MPO");
        session.NoteWritten("/sdmc/DCIM/100NIN03/HNI_0001.JPG");
        session.NoteWritten("/sdmc/DCIM/100NIN03/HNI_0001.JPG");
        session.NoteWritten("/sdmc/DCIM/100NIN03/HNI_0001.BIN");
        REQUIRE(last() == Page::GamePaused);
        session.NoteWritten("/sdmc/DCIM/100NIN03/HNI_0002.JPG");
        REQUIRE(opened.back() == Opened{Page::Picture, 0, "/sdmc/DCIM/100NIN03/HNI_0001.JPG"});
        REQUIRE(TickUntilDue(session, Session::PICTURE_TICKS, ticks) == Action::None);
        REQUIRE(opened.back() == Opened{Page::Picture, 0, "/sdmc/DCIM/100NIN03/HNI_0002.JPG"});
    }
    session.Stop();
    REQUIRE_FALSE(session.NeedsTick());
}

TEST_CASE("HOME Menu comes back when a program started from it restarts the console",
          "[core][home_menu]") {
    std::vector<Opened> opened;
    const auto on_open = [&](Page page, u64 title, const std::string& path) {
        opened.push_back({page, title, path});
    };
    Session session;
    REQUIRE_FALSE(session.ConsoleReset());
    session.Start({}, on_open); // The menu itself: the core starts it again
    REQUIRE_FALSE(session.ConsoleReset());
    session.PrepareForGame({}, on_open);
    REQUIRE(session.ConsoleReset());
    REQUIRE(opened == std::vector<Opened>{{Page::ConsoleReset, 0, ""}});
    session.Stop();
}

TEST_CASE("HOME Menu session: only what is opened first goes to the log", "[core][home_menu]") {
    Session session;
    REQUIRE_FALSE(session.LogsFiles());
    session.Start({}, {});
    for (int i = 0; i < Session::FILE_LOG_LINES; ++i) {
        REQUIRE(session.LogsFiles());
    }
    REQUIRE_FALSE(session.LogsFiles());
}
