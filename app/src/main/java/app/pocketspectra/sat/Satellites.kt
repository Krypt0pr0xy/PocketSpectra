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
 * Orbital elements: bundled in the app (assets/tle.txt), replaced by a fresh download from
 * CelesTrak when online (at most once every 12 h). Offline the stored ones are used; predictions
 * slowly get less accurate (roughly a few seconds per day of age).
 */
class SatelliteStore(private val ctx: Context, private val scope: CoroutineScope) {
    private val file = File(ctx.filesDir, "tle.txt")
    private val _tles = MutableStateFlow(load())
    val tles: StateFlow<Map<Int, Tle>> = _tles
    private val _syncing = MutableStateFlow(false)
    val syncing: StateFlow<Boolean> = _syncing
    private val _lastSync = MutableStateFlow(if (file.exists()) file.lastModified() else 0L)
    val lastSync: StateFlow<Long> = _lastSync

    /** Stored elements (last download) or the bundled ones. */
    private fun load(): Map<Int, Tle> {
        val text = runCatching { if (file.exists()) file.readText() else null }.getOrNull()
            ?: ctx.assets.open("tle.txt").bufferedReader().readText()
        return Tle.parseAll(text).associateBy { it.catalog }
    }

    /** Age of the oldest element set in days (shown to the user). */
    fun ageDays(now: Long = System.currentTimeMillis()): Double =
        _tles.value.values.maxOfOrNull { it.ageDays(now) } ?: 999.0

    /** Downloads fresh elements if online and the stored ones are older than [maxAgeHours]. */
    fun syncIfNeeded(force: Boolean = false, maxAgeHours: Int = 12) {
        if (_syncing.value) return
        val stale = System.currentTimeMillis() - _lastSync.value > maxAgeHours * 3_600_000L
        if (!force && !stale) return
        if (!isOnline(ctx)) return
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
                    file.writeText(merged.values.joinToString("\n") { "${it.name}\n${it.line1}\n${it.line2}" } + "\n")
                    _tles.value = merged
                    _lastSync.value = System.currentTimeMillis()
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
