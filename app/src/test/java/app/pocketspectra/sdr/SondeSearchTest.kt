// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.sdr

import app.pocketspectra.data.Demod
import kotlinx.coroutines.runBlocking
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

/** Sonde frequency search: channel list, the check by frame headers, the hit list with carriers, and the channel filter per sonde type. */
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
        var afc = 0f
        var foundAt = 0L
        val activity = SyncActivity({ count }, SondeSearch.VERIFY_MS, SondeSearch.ACTIVE_MS, { afc }, { foundAt = it; found++ }, { now }) { ms ->
            for (t in now + 1..now + ms) if (t in headerAtMs) count++
            now += ms
        }
    }

    @Test fun aHeaderWithinTheTimeIsASonde() = runBlocking {
        // tuned just after a header, the next one lost while the fine tuning settles: the third comes after 2.1 s
        val a = Air(setOf(2100L))
        assertTrue(a.activity.verify())
        // answers after the settling time, does not wait for the rest of the 3.5 s
        assertEquals(2100L + SondeSearch.SETTLE_MS, a.now)
    }

    @Test fun aSondeBesideTheRasterIsNamedByTheNextRasterFrequency() {
        val a = Air(emptySet())
        val scanned = ScanChannel(403_010_000, Demod.NFM, 15_000)
        // 3.2 kHz above the channel: the channel names it, the rest is its offset
        a.afc = 3200f
        assertEquals(scanned to 3200, a.activity.hit(scanned))
        assertEquals(403_010_000L, a.foundAt)
        // 6.4 kHz below: it belongs to the channel below, 3.6 kHz above that one
        a.afc = -6400f
        assertEquals(scanned.copy(freq = 403_000_000) to 3600, a.activity.hit(scanned))
        assertEquals(403_000_000L, a.foundAt)
        assertEquals(2, a.found)
        // on the raster
        a.afc = 40f
        assertEquals(scanned to 40, a.activity.hit(scanned))
    }

    @Test fun aCarrierWithoutHeadersIsNotASonde() = runBlocking {
        val a = Air(setOf(3600L))
        a.count = 7  // headers counted on earlier channels do not count here
        assertFalse(a.activity.verify())
        assertEquals(0, a.found)
        assertEquals(3500L, a.now)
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

    @Test fun otherActivitiesListTheScannedChannel() {
        val other = object : Scanner.Activity {
            override suspend fun verify() = true
            override fun active() = true
        }
        assertEquals(ch to 0, other.hit(ch))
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

    @Test fun aCarrierOnNeighbourChannelsIsListedOnce() {
        val below = ScanChannel(403_000_000, Demod.NFM, 15_000)
        val above = ScanChannel(403_020_000, Demod.NFM, 15_000)
        val far = ScanChannel(403_030_000, Demod.NFM, 15_000)
        // strongest first (the scanner takes the strongest channel of a window first): the weaker neighbours add nothing
        var hits = mergeHit(emptyList(), ch, 20f, 1000, unverified = true)
        hits = mergeHit(hits, below, 12f, 2000, unverified = true)
        hits = mergeHit(hits, above, 9f, 3000, unverified = true)
        assertEquals(listOf(403_010_000L), hits.map { it.freq })
        // a stronger neighbour takes its place; a carrier two channels away is another signal
        hits = mergeHit(hits, above, 25f, 4000, unverified = true)
        assertEquals(listOf(403_020_000L), hits.map { it.freq })
        hits = mergeHit(hits, ScanChannel(403_040_000, Demod.NFM, 15_000), 9f, 5000, unverified = true)
        assertEquals(listOf(403_040_000L, 403_020_000L), hits.map { it.freq })
        // a sonde found next to a carrier entry: the entry was that sonde
        hits = mergeHit(hits, far, 18f, 6000, offsetHz = -4200)
        assertEquals(listOf(403_030_000L), hits.map { it.freq })
        assertFalse(hits.single().unverified)
        assertEquals(-4200, hits.single().offsetHz)
        // and its neighbours are not listed as carriers afterwards
        hits = mergeHit(hits, above, 30f, 7000, unverified = true)
        assertEquals(1, hits.size)
    }

    @Test fun recognisedHitsOnNeighbourChannelsStaySeparate() {
        // what the analog scanner and the voice search record (12.5 kHz channels with 12.5 kHz width)
        val a = ScanChannel(446_006_250, Demod.NFM, 12_500)
        val b = ScanChannel(446_018_750, Demod.NFM, 12_500)
        val hits = mergeHit(mergeHit(emptyList(), a, 10f, 1), b, 20f, 2)
        assertEquals(2, hits.size)
    }

    // counters of frame starts: RS41, DFM, M10, M20
    @Test fun filterStaysOnTheSearchWidthForRs41AndDfm() {
        val f = SondeFilter()
        assertEquals(15_000, f.width)
        assertNull(f.update(longArrayOf(3, 0, 0, 0)))   // first look: only remembers the counters
        assertNull(f.update(longArrayOf(4, 0, 0, 0)))   // RS41
        assertNull(f.update(longArrayOf(4, 5, 0, 0)))   // DFM
        assertNull(f.update(longArrayOf(4, 5, 0, 0)))   // nothing
        assertEquals(15_000, f.width)
    }

    @Test fun filterWidensForM10AndM20AndComesBackOnANewChannel() {
        val f = SondeFilter()
        f.update(longArrayOf(0, 0, 0, 0))
        assertEquals(20_000, f.update(longArrayOf(0, 0, 1, 0)))  // M10
        assertNull(f.update(longArrayOf(0, 0, 2, 1)))            // stays; an M20 start in an M10 frame changes nothing
        assertEquals(20_000, f.width)
        f.reset()
        assertEquals(15_000, f.width)
        assertNull(f.update(longArrayOf(0, 0, 9, 9)))            // counts from the channel before do not count
        assertEquals(20_000, f.update(longArrayOf(0, 0, 9, 10))) // M20
        assertEquals(15_000, f.update(longArrayOf(2, 0, 9, 10))) // an RS41 on the same channel later
    }
}
