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

    /** After Stop the aircraft do not stay "just heard": they age on the list and leave it as during reception. */
    @Test fun aircraftFadeAfterStop() {
        val before = app.pocketspectra.sdr.Engine.impl
        app.pocketspectra.sdr.Engine.impl = app.pocketspectra.sdr.FakeEngine().api
        val scope = kotlinx.coroutines.CoroutineScope(kotlinx.coroutines.Dispatchers.Default)
        try {
            val r = AdsbRunner(androidx.test.core.app.ApplicationProvider.getApplicationContext(), scope)
            var now = 1_000_000L
            r.clock = { now }
            r.fadeMs = 20
            r.parse(JSONObject("""{"aircraft":[{"hex":"3c6444","flight":"DLH123","seen":0.5,"messages":10}]}"""))
            r.stop()
            fun waitFor(what: String, ok: () -> Boolean) {
                val end = System.currentTimeMillis() + 3_000
                while (!ok() && System.currentTimeMillis() < end) Thread.sleep(10)
                assertEquals(what, true, ok())
            }
            waitFor("still listed") { r.aircraft.value.singleOrNull()?.callsign == "DLH123" }
            assertEquals(false, r.aircraft.value.single().stale)
            now += 2 * 60_000
            waitFor("shown as last heard two minutes ago") { r.aircraft.value.singleOrNull()?.let { it.stale && it.seenSec > 119 } == true }
            now += 9 * 60_000
            waitFor("gone after ten minutes") { r.aircraft.value.isEmpty() }
        } finally {
            kotlinx.coroutines.runBlocking { scope.coroutineContext[kotlinx.coroutines.Job]?.let { it.cancel(); it.join() } }
            app.pocketspectra.sdr.Engine.impl = before
        }
    }

    /** An aircraft that dump1090 forgets stays 10 min with its last call sign and position, then goes. */
    @Test fun aircraftStayAfterTheyFade() {
        val m = app.pocketspectra.sdr.AircraftMemory()
        val full = plane(null).copy(callsign = "SWR123", altitudeFt = 35000, lat = 47.4, lon = 8.5, seenSec = 0.5, seenPosSec = 0.5)
        m.update(listOf(full), 1_000_000, null)
        // dump1090 already dropped call sign and position, then the aircraft itself
        val partial = m.update(listOf(plane(null).copy(seenSec = 1.0)), 1_030_000, null).single()
        assertEquals("SWR123", partial.callsign)
        assertEquals(47.4, partial.lat!!, 0.0)
        assertEquals(false, partial.stale)
        val quiet = m.update(emptyList(), 1_030_000 + 5 * 60_000, null).single()
        assertEquals(true, quiet.stale)
        assertEquals(35000, quiet.altitudeFt)
        assertEquals(301.0, quiet.seenSec, 0.5)
        assertEquals(emptyList<Any>(), m.update(emptyList(), 1_030_000 + 11 * 60_000, null))
    }

    /**
     * The memory is used from the caller of AdsbRunner.start() and from the polling thread at the
     * same time: no ConcurrentModificationException, nothing lost.
     */
    @Test fun aircraftMemoryFromTwoThreads() {
        val m = app.pocketspectra.sdr.AircraftMemory()
        val failed = java.util.concurrent.atomic.AtomicReference<Throwable>()
        val threads = (0 until 2).map { t ->
            Thread {
                try {
                    repeat(2_000) { i ->
                        val fresh = (0 until 20).map { plane(null).copy(hex = "%02x%04x".format(t, (i * 20 + it) % 300), seenSec = 0.0) }
                        // aircraft come and go: each round also drops what is older than KEEP_MS
                        m.update(fresh, 1_000_000L + i * 1_000L, null)
                        m.update(emptyList(), 1_000_000L + i * 1_000L, null)
                    }
                } catch (e: Throwable) {
                    failed.compareAndSet(null, e)
                }
            }.apply { start() }
        }
        threads.forEach { it.join() }
        failed.get()?.let { throw AssertionError("concurrent update failed", it) }
        assertEquals(600, m.update(emptyList(), 1_000_000L + 1_999 * 1_000L, null).size)
    }
}
