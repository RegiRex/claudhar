// Copyright 2026 Claudhar Project
// Licensed under GPLv3 or any later version
// Refer to the LICENSE.txt file included.

package org.citra.citra_emu.utils

import android.app.ActivityManager
import android.app.ApplicationExitInfo
import android.content.Context
import android.os.Build
import android.os.Process
import android.os.SystemClock
import androidx.annotation.RequiresApi
import androidx.documentfile.provider.DocumentFile
import androidx.fragment.app.FragmentActivity
import androidx.preference.PreferenceManager
import com.google.android.material.dialog.MaterialAlertDialogBuilder
import java.text.SimpleDateFormat
import java.util.Date
import java.util.Locale
import kotlin.math.abs
import org.citra.citra_emu.BuildConfig
import org.citra.citra_emu.R

/**
 * Claudhar: reports the last crash without needing a computer. When Claudhar crashes,
 * Android keeps a record of it; for a native crash that record (a tombstone) holds the
 * signal, the crashing thread's backtrace and recent log lines. On the next launch this
 * reads the record, decodes it to text, adds the end of the crashed session's log, saves it
 * as log/claudhar_crash_<date>.txt in the user folder and offers to share it, once per crash.
 * The newest few reports are kept. The emulator library keeps its symbol table, so the
 * backtrace names the crashing functions. Android stopping Claudhar during a game, for
 * instance for low memory, is reported the same way, with the memory it used.
 */
object CrashReport {
    private const val FILE_PREFIX = "claudhar_crash_"
    private const val KEPT_REPORTS = 5
    private const val LAST_REPORTED = "claudhar_last_reported_crash"

    /** Log lines scanned from the end, and the most kept after leaving out repeats. */
    private const val LOG_SCAN_LINES = 600
    private const val LOG_TAIL_LINES = 80

    /** A log written to within this long of the crash is taken as the crashed session's. */
    private const val LOG_MATCH_MS = 10 * 60 * 1000L

    /** Log lines written when a game starts and when its renderer is torn down at the end. */
    private const val GAME_STARTED = "[EmulationFragment] Starting application"
    private const val GAME_ENDED = "Claudhar shading at exit"
    private var checked = false

    /**
     * Checks once per app process, on the main thread, after the user folder is
     * available. The lookup and decoding run on a background thread.
     */
    fun offer(activity: FragmentActivity) {
        if (checked || Build.VERSION.SDK_INT < Build.VERSION_CODES.R) return
        checked = true
        val context = activity.applicationContext
        Thread {
            val (name, report) = describeLastCrash(context) ?: return@Thread
            val saved = DeviceProbe.save(context, name, report)
            removeOldReports(context)
            activity.runOnUiThread {
                if (activity.isFinishing || activity.isDestroyed) return@runOnUiThread
                MaterialAlertDialogBuilder(activity)
                    .setTitle(R.string.crash_report)
                    .setMessage(R.string.crash_report_description)
                    .setPositiveButton(R.string.device_probe_share) { _, _ ->
                        DeviceProbe.share(activity, saved, report, R.string.crash_report)
                    }
                    .setNegativeButton(android.R.string.cancel, null)
                    .show()
            }
        }.start()
    }

    /**
     * The last exit's file name and text if it was a crash not reported yet, otherwise null.
     */
    @RequiresApi(Build.VERSION_CODES.R)
    private fun describeLastCrash(context: Context): Pair<String, String>? {
        val exit = context.getSystemService(ActivityManager::class.java)
            .getHistoricalProcessExitReasons(context.packageName, 0, 1).firstOrNull()
            ?: return null
        // Claudhar: Android also ends a process for reasons that are not a crash of its own,
        // such as low memory. Those were not reported, so a game that vanished left no report
        // (Dark Moon in 0.0.6). They are now reported when the session ended inside a game,
        // which tells them from Android stopping Claudhar in the background. Being stopped by
        // the user (force stop, removing the task) or by an update is never reported.
        val crashed = when (exit.reason) {
            ApplicationExitInfo.REASON_CRASH_NATIVE -> "native crash"
            ApplicationExitInfo.REASON_CRASH -> "Java crash"
            ApplicationExitInfo.REASON_ANR -> "not responding (ANR)"
            else -> null
        }
        val stopped = when (exit.reason) {
            ApplicationExitInfo.REASON_LOW_MEMORY -> "stopped by Android: low memory"
            ApplicationExitInfo.REASON_SIGNALED -> "stopped by signal ${exit.status}"
            ApplicationExitInfo.REASON_EXCESSIVE_RESOURCE_USAGE ->
                "stopped by Android: excessive resource use"
            ApplicationExitInfo.REASON_INITIALIZATION_FAILURE -> "initialization failure"
            ApplicationExitInfo.REASON_DEPENDENCY_DIED -> "stopped: a dependency died"
            ApplicationExitInfo.REASON_EXIT_SELF -> "exited by itself, status ${exit.status}"
            ApplicationExitInfo.REASON_UNKNOWN -> "ended for an unknown reason"
            else -> null
        }
        val kind = crashed ?: stopped ?: return null
        val preferences = PreferenceManager.getDefaultSharedPreferences(context)
        if (preferences.getLong(LAST_REPORTED, 0L) >= exit.timestamp) return null
        val log = crashedSessionLog(context, exit.timestamp)
        if (crashed == null && log?.inGame != true) return null
        preferences.edit().putLong(LAST_REPORTED, exit.timestamp).apply()
        val trace = runCatching { exit.traceInputStream?.use { it.readBytes() } }.getOrNull()
        val name = FILE_PREFIX +
            SimpleDateFormat("yyyy-MM-dd_HH-mm-ss", Locale.US).format(Date(exit.timestamp)) +
            ".txt"
        return name to buildString {
            appendLine("== Claudhar crash report ==")
            appendLine(
                "app: ${BuildConfig.APPLICATION_ID} ${BuildConfig.VERSION_NAME} " +
                    "(${BuildConfig.GIT_HASH})"
            )
            appendLine("time: ${Date(exit.timestamp)}  kind: $kind  status: ${exit.status}")
            appendLine("description: ${exit.description}")
            appendLine("memory: pss ${exit.pss shr 10} MiB, rss ${exit.rss shr 10} MiB")
            when {
                trace == null -> appendLine("Android kept no trace for this exit.")

                exit.reason == ApplicationExitInfo.REASON_CRASH_NATIVE &&
                    Build.VERSION.SDK_INT >= Build.VERSION_CODES.S ->
                    // A malformed record must not crash the report itself.
                    append(runCatching { Tombstone(trace).toString() }.getOrElse { "$it\n" })

                else -> append(String(trace))
            }
            appendLine("last lines of the crashed session's log:")
            appendLine(log?.tail ?: "(not found)")
        }
    }

    /**
     * The end of the crashed session's log, and whether that session ended inside a game:
     * a game had started and its renderer had not logged its exit summary.
     */
    private class SessionLog(val tail: String, val inGame: Boolean)

    /**
     * The end of the log the crashed session wrote: among this application's log files other
     * than this process's own, the newest that was last written before this process started
     * and within LOG_MATCH_MS of the crash. Every process writes a file of its own that no
     * later start renames (Log.fileName), so the crashed session's log is still there after
     * any number of restarts, and a log of another build on the same folder is never read.
     * Until 0.0.10-alpha this looked at azahar_log.old.txt and azahar_log.txt, which all
     * builds shared: one restart renamed the crashed log, a second deleted it, and a start
     * of another build put its own log under those names.
     * Lines from a source that repeats many times near the end (stub warnings can fill a log)
     * are left out, except Claudhar's own lines.
     */
    private fun crashedSessionLog(context: Context, crashTime: Long): SessionLog? = try {
        val log = DocumentFile.fromTreeUri(context, PermissionsHandler.citraDirectory)
            ?.findFile("log")
        val started = System.currentTimeMillis() -
            (SystemClock.elapsedRealtime() - Process.getStartElapsedRealtime())
        val ownName = Log.fileName
        val file = log?.listFiles()
            ?.filter {
                val name = it.name
                Log.isThisApplicationsFile(name) && name != ownName
            }
            ?.filter {
                it.lastModified() < started && abs(it.lastModified() - crashTime) < LOG_MATCH_MS
            }
            ?.maxByOrNull { it.lastModified() }
        file?.let {
            context.contentResolver.openInputStream(it.uri)?.bufferedReader()?.useLines { lines ->
                val tail = ArrayDeque<String>()
                var inGame = false
                lines.forEach { line ->
                    tail.addLast(line)
                    if (tail.size > LOG_SCAN_LINES) tail.removeFirst()
                    // The lines that start and end a game; see SessionLog.
                    if (line.contains(GAME_STARTED)) {
                        inGame = true
                    } else if (line.contains(GAME_ENDED)) {
                        inGame = false
                    }
                }
                // A line's source is what comes before its message: class, level and location.
                val source = { line: String ->
                    line.substringAfter("] ", "").substringBefore(": ", "")
                }
                val counts = tail.groupingBy(source).eachCount()
                SessionLog(
                    tail.filter { (counts[source(it)] ?: 0) <= 3 || it.contains("Claudhar") }
                        .takeLast(LOG_TAIL_LINES)
                        .joinToString("\n"),
                    inGame
                )
            }
        }
    } catch (e: Exception) {
        null
    }

    /** Deletes all but the newest [KEPT_REPORTS] crash reports in the user folder. */
    private fun removeOldReports(context: Context) {
        runCatching {
            DocumentFile.fromTreeUri(context, PermissionsHandler.citraDirectory)
                ?.findFile("log")
                ?.listFiles()
                ?.filter { it.name?.startsWith(FILE_PREFIX) == true }
                ?.sortedByDescending { it.name }
                ?.drop(KEPT_REPORTS)
                ?.forEach { it.delete() }
        }
    }

    /**
     * Decodes the parts of Android's tombstone protobuf (system/core/debuggerd/proto/
     * tombstone.proto) that locate a crash: the signal, the abort message, every thread's
     * name, the crashing thread's backtrace and the last lines of each log buffer.
     */
    private class Tombstone(private val bytes: ByteArray) {
        /** One protobuf field: its number, a varint or fixed value, or a byte range. */
        private data class Field(val number: Int, val value: Long, val start: Int, val end: Int)

        /** The fields of the message in bytes [from, to). Stops at an unknown wire type. */
        private fun fields(from: Int = 0, to: Int = bytes.size): List<Field> {
            val out = ArrayList<Field>()
            var i = from
            fun varint(): Long {
                var result = 0L
                var shift = 0
                while (i < to) {
                    val b = bytes[i++].toInt()
                    result = result or ((b and 0x7f).toLong() shl shift)
                    if (b and 0x80 == 0) break
                    shift += 7
                }
                return result
            }
            fun fixed(size: Int): Long {
                var result = 0L
                for (k in 0 until size) {
                    result = result or ((bytes[i + k].toLong() and 0xff) shl (8 * k))
                }
                i += size
                return result
            }
            while (i < to) {
                val key = varint()
                val number = (key ushr 3).toInt()
                when ((key and 7).toInt()) {
                    0 -> out += Field(number, varint(), 0, 0)

                    1 -> out += Field(number, fixed(8), 0, 0)

                    2 -> {
                        val size = varint().toInt()
                        out += Field(number, size.toLong(), i, minOf(i + size, to))
                        i += size
                    }

                    5 -> out += Field(number, fixed(4), 0, 0)

                    else -> return out
                }
            }
            return out
        }

        private fun List<Field>.number(n: Int) = firstOrNull { it.number == n }?.value ?: 0L
        private fun List<Field>.text(n: Int) =
            firstOrNull { it.number == n }?.let { String(bytes, it.start, it.end - it.start) }
                ?: ""
        private fun Field.message() = fields(start, end)

        override fun toString(): String = buildString {
            val top = fields()
            val crashing = top.number(6)
            top.firstOrNull { it.number == 10 }?.message()?.let { signal ->
                appendLine(
                    "signal: ${signal.text(2)} (${signal.text(4)}) fault address " +
                        "0x%x".format(signal.number(9))
                )
            }
            top.text(14).takeIf { it.isNotEmpty() }?.let { appendLine("abort: $it") }
            // threads: map<uint32, Thread>, each entry {1: key, 2: Thread}.
            val threads = top.filter { it.number == 16 }
                .mapNotNull { entry -> entry.message().firstOrNull { it.number == 2 }?.message() }
            appendLine("threads: " + threads.joinToString { "${it.number(1)} ${it.text(2)}" })
            threads.firstOrNull { it.number(1) == crashing }?.let { thread ->
                appendLine("crashing thread ${thread.number(1)} \"${thread.text(2)}\":")
                thread.filter { it.number == 4 }.forEachIndexed { n, entry ->
                    val frame = entry.message()
                    appendLine(
                        "  #%02d rel_pc 0x%x %s (%s+%d) BuildId %s".format(
                            n,
                            frame.number(1),
                            frame.text(6),
                            frame.text(4),
                            frame.number(5),
                            frame.text(8)
                        )
                    )
                }
            }
            // log_buffers: {1: name, 2: LogMessage {1: time, 4: priority, 5: tag, 6: text}}.
            top.filter { it.number == 18 }.map { it.message() }.forEach { buffer ->
                appendLine("log ${buffer.text(1)}:")
                buffer.filter { it.number == 2 }.takeLast(80).forEach { entry ->
                    val line = entry.message()
                    appendLine("  ${line.text(1)} ${line.text(5)}: ${line.text(6).trimEnd()}")
                }
            }
        }
    }
}
