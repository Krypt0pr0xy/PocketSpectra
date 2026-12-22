// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.sdr

import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

/**
 * NXDN records of the engine (jni.cpp digitalVoicePoll: N|… calls, Q|… control channel site) ->
 * call log and site; the two NXDN modes, their decoder rate, channel filter and raster.
 */
class NxdnRunnerTest {
    private var clock = 0L
    private fun runner(mode: VoiceMode = VoiceMode.NXDN48) = DigitalVoiceRunner(CoroutineScope(Dispatchers.Unconfined)).apply {
        clock = { this@NxdnRunnerTest.clock }
        freq = 438_200_000
        // start() would switch the native decoders: the mode is set directly
        DigitalVoiceRunner::class.java.getDeclaredField("mode").apply { isAccessible = true }.set(this, mode)
    }

    @Test fun modesRatesFiltersRasters() {
        assertEquals(2400, VoiceMode.NXDN48.nxdnBaud)
        assertEquals(4800, VoiceMode.NXDN96.nxdnBaud)
        assertEquals(0, VoiceMode.DMR.nxdnBaud)
        assertEquals(0, VoiceMode.DPMR.nxdnBaud)
        assertEquals(8_000 to 6_250, VoiceMode.NXDN48.filter to VoiceMode.NXDN48.raster)
        assertEquals(12_500 to 12_500, VoiceMode.NXDN96.filter to VoiceMode.NXDN96.raster)
        assertTrue(VoiceMode.NXDN48.speech && VoiceMode.NXDN96.speech)
        assertEquals(6_250, VoiceRange.default(VoiceMode.NXDN48, 430_000_000).raster)
        assertEquals(12_500, VoiceRange.default(VoiceMode.NXDN96, 430_000_000).raster)
    }

    @Test fun callWithIdsLater() {
        val r = runner()
        // voice first (late entry: nothing known yet), then the RAN, then VCALL of the SACCH superframe
        r.handle("N|V|-1|0|0|1|0|0", now = 1000)
        val c0 = r.calls.value.single()
        assertTrue(c0.running)
        assertEquals(VoiceMode.NXDN48, c0.mode)
        assertEquals(-1, c0.colorCode)
        assertEquals("", c0.source)
        assertEquals(438_200_000, c0.freq)
        r.handle("N|H|17|0|0|1|0|0", now = 1160)
        assertEquals(17, r.calls.value.single().colorCode)
        r.handle("N|H|17|4321|77|1|0|0", now = 1320)
        r.handle("N|E|17|4321|77|1|0|0", now = 4000)
        val c = r.calls.value.single()
        assertFalse(c.running)
        assertEquals("4321", c.source)
        assertEquals("77", c.target)
        assertTrue(c.group)
        assertEquals(17, c.colorCode)
        assertEquals(3, c.seconds)
        assertFalse(c.encrypted)
    }

    @Test fun individualEncryptedAndFullRate() {
        val r = runner(VoiceMode.NXDN96)
        r.handle("N|V|1|65000|3|0|1|0", now = 1000)
        val c = r.calls.value.single()
        assertEquals(VoiceMode.NXDN96, c.mode)
        assertFalse(c.group)
        assertTrue(c.encrypted)
        // a later record without the flag does not take it back
        r.handle("N|E|1|65000|3|0|0|0", now = 2000)
        assertTrue(r.calls.value.single().encrypted)
        r.handle("N|V|2|10|20|1|0|1", now = 3000)
        assertEquals("EFR", r.calls.value.first().info)
        assertEquals(2, r.calls.value.size)
    }

    @Test fun newCallEndsOneWhoseEndWasMissed() {
        val r = runner()
        r.handle("N|V|5|1|2|1|0|0", now = 1000)
        r.handle("N|V|5|3|4|1|0|0", now = 2000)
        assertEquals(1, r.calls.value.count { it.running })
        assertEquals("3", r.calls.value.first { it.running }.source)
        assertEquals(2000, r.calls.value.first { !it.running }.end)
    }

    @Test fun badRecordsChangeNothing() {
        val r = runner()
        r.handle("N|V|5", now = 1000)
        r.handle("N|E|5|1|2|1|0|0", now = 1000)  // an end without a call
        assertTrue(r.calls.value.isEmpty())
        r.handle("N|V|99|1x|2|1|0|0", now = 1000)
        val c = r.calls.value.single()
        assertEquals(-1, c.colorCode)
        assertEquals("", c.source)
    }

    @Test fun controlChannelSite() {
        val r = runner()
        clock = 0
        r.freq = 460_000_000
        r.handle("Q|56|2|1234|56", now = 1000, polledAt = 1000)
        val s = r.nxdnSite.value!!
        assertEquals(56, s.ran)
        assertEquals(2, s.category)
        assertEquals(1234, s.system)
        assertEquals(56, s.site)
        assertTrue(r.calls.value.isEmpty())
        // out of range for its category (regional: 14-bit system, 8-bit site): dropped
        r.handle("Q|1|2|1234|256", now = 1100, polledAt = 1100)
        assertEquals(56, r.nxdnSite.value!!.site)
        // forgotten after 30 s without CAC, and on another channel
        r.expire(now = 1000 + NxdnSite.AGE_MS)
        assertEquals(56, r.nxdnSite.value!!.site)
        r.expire(now = 1000 + NxdnSite.AGE_MS + 1)
        assertNull(r.nxdnSite.value)
        r.handle("Q|56|2|1234|56", now = 40_000, polledAt = 40_000)
        clock = 40_100
        r.freq = 460_012_500
        assertNull(r.nxdnSite.value)
        // a record of a poll begun before the change (or just after it) may be of the old channel
        r.handle("Q|56|2|1234|56", now = 40_200, polledAt = 40_200)
        assertNull(r.nxdnSite.value)
        r.handle("Q|56|2|1234|56", now = 40_700, polledAt = 40_700)
        assertEquals(56, r.nxdnSite.value!!.site)
    }

    @Test fun siteOnlyInNxdnMode() {
        val r = runner(VoiceMode.DMR)
        r.handle("Q|56|2|1234|56", now = 1000, polledAt = 1000)
        assertNull(r.nxdnSite.value)
        assertNull(NxdnSite.parse("Q|64|2|1|1".split('|'), 0))
        assertNull(NxdnSite.parse("Q|1|3|1|1".split('|'), 0))
        assertEquals(NxdnSite(1, 1, 131_071, 31, 0), NxdnSite.parse("Q|1|1|131071|31".split('|'), 0))
        assertEquals(NxdnSite(1, 0, 1023, 4095, 0), NxdnSite.parse("Q|1|0|1023|4095".split('|'), 0))
    }
}
