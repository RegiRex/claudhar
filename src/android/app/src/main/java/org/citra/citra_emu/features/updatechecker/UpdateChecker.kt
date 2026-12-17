// Copyright 2026 Citra Emulator Project / Azahar Emulator Project
// Licensed under GPLv2 or any later version
// Refer to the misc/licenses/gplv2.txt file included.
// Modified by the Claudhar Project in 2026; changes are marked "Claudhar:".

package org.citra.citra_emu.features.updatechecker

import android.app.PendingIntent
import android.content.Context
import android.content.Intent
import android.content.pm.PackageInfo
import android.content.pm.PackageInstaller
import android.content.pm.PackageManager
import android.os.Build
import androidx.preference.PreferenceManager
import java.io.File
import java.io.IOException
import java.net.HttpURLConnection
import java.net.URL
import java.security.MessageDigest
import java.time.Instant
import java.util.concurrent.atomic.AtomicBoolean
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.currentCoroutineContext
import kotlinx.coroutines.ensureActive
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import org.citra.citra_emu.BuildConfig
import org.citra.citra_emu.R
import org.citra.citra_emu.features.settings.model.CitraSettings
import org.citra.citra_emu.features.settings.model.IntSetting
import org.citra.citra_emu.utils.Log
import org.json.JSONArray
import org.json.JSONObject

/**
 * This fork's releases on GitHub: the latest one, when it is newer than this app, with its notes
 * and its APK. A check runs once as the games list opens (when the setting says so) and on demand
 * from the home list; the APK is downloaded into the cache, checked to be this app, signed as
 * this app and a later build of it, and handed to the system installer, which asks the user
 * (UpdateInstallReceiver takes its answers).
 *
 * The releases are named by their commit, so a name does not tell which of two is the newer. A
 * release is newer than this app when its APK is not this app's file (GitHub tells each file's
 * SHA-256) and was uploaded after this app was built.
 */
object UpdateChecker {
    private const val TAG = "[UpdateChecker]"
    // Claudhar: Claudhar's releases, where its signed APKs are published.
    private const val REPOSITORY = "RegiRex/claudhar"
    private const val TIMEOUT_MS = 15_000
    private const val OWN_FILE_KEY = "update_checker_own_file"

    class Release(
        /** The release's name, or its tag: "0538b117c". */
        val name: String,
        /** The release notes, Markdown; blank when it has none. */
        val notes: String,
        /**
         * A release candidate: marked as a pre-release on GitHub, a build put out for testing
         * before it is a release. The update dialog says so and asks before it installs one.
         */
        val candidate: Boolean,
        val apkName: String,
        val apkUrl: String,
        val apkSize: Long,
        /** The APK's SHA-256 in lower-case hex as GitHub tells it, or "" where it does not. */
        val apkSha256: String,
        /** When the APK was uploaded. */
        val uploaded: Instant
    )

    /** Where the download of a release's APK is. */
    sealed interface Download {
        data object Idle : Download

        /** Bytes so far and in all (0: not known). */
        class Running(val done: Long, val total: Long) : Download

        class Failed(val reason: String) : Download

        /** The APK is with the system installer, which asks the user now. */
        data object HandedOver : Download
    }

    private val _available = MutableStateFlow<Release?>(null)

    /** The newer release the last check found, or null. */
    val available: StateFlow<Release?> = _available

    private val _checking = MutableStateFlow(false)

    /** A check is under way. */
    val checking: StateFlow<Boolean> = _checking

    private val _download = MutableStateFlow<Download>(Download.Idle)
    val download: StateFlow<Download> = _download

    private val startChecked = AtomicBoolean(false)

    // A download outlives the dialog that started it (a turn of the screen makes a new one)
    private val scope = CoroutineScope(SupervisorJob() + Dispatchers.Main.immediate)
    private var downloadJob: Job? = null

    /** The version this app is: the commit it was built from. */
    val installedVersion: String get() = BuildConfig.GIT_VERSION

    /**
     * When this app was built, to ten seconds: its version code counts tens of seconds since
     * 2016-01-01 (autoVersion in build.gradle.kts).
     */
    val builtAt: Instant
        get() = Instant.ofEpochSecond(1451606400L + BuildConfig.VERSION_CODE * 10L)

    /** Release candidates are looked for too: the update channel says Prerelease. */
    val candidatesWanted: Boolean
        get() = CitraSettings.activeSettings.get(IntSetting.UPDATE_CHECK_CHANNEL) == 1

    /**
     * The latest release, when it is newer than this app (null: none newer, or no release with
     * an APK). Release candidates count when [includeCandidates] says so or this app is one
     * itself. Network and format failures throw.
     */
    suspend fun check(context: Context, includeCandidates: Boolean = candidatesWanted): Release? {
        _checking.value = true
        try {
            return withContext(Dispatchers.IO) {
                val listed = parse(
                    read("https://api.github.com/repos/$REPOSITORY/releases?per_page=30")
                )
                pick(listed, ownFile(context), includeCandidates)
            }.also { _available.value = it }
        } finally {
            _checking.value = false
        }
    }

    /**
     * The check as the games list opens: once a process, quietly (a failure is only logged).
     * Leftover downloads go first. The release found, or null.
     */
    suspend fun checkAtStart(context: Context): Release? {
        if (!startChecked.compareAndSet(false, true)) {
            return null
        }
        if (_download.value !is Download.Running) {
            withContext(Dispatchers.IO) { File(context.cacheDir, "updates").deleteRecursively() }
        }
        return try {
            check(context)
        } catch (e: CancellationException) {
            throw e
        } catch (e: Exception) {
            Log.warning("$TAG The check at start failed: $e")
            null
        }
    }

    /**
     * Downloads [release]'s APK and hands it to the system installer; [download] tells how far
     * it is. Nothing happens while a download runs.
     */
    fun startDownload(context: Context, release: Release) {
        if (downloadJob?.isActive == true) {
            return
        }
        val appContext = context.applicationContext
        _download.value = Download.Running(0, release.apkSize)
        downloadJob = scope.launch {
            try {
                val apk = fetch(appContext, release) { done, total ->
                    _download.value = Download.Running(done, total)
                }
                install(appContext, apk)
                _download.value = Download.HandedOver
            } catch (e: CancellationException) {
                _download.value = Download.Idle
                throw e
            } catch (e: Exception) {
                Log.warning("$TAG The update to ${release.name} failed: $e")
                _download.value = Download.Failed(e.message ?: e.javaClass.simpleName)
            }
        }
    }

    fun cancelDownload() {
        downloadJob?.cancel()
    }

    /** A failure or a hand-over has been shown: the next download starts from nothing. */
    fun resetDownload() {
        if (_download.value !is Download.Running) {
            _download.value = Download.Idle
        }
    }

    /** This app's own file: what tells a release's APK to be this very build. */
    private class OwnFile(val size: Long, val sha256: String)

    /** JSON's null reads as "null" with optString. */
    private fun JSONObject.text(key: String): String = if (isNull(key)) "" else optString(key)

    /** The releases that have an APK, drafts left out. */
    private fun parse(json: String): List<Release> {
        val releases = JSONArray(json)
        val listed = ArrayList<Release>()
        for (i in 0 until releases.length()) {
            val release = releases.getJSONObject(i)
            val assets = release.optJSONArray("assets")
            if (release.optBoolean("draft") || assets == null) {
                continue
            }
            val apk = (0 until assets.length()).map { assets.getJSONObject(it) }.firstOrNull {
                it.text("name").endsWith(".apk", ignoreCase = true) &&
                    it.text("state").ifEmpty { "uploaded" } == "uploaded"
            } ?: continue
            val uploaded = try {
                Instant.parse(apk.text("updated_at"))
            } catch (e: Exception) {
                continue
            }
            listed.add(
                Release(
                    name = release.text("name").ifBlank { release.text("tag_name") },
                    notes = release.text("body").trim(),
                    candidate = release.optBoolean("prerelease"),
                    apkName = apk.text("name"),
                    apkUrl = apk.getString("browser_download_url"),
                    apkSize = apk.optLong("size"),
                    apkSha256 = apk.text("digest").removePrefix("sha256:").lowercase(),
                    uploaded = uploaded
                )
            )
        }
        return listed
    }

    private fun Release.isFile(own: OwnFile): Boolean =
        if (apkSha256.isNotEmpty()) apkSha256 == own.sha256 else apkSize == own.size

    /**
     * Profile builds only, for trying the update path against the releases there are (none is
     * newer than a build made after it): the system property debug.azahar.update_test names a
     * release, which a check then offers whatever its age, and whose download is handed to the
     * system installer even when it is an older build (Android refuses such an install itself,
     * after its prompt). Empty: no test.
     */
    private fun testRelease(): String {
        if (BuildConfig.BUILD_TYPE != "profile") {
            return ""
        }
        return try {
            Class.forName("android.os.SystemProperties")
                .getMethod("get", String::class.java, String::class.java)
                .invoke(null, "debug.azahar.update_test", "") as String
        } catch (e: Exception) {
            ""
        }
    }

    private fun pick(listed: List<Release>, own: OwnFile, includeCandidates: Boolean): Release? {
        val test = testRelease()
        if (test.isNotEmpty()) {
            val chosen = listed.firstOrNull { it.name == test }
            Log.info("$TAG Test: the release $test is offered: ${chosen != null}")
            return chosen
        }
        val mine = listed.firstOrNull { it.isFile(own) }
        val candidates = includeCandidates || mine?.candidate == true
        val latest = listed.filter { candidates || !it.candidate }.maxByOrNull { it.uploaded }
        val newer = latest != null && !latest.isFile(own) && latest.uploaded > builtAt
        Log.info(
            "$TAG Latest release ${latest?.name} of ${latest?.uploaded}" +
                (if (candidates) " (release candidates counted)" else "") +
                ", this app $installedVersion of $builtAt" +
                (mine?.let { " (the release ${it.name})" } ?: "") +
                ": " + (if (newer) "newer" else "not newer")
        )
        return latest.takeIf { newer }
    }

    /**
     * This app's installed file, by size and SHA-256. The hash is kept with the time of the
     * install it belongs to, so the file is read once an install and not at every start.
     */
    private fun ownFile(context: Context): OwnFile {
        val file = File(context.applicationInfo.sourceDir)
        val installed = context.packageManager.getPackageInfo(context.packageName, 0).lastUpdateTime
        val stamp = "$installed:${file.length()}:"
        val preferences = PreferenceManager.getDefaultSharedPreferences(context)
        preferences.getString(OWN_FILE_KEY, null)?.takeIf { it.startsWith(stamp) }?.let {
            return OwnFile(file.length(), it.removePrefix(stamp))
        }
        val digest = MessageDigest.getInstance("SHA-256")
        file.inputStream().use { input ->
            val buffer = ByteArray(1 shl 16)
            while (true) {
                val count = input.read(buffer)
                if (count < 0) {
                    break
                }
                digest.update(buffer, 0, count)
            }
        }
        val sha256 = digest.digest().toHex()
        preferences.edit().putString(OWN_FILE_KEY, stamp + sha256).apply()
        return OwnFile(file.length(), sha256)
    }

    private fun ByteArray.toHex(): String = joinToString("") { "%02x".format(it) }

    private fun open(url: String): HttpURLConnection =
        (URL(url).openConnection() as HttpURLConnection).apply {
            connectTimeout = TIMEOUT_MS
            readTimeout = TIMEOUT_MS
            instanceFollowRedirects = true // a release's file redirects to GitHub's file host
            setRequestProperty("User-Agent", "AzaharRF/${BuildConfig.GIT_VERSION} (Android)")
        }

    private fun read(url: String): String {
        val connection = open(url)
        connection.setRequestProperty("Accept", "application/vnd.github+json")
        try {
            if (connection.responseCode != HttpURLConnection.HTTP_OK) {
                throw IOException("GitHub answered ${connection.responseCode}")
            }
            return connection.inputStream.bufferedReader().use { it.readText() }
        } finally {
            connection.disconnect()
        }
    }

    /**
     * The release's APK, downloaded into the cache and checked: the file GitHub tells of, this
     * app's package, signed as this app is, and a later build than this one. Cancelled with its
     * coroutine.
     */
    private suspend fun fetch(
        context: Context,
        release: Release,
        progress: (Long, Long) -> Unit
    ): File = withContext(Dispatchers.IO) {
        val directory = File(context.cacheDir, "updates").apply {
            deleteRecursively()
            mkdirs()
        }
        val apk = File(directory, "update.apk")
        val part = File(directory, "update.apk.part")
        val digest = MessageDigest.getInstance("SHA-256")
        val connection = open(release.apkUrl)
        try {
            if (connection.responseCode != HttpURLConnection.HTTP_OK) {
                throw IOException("the download answered ${connection.responseCode}")
            }
            val total = connection.contentLengthLong.takeIf { it > 0 } ?: release.apkSize
            var done = 0L
            var told = 0L
            connection.inputStream.use { input ->
                part.outputStream().use { output ->
                    val buffer = ByteArray(1 shl 16)
                    while (true) {
                        currentCoroutineContext().ensureActive()
                        val count = input.read(buffer)
                        if (count < 0) {
                            break
                        }
                        output.write(buffer, 0, count)
                        digest.update(buffer, 0, count)
                        done += count
                        if (done - told >= (1 shl 19)) {
                            told = done
                            progress(done, total)
                        }
                    }
                }
            }
            if (total > 0 && done != total) {
                throw IOException("the download stopped at $done of $total bytes")
            }
            progress(done, total)
        } finally {
            connection.disconnect()
        }
        if (release.apkSha256.isNotEmpty() && digest.digest().toHex() != release.apkSha256) {
            throw IOException(context.getString(R.string.update_error_other_file))
        }
        if (!part.renameTo(apk)) {
            throw IOException("the download could not be kept")
        }
        verify(context, apk)
        apk
    }

    @Suppress("DEPRECATION")
    private fun signers(info: PackageInfo): Set<String> {
        val signing = info.signingInfo
        val signatures = when {
            signing == null -> info.signatures
            signing.hasMultipleSigners() -> signing.apkContentsSigners
            else -> signing.signingCertificateHistory
        }
        return signatures.orEmpty().map { it.toCharsString() }.toSet()
    }

    /** The APK is this app, signed with this app's key, and built after this app. */
    private fun verify(context: Context, apk: File) {
        val manager = context.packageManager
        // An archive's signing certificates come back empty on some versions of Android: the
        // older way of asking is tried then
        @Suppress("DEPRECATION")
        val flags = PackageManager.GET_SIGNING_CERTIFICATES or PackageManager.GET_SIGNATURES
        val theirs = manager.getPackageArchiveInfo(apk.path, flags)
            ?: throw IOException(context.getString(R.string.update_error_not_an_app))
        val ours = manager.getPackageInfo(context.packageName, flags)
        if (theirs.packageName != context.packageName) {
            throw IOException(
                context.getString(R.string.update_error_other_app, theirs.packageName)
            )
        }
        val theirSigners = signers(theirs)
        if (theirSigners.isEmpty()) {
            // The system installer checks the key too, and refuses another's
            Log.warning("$TAG The download's signers could not be read")
        } else if (theirSigners != signers(ours)) {
            throw IOException(context.getString(R.string.update_error_other_key))
        }
        if (theirs.longVersionCode <= ours.longVersionCode) {
            if (testRelease().isEmpty()) {
                throw IOException(context.getString(R.string.update_error_not_newer))
            }
            Log.info("$TAG Test: an older build goes to the system installer")
        }
    }

    /**
     * The APK to the system installer (a PackageInstaller session): it asks the user, then
     * replaces this app (UpdateInstallReceiver takes its answers).
     */
    private suspend fun install(context: Context, apk: File) = withContext(Dispatchers.IO) {
        val installer = context.packageManager.packageInstaller
        // What an earlier try left behind, never answered, would only take up room
        installer.mySessions.forEach {
            try {
                installer.abandonSession(it.sessionId)
            } catch (e: Exception) {
                Log.warning("$TAG An earlier install session could not be given up: $e")
            }
        }
        val parameters =
            PackageInstaller.SessionParams(PackageInstaller.SessionParams.MODE_FULL_INSTALL)
        parameters.setAppPackageName(context.packageName)
        parameters.setSize(apk.length())
        val id = installer.createSession(parameters)
        installer.openSession(id).use { session ->
            session.openWrite("base.apk", 0, apk.length()).use { output ->
                apk.inputStream().use { it.copyTo(output, 1 shl 16) }
                session.fsync(output)
            }
            val flags = PendingIntent.FLAG_UPDATE_CURRENT or
                (if (Build.VERSION.SDK_INT >= 31) PendingIntent.FLAG_MUTABLE else 0)
            val answer = PendingIntent.getBroadcast(
                context,
                id,
                Intent(context, UpdateInstallReceiver::class.java).setPackage(context.packageName),
                flags
            )
            session.commit(answer.intentSender)
        }
        Log.info("$TAG ${apk.length()} bytes handed to the system installer, session $id")
    }
}
