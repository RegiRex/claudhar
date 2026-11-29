// Copyright 2014-2026 Citra Emulator Project / Azahar Emulator Project
// Licensed under GPLv2 or any later version
// Refer to the license.txt file included.
// Modified by the Claudhar Project in 2026; changes are marked "Claudhar:".

#pragma once

#include <cstddef>
#include <ctime>
#include <string>
#include <string_view>
#include "common/logging/filter.h"
#ifdef HAVE_LIBRETRO
#include "libretro.h"
#endif

namespace Common::Log {

class Filter;

/// Initializes the logging system. This should be the first thing called in main.
/// Claudhar: this is Azahar's one fixed file per folder (azahar_log.txt unless a name is
/// given), whose last copy every start renames to .old.txt and whose copy before that it
/// deletes. Only Azahar's desktop frontends still call it; Claudhar builds none of them, and
/// its host tests and tools open no log file. The Android app calls InitializeForProcess.
void Initialize(std::string_view log_file = "");

// Claudhar: one log file per process, since 0.0.10-alpha. With the fixed file, two builds on
// one data folder renamed and deleted each other's logs at every start, and a crash followed
// by two restarts deleted the crashed session's log; a Luigi's Mansion: Dark Moon session was
// lost that way (docs/analysis/2026-11-28_0.0.9_investigations.md, "the lost Dark Moon
// logs"). Each process of the app now writes
//     log/claudhar_<application ID>_<yyyy-mm-dd_hh-mm-ss>.txt
// in the user folder, with its local start time. The file is never renamed. A start removes
// only files of its own application ID, and of those only the ones beyond the newest
// KEPT_PROCESS_LOGS by the time they were last written. Files of another application ID,
// azahar_log.txt and azahar_log.old.txt (which 0.0.9 and older builds keep rotating) and
// anything else in the folder are never touched.
// The app's Kotlin side finds this application's files by the same name rule
// (org.citra.citra_emu.utils.Log.isThisApplicationsFile); change the two together.

/// The log files kept for one application ID, the running process's own included.
inline constexpr std::size_t KEPT_PROCESS_LOGS = 8;

/// The name of the log file of a process of the application `application_id` (an Android
/// application ID: letters, digits, dots and underscores) that started at the local time
/// `start`. Any thread; touches nothing.
[[nodiscard]] std::string ProcessLogName(std::string_view application_id, const std::tm& start);

/// Whether `file_name` is a name ProcessLogName gives for `application_id`: the prefix, the
/// ID, a start time of exactly that shape and the extension, with nothing before, between or
/// after. An ID that only begins with this one (a ".debug" or "_test" variant) does not
/// match, nor does a copy a file manager renamed. Any thread; touches nothing.
[[nodiscard]] bool IsProcessLogOf(std::string_view file_name, std::string_view application_id);

/// Deletes the log files of `application_id` in `log_dir` (which ends with a separator)
/// beyond the newest KEPT_PROCESS_LOGS, counting `own_name`, the caller's own file, as one
/// of the kept whatever its time. "Newest" is by the time last written; the name decides
/// only between two written in the same second. A file whose time cannot be read is left
/// alone. Called once per process by InitializeForProcess, on the frontend thread that sets
/// up the user folder; declared for the host test.
void RemoveOldProcessLogs(const std::string& log_dir, std::string_view application_id,
                          std::string_view own_name);

/// Initializes the logging system on this process's own file, starts its writer thread (the
/// caller does not call Start), removes this application's old files and returns the file's
/// name, which is in the user folder's log directory. A later call in the same process (the
/// app sets the user folder up again when the user moves it) changes nothing and returns the
/// same name: the process keeps the file it opened. Called by the frontend thread that sets
/// up the user folder; not synchronised.
std::string InitializeForProcess(std::string_view application_id);

#ifdef HAVE_LIBRETRO
void LibRetroStart(retro_log_printf_t callback);
#endif

void Start();

/// Explictily stops the logger thread and flushes the buffers
void Stop();

void DisableLoggingInTests();

/**
 * The global filter will prevent any messages from even being processed if they are filtered.
 */
void SetGlobalFilter(const Filter& filter);

/**
 * Only allow messages that match the specified regex. The regex is matched against the final log
 * text.
 */
bool SetRegexFilter(const std::string& regex);

void SetColorConsoleBackendEnabled(bool enabled);
} // namespace Common::Log
