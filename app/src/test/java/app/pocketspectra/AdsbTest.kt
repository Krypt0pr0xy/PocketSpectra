// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra

import app.pocketspectra.sdr.AdsbRunner
import org.json.JSONObject
import org.junit.Assert.assertEquals
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.annotation.Config

/** ADS-B: SNR from dump1090's stats.json (values from the test recording tests/data/adsb_modes1_2400k.cu8), emergency codes. */
@RunWith(RobolectricTestRunner::class)
@Config(sdk = [34], application = android.app.Application::class)
class AdsbTest {
    private fun plane(squawk: String?) = app.pocketspectra.sdr.Aircraft("3c6444", null, null, false, null, null, null, squawk, null, null, 1.0, null, null, 1, null)

    @Test fun emergencyCodes() {
        app.pocketspectra.i18n.I18n.setForTest("de", emptyMap())
        assertEquals("Entführung", plane("7500").emergency)
        assertEquals("Funkausfall", plane("7600").emergency)
        assertEquals("Notfall", plane("7700").emergency)
        assertEquals(null, plane("1000").emergency)
        assertEquals(null, plane(null).emergency)
    }

    @Test fun latestMinute() {
        val o = JSONObject("""{"latest":{"local":{"modes":33869,"signal":-8.7,"noise":-27.3}},"last1min":{"local":{"modes":0}}}""")
        assertEquals(-8.7 to -27.3, AdsbRunner.signalNoise(o))
    }

    /** right after the minute change "latest" has no messages yet: the last full minute counts */
    @Test fun lastMinuteAfterReset() {
        val o = JSONObject("""{"latest":{"local":{"modes":0}},"last1min":{"local":{"signal":-12.0,"noise":-30.5}}}""")
        assertEquals(-12.0 to -30.5, AdsbRunner.signalNoise(o))
    }

    @Test fun snrValue() {
        assertEquals(18.6, AdsbRunner.snrOf(-8.7, -27.3)!!, 1e-9)
        assertEquals(0.0, AdsbRunner.snrOf(null, -30.0)!!, 0.0)  // no aircraft: only noise
        assertEquals(null, AdsbRunner.snrOf(null, null))
    }

    @Test fun nothingYet() {
        assertEquals(null to null, AdsbRunner.signalNoise(JSONObject("""{"latest":{"local":{"modes":0}}}""")))
    }
}
