// Copyright 2026 Claudhar Project
// Licensed under GPLv3 or any later version
// Refer to the LICENSE.txt file included.

// Tests for the log file each process of the app writes for itself
// (common/logging/backend.h): the name it gets, which names count as one application's,
// and which files a start removes. The rule under test is the one that lost a session's
// log before: a start may remove only its own application's files, and of those only the
// ones beyond the newest eight by the time they were last written. Everything runs on the
// test's thread in a directory of its own under the system's temporary directory.

#include <chrono>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <random>
#include <set>
#include <string>

#include <catch2/catch_test_macros.hpp>

#include "common/file_util.h"
#include "common/logging/backend.h"

namespace {

namespace fs = std::filesystem;

constexpr const char* APP = "io.github.regirex.claudhar.app";

/// A directory of the test's own, removed with everything in it when the test ends.
struct LogDir {
    LogDir() {
        // ctest runs every test case as a process of its own, several at a time, so the
        // name carries a number drawn for this process: the second and a count alone gave
        // cases started together one directory, and each removed the other's files.
        static const unsigned int process_number = std::random_device{}();
        static int serial = 0;
        path = fs::temp_directory_path() /
               ("claudhar_process_log_test_" + std::to_string(std::time(nullptr)) + "_" +
                std::to_string(process_number) + "_" + std::to_string(serial++));
        fs::remove_all(path);
        fs::create_directories(path);
        // Every time the test sets is counted back from this one.
        std::ofstream(path / "reference").put('x');
        newest = fs::last_write_time(path / "reference");
        fs::remove(path / "reference");
    }
    ~LogDir() {
        fs::remove_all(path);
    }

    /// Creates a file last written `age` seconds before the directory was made.
    void Add(const std::string& name, int age) const {
        std::ofstream(path / name).put('x');
        fs::last_write_time(path / name, newest - std::chrono::seconds(age));
    }

    /// The names now in the directory.
    std::set<std::string> Names() const {
        std::set<std::string> names;
        for (const auto& entry : fs::directory_iterator(path)) {
            names.insert(entry.path().filename().string());
        }
        return names;
    }

    /// The directory as the logging backend takes it: with a separator at the end.
    std::string Dir() const {
        return path.string() + "/";
    }

    fs::path path;
    fs::file_time_type newest;
};

/// The log name of `application_id` for a start at `second` seconds past 07:05 on
/// 2026-11-29.
std::string Name(const char* application_id, int second) {
    std::tm start{};
    start.tm_year = 2026 - 1900;
    start.tm_mon = 11 - 1;
    start.tm_mday = 29;
    start.tm_hour = 7;
    start.tm_min = 5;
    start.tm_sec = second;
    return Common::Log::ProcessLogName(application_id, start);
}

} // namespace

TEST_CASE("A process's log is named by its application ID and start time", "[claudhar][log]") {
    using Common::Log::IsProcessLogOf;
    const std::string name = Name(APP, 9);
    REQUIRE(name == "claudhar_io.github.regirex.claudhar.app_2026-11-29_07-05-09.txt");
    REQUIRE(IsProcessLogOf(name, APP));

    // Application IDs that begin with this one have names that begin like this one's.
    const std::string debug = Name("io.github.regirex.claudhar.app.debug", 9);
    const std::string test = Name("io.github.regirex.claudhar.app_test", 9);
    REQUIRE_FALSE(IsProcessLogOf(debug, APP));
    REQUIRE_FALSE(IsProcessLogOf(test, APP));
    REQUIRE(IsProcessLogOf(debug, "io.github.regirex.claudhar.app.debug"));
    REQUIRE(IsProcessLogOf(test, "io.github.regirex.claudhar.app_test"));
    REQUIRE_FALSE(IsProcessLogOf(name, "io.github.regirex.claudhar"));
    REQUIRE_FALSE(IsProcessLogOf(name, "io.github.regirex.claudhar.app.debug"));

    // The older builds' files, the crash reports beside the logs, and copies.
    REQUIRE_FALSE(IsProcessLogOf("azahar_log.txt", APP));
    REQUIRE_FALSE(IsProcessLogOf("azahar_log.old.txt", APP));
    REQUIRE_FALSE(IsProcessLogOf("claudhar_crash_2026-11-29_07-05-09.txt", APP));
    REQUIRE_FALSE(
        IsProcessLogOf("claudhar_io.github.regirex.claudhar.app_2026-11-29_07-05-09 (1).txt", APP));
    REQUIRE_FALSE(
        IsProcessLogOf("claudhar_io.github.regirex.claudhar.app_2026-11-29_07-05-09.old.txt", APP));
    REQUIRE_FALSE(
        IsProcessLogOf("claudhar_io.github.regirex.claudhar.app_2026-11-29_07-05-09.log", APP));
    REQUIRE_FALSE(
        IsProcessLogOf("claudhar_io.github.regirex.claudhar.app_2026-11-29_07-05-09", APP));
    REQUIRE_FALSE(
        IsProcessLogOf("claudhar_io.github.regirex.claudhar.app_2026-11-29 07-05-09.txt", APP));
    REQUIRE_FALSE(
        IsProcessLogOf("claudhar_io.github.regirex.claudhar.app_2026-11-2x_07-05-09.txt", APP));
    REQUIRE_FALSE(IsProcessLogOf("claudhar_io.github.regirex.claudhar.app_", APP));
    REQUIRE_FALSE(IsProcessLogOf("", APP));
}

TEST_CASE("A start removes only its own application's logs beyond the newest eight",
          "[claudhar][log]") {
    const LogDir dir;
    // Twelve logs of this application. The later a file is named, the longer ago it was
    // written, as after the clock was set back: the times must decide, not the names.
    for (int i = 0; i < 12; ++i) {
        dir.Add(Name(APP, i), 100 + 10 * i);
    }
    // The running process's own file is the one written longest ago of all.
    const std::string own = Name(APP, 11);
    // Files that are not this application's, all older than any of its own.
    const std::set<std::string> foreign{
        Name("io.github.regirex.claudhar.app.debug", 1),
        Name("io.github.regirex.claudhar.app_test", 2),
        Name("org.azahar_emu.azahar", 3),
        "azahar_log.txt",
        "azahar_log.old.txt",
        "claudhar_crash_2026-11-29_07-05-09.txt",
        "claudhar_io.github.regirex.claudhar.app_2026-11-29_07-05-03 (1).txt",
    };
    for (const auto& name : foreign) {
        dir.Add(name, 100000);
    }

    Common::Log::RemoveOldProcessLogs(dir.Dir(), APP, own);

    // Kept: the own file and the seven others written last, which are the first seven by
    // name. Removed: the four between them.
    std::set<std::string> expected = foreign;
    expected.insert(own);
    for (int i = 0; i < 7; ++i) {
        expected.insert(Name(APP, i));
    }
    REQUIRE(Common::Log::KEPT_PROCESS_LOGS == 8);
    REQUIRE(dir.Names() == expected);

    // A second start with nothing new removes nothing more.
    Common::Log::RemoveOldProcessLogs(dir.Dir(), APP, own);
    REQUIRE(dir.Names() == expected);
}

TEST_CASE("Logs written in the same second are kept by name, and few logs are all kept",
          "[claudhar][log]") {
    const LogDir dir;
    for (int i = 0; i < 8; ++i) {
        dir.Add(Name(APP, i), 50);
    }

    // Eight files with the own one: nothing goes.
    Common::Log::RemoveOldProcessLogs(dir.Dir(), APP, Name(APP, 0));
    REQUIRE(dir.Names().size() == 8);

    // Nine with a new own one, all eight others written in one second: the one with the
    // earliest start in its name goes.
    const std::string own = Name(APP, 30);
    dir.Add(own, 0);
    Common::Log::RemoveOldProcessLogs(dir.Dir(), APP, own);
    std::set<std::string> expected{own};
    for (int i = 1; i < 8; ++i) {
        expected.insert(Name(APP, i));
    }
    REQUIRE(dir.Names() == expected);

    // A directory that does not exist is not an error.
    Common::Log::RemoveOldProcessLogs(dir.Dir() + "missing/", APP, own);
    REQUIRE(dir.Names() == expected);
}

TEST_CASE("A file's modification time is read in seconds", "[claudhar][log]") {
    const LogDir dir;
    dir.Add("older", 120);
    dir.Add("newer", 60);
    const auto older = FileUtil::GetModificationTime(dir.Dir() + "older");
    const auto newer = FileUtil::GetModificationTime(dir.Dir() + "newer");
    REQUIRE(older.has_value());
    REQUIRE(newer.has_value());
    REQUIRE(*newer - *older == 60);
    REQUIRE_FALSE(FileUtil::GetModificationTime(dir.Dir() + "missing").has_value());
}
