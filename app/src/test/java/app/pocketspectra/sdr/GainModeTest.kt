// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.sdr

import app.pocketspectra.data.Demod
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNotEquals
import org.junit.Test

/** What gain "Automatisch" runs per function: the table of [GainMode.auto] and the forced positions. */
class GainModeTest {
    /** Every function and demodulator has a decided control (a new function without a decision does not compile: the `when` is exhaustive). */
    @Test
    fun everyFunctionHasADecision() {
        for (f in Function.entries) for (d in Demod.entries) assertNotEquals("$f $d", GainMode.AUTO, GainMode.auto(f, d))
    }

    /** The owner's rule: the stick for continuous signals, the app for AM and intermittent traffic; ADS-B stays with the app (see the table). */
    @Test
    fun theTable() {
        val stick = GainMode.STICK
        val app = GainMode.APP
        assertEquals(stick, GainMode.auto(Function.RADIO, Demod.WFM))
        for (d in listOf(Demod.NFM, Demod.AM, Demod.SAM, Demod.USB, Demod.LSB, Demod.CW, Demod.DSB)) assertEquals("$d", app, GainMode.auto(Function.RADIO, d))
        for (f in listOf(Function.DAB, Function.TETRA, Function.TETRAPOL, Function.P25, Function.WXSAT, Function.LRPT)) assertEquals("$f", stick, GainMode.auto(f, Demod.NFM))
        for (f in listOf(Function.ADSB, Function.DIGIVOICE, Function.ISM, Function.AIS, Function.ACARS, Function.APRS, Function.VDL2, Function.PAGER, Function.SONDE,
            Function.SSTV, Function.FAX, Function.RTTY, Function.FT8, Function.DCF77)) assertEquals("$f", app, GainMode.auto(f, Demod.NFM))
        // outside the radio the demodulator does not matter
        for (d in Demod.entries) assertEquals(stick, GainMode.auto(Function.DAB, d))
    }

    /** "Stick" and "App" force one control everywhere; "Automatisch" follows the table. */
    @Test
    fun forcing() {
        for (f in Function.entries) for (d in Demod.entries) {
            assertEquals(GainMode.STICK, GainMode.effective(GainMode.STICK, f, d))
            assertEquals(GainMode.APP, GainMode.effective(GainMode.APP, f, d))
            assertEquals(GainMode.auto(f, d), GainMode.effective(GainMode.AUTO, f, d))
        }
    }

    /** Stored names; anything unknown (nothing stored yet) is "Automatisch". */
    @Test
    fun parse() {
        for (m in GainMode.entries) assertEquals(m, GainMode.parse(m.name))
        assertEquals(GainMode.AUTO, GainMode.parse(null))
        assertEquals(GainMode.AUTO, GainMode.parse("SOMETHING"))
    }
}
