// Copyright 2023 Citra Emulator Project
// Licensed under GPLv2 or any later version
// Refer to the license.txt file included.
// Modified by the Claudhar Project in 2026; changes are marked "Claudhar:".

package org.citra.citra_emu.utils

import org.citra.citra_emu.BuildConfig
import org.citra.citra_emu.NativeLibrary

object Log {
    // Tracks whether we should share the old log or the current log
    // Claudhar: the current log is this process's own file and the old one the file of the
    // process of this application before it; see fileName.
    var gameLaunched = false

    /**
     * Claudhar: the name of the log file this process writes, in the user folder's log
     * directory, or null while it has none (before the user folder is chosen). Since
     * 0.0.10-alpha every process writes a file of its own,
     * claudhar_<application ID>_<yyyy-MM-dd_HH-mm-ss>.txt, which nothing renames; the native
     * side names it, keeps the newest 8 of this application ID and deletes no other file
     * (src/common/logging/backend.h). Before that all builds on a folder shared
     * azahar_log.txt and renamed or deleted each other's logs at every start. Written on the
     * main thread by createFile; read there and by the crash report's thread.
     */
    @Volatile
    var fileName: String? = null
        private set

    /**
     * Claudhar: the names the native side gives this application's log files, as
     * Common::Log::IsProcessLogOf in src/common/logging/backend.cpp has them: the prefix,
     * the application ID, one start time and the extension, and nothing else, so that an
     * application ID which only begins with this one does not match. Change the two together.
     */
    private val thisApplicationsFile = Regex(
        Regex.escape("claudhar_${BuildConfig.APPLICATION_ID}_") +
            "[0-9]{4}-[0-9]{2}-[0-9]{2}_[0-9]{2}-[0-9]{2}-[0-9]{2}\\.txt"
    )

    /**
     * Claudhar: whether a file in the log directory with this name is a log of this
     * application, from this process or an earlier one. Share Log and the crash report use
     * nothing else to choose a file, so neither can pick up another build's log. Any thread.
     */
    fun isThisApplicationsFile(name: String?): Boolean =
        name != null && thisApplicationsFile.matches(name)

    /**
     * Claudhar: starts this process's log file and remembers its name. Returns true the
     * first time in this process, when the file has just been created; a later call (the
     * user folder was set up again) changes nothing and returns false. Called on the main
     * thread by DirectoryInitialization.start().
     */
    fun createFile(): Boolean {
        val first = fileName == null
        fileName = NativeLibrary.createLogFile(BuildConfig.APPLICATION_ID)
        return first
    }

    external fun debug(message: String)

    external fun warning(message: String)

    external fun info(message: String)

    external fun error(message: String)

    external fun critical(message: String)
}
