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
    /** "RS41", "DFM09", "M10", "M20", ...; "DFM" while the model is not known yet */
    val type: String,
    /** empty while a DFM has not sent it yet (some seconds); at most one such entry exists */
    val serial: String,
    val frame: Int,
    val lat: Double?,
    val lon: Double?,
    val altM: Double?,
    val climb: Double?,
    val speed: Double?,       // horizontal
    val course: Int?,
    val sats: Int?,           // null = the type does not send it
    val batteryV: Float?,
    val lastSeen: Long,
    val frames: Int,
    val distanceKm: Double?,
    /** Rough landing point while descending: straight on with the current wind and sink rate. */
    val landing: Pair<Double, Double>? = null,
    val landingMin: Int? = null,
) {
    val descending: Boolean get() = (climb ?: 0.0) < -1.0
}

/** Types that are the same sonde before and after it has named itself: all Graw models start as "DFM". */
private fun family(type: String) = if (type.startsWith("DFM") || type == "PS15") "DFM" else type

/** Polls the native sonde decoders while the sonde function runs; keeps tracks per serial. */
class SondeRunner(private val scope: CoroutineScope) {
    private val _sondes = MutableStateFlow<List<Sonde>>(emptyList())
    val sondes: StateFlow<List<Sonde>> = _sondes
    private val _tracks = MutableStateFlow<Map<String, List<Pair<Double, Double>>>>(emptyMap())
    val tracks: StateFlow<Map<String, List<Pair<Double, Double>>>> = _tracks
    var home: Pair<Double, Double>? = null
        private set
    private var job: Job? = null
    /** called with every poll (Radio watches which type is heard) */
    var onPoll: () -> Unit = {}

    /** Starts polling the native decoders; [home] is used for distances. */
    fun start(home: Pair<Double, Double>?) {
        stop()
        this.home = home
        Engine.setSondeDecoder(true)
        job = scope.launch {
            while (isActive) {
                pollRound("Sonden") {
                    Engine.sondePoll().lineSequence().filter { it.isNotBlank() }.forEach { handle(it) }
                    onPoll()
                }
                delay(500)
            }
        }
    }

    /** Stops polling. */
    fun stop() {
        job?.cancel()
        job = null
        if (Engine.loaded) Engine.setSondeDecoder(false)
    }

    /** Forgets all sondes. */
    fun clear() {
        _sondes.value = emptyList()
        _tracks.value = emptyMap()
    }

    /**
     * The receiver moved to another frequency: a sonde that has not named itself yet is dropped,
     * its frames must not be given to the next sonde.
     */
    fun retuned() {
        if (_sondes.value.none { it.serial.isEmpty() }) return
        _sondes.value = _sondes.value.filter { it.serial.isNotEmpty() }
        _tracks.value = _tracks.value - ""
    }

    /**
     * One line from the engine: type|serial|frame|lat|lon|alt|vE|vN|vU|sats|battery|hasPos.
     * Frames without a serial (DFM, first seconds) are kept in one entry without serial; the first
     * frame of that family with a serial takes the entry over, with its track and frame count.
     */
    internal fun handle(line: String) {
        val p = line.split('|')
        if (p.size < 12) return
        val type = p[0]
        val serial = p[1]
        val hasPos = p[11] == "1"
        val unnamed = if (serial.isEmpty()) null else _sondes.value.firstOrNull { it.serial.isEmpty() && family(it.type) == family(type) }
        val known = _sondes.value.firstOrNull { it.serial == serial }
        val old = known ?: unnamed
        val lat = if (hasPos) p[3].toDoubleOrNull() else old?.lat
        val lon = if (hasPos) p[4].toDoubleOrNull() else old?.lon
        val alt = if (hasPos) p[5].toDoubleOrNull() else old?.altM
        val vE = p[6].toDoubleOrNull() ?: 0.0
        val vN = p[7].toDoubleOrNull() ?: 0.0
        val vU = if (hasPos) p[8].toDoubleOrNull() else old?.climb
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
            type, serial, p[2].toIntOrNull() ?: -1, lat, lon, alt, vU, speed, course, p[9].toIntOrNull() ?: old?.sats,
            p[10].toFloatOrNull() ?: old?.batteryV, System.currentTimeMillis(), (known?.frames ?: 0) + (unnamed?.frames ?: 0) + 1,
            if (lat != null && lon != null) home?.let { AprsParser.distKm(it.first, it.second, lat, lon) } else null,
            landing ?: old?.landing.takeIf { old?.descending == true }, landingMin ?: old?.landingMin,
        )
        val list = (listOf(s) + _sondes.value.filter { it.serial != serial && it !== unnamed }).take(50)
        _sondes.value = list
        var t = _tracks.value
        // the track flown before the serial was known goes to the sonde
        if (unnamed != null) t = (t - "").let { rest -> t[""]?.let { rest + (serial to (rest[serial].orEmpty() + it).takeLast(4000)) } ?: rest }
        if (hasPos && lat != null && lon != null) {
            val list = t[serial].orEmpty()
            if (list.lastOrNull() != (lat to lon)) t = t + (serial to (list + (lat to lon)).takeLast(4000))
        }
        // a sonde that left the list takes its track with it
        if (t.keys.any { k -> list.none { it.serial == k } }) t = t.filterKeys { k -> list.any { it.serial == k } }
        if (t != _tracks.value) _tracks.value = t
    }
}
