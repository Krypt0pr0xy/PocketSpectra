// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.sat

import app.pocketspectra.i18n.N
import app.pocketspectra.i18n.tr

import app.pocketspectra.data.countOf

import android.content.Context
import app.pocketspectra.AppLog
import app.pocketspectra.data.isOnline
import java.io.File
import java.net.HttpURLConnection
import java.net.URL
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.launch

/** How a satellite transmits pictures and which receiver the app uses for it. */
enum class SatMode(val label: String, private val descriptionDe: String) {
    APT("APT", N("analoges Wetterbild (NOAA)")),
    LRPT("LRPT", N("digitales Wetterbild (Meteor)")),
    FM("FM", N("Sprechfunk / SSTV")),
    ;

    val description: String get() = tr(descriptionDe)
}

/** A satellite the app knows how to receive. */
data class SatInfo(
    val catalog: Int,
    val name: String,
    val freqHz: Long,
    val mode: SatMode,
    val weather: Boolean,
    val noteDe: String = "",   // e.g. operational status
    val active: Boolean = true,
) {
    val note: String get() = if (noteDe.isEmpty()) "" else tr(noteDe)
}

/** Satellites shown in the pass list with their downlink frequency. */
val SATELLITES = listOf(
    SatInfo(57166, "Meteor-M2-3", 137_100_000, SatMode.LRPT, true),
    SatInfo(59051, "Meteor-M2-4", 137_900_000, SatMode.LRPT, true),
    SatInfo(33591, "NOAA 19", 137_100_000, SatMode.APT, true, N("seit 13.08.2025 abgeschaltet"), active = false),
    SatInfo(25338, "NOAA 15", 137_620_000, SatMode.APT, true, N("seit 19.08.2025 abgeschaltet"), active = false),
    SatInfo(28654, "NOAA 18", 137_912_500, SatMode.APT, true, N("seit 06.06.2025 abgeschaltet"), active = false),
    SatInfo(25544, "ISS", 145_800_000, SatMode.FM, false, N("SSTV-Aktionen und Sprechfunk")),
)

/**
 * Orbital elements: bundled in the app (assets/tle.txt), with the last download from CelesTrak
 * laid over them. Fresh ones are fetched when the satellite screen is opened and the stored ones
 * are older than 12 h, or on its "Abgleichen" button; never at app start. Offline the stored ones
 * are used; predictions slowly get less accurate (roughly a few seconds per day of age).
 */
class SatelliteStore(private val ctx: Context, private val scope: CoroutineScope) {
    private val file = File(ctx.filesDir, "tle.txt")
    private val _tles = MutableStateFlow(load())
    val tles: StateFlow<Map<Int, Tle>> = _tles
    private val _syncing = MutableStateFlow(false)
    val syncing: StateFlow<Boolean> = _syncing
    private val _lastSync = MutableStateFlow(if (file.exists()) file.lastModified() else 0L)
    val lastSync: StateFlow<Long> = _lastSync

    /** Bundled elements with the stored ones (last download) laid over them. */
    private fun load(): Map<Int, Tle> = mergeTles(
        ctx.assets.open("tle.txt").bufferedReader().use { it.readText() },
        runCatching { if (file.exists()) file.readText() else null }.getOrNull(),
    )

    /** Age of the oldest element set in days (shown to the user). */
    fun ageDays(now: Long = System.currentTimeMillis()): Double =
        _tles.value.values.maxOfOrNull { it.ageDays(now) } ?: 999.0

    private var lastAttempt = 0L
    private val RETRY_MS = 2 * 3_600_000L

    /** Downloads fresh elements if online and the stored ones are older than [maxAgeHours] (one request per satellite). */
    fun syncIfNeeded(force: Boolean = false, maxAgeHours: Int = 12) {
        if (_syncing.value) return
        val now = System.currentTimeMillis()
        val stale = now - _lastSync.value > maxAgeHours * 3_600_000L
        if (!force && !stale) return
        // a download that brought nothing (rate limit, error page) is not repeated at every
        // opening of the screen: at most every 2 hours unless the user asks
        if (!force && now - lastAttempt < RETRY_MS) return
        if (!isOnline(ctx)) return
        lastAttempt = now
        _syncing.value = true
        scope.launch(Dispatchers.IO) {
            try {
                val sb = StringBuilder()
                for (s in SATELLITES) {
                    val text = get("https://celestrak.org/NORAD/elements/gp.php?CATNR=${s.catalog}&FORMAT=TLE") ?: continue
                    if (Tle.parseAll(text).isNotEmpty()) sb.append(text.trim()).append('\n')
                }
                val fresh = Tle.parseAll(sb.toString())
                if (fresh.isNotEmpty()) {
                    // keep old elements for satellites the download did not return
                    val merged = _tles.value + fresh.associateBy { it.catalog }
                    _tles.value = merged
                    // not stored (disk full): the elements are used from memory, the sync time stays
                    // old, so the first opening of the screen after the 2-hour gate downloads again
                    runCatching { writeAtomic(file, merged.values.joinToString("\n") { "${it.name}\n${it.line1}\n${it.line2}" } + "\n") }
                        .onSuccess { _lastSync.value = System.currentTimeMillis() }
                        .onFailure { AppLog.w("Bahndaten nicht gespeichert: ${it.message}") }
                    AppLog.i("Bahndaten aktualisiert: ${countOf(fresh.size, "Satellit", "Satelliten")}")
                }
            } finally {
                _syncing.value = false
            }
        }
    }

    /** Plain HTTP GET with short timeouts; null when offline or on error. */
    private fun get(url: String): String? = runCatching {
        val c = URL(url).openConnection() as HttpURLConnection
        c.connectTimeout = 10_000
        c.readTimeout = 10_000
        c.setRequestProperty("User-Agent", "PocketSpectra-Android")
        try {
            if (c.responseCode == 200) c.inputStream.bufferedReader().readText() else null
        } finally {
            c.disconnect()
        }
    }.onFailure { AppLog.w("Bahndaten nicht abrufbar: ${it.message}") }.getOrNull()
}

/**
 * The [bundled] elements with the [stored] ones laid over them; per satellite the newer epoch wins.
 * A satellite added in an app update has elements before the first download, a damaged or empty
 * stored file leaves the bundled set, and an update with newer bundled elements is not held back.
 */
internal fun mergeTles(bundled: String, stored: String?): Map<Int, Tle> {
    val out = Tle.parseAll(bundled).associateBy { it.catalog }.toMutableMap()
    for (t in Tle.parseAll(stored ?: "")) {
        if (t.epochJd >= (out[t.catalog]?.epochJd ?: 0.0)) out[t.catalog] = t
    }
    return out
}

/** Writes [text] to a file next to [file] and renames it: a kill during the write leaves the old file. */
internal fun writeAtomic(file: File, text: String) {
    val tmp = File(file.parentFile, file.name + ".tmp")
    tmp.writeText(text)
    if (!tmp.renameTo(file)) {
        tmp.delete()
        throw java.io.IOException("rename to ${file.name} failed")
    }
}
