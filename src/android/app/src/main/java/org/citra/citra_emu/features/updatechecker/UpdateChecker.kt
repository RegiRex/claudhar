// Copyright 2026 Citra Emulator Project / Azahar Emulator Project
// Licensed under GPLv2 or any later version
// Refer to the license.txt file included.
// Modified by the Claudhar Project in 2026; changes are marked "Claudhar:".

package org.citra.citra_emu.features.updatechecker

import java.net.HttpURLConnection
import java.net.URL
import kotlin.time.Duration.Companion.seconds
import kotlinx.serialization.json.Json
import kotlinx.serialization.json.JsonArray
import kotlinx.serialization.json.booleanOrNull
import kotlinx.serialization.json.contentOrNull
import kotlinx.serialization.json.jsonObject
import kotlinx.serialization.json.jsonPrimitive
import org.citra.citra_emu.utils.Log

object UpdateChecker {

    private fun getResponse(urlString: String): String? {
        var connection: HttpURLConnection? = null
        try {
            val url = URL(urlString)
            connection = url.openConnection() as HttpURLConnection
            connection.requestMethod = "GET"
            connection.connectTimeout = 15.seconds.inWholeMilliseconds.toInt()
            connection.readTimeout = 15.seconds.inWholeMilliseconds.toInt()

            if (connection.responseCode == HttpURLConnection.HTTP_OK) {
                return connection.inputStream.bufferedReader().use { it.readText() }
            } else {
                Log.error(
                    "[UpdateChecker] Failed to get HTTP response with HTTP response code ${connection.responseCode}"
                )
                return null
            }
        } catch (e: Exception) {
            Log.error(
                "[UpdateChecker] Failed to get HTTP response with Kotlin exception:\n" +
                    "Type: $e\n" +
                    "Message: ${e.message}"
            )
            return null
        } finally {
            connection?.disconnect()
        }
    }

    /**
     * Claudhar: the numbers of a version `full.beta.alpha` (a missing third is 0), from a tag
     * such as 0.1.1 or 0.0.11-alpha, or null if it does not start with them. Any thread.
     */
    fun versionNumbers(version: String): List<Int>? {
        val match = Regex("^(\\d+)\\.(\\d+)(?:\\.(\\d+))?").find(version) ?: return null
        return match.groupValues.drop(1).map { it.toIntOrNull() ?: 0 }
    }

    /** Claudhar: whether version `a` is newer than `b`; false if either cannot be read. */
    fun isNewer(a: String, b: String): Boolean {
        val x = versionNumbers(a) ?: return false
        val y = versionNumbers(b) ?: return false
        for (i in x.indices) {
            if (x[i] != y[i]) {
                return x[i] > y[i]
            }
        }
        return false
    }

    /**
     * Claudhar: the tag of the newest published release, by version number, not by the order
     * GitHub lists tags in; prereleases count only with `includePrereleases`. Azahar asked
     * GitHub for its first tag or its "latest" release and offered whatever differed from the
     * running build, so an alpha newer than the latest beta was offered that older beta.
     * Called on a background thread; makes one request.
     */
    fun getLatestRelease(includePrereleases: Boolean): String? {
        val response =
            getResponse("https://api.github.com/repos/RegiRex/claudhar/releases?per_page=100")
        if (response.isNullOrEmpty()) {
            return null
        }
        return try {
            Json.decodeFromString<JsonArray>(response)
                .map { it.jsonObject }
                .filter {
                    it["draft"]?.jsonPrimitive?.booleanOrNull != true &&
                        (
                            includePrereleases ||
                                it["prerelease"]?.jsonPrimitive?.booleanOrNull != true
                            )
                }
                .mapNotNull { it["tag_name"]?.jsonPrimitive?.contentOrNull }
                .filter { versionNumbers(it) != null }
                .reduceOrNull { best, tag -> if (isNewer(tag, best)) tag else best }
        } catch (e: Exception) {
            Log.error("[UpdateChecker] JSON decode failed: $e")
            null
        }
    }
}
