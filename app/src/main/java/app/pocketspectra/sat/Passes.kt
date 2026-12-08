// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.sat

import app.pocketspectra.i18n.N
import app.pocketspectra.i18n.tr
import kotlin.math.asin
import kotlin.math.atan2
import kotlin.math.cos
import kotlin.math.sin
import kotlin.math.sqrt

/** Ground station (geodetic, degrees / metres). */
data class Observer(val latDeg: Double, val lonDeg: Double, val altM: Double = 0.0)

/** Where to look: azimuth/elevation in degrees, range in km, range rate in km/s (positive = receding). */
data class LookAngle(val azimuth: Double, val elevation: Double, val rangeKm: Double, val rangeRate: Double) {
    /** Doppler shift in Hz for a downlink frequency. */
    fun doppler(freqHz: Long): Double = -rangeRate / 299_792.458 * freqHz
}

/** One pass over the observer: rise, culmination and set time, maximum elevation and direction. */
data class Pass(
    val aos: Long,              // rise (ms)
    val los: Long,              // set (ms)
    val tca: Long,              // highest point (ms)
    val maxElevation: Double,
    val aosAzimuth: Double,
    val losAzimuth: Double,
) {
    val durationSec: Long get() = (los - aos) / 1000
}

/** Look angles of a satellite from an observer (TEME -> ECEF via GMST, WGS-84 observer). */
fun lookAngle(sgp: Sgp4, obs: Observer, millis: Long): LookAngle {
    val s = sgp.at(millis)
    val theta = gmst(julianDayOf(millis))
    val ct = cos(theta); val st = sin(theta)
    // satellite in earth-fixed frame
    val x = ct * s[0] + st * s[1]
    val y = -st * s[0] + ct * s[1]
    val z = s[2]
    // earth rotation removed from velocity (omega x r)
    val we = 7.292115e-5
    val vx = ct * s[3] + st * s[4] + we * y
    val vy = -st * s[3] + ct * s[4] - we * x
    val vz = s[5]
    // observer in earth-fixed frame
    val a = 6378.137
    val f = 1 / 298.257223563
    val lat = Math.toRadians(obs.latDeg)
    val lon = Math.toRadians(obs.lonDeg)
    val e2 = f * (2 - f)
    val n = a / sqrt(1 - e2 * sin(lat) * sin(lat))
    val h = obs.altM / 1000.0
    val ox = (n + h) * cos(lat) * cos(lon)
    val oy = (n + h) * cos(lat) * sin(lon)
    val oz = (n * (1 - e2) + h) * sin(lat)
    val rx = x - ox; val ry = y - oy; val rz = z - oz
    // to local south-east-zenith
    val sl = sin(lat); val cl = cos(lat); val so = sin(lon); val co = cos(lon)
    val south = sl * co * rx + sl * so * ry - cl * rz
    val east = -so * rx + co * ry
    val zen = cl * co * rx + cl * so * ry + sl * rz
    val range = sqrt(rx * rx + ry * ry + rz * rz)
    val el = Math.toDegrees(asin(zen / range))
    var az = Math.toDegrees(atan2(east, -south))
    if (az < 0) az += 360.0
    val rate = (rx * vx + ry * vy + rz * vz) / range
    return LookAngle(az, el, range, rate)
}

/**
 * Passes above [minElevation] between [from] and [from] + [hours]. Coarse 30 s scan for horizon
 * crossings, refined to the second by bisection.
 */
fun findPasses(tle: Tle, obs: Observer, from: Long, hours: Int = 36, minElevation: Double = 0.0): List<Pass> {
    val sgp = Sgp4(tle)
    val step = 30_000L
    val end = from + hours * 3_600_000L
    val out = mutableListOf<Pass>()
    // elevation at time t; passes are found by stepping 30 s and refining each horizon crossing
    fun el(t: Long) = lookAngle(sgp, obs, t).elevation
    fun crossing(a: Long, b: Long, rising: Boolean): Long {
        var lo = a; var hi = b
        while (hi - lo > 1000) {
            val mid = (lo + hi) / 2
            if ((el(mid) > 0) == rising) hi = mid else lo = mid
        }
        return hi
    }
    var t = from
    var prev = el(t)
    var aos: Long? = if (prev > 0) from else null
    while (t < end) {
        val t2 = t + step
        val e2 = el(t2)
        if (prev <= 0 && e2 > 0) aos = crossing(t, t2, true)
        val rise = aos
        if (prev > 0 && e2 <= 0 && rise != null) {
            val los = crossing(t, t2, false)
            // highest point: golden search would be overkill, 5 s sampling is fine
            var tca: Long = rise
            var maxEl = -90.0
            var s: Long = rise
            while (s <= los) {
                val e = el(s)
                if (e > maxEl) { maxEl = e; tca = s }
                s += 5_000
            }
            if (maxEl >= minElevation) {
                out += Pass(rise, los, tca, maxEl, lookAngle(sgp, obs, rise).azimuth, lookAngle(sgp, obs, los).azimuth)
            }
            aos = null
        }
        prev = e2
        t = t2
    }
    return out
}

/** Sky track of a pass (az, el) every [stepSec] seconds, for the polar plot. */
fun skyTrack(tle: Tle, obs: Observer, pass: Pass, stepSec: Int = 15): List<LookAngle> {
    val sgp = Sgp4(tle)
    val out = mutableListOf<LookAngle>()
    var t = pass.aos
    while (t <= pass.los) {
        out += lookAngle(sgp, obs, t)
        t += stepSec * 1000L
    }
    return out
}

private val COMPASS = listOf(
    N("N||Himmelsrichtung"), N("NO||Himmelsrichtung"), N("O||Himmelsrichtung"), N("SO||Himmelsrichtung"),
    N("S||Himmelsrichtung"), N("SW||Himmelsrichtung"), N("W||Himmelsrichtung"), N("NW||Himmelsrichtung"),
)

/** Compass direction (N, NO, O, ... in German; translated) for an azimuth in degrees. */
fun compass(deg: Double): String = tr(COMPASS[(((deg % 360) + 360) % 360 / 45.0 + 0.5).toInt() % 8])

/** Position as "47.400° N, 8.500° O": the hemisphere letter instead of the sign. */
fun formatPosition(latDeg: Double, lonDeg: Double, locale: java.util.Locale): String = String.format(
    locale, "%.3f° %s, %.3f° %s",
    kotlin.math.abs(latDeg), compass(if (latDeg < 0) 180.0 else 0.0),
    kotlin.math.abs(lonDeg), compass(if (lonDeg < 0) 270.0 else 90.0),
)

/** A typed coordinate: point or comma, optional minus (also the typographic one); null when not within ±[limit]. */
fun parseCoordinate(s: String, limit: Double): Double? =
    s.trim().replace(',', '.').replace('\u2212', '-').toDoubleOrNull()?.takeIf { it.isFinite() && kotlin.math.abs(it) <= limit }

/** "47.4" <-> "-47.4": the sign button beside the fields, for keyboards without a minus key. */
fun flipSign(s: String): String = s.trim().let { if (it.startsWith('-') || it.startsWith('\u2212')) it.drop(1) else "-$it" }

