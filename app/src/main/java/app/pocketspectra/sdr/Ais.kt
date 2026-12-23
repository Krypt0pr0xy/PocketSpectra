// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.sdr

import app.pocketspectra.i18n.tr

import app.pocketspectra.AppLog
import kotlin.math.asin
import kotlin.math.cos
import kotlin.math.pow
import kotlin.math.sin
import kotlin.math.sqrt
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Job
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.isActive
import kotlinx.coroutines.launch

/** A vessel (or base station / aid to navigation) known from AIS. */
data class Ship(
    val mmsi: Int,
    val name: String? = null,
    val callsign: String? = null,
    val imo: Int? = null,
    val shipType: Int? = null,
    val lat: Double? = null,
    val lon: Double? = null,
    val sogKn: Double? = null,
    val cogDeg: Double? = null,
    val headingDeg: Int? = null,
    val status: Int? = null,
    val destination: String? = null,
    val eta: String? = null,
    val draughtM: Double? = null,
    val lengthM: Int? = null,
    val widthM: Int? = null,
    val classB: Boolean = false,
    val kind: Kind = Kind.SHIP,
    val lastSeen: Long = 0,
    val messages: Int = 0,
    val levelDb: Float = 0f,
    val distanceKm: Double? = null,
) {
    /** Vessel, base station (type 4), aid to navigation (type 21), search-and-rescue aircraft (type 9 or MMSI 111…). */
    enum class Kind { SHIP, BASE, AID, SAR }

    val label get() = name?.takeIf { it.isNotBlank() } ?: callsign?.takeIf { it.isNotBlank() } ?: mmsi.toString()
}

/** One decoded AIS message: only the fields it carries are set. */
data class AisMessage(
    val type: Int,
    val mmsi: Int,
    val lat: Double? = null,
    val lon: Double? = null,
    val sogKn: Double? = null,
    val cogDeg: Double? = null,
    val headingDeg: Int? = null,
    val status: Int? = null,
    val name: String? = null,
    val callsign: String? = null,
    val imo: Int? = null,
    val shipType: Int? = null,
    val destination: String? = null,
    val eta: String? = null,
    val draughtM: Double? = null,
    val lengthM: Int? = null,
    val widthM: Int? = null,
)

/** Decoder for the AIS message types that matter for a ship map (ITU-R M.1371). */
object AisParser {
    /** Reads unsigned/signed bit fields and 6-bit ASCII text from an AIS payload (MSB first). */
    private class Bits(private val b: ByteArray) {
        val size = b.size * 8
        /** Unsigned field of [len] bits from bit [start]. */
        fun u(start: Int, len: Int): Long {
            var v = 0L
            for (i in start until start + len) {
                if (i >= size) return v shl (start + len - i)  // short message: the missing bits are zeros
                v = (v shl 1) or ((b[i / 8].toInt() shr (7 - i % 8)) and 1).toLong()
            }
            return v
        }
        /** Signed (two's complement) field. */
        fun s(start: Int, len: Int): Long {
            val v = u(start, len)
            return if (v and (1L shl (len - 1)) != 0L) v - (1L shl len) else v
        }
        /** 6-bit ASCII text of [chars] characters, cleaned up; null if empty. */
        fun text(start: Int, chars: Int): String? {
            val sb = StringBuilder()
            for (k in 0 until chars) {
                if (start + 6 * k + 6 > size) break
                val c = u(start + 6 * k, 6).toInt()
                sb.append(if (c < 32) (c + 64).toChar() else c.toChar())
            }
            return sb.toString().substringBefore('@').trim().ifEmpty { null }
        }
    }

    // Value conversions; AIS marks "not available" with out-of-range values (e.g. 181° longitude).
    private fun lon(v: Long) = (v / 600000.0).takeIf { it in -180.0..180.0 }
    private fun lat(v: Long) = (v / 600000.0).takeIf { it in -90.0..90.0 }
    private fun sog(v: Long) = if (v >= 1023) null else v / 10.0
    private fun cog(v: Long) = if (v >= 3600) null else v / 10.0
    private fun hdg(v: Long) = if (v >= 360) null else v.toInt()

    /** Decodes position reports (1-3, 18, 19, 27 long range), base station (4), static data (5, 24), SAR aircraft (9) and AtoN (21). */
    fun parse(bytes: ByteArray): AisMessage? {
        if (bytes.size < 5) return null
        val b = Bits(bytes)
        val type = b.u(0, 6).toInt()
        val mmsi = b.u(8, 30).toInt()
        return when (type) {
            1, 2, 3 -> if (b.size < 149) null else AisMessage(
                type, mmsi, lat = lat(b.s(89, 27)), lon = lon(b.s(61, 28)), sogKn = sog(b.u(50, 10)),
                cogDeg = cog(b.u(116, 12)), headingDeg = hdg(b.u(128, 9)), status = b.u(38, 4).toInt(),
            )
            4 -> if (b.size < 134) null else AisMessage(type, mmsi, lat = lat(b.s(107, 27)), lon = lon(b.s(79, 28)))
            5 -> if (b.size < 420) null else {
                // hour 24 and minute 60 mean "not available": then the day alone
                val timed = b.u(283, 5) < 24 && b.u(288, 6) < 60
                val eta = String.format(
                    app.pocketspectra.i18n.I18n.locale, if (timed) "%02d.%02d. %02d:%02d" else "%02d.%02d.",
                    b.u(278, 5), b.u(274, 4), b.u(283, 5), b.u(288, 6),
                ).takeIf { b.u(274, 4) in 1..12 && b.u(278, 5) in 1..31 }
                AisMessage(
                    type, mmsi, imo = b.u(40, 30).toInt().takeIf { it > 0 }, callsign = b.text(70, 7), name = b.text(112, 20),
                    shipType = b.u(232, 8).toInt(), lengthM = (b.u(240, 9) + b.u(249, 9)).toInt().takeIf { it > 0 },
                    widthM = (b.u(258, 6) + b.u(264, 6)).toInt().takeIf { it > 0 }, eta = eta,
                    draughtM = (b.u(294, 8) / 10.0).takeIf { it > 0 }, destination = b.text(302, 20),
                )
            }
            // search-and-rescue aircraft: speed in whole knots (1023 = not available), no heading
            9 -> if (b.size < 128) null else AisMessage(
                type, mmsi, lat = lat(b.s(89, 27)), lon = lon(b.s(61, 28)), sogKn = b.u(50, 10).toDouble().takeIf { it < 1023 },
                cogDeg = cog(b.u(116, 12)),
            )
            18 -> if (b.size < 133) null else AisMessage(
                type, mmsi, lat = lat(b.s(85, 27)), lon = lon(b.s(57, 28)), sogKn = sog(b.u(46, 10)),
                cogDeg = cog(b.u(112, 12)), headingDeg = hdg(b.u(124, 9)),
            )
            19 -> if (b.size < 300) null else AisMessage(
                type, mmsi, lat = lat(b.s(85, 27)), lon = lon(b.s(57, 28)), sogKn = sog(b.u(46, 10)),
                cogDeg = cog(b.u(112, 12)), headingDeg = hdg(b.u(124, 9)), name = b.text(143, 20), shipType = b.u(263, 8).toInt(),
                lengthM = (b.u(271, 9) + b.u(280, 9)).toInt().takeIf { it > 0 }, widthM = (b.u(289, 6) + b.u(295, 6)).toInt().takeIf { it > 0 },
            )
            21 -> if (b.size < 219) null else AisMessage(type, mmsi, name = b.text(43, 20), lat = lat(b.s(192, 27)), lon = lon(b.s(164, 28)))
            24 -> when (b.u(38, 2)) {  // part number: 0 = A (name), 1 = B (type, call sign, size), 2/3 not defined
                0L -> AisMessage(type, mmsi, name = b.text(40, 20))
                1L -> AisMessage(
                type, mmsi, shipType = b.u(40, 8).toInt(), callsign = b.text(90, 7),
                lengthM = (b.u(132, 9) + b.u(141, 9)).toInt().takeIf { it > 0 }, widthM = (b.u(150, 6) + b.u(156, 6)).toInt().takeIf { it > 0 },
                )
                else -> AisMessage(type, mmsi)
            }
            27 -> if (b.size < 96) null else AisMessage(
                type, mmsi, status = b.u(40, 4).toInt(),
                lon = (b.s(44, 18) / 600.0).takeIf { it in -180.0..180.0 }, lat = (b.s(62, 17) / 600.0).takeIf { it in -90.0..90.0 },
                sogKn = b.u(79, 6).toDouble().takeIf { it < 63 }, cogDeg = b.u(85, 9).toDouble().takeIf { it < 360 },
            )
            else -> AisMessage(type, mmsi)
        }
    }

    /** German name for the AIS ship type code. */
    fun shipTypeName(t: Int?): String? = when (t) {
        null, 0 -> null
        30 -> tr("Fischereifahrzeug")
        31, 32, 52 -> tr("Schlepper")
        33 -> tr("Baggerschiff")
        34 -> tr("Taucherschiff")
        35 -> tr("Militär")
        36 -> tr("Segelboot")
        37 -> tr("Sportboot")
        50 -> tr("Lotsenboot")
        51 -> tr("Such- und Rettungsschiff")
        53 -> tr("Hafenschlepper")
        54 -> tr("Umweltschutz")
        55 -> tr("Behördenschiff")
        58 -> tr("Sanitätsschiff")
        in 20..29 -> tr("Bodeneffektfahrzeug")
        in 40..49 -> tr("Schnellfähre")
        in 60..69 -> tr("Passagierschiff")
        in 70..79 -> tr("Frachtschiff")
        in 80..89 -> tr("Tanker")
        in 90..99 -> tr("Sonstiges Schiff")
        else -> null
    }

    /** German name for the navigational status (under way, at anchor, moored, ...). */
    fun statusName(s: Int?): String? = when (s) {
        0 -> tr("unter Maschine")
        1 -> tr("vor Anker")
        2 -> tr("manövrierunfähig")
        3 -> tr("eingeschränkt manövrierfähig")
        4 -> tr("tiefgangbehindert")
        5 -> tr("festgemacht")
        6 -> tr("auf Grund gelaufen")
        7 -> tr("beim Fischen")
        8 -> tr("segelnd")
        14 -> tr("NOTFALL (AIS-SART)")
        else -> null
    }

    /** Flag state from the first three digits of the MMSI (MID), common ones only. */
    fun country(mmsi: Int): String? {
        val s = mmsi.toString()
        val mid = when {
            s.length != 9 -> return null
            s.startsWith("00") -> return tr("Küstenstation")
            s.startsWith("99") -> s.substring(2, 5)
            s.startsWith("98") || s.startsWith("97") -> s.substring(2, 5)
            else -> s.substring(0, 3)
        }.toIntOrNull() ?: return null
        return when (mid) {
            211, 218 -> tr("Deutschland"); 244, 245, 246 -> tr("Niederlande"); 205 -> tr("Belgien"); 219, 220 -> tr("Dänemark")
            265, 266 -> tr("Schweden"); 257, 258, 259 -> tr("Norwegen"); 230 -> tr("Finnland"); 276 -> tr("Estland"); 275 -> tr("Lettland")
            277 -> tr("Litauen"); 261 -> tr("Polen"); 273 -> tr("Russland"); 226, 227, 228 -> tr("Frankreich"); 232, 233, 234, 235 -> tr("Großbritannien")
            250 -> tr("Irland"); 224, 225 -> tr("Spanien"); 263 -> tr("Portugal"); 255 -> tr("Madeira"); 247 -> tr("Italien"); 238 -> tr("Kroatien")
            237, 239, 240, 241 -> tr("Griechenland"); 271 -> tr("Türkei"); 209, 210, 212 -> tr("Zypern"); 215, 229, 248, 249, 256 -> tr("Malta")
            203 -> tr("Österreich"); 269 -> tr("Schweiz"); 270 -> tr("Tschechien"); 236 -> tr("Gibraltar")
            636 -> tr("Liberia"); 538 -> tr("Marshallinseln"); in 351..357, in 370..373 -> tr("Panama"); 477 -> tr("Hongkong")
            in 563..566 -> tr("Singapur"); 308, 309, 311 -> tr("Bahamas"); 305 -> tr("Antigua und Barbuda"); 314 -> tr("Barbados")
            in 412..414 -> tr("China"); 431, 432 -> tr("Japan"); 440, 441 -> tr("Südkorea"); 303, 338, in 366..369 -> "USA"; 316 -> tr("Kanada")
            else -> null
        }
    }
}

/** Collects ships from the native AIS receiver while the AIS function runs. */
class AisRunner(private val scope: CoroutineScope) {
    private val _ships = MutableStateFlow<List<Ship>>(emptyList())
    val ships: StateFlow<List<Ship>> = _ships
    private val _tracks = MutableStateFlow<Map<String, List<Pair<Double, Double>>>>(emptyMap())
    val tracks: StateFlow<Map<String, List<Pair<Double, Double>>>> = _tracks
    private val _rate = MutableStateFlow(0)   // messages in the last minute
    val rate: StateFlow<Int> = _rate
    private val map = HashMap<Int, Ship>()
    private val trackMap = HashMap<Int, ArrayList<Pair<Double, Double>>>()
    private val times = ArrayDeque<Long>()
    private var job: Job? = null
    var home: Pair<Double, Double>? = null
        private set

    /** Starts polling the native AIS receiver; [home] is used for the distance to each ship. */
    fun start(home: Pair<Double, Double>?) {
        this.home = home
        job?.cancel()
        job = scope.launch {
            while (isActive) {
                pollRound("AIS") { poll() }
                delay(400)
            }
        }
        AppLog.i("AIS-Empfang gestartet")
    }

    /** Stops polling; the ship list is kept. */
    fun stop() {
        job?.cancel()
        job = null
    }

    /** Reads the frame records from Engine.aisPoll() (layout in jni.cpp). */
    @Synchronized  // clear() comes from the main thread while this iterates the map
    private fun poll() {
        val raw = Engine.aisPoll()
        var i = 0
        val now = System.currentTimeMillis()
        var changed = false
        while (i + 4 <= raw.size) {
            val level = raw[i + 1].toFloat()
            val len = (raw[i + 2].toInt() and 0xFF) or ((raw[i + 3].toInt() and 0xFF) shl 8)
            if (i + 4 + len > raw.size) break
            val payload = raw.copyOfRange(i + 4, i + 4 + len)
            i += 4 + len
            val m = AisParser.parse(payload) ?: continue
            if (m.mmsi <= 0) continue
            apply(m, level, now)
            times.addLast(now)
            changed = true
        }
        while (times.isNotEmpty() && now - times.first() > 60_000) times.removeFirst()
        // ships disappear after 20 minutes without a message
        val gone = map.values.filter { now - it.lastSeen > 20 * 60_000 }.map { it.mmsi }
        if (gone.isNotEmpty()) {
            gone.forEach { map.remove(it); trackMap.remove(it) }
            changed = true
        }
        if (changed) publish()
        _rate.value = times.size
    }

    /** Merges one message into the ship it belongs to (position and static data come separately). */
    private fun apply(m: AisMessage, level: Float, now: Long) {
        val old = map[m.mmsi] ?: Ship(m.mmsi)
        val kind = when {
            m.type == 4 -> Ship.Kind.BASE
            m.type == 21 -> Ship.Kind.AID
            m.type == 9 || m.mmsi.toString().startsWith("111") -> Ship.Kind.SAR
            else -> old.kind
        }
        // a position is taken whole: a message with only one valid coordinate keeps the old pair
        val fresh = m.lat != null && m.lon != null
        val lat = if (fresh) m.lat else old.lat
        val lon = if (fresh) m.lon else old.lon
        val s = old.copy(
            name = m.name ?: old.name, callsign = m.callsign ?: old.callsign, imo = m.imo ?: old.imo,
            shipType = m.shipType?.takeIf { it > 0 } ?: old.shipType, lat = lat, lon = lon,
            sogKn = if (m.lat != null) m.sogKn else old.sogKn, cogDeg = if (m.lat != null) m.cogDeg else old.cogDeg,
            headingDeg = if (m.lat != null) m.headingDeg else old.headingDeg, status = m.status ?: old.status,
            destination = m.destination ?: old.destination, eta = m.eta ?: old.eta, draughtM = m.draughtM ?: old.draughtM,
            lengthM = m.lengthM ?: old.lengthM, widthM = m.widthM ?: old.widthM,
            classB = old.classB || m.type in listOf(18, 19, 24), kind = kind, lastSeen = now, messages = old.messages + 1,
            levelDb = level, distanceKm = if (lat != null && lon != null) home?.let { distKm(it.first, it.second, lat, lon) } else old.distanceKm,
        )
        map[m.mmsi] = s
        if (m.lat != null && m.lon != null) {
            val t = trackMap.getOrPut(m.mmsi) { ArrayList() }
            if (t.isEmpty() || t.last() != (m.lat to m.lon)) t.add(m.lat to m.lon)
            if (t.size > 200) t.removeAt(0)
        }
    }

    /** Publishes the ship list, most recently heard first. */
    private fun publish() {
        _ships.value = map.values.sortedWith(compareBy<Ship> { it.distanceKm ?: 1e9 }.thenBy { it.label })
        _tracks.value = trackMap.mapKeys { it.key.toString() }.mapValues { it.value.toList() }
    }

    /** Forgets all ships. */
    @Synchronized
    fun clear() {
        map.clear()
        trackMap.clear()
        publish()
    }

    /** Great-circle distance (haversine). */
    private fun distKm(la1: Double, lo1: Double, la2: Double, lo2: Double): Double {
        val r = Math.toRadians(1.0)
        val a = sin((la2 - la1) * r / 2).pow(2) + cos(la1 * r) * cos(la2 * r) * sin((lo2 - lo1) * r / 2).pow(2)
        return 2 * 6371.0 * asin(sqrt(a))
    }
}
