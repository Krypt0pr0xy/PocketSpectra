// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.sdr

import app.pocketspectra.data.Demod
import org.junit.Assert.assertEquals
import org.junit.Test

/** What gain "Automatisch" runs per function: the table of [GainMode.auto] and the forced positions. */
class GainModeTest {
    private val stick = GainMode.STICK
    private val app = GainMode.APP

    /** The expected choice for every function outside the radio (the demodulator does not matter there). */
    private val expected = mapOf(
        Function.DAB to stick, Function.TETRA to stick, Function.TETRAPOL to stick, Function.P25 to stick,
        Function.WXSAT to stick, Function.LRPT to stick, Function.DIGIVOICE to stick, Function.SONDE to stick,
        Function.ADSB to app, Function.ISM to app, Function.AIS to app, Function.ACARS to app, Function.APRS to app,
        Function.VDL2 to app, Function.PAGER to app, Function.SSTV to app, Function.FAX to app, Function.RTTY to app,
        Function.FT8 to app, Function.DCF77 to app, Function.IDLE to app,
    )

    /** The radio: by demodulator. */
    private val radio = mapOf(
        Demod.WFM to stick, Demod.NFM to app, Demod.AM to app, Demod.SAM to app,
        Demod.USB to app, Demod.LSB to app, Demod.CW to app, Demod.DSB to app,
    )

    /** The table, pair by pair; a function or demodulator added without an expectation here fails. */
    @Test
    fun theTable() {
        assertEquals(Function.entries.toSet() - Function.RADIO, expected.keys)
        assertEquals(Demod.entries.toSet(), radio.keys)
        for ((f, m) in expected) for (d in Demod.entries) assertEquals("$f $d", m, GainMode.auto(f, d))
        for ((d, m) in radio) assertEquals("RADIO $d", m, GainMode.auto(Function.RADIO, d))
    }

    /** "Stick" and "App" force one control everywhere, "Automatisch" follows the table; a tuner without AGC always gets the app. */
    @Test
    fun forcing() {
        for (f in Function.entries) for (d in Demod.entries) {
            assertEquals(stick, GainMode.effective(GainMode.STICK, f, d))
            assertEquals(app, GainMode.effective(GainMode.APP, f, d))
            assertEquals(GainMode.auto(f, d), GainMode.effective(GainMode.AUTO, f, d))
            for (m in GainMode.entries) assertEquals(app, GainMode.effective(m, f, d, stickAgc = false))
        }
    }

    /** FC0012 and FC2580 have no AGC in the bundled librtlsdr (their gain-mode call does nothing). */
    @Test
    fun tunersWithoutAgc() {
        for (t in listOf("R820T", "R828D", "E4000", "FC0013")) assertEquals(t, true, GainMode.stickAgc("Generic RTL2832U, Tuner $t"))
        for (t in listOf("FC0012", "FC2580")) assertEquals(t, false, GainMode.stickAgc("Generic RTL2832U, Tuner $t"))
        assertEquals(true, GainMode.stickAgc("rtl_tcp 10.0.0.2:1234, Tuner R820T"))
    }

    /** Stored names; anything unknown (nothing stored yet) is "Automatisch". */
    @Test
    fun parse() {
        for (m in GainMode.entries) assertEquals(m, GainMode.parse(m.name))
        assertEquals(GainMode.AUTO, GainMode.parse(null))
        assertEquals(GainMode.AUTO, GainMode.parse("SOMETHING"))
    }
}
