// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.sat

import kotlin.math.abs
import kotlin.math.atan2
import kotlin.math.cos
import kotlin.math.floor
import kotlin.math.pow
import kotlin.math.sin
import kotlin.math.sqrt

/** Two-line element set. */
class Tle(val name: String, val line1: String, val line2: String) {
    val catalog: Int = line1.substring(2, 7).trim().toInt()
    val epochJd: Double
    val bstar: Double
    val inclination: Double   // rad
    val raan: Double          // rad
    val eccentricity: Double
    val argPerigee: Double    // rad
    val meanAnomaly: Double   // rad
    val meanMotion: Double    // rad/min (Kozai)

    init {
        val yy = line1.substring(18, 20).trim().toInt()
        val year = if (yy < 57) 2000 + yy else 1900 + yy
        val days = line1.substring(20, 32).trim().toDouble()
        epochJd = julianDay(year, 1, 0, 0, 0, 0.0) + days
        bstar = expField(line1.substring(53, 61))
        val d2r = Math.PI / 180
        inclination = line2.substring(8, 16).trim().toDouble() * d2r
        raan = line2.substring(17, 25).trim().toDouble() * d2r
        eccentricity = ("0." + line2.substring(26, 33).trim()).toDouble()
        argPerigee = line2.substring(34, 42).trim().toDouble() * d2r
        meanAnomaly = line2.substring(43, 51).trim().toDouble() * d2r
        meanMotion = line2.substring(52, 63).trim().toDouble() * 2 * Math.PI / 1440.0
    }

    /** Age of the elements in days at the given time. */
    fun ageDays(millis: Long) = julianDayOf(millis) - epochJd

    companion object {
        /** "-11606-4" style field: mantissa with implied decimal point, exponent. */
        private fun expField(s: String): Double {
            val t = s.trim()
            if (t.isEmpty()) return 0.0
            val sign = if (t.startsWith("-")) -1.0 else 1.0
            val body = t.trimStart('-', '+')
            val expPos = body.indexOfAny(charArrayOf('-', '+'), 1)
            if (expPos < 0) return sign * ("0.$body").toDouble()
            val mant = ("0." + body.substring(0, expPos)).toDouble()
            val exp = body.substring(expPos).toInt()
            return sign * mant * 10.0.pow(exp)
        }

        /** Parses a text with 3-line (name + 2 lines) or 2-line entries. */
        /** The modulo-10 checksum in column 69: digits count their value, a minus counts 1. */
        fun checksumOk(line: String): Boolean {
            if (line.length < 69 || !line[68].isDigit()) return false
            val sum = line.take(68).sumOf { c -> if (c.isDigit()) c - '0' else if (c == '-') 1 else 0 }
            return sum % 10 == line[68] - '0'
        }

        /** Element sets in [text]; a pair of lines whose checksum fails (damaged download) is left out. */
        fun parseAll(text: String): List<Tle> {
            val lines = text.lines().map { it.trimEnd() }.filter { it.isNotEmpty() }
            val out = mutableListOf<Tle>()
            var i = 0
            while (i < lines.size) {
                if (lines[i].startsWith("1 ") && i + 1 < lines.size && lines[i + 1].startsWith("2 ")) {
                    if (checksumOk(lines[i]) && checksumOk(lines[i + 1])) runCatching { out += Tle("SAT ${lines[i].substring(2, 7).trim()}", lines[i], lines[i + 1]) }
                    i += 2
                } else if (i + 2 < lines.size && lines[i + 1].startsWith("1 ") && lines[i + 2].startsWith("2 ")) {
                    if (checksumOk(lines[i + 1]) && checksumOk(lines[i + 2])) runCatching { out += Tle(lines[i].trim(), lines[i + 1], lines[i + 2]) }
                    i += 3
                } else {
                    i++
                }
            }
            return out
        }
    }
}

/**
 * SGP4 orbit propagator (near-earth branch, WGS-72), following Vallado et al.,
 * "Revisiting Spacetrack Report #3" (AIAA 2006-6753). Adequate for low earth orbit satellites
 * (period < 225 min), which covers weather satellites and the ISS.
 * Output: position (km) and velocity (km/s) in the TEME frame.
 */
class Sgp4(private val tle: Tle) {
    private val e = tle.eccentricity
    private val io = tle.inclination
    private val bstar = tle.bstar
    private val argpo = tle.argPerigee
    private val nodeo = tle.raan
    private val mo = tle.meanAnomaly

    private val no: Double           // un-Kozai'd mean motion
    private val isimp: Boolean
    private val con41: Double; private val x1mth2: Double; private val x7thm1: Double
    private val cc1: Double; private val cc4: Double; private val cc5: Double
    private val d2: Double; private val d3: Double; private val d4: Double
    private val delmo: Double; private val eta: Double; private val sinmao: Double
    private val mdot: Double; private val argpdot: Double; private val nodedot: Double
    private val omgcof: Double; private val xmcof: Double; private val nodecf: Double
    private val t2cof: Double; private val t3cof: Double; private val t4cof: Double; private val t5cof: Double
    private val xlcof: Double; private val aycof: Double

    init {
        val ss = 78.0 / RE + 1.0
        val qzms2t = ((120.0 - 78.0) / RE).pow(4)
        val eccsq = e * e
        val omeosq = 1.0 - eccsq
        val rteosq = sqrt(omeosq)
        val cosio = cos(io)
        val cosio2 = cosio * cosio

        // un-Kozai the mean motion
        val ak = (XKE / tle.meanMotion).pow(2.0 / 3.0)
        val d1 = 0.75 * J2 * (3.0 * cosio2 - 1.0) / (rteosq * omeosq)
        var del = d1 / (ak * ak)
        val adel = ak * (1.0 - del * del - del * (1.0 / 3.0 + 134.0 * del * del / 81.0))
        del = d1 / (adel * adel)
        no = tle.meanMotion / (1.0 + del)

        val ao = (XKE / no).pow(2.0 / 3.0)
        val sinio = sin(io)
        val po = ao * omeosq
        val con42 = 1.0 - 5.0 * cosio2
        con41 = -con42 - cosio2 - cosio2
        val posq = po * po
        val rp = ao * (1.0 - e)
        isimp = rp < 220.0 / RE + 1.0

        var sfour = ss
        var qzms24 = qzms2t
        val perige = (rp - 1.0) * RE
        if (perige < 156.0) {
            sfour = perige - 78.0
            if (perige < 98.0) sfour = 20.0
            qzms24 = ((120.0 - sfour) / RE).pow(4)
            sfour = sfour / RE + 1.0
        }
        val pinvsq = 1.0 / posq
        val tsi = 1.0 / (ao - sfour)
        eta = ao * e * tsi
        val etasq = eta * eta
        val eeta = e * eta
        val psisq = abs(1.0 - etasq)
        val coef = qzms24 * tsi.pow(4)
        val coef1 = coef / psisq.pow(3.5)
        val cc2 = coef1 * no * (ao * (1.0 + 1.5 * etasq + eeta * (4.0 + etasq)) +
            0.375 * J2 * tsi / psisq * con41 * (8.0 + 3.0 * etasq * (8.0 + etasq)))
        cc1 = bstar * cc2
        val cc3 = if (e > 1.0e-4) -2.0 * coef * tsi * J3OJ2 * no * sinio / e else 0.0
        x1mth2 = 1.0 - cosio2
        cc4 = 2.0 * no * coef1 * ao * omeosq * (eta * (2.0 + 0.5 * etasq) + e * (0.5 + 2.0 * etasq) -
            J2 * tsi / (ao * psisq) * (-3.0 * con41 * (1.0 - 2.0 * eeta + etasq * (1.5 - 0.5 * eeta)) +
                0.75 * x1mth2 * (2.0 * etasq - eeta * (1.0 + etasq)) * cos(2.0 * argpo)))
        cc5 = 2.0 * coef1 * ao * omeosq * (1.0 + 2.75 * (etasq + eeta) + eeta * etasq)
        val cosio4 = cosio2 * cosio2
        val temp1 = 1.5 * J2 * pinvsq * no
        val temp2 = 0.5 * temp1 * J2 * pinvsq
        val temp3 = -0.46875 * J4 * pinvsq * pinvsq * no
        mdot = no + 0.5 * temp1 * rteosq * con41 + 0.0625 * temp2 * rteosq * (13.0 - 78.0 * cosio2 + 137.0 * cosio4)
        argpdot = -0.5 * temp1 * con42 + 0.0625 * temp2 * (7.0 - 114.0 * cosio2 + 395.0 * cosio4) +
            temp3 * (3.0 - 36.0 * cosio2 + 49.0 * cosio4)
        val xhdot1 = -temp1 * cosio
        nodedot = xhdot1 + (0.5 * temp2 * (4.0 - 19.0 * cosio2) + 2.0 * temp3 * (3.0 - 7.0 * cosio2)) * cosio
        omgcof = bstar * cc3 * cos(argpo)
        xmcof = if (e > 1.0e-4) -2.0 / 3.0 * coef * bstar / eeta else 0.0
        nodecf = 3.5 * omeosq * xhdot1 * cc1
        t2cof = 1.5 * cc1
        xlcof = if (abs(cosio + 1.0) > 1.5e-12) -0.25 * J3OJ2 * sinio * (3.0 + 5.0 * cosio) / (1.0 + cosio)
        else -0.25 * J3OJ2 * sinio * (3.0 + 5.0 * cosio) / 1.5e-12
        aycof = -0.5 * J3OJ2 * sinio
        delmo = (1.0 + eta * cos(mo)).pow(3)
        sinmao = sin(mo)
        x7thm1 = 7.0 * cosio2 - 1.0

        if (!isimp) {
            val cc1sq = cc1 * cc1
            d2 = 4.0 * ao * tsi * cc1sq
            val temp = d2 * tsi * cc1 / 3.0
            d3 = (17.0 * ao + sfour) * temp
            d4 = 0.5 * temp * ao * tsi * (221.0 * ao + 31.0 * sfour) * cc1
            t3cof = d2 + 2.0 * cc1sq
            t4cof = 0.25 * (3.0 * d3 + cc1 * (12.0 * d2 + 10.0 * cc1sq))
            t5cof = 0.2 * (3.0 * d4 + 12.0 * cc1 * d3 + 6.0 * d2 * d2 + 15.0 * cc1sq * (2.0 * d2 + cc1sq))
        } else {
            d2 = 0.0; d3 = 0.0; d4 = 0.0; t3cof = 0.0; t4cof = 0.0; t5cof = 0.0
        }
    }

    /** State at [tsince] minutes after the TLE epoch: doubleArrayOf(x, y, z, vx, vy, vz). */
    fun propagate(tsince: Double): DoubleArray {
        val t = tsince
        val xmdf = mo + mdot * t
        val argpdf = argpo + argpdot * t
        val nodedf = nodeo + nodedot * t
        var argpm = argpdf
        var mm = xmdf
        val t2 = t * t
        var nodem = nodedf + nodecf * t2
        var tempa = 1.0 - cc1 * t
        var tempe = bstar * cc4 * t
        var templ = t2cof * t2
        if (!isimp) {
            val delomg = omgcof * t
            val delm = xmcof * ((1.0 + eta * cos(xmdf)).pow(3) - delmo)
            val temp = delomg + delm
            mm = xmdf + temp
            argpm = argpdf - temp
            val t3 = t2 * t
            val t4 = t3 * t
            tempa = tempa - d2 * t2 - d3 * t3 - d4 * t4
            tempe += bstar * cc5 * (sin(mm) - sinmao)
            templ = templ + t3cof * t3 + t4 * (t4cof + t * t5cof)
        }
        var nm = no
        var em = e
        val inclm = io
        val am = (XKE / nm).pow(2.0 / 3.0) * tempa * tempa
        nm = XKE / am.pow(1.5)
        em -= tempe
        if (em < 1.0e-6) em = 1.0e-6
        mm += no * templ
        var xlm = mm + argpm + nodem
        nodem = mod2pi(nodem)
        argpm = mod2pi(argpm)
        xlm = mod2pi(xlm)
        mm = mod2pi(xlm - argpm - nodem)

        val sinip = sin(inclm)
        val cosip = cos(inclm)
        val axnl = em * cos(argpm)
        var temp = 1.0 / (am * (1.0 - em * em))
        val aynl = em * sin(argpm) + temp * aycof
        val xl = mm + argpm + nodem + temp * xlcof * axnl

        // Kepler's equation
        val u = mod2pi(xl - nodem)
        var eo1 = u
        var tem5 = 9999.9
        var ktr = 1
        var sineo1 = 0.0
        var coseo1 = 0.0
        while (abs(tem5) >= 1.0e-12 && ktr <= 10) {
            sineo1 = sin(eo1)
            coseo1 = cos(eo1)
            tem5 = 1.0 - coseo1 * axnl - sineo1 * aynl
            tem5 = (u - aynl * coseo1 + axnl * sineo1 - eo1) / tem5
            if (abs(tem5) >= 0.95) tem5 = if (tem5 > 0) 0.95 else -0.95
            eo1 += tem5
            ktr++
        }

        val ecose = axnl * coseo1 + aynl * sineo1
        val esine = axnl * sineo1 - aynl * coseo1
        val el2 = axnl * axnl + aynl * aynl
        val pl = am * (1.0 - el2)
        val rl = am * (1.0 - ecose)
        val rdotl = sqrt(am) * esine / rl
        val rvdotl = sqrt(pl) / rl
        val betal = sqrt(1.0 - el2)
        temp = esine / (1.0 + betal)
        val sinu = am / rl * (sineo1 - aynl - axnl * temp)
        val cosu = am / rl * (coseo1 - axnl + aynl * temp)
        var su = atan2(sinu, cosu)
        val sin2u = (cosu + cosu) * sinu
        val cos2u = 1.0 - 2.0 * sinu * sinu
        temp = 1.0 / pl
        val temp1 = 0.5 * J2 * temp
        val temp2 = temp1 * temp

        val mrt = rl * (1.0 - 1.5 * temp2 * betal * con41) + 0.5 * temp1 * x1mth2 * cos2u
        su -= 0.25 * temp2 * x7thm1 * sin2u
        val xnode = nodem + 1.5 * temp2 * cosip * sin2u
        val xinc = inclm + 1.5 * temp2 * cosip * sinip * cos2u
        val mvt = rdotl - nm * temp1 * x1mth2 * sin2u / XKE
        val rvdot = rvdotl + nm * temp1 * (x1mth2 * cos2u + 1.5 * con41) / XKE

        val sinsu = sin(su); val cossu = cos(su)
        val snod = sin(xnode); val cnod = cos(xnode)
        val sini = sin(xinc); val cosi = cos(xinc)
        val xmx = -snod * cosi
        val xmy = cnod * cosi
        val ux = xmx * sinsu + cnod * cossu
        val uy = xmy * sinsu + snod * cossu
        val uz = sini * sinsu
        val vx = xmx * cossu - cnod * sinsu
        val vy = xmy * cossu - snod * sinsu
        val vz = sini * cossu
        val vkms = RE * XKE / 60.0
        return doubleArrayOf(
            mrt * ux * RE, mrt * uy * RE, mrt * uz * RE,
            (mvt * ux + rvdot * vx) * vkms, (mvt * uy + rvdot * vy) * vkms, (mvt * uz + rvdot * vz) * vkms,
        )
    }

    /** State at a wall-clock time. */
    fun at(millis: Long): DoubleArray = propagate((julianDayOf(millis) - tle.epochJd) * 1440.0)

    companion object {
        // WGS-72 constants as used by SGP4
        const val RE = 6378.135
        const val MU = 398600.8
        val XKE = 60.0 / sqrt(RE * RE * RE / MU)
        const val J2 = 0.001082616
        const val J3 = -0.00000253881
        const val J4 = -0.00000165597
        const val J3OJ2 = J3 / J2

        private fun mod2pi(x: Double): Double {
            val r = x % (2 * Math.PI)
            return if (r < 0) r + 2 * Math.PI else r
        }
    }
}

/** Julian date for a UTC calendar time. */
fun julianDay(year: Int, mon: Int, day: Int, hr: Int, minute: Int, sec: Double): Double =
    367.0 * year - floor(7.0 * (year + floor((mon + 9) / 12.0)) * 0.25) + floor(275.0 * mon / 9.0) +
        day + 1721013.5 + ((sec / 60.0 + minute) / 60.0 + hr) / 24.0

/** Julian date for Unix milliseconds. */
fun julianDayOf(millis: Long): Double = millis / 86_400_000.0 + 2440587.5

/** Greenwich mean sidereal time (rad), IAU-82. */
fun gmst(jdUt1: Double): Double {
    val tut1 = (jdUt1 - 2451545.0) / 36525.0
    var temp = -6.2e-6 * tut1 * tut1 * tut1 + 0.093104 * tut1 * tut1 +
        (876600.0 * 3600 + 8640184.812866) * tut1 + 67310.54841
    temp = (temp * Math.PI / 180.0 / 240.0) % (2 * Math.PI)
    return if (temp < 0) temp + 2 * Math.PI else temp
}
