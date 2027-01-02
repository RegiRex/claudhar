// Copyright 2026 Claudhar Project
// Licensed under GPLv3 or any later version
// Refer to the LICENSE.txt file included.

package org.citra.citra_emu.utils

import android.content.Context
import android.view.View
import android.widget.Toast
import androidx.appcompat.app.AppCompatActivity
import androidx.lifecycle.lifecycleScope
import androidx.preference.PreferenceManager
import com.google.android.material.dialog.MaterialAlertDialogBuilder
import java.io.File
import java.io.IOException
import java.net.HttpURLConnection
import java.net.URL
import java.security.MessageDigest
import java.util.zip.ZipFile
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.CoroutineStart
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.currentCoroutineContext
import kotlinx.coroutines.ensureActive
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import org.citra.citra_emu.NativeLibrary
import org.citra.citra_emu.R
import org.citra.citra_emu.databinding.DialogProgressBarBinding
import org.json.JSONObject

/**
 * Homebrew for the 3DS HOME Menu: Nimbus, the Pretendo account manager, and Anemone3DS, the theme
 * manager. Each is downloaded from its project's own newest release on GitHub when the user asks
 * for it, so that nothing of theirs is part of Claudhar and it is never out of date. The program
 * is installed as any .cia is, which is what puts it into the menu; the files a release brings for
 * the SD card go to the emulated one.
 */
object Homebrew {
    /**
     * [repository] is the project on GitHub, [file] the name of the release's file to install: a
     * .cia, or a .zip with one in it beside the folders for the SD card.
     */
    enum class App(val title: Int, val repository: String, val file: Regex) {
        NIMBUS(
            R.string.claudhar_homebrew_nimbus,
            "PretendoNetwork/nimbus",
            Regex("""cia\..*\.zip""")
        ),
        ANEMONE(
            R.string.claudhar_homebrew_anemone,
            "astronautlevel2/Anemone3DS",
            Regex("""Anemone3DS\.cia""")
        )
    }

    private const val PREF_OFFERED = "ClaudharHomebrewOffered"
    private const val PREF_VERSION = "ClaudharHomebrewVersion_"
    private const val TIMEOUT_MS = 15_000

    // Far above what these programs need; a larger file is not one of them
    private const val MAX_BYTES = 64L * 1024 * 1024

    private class Release(val version: String, val url: String, val size: Long, val hash: String)

    /**
     * Over the 3DS HOME Menu, once it is on screen: offers the programs, once per install of
     * Claudhar. [installed] is told when there is something new for the menu to show. UI thread.
     */
    fun offerOnce(activity: AppCompatActivity, installed: () -> Unit) {
        val preferences = PreferenceManager.getDefaultSharedPreferences(activity)
        if (preferences.getBoolean(PREF_OFFERED, false) || activity.isFinishing) {
            return
        }
        preferences.edit().putBoolean(PREF_OFFERED, true).apply()
        choose(activity, installed)
    }

    /** Lists the programs to install or update, and installs those picked, see [offerOnce]. */
    fun choose(activity: AppCompatActivity, installed: () -> Unit = {}) {
        val preferences = PreferenceManager.getDefaultSharedPreferences(activity)
        val apps = App.entries
        val versions = apps.map { preferences.getString(PREF_VERSION + it.name, null) }
        val picked = BooleanArray(apps.size) { versions[it] == null }
        val names = apps.mapIndexed { i, app ->
            val name = activity.getString(app.title)
            versions[i]?.let { activity.getString(R.string.claudhar_homebrew_have, name, it) }
                ?: name
        }
        MaterialAlertDialogBuilder(activity)
            .setTitle(R.string.claudhar_homebrew_choose)
            .setMultiChoiceItems(names.toTypedArray(), picked) { _, which, checked ->
                picked[which] = checked
            }
            .setPositiveButton(R.string.claudhar_homebrew_install) { _, _ ->
                install(activity, apps.filterIndexed { i, _ -> picked[i] }, installed)
            }
            .setNegativeButton(R.string.claudhar_homebrew_not_now, null)
            .show()
    }

    /** Installs [apps] one after the other behind a progress dialog. UI thread. */
    private fun install(activity: AppCompatActivity, apps: List<App>, installed: () -> Unit) {
        if (apps.isEmpty()) {
            return
        }
        val binding = DialogProgressBarBinding.inflate(activity.layoutInflater)
        binding.progressBar.isIndeterminate = true
        binding.progressText.textAlignment = View.TEXT_ALIGNMENT_VIEW_START
        val context = activity.applicationContext
        val job = activity.lifecycleScope.launch(start = CoroutineStart.LAZY) {
            val failed = ArrayList<String>()
            for (app in apps) {
                val name = activity.getString(app.title)
                binding.progressText.text =
                    activity.getString(R.string.claudhar_homebrew_installing, name)
                try {
                    withContext(Dispatchers.IO) { install(context, app) }
                } catch (e: CancellationException) {
                    throw e
                } catch (e: Exception) {
                    Log.error("[Homebrew] ${app.repository} was not installed: $e")
                    failed.add("$name: ${e.message ?: e.javaClass.simpleName}")
                }
            }
            // The menu finds installed programs itself; the app's library needs a new look
            HomeMenu.scanFirst = true
            if (failed.size < apps.size) {
                Toast.makeText(context, R.string.claudhar_homebrew_done, Toast.LENGTH_LONG).show()
            }
            // Nimbus is for Pretendo Network, which does not work with some settings
            val nimbus = activity.getString(App.NIMBUS.title)
            val changes = if (App.NIMBUS in apps && failed.none { it.startsWith(nimbus) }) {
                Pretendo.applySettings(activity)
            } else {
                ""
            }
            val done = {
                if (failed.size < apps.size) {
                    tellChanges(activity, changes, installed)
                }
            }
            if (failed.isEmpty()) {
                done()
                return@launch
            }
            MaterialAlertDialogBuilder(activity)
                .setTitle(R.string.claudhar_homebrew_failed)
                .setMessage(failed.joinToString("\n\n"))
                .setPositiveButton(android.R.string.ok, null)
                .setOnDismissListener { done() }
                .show()
        }
        val dialog = MaterialAlertDialogBuilder(activity)
            .setTitle(R.string.claudhar_homebrew)
            .setView(binding.root)
            .setCancelable(false)
            .setNegativeButton(android.R.string.cancel) { _, _ -> job.cancel() }
            .show()
        job.invokeOnCompletion { activity.runOnUiThread { dialog.dismiss() } }
        job.start()
    }

    /** Tells which settings were changed for Pretendo, if any, and calls [next]. UI thread. */
    private fun tellChanges(activity: AppCompatActivity, changes: String, next: () -> Unit) {
        if (changes.isEmpty()) {
            next()
            return
        }
        MaterialAlertDialogBuilder(activity)
            .setTitle(R.string.claudhar_pretendo_settings)
            .setMessage(activity.getString(R.string.claudhar_pretendo_settings_set, changes))
            .setPositiveButton(android.R.string.ok, null)
            .setOnDismissListener { next() }
            .show()
    }

    /** Downloads and installs [app]'s newest release. Throws with a reason. IO thread. */
    private suspend fun install(context: Context, app: App) {
        val release = newest(app)
        val folder = File(context.cacheDir, "homebrew")
        folder.deleteRecursively()
        try {
            val files = File(folder, "files").apply { mkdirs() }
            val download = File(folder, "download")
            fetch(release, download)
            if (app.file.pattern.endsWith("zip")) {
                unpack(download, files)
            } else {
                download.renameTo(File(files, "program.cia"))
            }
            currentCoroutineContext().ensureActive()
            val (programs, others) = files.walkTopDown().filter { it.isFile }
                .partition { it.extension.equals("cia", ignoreCase = true) }
            if (programs.isEmpty()) {
                throw IOException(context.getString(R.string.claudhar_homebrew_no_program))
            }
            // The SD card's folders of a release; other files in it, such as a readme, stay out
            for (file in others) {
                val names = file.relativeTo(files).invariantSeparatorsPath.split('/')
                val top = names.dropLast(1).indexOfFirst { it in SD_FOLDERS }
                if (top < 0) {
                    continue
                }
                val path = names.drop(top).joinToString("/")
                if (!NativeLibrary.homebrewCopyToSd("!" + file.path, path)) {
                    throw IOException(context.getString(R.string.claudhar_homebrew_no_copy, path))
                }
            }
            for (program in programs) {
                val status = NativeLibrary.homebrewInstall("!" + program.path)
                if (status != 0) {
                    throw IOException(
                        context.getString(R.string.claudhar_homebrew_not_installed, status)
                    )
                }
            }
        } finally {
            folder.deleteRecursively()
        }
        PreferenceManager.getDefaultSharedPreferences(context).edit()
            .putString(PREF_VERSION + app.name, release.version).apply()
        Log.info("[Homebrew] ${app.repository} ${release.version} installed")
    }

    private val SD_FOLDERS = setOf("3ds", "luma")

    /** The newest full release of [app] and its file to install. IO thread. */
    private fun newest(app: App): Release {
        val connection = open("https://api.github.com/repos/${app.repository}/releases/latest")
        val json = try {
            connection.setRequestProperty("Accept", "application/vnd.github+json")
            check(connection)
            JSONObject(connection.inputStream.bufferedReader().use { it.readText() })
        } finally {
            connection.disconnect()
        }
        val assets = json.getJSONArray("assets")
        val asset = (0 until assets.length()).map { assets.getJSONObject(it) }
            .firstOrNull { app.file.matches(it.getString("name")) }
            ?: throw IOException("the newest release has no file of the expected name")
        return Release(
            json.getString("tag_name"),
            asset.getString("browser_download_url"),
            asset.getLong("size"),
            // (GitHub has none for files uploaded before the middle of 2025)
            if (asset.isNull("digest")) "" else asset.optString("digest")
        )
    }

    /** Downloads [release] into [target] and checks its size and, where told, its SHA-256. */
    private suspend fun fetch(release: Release, target: File) {
        if (!release.url.startsWith("https://github.com/") || release.size > MAX_BYTES) {
            throw IOException("the release's file is not one Claudhar installs")
        }
        val digest = MessageDigest.getInstance("SHA-256")
        val connection = open(release.url)
        var done = 0L
        try {
            check(connection)
            connection.inputStream.use { input ->
                target.outputStream().use { output ->
                    val buffer = ByteArray(1 shl 16)
                    while (true) {
                        currentCoroutineContext().ensureActive()
                        val count = input.read(buffer)
                        if (count < 0) {
                            break
                        }
                        done += count
                        if (done > MAX_BYTES) {
                            break
                        }
                        output.write(buffer, 0, count)
                        digest.update(buffer, 0, count)
                    }
                }
            }
        } finally {
            connection.disconnect()
        }
        val hash = "sha256:" + digest.digest().joinToString("") { "%02x".format(it) }
        if (done != release.size || (release.hash.isNotEmpty() && release.hash != hash)) {
            throw IOException("the download is not the release's file")
        }
    }

    /** Unpacks [zip] into [folder], and nothing outside it whatever the names in the zip. */
    private fun unpack(zip: File, folder: File) {
        val root = folder.canonicalPath + File.separator
        var left = MAX_BYTES
        ZipFile(zip).use { archive ->
            for (entry in archive.entries()) {
                val file = File(folder, entry.name).canonicalFile
                if (entry.isDirectory) {
                    continue
                }
                left -= entry.size
                if (!file.path.startsWith(root) || left < 0) {
                    throw IOException("the release has a file out of place: ${entry.name}")
                }
                file.parentFile?.mkdirs()
                archive.getInputStream(entry).use { input ->
                    file.outputStream().use { input.copyTo(it) }
                }
            }
        }
    }

    private fun open(url: String): HttpURLConnection =
        (URL(url).openConnection() as HttpURLConnection).apply {
            connectTimeout = TIMEOUT_MS
            readTimeout = TIMEOUT_MS
            setRequestProperty("User-Agent", "Claudhar")
        }

    private fun check(connection: HttpURLConnection) {
        if (connection.responseCode != HttpURLConnection.HTTP_OK) {
            throw IOException("GitHub answered ${connection.responseCode}")
        }
    }
}
