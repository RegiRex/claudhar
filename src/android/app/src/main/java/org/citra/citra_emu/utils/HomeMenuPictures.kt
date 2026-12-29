// Copyright 2026 Claudhar Project
// Licensed under GPLv3 or any later version
// Refer to the LICENSE.txt file included.

package org.citra.citra_emu.utils

import android.content.ContentValues
import android.content.Context
import android.os.Environment
import android.provider.MediaStore
import java.io.IOException
import org.citra.citra_emu.NativeLibrary

/**
 * The 3DS HOME Menu's screenshots (Y with up, down or right on the D-pad), which the console saves
 * on its SD card. Android's gallery does not look into Claudhar's folder, so each one is also put
 * among the device's own pictures, in Pictures/Claudhar.
 */
object HomeMenuPictures {
    private const val FOLDER = "Claudhar"

    /**
     * Copies the picture that the menu saved at [path], a file on the emulated SD card. Returns
     * whether it is among the device's pictures. IO thread.
     */
    fun copyToDevice(context: Context, path: String): Boolean {
        val picture = NativeLibrary.homeMenuReadPicture(path) ?: return false
        val resolver = context.contentResolver
        val values = ContentValues().apply {
            put(MediaStore.Images.Media.DISPLAY_NAME, "HOME Menu ${path.substringAfterLast('/')}")
            put(MediaStore.Images.Media.MIME_TYPE, "image/jpeg")
            put(
                MediaStore.Images.Media.RELATIVE_PATH,
                "${Environment.DIRECTORY_PICTURES}/$FOLDER"
            )
            put(MediaStore.Images.Media.IS_PENDING, 1)
        }
        val uri = resolver.insert(MediaStore.Images.Media.EXTERNAL_CONTENT_URI, values)
            ?: return false
        return try {
            resolver.openOutputStream(uri)?.use { it.write(picture) }
                ?: throw IOException("no stream")
            values.clear()
            values.put(MediaStore.Images.Media.IS_PENDING, 0)
            resolver.update(uri, values, null, null)
            Log.info("[HomeMenuPictures] $path copied, ${picture.size} bytes")
            true
        } catch (e: IOException) {
            resolver.delete(uri, null, null)
            Log.error("[HomeMenuPictures] $path was not copied: $e")
            false
        }
    }
}
