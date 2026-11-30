// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.sdr

import app.pocketspectra.data.Demod
import kotlinx.coroutines.runBlocking
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

/** Sonde frequency search: channel list, the check by frame headers, and the hit list with carriers. */
class SondeSearchTest {
    @Test fun channelsCoverTheBandOnTheRaster() {
        val c = SondeSearch.channels()
        assertEquals(601, c.size)
        assertEquals(400_000_000L, c.first().freq)
        assertEquals(406_000_000L, c.last().freq)
        assertTrue(c.all { it.freq % 10_000 == 0L && it.demod == Demod.NFM && it.bandwidth == 15_000 })
    }

    @Test fun searchOnLeavesOutFoundSondesAndTheirNeighbours() {
        val c = SondeSearch.channels(listOf(403_010_000L, 400_000_000L)).map { it.freq }
        assertEquals(601 - 3 - 2, c.size)
        assertFalse(403_000_000L in c || 403_010_000L in c || 403_020_000L in c || 400_000_000L in c || 400_010_000L in c)
        assertTrue(402_990_000L in c && 403_030_000L in c && 400_020_000L in c)
    }

    /** Counter and clock by hand: every wait of the activity advances the time and may bring a header. */
    private class Air(private val headerAtMs: Set<Long>) {
        var now = 0L
        var count = 0L
        var found = 0
        val activity = SyncActivity({ count }, SondeSearch.VERIFY_MS, SondeSearch.ACTIVE_MS, { found++ }, { now }) { ms ->
            for (t in now + 1..now + ms) if (t in headerAtMs) count++
            now += ms
        }
    }

    @Test fun aHeaderWithinTwoAndAHalfSecondsIsASonde() = runBlocking {
        // tuned just after a header and the next one lost: the third comes after 2.1 s
        val a = Air(setOf(2100L))
        assertTrue(a.activity.verify())
        assertEquals(1, a.found)
        assertEquals(2100L, a.now)  // answers at once, does not wait for the rest of the time
    }

    @Test fun aCarrierWithoutHeadersIsNotASonde() = runBlocking {
        val a = Air(setOf(2600L))
        a.count = 7  // headers counted on earlier channels do not count here
        assertFalse(a.activity.verify())
        assertEquals(0, a.found)
        assertEquals(2500L, a.now)
    }

    @Test fun activeUntilThreeSecondsWithoutHeader() = runBlocking {
        val a = Air(setOf(500L))
        assertTrue(a.activity.verify())
        a.now = 3400; assertTrue(a.activity.active())    // one header lost: 2.9 s since the last
        a.now = 3600; assertFalse(a.activity.active())
        a.count++; assertTrue(a.activity.active())       // the sonde is back
        a.now = 6500; assertTrue(a.activity.active())
        a.now = 6700; assertFalse(a.activity.active())
    }

    @Test fun onlyTheSondeSearchListsCarriersAndStopsOnAHit() {
        val a = Air(emptySet()).activity
        assertTrue(a.recordUnverified && a.stopOnHit)
        // the DMR/dPMR channel search and every other activity keep the scanner's behaviour
        val other = object : Scanner.Activity {
            override suspend fun verify() = true
            override fun active() = true
        }
        assertFalse(other.recordUnverified || other.stopOnHit)
    }

    private val ch = ScanChannel(403_010_000, Demod.NFM, 15_000)

    @Test fun carriersAreListedAsNotDecoded() {
        var hits = mergeHit(emptyList(), ch, 12f, 1000, unverified = true)
        assertTrue(hits.single().unverified)
        hits = mergeHit(hits, ch, 15f, 2000, unverified = true)
        assertEquals(2, hits.single().count)
        assertEquals(15f, hits.single().bestSnr)
        assertEquals(2000L, hits.single().lastSeen)
        assertTrue(hits.single().unverified)
    }

    @Test fun aSondeStaysASonde() {
        // first only a carrier (frames lost), then headers: a sonde. Later seen as a carrier again: still listed as sonde
        var hits = mergeHit(emptyList(), ch, 12f, 1000, unverified = true)
        hits = mergeHit(hits, ch, 12f, 2000)
        assertFalse(hits.single().unverified)
        hits = mergeHit(hits, ch, 12f, 3000, unverified = true)
        assertFalse(hits.single().unverified)
        assertEquals(3, hits.single().count)
    }

    @Test fun hitListNewestFirstAndBounded() {
        var hits = emptyList<ScanHit>()
        for (i in 0 until 120) hits = mergeHit(hits, ScanChannel(400_000_000L + i * 10_000, Demod.NFM, 15_000), 10f, i.toLong())
        assertEquals(100, hits.size)
        assertEquals(401_190_000L, hits.first().freq)
        assertFalse(hits.any { it.unverified })  // what the analog scanner and the voice search record
    }
}
