// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.sdr

import kotlin.math.atan2
import kotlin.math.cos
import kotlin.math.hypot
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Job
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.isActive
import kotlinx.coroutines.launch

/** One radiosonde with its latest values (heights in m, speeds in m/s). */
data class Sonde(
    val serial: String,
    val frame: Int,
    val lat: Double?,
    val lon: Double?,
    val altM: Double?,
    val climb: Double?,
    val speed: Double?,       // horizontal
    val course: Int?,
    val sats: Int,
    val batteryV: Float,
    val lastSeen: Long,
    val frames: Int,
    val distanceKm: Double?,
    /** Rough landing point while descending: straight on with the current wind and sink rate. */
    val landing: Pair<Double, Double>? = null,
    val landingMin: Int? = null,
) {
    val descending: Boolean get() = (climb ?: 0.0) < -1.0
}

/** Polls the native RS41 decoder while the sonde function runs; keeps tracks per serial. */
class SondeRunner(private val scope: CoroutineScope) {
    private val _sondes = MutableStateFlow<List<Sonde>>(emptyList())
    val sondes: StateFlow<List<Sonde>> = _sondes
    private val _tracks = MutableStateFlow<Map<String, List<Pair<Double, Double>>>>(emptyMap())
    val tracks: StateFlow<Map<String, List<Pair<Double, Double>>>> = _tracks
    var home: Pair<Double, Double>? = null
        private set
    private var job: Job? = null

    /** Starts polling the native RS41 decoder; [home] is used for distances. */
    fun start(home: Pair<Double, Double>?) {
        stop()
        this.home = home
        NativeSdr.setSondeDecoder(true)
        job = scope.launch {
            while (isActive) {
                NativeSdr.sondePoll().lineSequence().filter { it.isNotBlank() }.forEach { handle(it) }
                delay(500)
            }
        }
    }

    /** Stops polling. */
    fun stop() {
        job?.cancel()
        job = null
        if (NativeSdr.loaded) NativeSdr.setSondeDecoder(false)
    }

    /** Forgets all sondes. */
    fun clear() {
        _sondes.value = emptyList()
        _tracks.value = emptyMap()
    }

    /** One line from the engine: serial|frame|lat|lon|alt|vE|vN|vU|sats|battery|hasPos */
    internal fun handle(line: String) {
        val p = line.split('|')
        if (p.size < 11) return
        val serial = p[0]
        val hasPos = p[10] == "1"
        val old = _sondes.value.firstOrNull { it.serial == serial }
        val lat = if (hasPos) p[2].toDoubleOrNull() else old?.lat
        val lon = if (hasPos) p[3].toDoubleOrNull() else old?.lon
        val alt = if (hasPos) p[4].toDoubleOrNull() else old?.altM
        val vE = p[5].toDoubleOrNull() ?: 0.0
        val vN = p[6].toDoubleOrNull() ?: 0.0
        val vU = if (hasPos) p[7].toDoubleOrNull() else old?.climb
        val speed = if (hasPos) hypot(vE, vN) else old?.speed
        val course = if (hasPos && speed != null && speed > 0.5) ((Math.toDegrees(atan2(vE, vN)) + 360) % 360).toInt() else old?.course
        var landing: Pair<Double, Double>? = null
        var landingMin: Int? = null
        if (lat != null && lon != null && alt != null && vU != null && vU < -1.0 && hasPos) {
            val t = alt / -vU  // seconds to sea level, terrain ignored
            landing = lat + vN * t / 111_320.0 to lon + vE * t / (111_320.0 * cos(Math.toRadians(lat)))
            landingMin = (t / 60).toInt()
        }
        val s = Sonde(
            serial, p[1].toIntOrNull() ?: -1, lat, lon, alt, vU, speed, course, p[8].toIntOrNull() ?: 0,
            p[9].toFloatOrNull() ?: 0f, System.currentTimeMillis(), (old?.frames ?: 0) + 1,
            if (lat != null && lon != null) home?.let { AprsParser.distKm(it.first, it.second, lat, lon) } else null,
            landing ?: old?.landing.takeIf { old?.descending == true }, landingMin ?: old?.landingMin,
        )
        _sondes.value = (listOf(s) + _sondes.value.filter { it.serial != serial }).take(50)
        if (hasPos && lat != null && lon != null) {
            val t = _tracks.value
            val list = t[serial].orEmpty()
            if (list.lastOrNull() != (lat to lon)) _tracks.value = t + (serial to (list + (lat to lon)).takeLast(4000))
        }
    }
}
