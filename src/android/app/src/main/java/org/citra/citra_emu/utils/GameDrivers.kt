// Copyright 2026 Claudhar Project
// Licensed under GPLv3 or any later version
// Refer to the LICENSE.txt file included.

package org.citra.citra_emu.utils

import android.content.Context
import android.net.Uri
import android.os.Build
import android.os.Handler
import android.os.Looper
import android.widget.Toast
import androidx.appcompat.app.AppCompatActivity
import androidx.documentfile.provider.DocumentFile
import androidx.lifecycle.lifecycleScope
import com.google.android.material.dialog.MaterialAlertDialogBuilder
import java.io.BufferedInputStream
import java.io.File
import java.io.IOException
import java.io.InputStream
import java.io.OutputStream
import java.security.MessageDigest
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import org.citra.citra_emu.CitraApplication
import org.citra.citra_emu.R
import org.ini4j.Wini

/**
 * Claudhar: the GPU driver each game uses. RF loads one driver, the one picked in the GPU Driver
 * Manager, for every game. A game can instead use the system driver, the app's own or another
 * driver from the gpu_drivers folder. The choice is kept in config/drivers.ini in the user
 * folder, one section per title ID, next to the per-game settings, and applies when the game
 * next starts: [prepare] loads the driver just before the game boots. A chosen driver is
 * unpacked once into a private folder named after the SHA-256 of its zip, so the Driver
 * Manager's installation is never touched and a zip replaced under the same name cannot change
 * an unpacked driver. Ported from Claudhar 0.1.x (08c714a1a), first adapted from the owner's
 * Uberhar build. The Quick Settings page also picks the global driver here ([showGlobalPicker]).
 */
object GameDrivers {
    /** The choice for the system driver. */
    const val SYSTEM = "system"

    /** The choice for the driver the app comes with; any other is a zip in gpu_drivers. */
    const val BUILT_IN = "built-in"

    private const val CONFIG_DIR = "config"
    private const val FILE_NAME = "drivers.ini"
    private const val UNPACKED_DIR = "gpu_driver_games"
    private const val KEPT_UNPACKED = 8
    private const val MAX_ZIP_BYTES = 128L * 1024 * 1024

    /** A game's driver: [archive] is [SYSTEM], [BUILT_IN] or a zip, [name] what is shown. */
    data class Choice(val archive: String, val name: String)

    /** The driver chosen for [gameId], or null when it uses the global one. Any thread. */
    fun load(gameId: String): Choice? {
        val ini = read()
        val archive = ini.get(gameId, "archive")?.takeIf { it.isNotBlank() } ?: return null
        return Choice(archive, ini.get(gameId, "name") ?: archive)
    }

    /** Saves [choice] for [gameId]; null returns the game to the global driver. Any thread. */
    fun save(gameId: String, choice: Choice?): Boolean {
        val ini = read()
        if (choice == null) {
            ini.remove(gameId)
        } else {
            ini.put(gameId, "archive", choice.archive)
            ini.put(gameId, "name", choice.name)
        }
        return write(ini)
    }

    /** Forgets every game's choice, as resetting all settings does. Any thread. */
    fun clear() {
        runCatching { write(Wini()) }
    }

    /** What the settings show for [gameId]'s driver, or the global one without [gameId]. */
    fun label(context: Context, gameId: String?): String {
        val global = globalName(context)
        return if (gameId == null) {
            global
        } else {
            load(gameId)?.name ?: context.getString(R.string.game_gpu_driver_global, global)
        }
    }

    /**
     * Lets the user pick [gameId]'s driver: the global one, the system driver, the app's own or
     * a zip in gpu_drivers. Saves the pick and calls [changed]. Main thread.
     */
    fun showPicker(activity: AppCompatActivity, gameId: String, changed: () -> Unit) {
        activity.lifecycleScope.launch {
            val choices = listChoices(activity)
            val labels = listOf(
                activity.getString(R.string.game_gpu_driver_global, globalName(activity))
            ) + choices.map { it.second.name }
            val saved = load(gameId)
            val selected = if (saved == null) {
                0
            } else {
                val index = choices.indexOfFirst { it.second.archive == saved.archive }
                if (index < 0) -1 else index + 1
            }
            MaterialAlertDialogBuilder(activity)
                .setTitle(R.string.game_gpu_driver)
                .setSingleChoiceItems(labels.toTypedArray(), selected) { dialog, index ->
                    val choice = if (index == 0) null else choices[index - 1].second
                    if (!save(gameId, choice)) {
                        Toast.makeText(
                            activity,
                            R.string.game_gpu_driver_save_failed,
                            Toast.LENGTH_LONG
                        ).show()
                    }
                    changed()
                    dialog.dismiss()
                }
                .setNegativeButton(android.R.string.cancel, null)
                .show()
        }
    }

    /**
     * Lets the user pick the global driver from the same list, and installs it as the GPU
     * Driver Manager does (RF's DriverViewModel.onCloseDriverManager). Calls [changed] once it
     * is in. Main thread.
     */
    fun showGlobalPicker(activity: AppCompatActivity, changed: () -> Unit) {
        activity.lifecycleScope.launch {
            val choices = listChoices(activity)
            val current = choices.indexOfFirst { GpuDriverHelper.isCurrentDriver(it.first) }
            MaterialAlertDialogBuilder(activity)
                .setTitle(R.string.game_gpu_driver)
                .setSingleChoiceItems(
                    choices.map { it.second.name }.toTypedArray(),
                    current
                ) { dialog, index ->
                    dialog.dismiss()
                    if (index == current) {
                        return@setSingleChoiceItems
                    }
                    val driver = choices[index].first
                    activity.lifecycleScope.launch {
                        withContext(Dispatchers.IO) {
                            val uri = driver.first
                            when (uri) {
                                GpuDriverHelper.SYSTEM_DRIVER ->
                                    GpuDriverHelper.installSystemDriver()
                                GpuDriverHelper.BUILT_IN_DRIVER ->
                                    GpuDriverHelper.installBuiltInDriver()
                                else -> {
                                    val installed = GpuDriverHelper.installCustomDriverPartial(uri)
                                    if (!installed) {
                                        GpuDriverHelper.installDefaultDriver()
                                    }
                                }
                            }
                        }
                        changed()
                    }
                }
                .setNegativeButton(android.R.string.cancel, null)
                .show()
        }
    }

    /**
     * Loads the driver chosen for [gameId], or the global driver for a game without a choice
     * or whose driver cannot be loaded. Called on the emulation thread just before the game
     * boots; does nothing when the right driver is loaded already, so games that use the global
     * driver start as before. A game still closing, as when a shortcut starts another, is
     * waited for, as the boot waits for it anyway.
     */
    @Synchronized
    fun prepare(gameId: String?) {
        val choice = gameId?.let { load(it) }
        val outcome = when (choice?.archive) {
            null -> GpuDriverHelper.loadGlobalDriver(waitForGame = true)
            SYSTEM -> GpuDriverHelper.loadDriver(null, null, waitForGame = true)
            BUILT_IN -> GpuDriverHelper.builtInDriverData?.let {
                GpuDriverHelper.loadDriver(
                    GpuDriverHelper.nativeLibraryPath,
                    it.libraryName,
                    waitForGame = true
                )
            } ?: 0
            else -> try {
                val (directory, library) = unpack(choice.archive)
                GpuDriverHelper.loadDriver(directory, library, waitForGame = true)
            } catch (e: Exception) {
                Log.warning("[GameDrivers] ${choice.name} for $gameId not usable: ${e.message}")
                0
            }
        }
        // A driver of its own that did not load gives the system driver (1) or nothing (0).
        if (choice != null && choice.archive != SYSTEM && outcome != 2) {
            val fallback = GpuDriverHelper.loadGlobalDriver(waitForGame = true)
            Handler(Looper.getMainLooper()).post {
                val context = CitraApplication.appContext
                Toast.makeText(
                    context,
                    context.getString(R.string.game_gpu_driver_failed, globalName(context)),
                    Toast.LENGTH_LONG
                ).show()
            }
            Log.warning("[GameDrivers] $gameId: chosen driver failed, global driver gave $fallback")
        }
        Log.info(
            "[GameDrivers] $gameId: driver ${choice?.name ?: "global"}, " +
                "loaded ${if (outcome == 2) "custom" else if (outcome == 1) "system" else "none"}"
        )
    }

    /**
     * The drivers there are, as the GPU Driver Manager lists them, each with the choice a game
     * saves for it. Reading each zip's metadata goes through the user folder, so off the UI.
     */
    private suspend fun listChoices(
        context: Context
    ): List<Pair<Pair<Uri, GpuDriverMetadata>, Choice>> = withContext(Dispatchers.IO) {
        runCatching { GpuDriverHelper.getDrivers() }.getOrDefault(mutableListOf()).map {
            val (uri, metadata) = it
            val choice = when (uri) {
                GpuDriverHelper.SYSTEM_DRIVER ->
                    Choice(SYSTEM, context.getString(R.string.system_gpu_driver))
                GpuDriverHelper.BUILT_IN_DRIVER -> Choice(BUILT_IN, metadata.name ?: BUILT_IN)
                else -> {
                    val file = FileUtil.getFilename(uri)
                    Choice(file, metadata.name ?: file)
                }
            }
            Pair(it, choice)
        }
    }

    /** The global driver's name, as the Driver Manager shows it. */
    private fun globalName(context: Context): String =
        GpuDriverHelper.currentDriverData.name ?: context.getString(R.string.system_gpu_driver)

    /**
     * Unpacks the zip [archive] from gpu_drivers into its own folder, once, and returns that
     * folder and the driver library's file name. The zip is hashed from a private copy, so the
     * files unpacked are exactly the ones hashed. Emulation thread.
     */
    private fun unpack(archive: String): Pair<String, String> {
        val context = CitraApplication.appContext
        val zip = GpuDriverHelper.driverStoragePath.findFile(archive)?.takeIf { it.isFile }
            ?: throw IOException("$archive is no longer in gpu_drivers")
        val root = File(context.filesDir, UNPACKED_DIR)
        if (!root.isDirectory && !root.mkdirs()) throw IOException("cannot create $root")
        val copy = File.createTempFile("driver-", ".zip", context.cacheDir)
        try {
            val digest = MessageDigest.getInstance("SHA-256")
            var total = 0L
            context.contentResolver.openInputStream(zip.uri)!!.use { input ->
                copy.outputStream().use { output ->
                    val buffer = ByteArray(64 * 1024)
                    var count = input.read(buffer)
                    while (count >= 0) {
                        total += count
                        if (total > MAX_ZIP_BYTES) throw IOException("$archive is over 128 MiB")
                        digest.update(buffer, 0, count)
                        output.write(buffer, 0, count)
                        count = input.read(buffer)
                    }
                }
            }
            val folder = File(root, digest.digest().joinToString("") { "%02x".format(it) })
            if (!folder.isDirectory) {
                val staging = File(root, "${folder.name}.partial")
                staging.deleteRecursively()
                try {
                    val stream = BufferedInputStream(copy.inputStream())
                    FileUtil.unzipToInternalStorage(stream, staging)
                    if (!staging.renameTo(folder)) throw IOException("cannot unpack $archive")
                } finally {
                    staging.deleteRecursively()
                }
            }
            val metadata = GpuDriverMetadata(File(folder, "meta.json"))
            if (metadata.minApi > Build.VERSION.SDK_INT) {
                throw IOException("$archive needs Android API ${metadata.minApi}")
            }
            val library = metadata.libraryName
                ?.takeIf { it.isNotEmpty() && File(it).name == it && File(folder, it).isFile }
                ?: throw IOException("$archive has no driver library")
            folder.setLastModified(System.currentTimeMillis())
            prune(root, folder)
            return Pair(folder.canonicalPath + "/", library)
        } finally {
            copy.delete()
        }
    }

    /** Keeps the [KEPT_UNPACKED] most recently used unpacked drivers, [current] among them. */
    private fun prune(root: File, current: File) {
        root.listFiles()
            ?.filter { it.isDirectory && it != current && !it.name.endsWith(".partial") }
            ?.sortedByDescending { it.lastModified() }
            ?.drop(KEPT_UNPACKED - 1)
            ?.forEach { it.deleteRecursively() }
    }

    /**
     * Opens drivers.ini for reading, or null when there is none. The user folder is reached
     * directly where the app may (RF's userRootRawDir), else through its document tree.
     */
    private fun openInput(): InputStream? {
        DirectoryInitialization.userRootRawDir()?.let { root ->
            val file = File(File(root, CONFIG_DIR), FILE_NAME)
            return if (file.isFile) file.inputStream() else null
        }
        val uri = CitraApplication.documentsTree.getUri("/$CONFIG_DIR/$FILE_NAME")
        if (uri == Uri.EMPTY) return null
        return CitraApplication.appContext.contentResolver.openInputStream(uri)
    }

    /** Opens drivers.ini for writing it anew, creating it and the config folder as needed. */
    private fun openOutput(): OutputStream {
        DirectoryInitialization.userRootRawDir()?.let { root ->
            val directory = File(root, CONFIG_DIR)
            if (!directory.isDirectory && !directory.mkdirs()) {
                throw IOException("cannot create $directory")
            }
            return File(directory, FILE_NAME).outputStream()
        }
        val tree = CitraApplication.documentsTree
        tree.folderUriHelper("/$CONFIG_DIR", createIfNotExists = true)
            ?: throw IOException("no config folder")
        if (!tree.createFile("/$CONFIG_DIR", FILE_NAME)) throw IOException("cannot create file")
        val file = DocumentFile.fromSingleUri(
            CitraApplication.appContext,
            tree.getUri("/$CONFIG_DIR/$FILE_NAME")
        ) ?: throw IOException("cannot open $FILE_NAME")
        return CitraApplication.appContext.contentResolver.openOutputStream(file.uri, "wt")
            ?: throw IOException("cannot open $FILE_NAME")
    }

    /** The driver choices; empty when there are none yet or the file cannot be read. */
    private fun read(): Wini = try {
        openInput()?.use { Wini(it) } ?: Wini()
    } catch (e: Exception) {
        Log.error("[GameDrivers] Cannot read $FILE_NAME: ${e.message}")
        Wini()
    }

    private fun write(ini: Wini): Boolean = try {
        openOutput().use { ini.store(it) }
        true
    } catch (e: Exception) {
        Log.error("[GameDrivers] Cannot save $FILE_NAME: ${e.message}")
        false
    }
}
