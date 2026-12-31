// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.sdr

import app.pocketspectra.data.Demod
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Before
import org.junit.Test

/**
 * The own range of the channel search: which channels it visits (edges, raster, a raster with an
 * offset), what it refuses and why, how the channels fall into stick windows, the estimate of one
 * pass and the stored form; «Frei» ([VoiceRange.FREE]) without a channel count, limited by the
 * time of one pass. Synthetic frequencies only.
 */
class VoiceRangeTest {
    @Before fun german() = app.pocketspectra.i18n.I18n.setForTest("de", emptyMap())

    @Test fun channelsIncludeBothEdgesOnTheRaster() {
        val ch = VoiceRange.channels(430_000_000, 430_500_000, 12_500)
        assertEquals(41, ch.size)
        assertEquals(430_000_000L, ch.first())
        assertEquals(430_500_000L, ch.last())
        assertTrue(ch.zipWithNext().all { (a, b) -> b - a == 12_500L })
        assertEquals(41L, VoiceRange.count(430_000_000, 430_500_000, 12_500))
    }

    @Test fun anEndBesideTheRasterIsNotPassed() {
        val ch = VoiceRange.channels(430_000_000, 430_030_000, 12_500)
        assertEquals(listOf(430_000_000L, 430_012_500L, 430_025_000L), ch)
    }

    @Test fun theStartSetsTheGrid() {
        // a 12.5 kHz raster shifted by 6.25 kHz: entered as its first channel
        val ch = VoiceRange.channels(430_006_250, 430_100_000, 12_500)
        assertEquals(430_006_250L, ch.first())
        assertEquals(430_093_750L, ch.last())
        assertTrue(ch.all { (it - 430_006_250L) % 12_500 == 0L })
        assertEquals(17, VoiceRange.channels(430_000_000, 430_100_000, 6_250).size)
        assertEquals(5, VoiceRange.channels(430_000_000, 430_100_000, 25_000).size)
    }

    @Test fun nothingForAnEmptyRange() {
        assertEquals(emptyList<Long>(), VoiceRange.channels(430_500_000, 430_000_000, 12_500))
        assertEquals(emptyList<Long>(), VoiceRange.channels(430_000_000, 430_500_000, 0))
        assertEquals(listOf(430_000_000L), VoiceRange.channels(430_000_000, 430_000_000, 12_500))
    }

    @Test fun validationMessages() {
        assertNull(VoiceRange.check(430_000_000, 430_500_000, 12_500))
        assertEquals("In MHz eingeben, z. B. 430,000.", VoiceRange.check(null, 430_500_000, 12_500))
        assertEquals("In MHz eingeben, z. B. 430,000.", VoiceRange.check(430_000_000, null, 12_500))
        assertEquals("Stick-Bereich: 24 bis 1766 MHz.", VoiceRange.check(20_000_000, 30_000_000, 12_500))
        assertEquals("Stick-Bereich: 24 bis 1766 MHz.", VoiceRange.check(1_760_000_000, 1_770_000_000, 12_500))
        assertEquals("Ende muss über dem Anfang liegen.", VoiceRange.check(430_500_000, 430_000_000, 12_500))
        assertEquals("Ende muss über dem Anfang liegen.", VoiceRange.check(430_000_000, 430_000_000, 12_500))
        assertEquals("Raster wählen.", VoiceRange.check(430_000_000, 430_500_000, 10_000))
        // 60 MHz in 25 kHz steps: 65 windows, 9.8 s over USB, 39 s over rtl_tcp
        assertNull(VoiceRange.check(430_000_000, 490_000_000, 25_000))
        assertEquals(
            "Ein Durchlauf ohne Funde dauert ca. 39,0 s, höchstens 35 s: Bereich kleiner.",
            VoiceRange.check(430_000_000, 490_000_000, 25_000, network = true),
        )
        // the edges of the tuner range themselves are allowed
        assertNull(VoiceRange.check(VoiceRange.MIN_HZ, VoiceRange.MIN_HZ + 1_000_000, 25_000))
        assertNull(VoiceRange.check(VoiceRange.MAX_HZ - 1_000_000, VoiceRange.MAX_HZ, 25_000))
    }

    /** The widest range from 430 MHz in [raster] whose pass fits [VoiceRange.MAX_PASS_MS], as a channel count. */
    private fun widest(raster: Int, network: Boolean): Long {
        var lo = 1L
        var hi = 400_000L
        while (lo < hi) {
            val m = (lo + hi + 1) / 2
            if (VoiceRange.passMs(VoiceRange(430_000_000, 430_000_000 + (m - 1) * raster, raster), network) <= VoiceRange.MAX_PASS_MS) lo = m else hi = m - 1
        }
        return lo
    }

    /** The limit is the time of one pass on the connection in use, not a number of channels. */
    @Test fun aPassMayTakeAtMostTheLimitOnEachConnection() {
        for (network in listOf(false, true)) for (raster in VoiceRange.RASTERS) {
            val n = widest(raster, network)
            val ok = VoiceRange(430_000_000, 430_000_000 + (n - 1) * raster, raster)
            val wider = ok.copy(to = ok.to + raster)
            assertTrue(VoiceRange.passMs(ok, network) <= VoiceRange.MAX_PASS_MS)
            assertTrue(VoiceRange.passMs(wider, network) > VoiceRange.MAX_PASS_MS)
            // the boundary: the widest range passes, one channel more does not
            assertNull("$n channels in $raster Hz, network $network", VoiceRange.check(ok.from, ok.to, raster, network))
            val msg = VoiceRange.check(wider.from, wider.to, raster, network)
            assertTrue(msg, msg!!.startsWith("Ein Durchlauf ohne Funde dauert ca. ") && msg.endsWith(", höchstens 35 s: Bereich kleiner."))
            assertEquals(msg, VoiceRange.passProblem(wider, network))
            assertNull(VoiceRange.passProblem(ok, network))
            if (network) {
                // over USB the same range is four times quicker
                assertNull(VoiceRange.check(wider.from, wider.to, raster, network = false))
            }
        }
        // over USB the 6.25 kHz raster gets well over 2000 channels: about 215 MHz
        assertTrue(widest(6_250, network = false) > 30_000)
        assertTrue(widest(6_250, network = true) > 8_000)
    }

    /** 20 MHz in 6.25 kHz steps (3201 channels) was refused by the old limit of 2000 channels: 22 windows. */
    @Test fun aWideDpmrRangeCanBeSearched() {
        val r = VoiceRange(430_000_000, 450_000_000, 6_250)
        assertEquals(3_201L, VoiceRange.count(r.from, r.to, r.raster))
        assertNull(VoiceRange.check(r.from, r.to, r.raster, network = false))
        assertNull(VoiceRange.check(r.from, r.to, r.raster, network = true))
        assertEquals(r, VoiceRange.decode(r.encode()))
    }

    /** Every range of at most 2000 channels (the earlier limit) stays searchable and stored, also over rtl_tcp. */
    @Test fun rangesTheOldLimitAllowedStayValid() {
        for (raster in VoiceRange.RASTERS) for (from in listOf(VoiceRange.MIN_HZ, 430_003_125L, VoiceRange.MAX_HZ - 1_999L * raster)) {
            val r = VoiceRange(from, from + 1_999L * raster, raster)
            assertNull("$r over rtl_tcp", VoiceRange.check(r.from, r.to, r.raster, network = true))
            assertEquals(r, VoiceRange.decode(r.encode()))
        }
    }

    /** A range stored over USB that is too slow over rtl_tcp stays stored: the screen says why it cannot be searched there. */
    @Test fun aStoredRangeIsCheckedAsOverUsb() {
        val r = VoiceRange(430_000_000, 490_000_000, 25_000)
        assertTrue(VoiceRange.check(r.from, r.to, r.raster, network = true) != null)
        assertEquals(r, VoiceRange.decode(r.encode()))
        assertNull(VoiceRange.decode(VoiceRange(VoiceRange.MIN_HZ, VoiceRange.MAX_HZ, 6_250).encode()))
    }

    /**
     * Wide ranges are cheap to check and to plan: the whole tuner range in 6.25 kHz steps (278 721
     * channels) is refused at once, and the widest range the limit allows over USB (about 34 500
     * channels) is planned quickly. The planner before took time with the channels times the windows.
     */
    @Test fun wideRangesArePlannedQuickly() {
        VoiceRange.check(430_000_000, 431_000_000, 6_250)  // warm up
        var t = System.nanoTime()
        assertTrue(VoiceRange.check(VoiceRange.MIN_HZ, VoiceRange.MAX_HZ, 6_250) != null)
        val checkMs = (System.nanoTime() - t) / 1_000_000
        assertTrue("whole tuner range checked in $checkMs ms", checkMs < 2_000)
        val n = widest(6_250, network = false)
        val chs = VoiceRange.channels(430_000_000, 430_000_000 + (n - 1) * 6_250, 6_250).map { ScanChannel(it, Demod.NFM, 6_250) }
        t = System.nanoTime()
        val windows = planScanWindows(chs, NativeSdr.RATE_ANALOG)
        val planMs = (System.nanoTime() - t) / 1_000_000
        assertTrue("${chs.size} channels planned in $planMs ms", planMs < 1_000)
        assertEquals(chs.size, windows.sumOf { it.channels.size })
        assertEquals(windows.size, VoiceRange.windows(VoiceRange(chs.first().freq, chs.last().freq, 6_250)))
    }

    /** The planning as it was before it was made linear: one filter over all remaining channels per window. */
    private fun oldPlan(channels: List<ScanChannel>, rate: Int): List<Pair<Long, List<Long>>> {
        val edge = scanEdgeHz(rate)
        val remaining = channels.toMutableList()
        val out = mutableListOf<Pair<Long, List<Long>>>()
        while (remaining.isNotEmpty()) {
            val first = remaining.first().freq
            var center = minOf(first + edge - 1_000, MAX_FREQ_HZ)
            if (first > center - SCAN_HOLE_HZ) center = first - SCAN_HOLE_HZ - 1_000
            val inWin = remaining.filter { kotlin.math.abs(it.freq - center) in SCAN_HOLE_HZ until edge }
            out += center to inWin.map { it.freq }
            remaining.removeAll(inWin.toSet())
        }
        return out
    }

    /** The linear planning makes the same windows as before: rasters, offsets, the top of the tuner, uneven channel lists. */
    @Test fun planningIsUnchanged() {
        val rnd = java.util.Random(7)
        val sets = mutableListOf<List<Long>>()
        for (raster in listOf(5_000, 6_250, 8_333, 12_500, 25_000, 100_000)) {
            sets += VoiceRange.channels(430_000_000, 440_000_000, raster)
            sets += VoiceRange.channels(430_003_125, 433_000_000, raster)
            sets += VoiceRange.channels(VoiceRange.MAX_HZ - 5_000_000, VoiceRange.MAX_HZ, raster)
        }
        repeat(20) { sets += List(1 + rnd.nextInt(400)) { 400_000_000L + rnd.nextInt(30_000_000) }.distinct().sorted() }
        for (rate in listOf(NativeSdr.RATE_ANALOG, 2_400_000, 1_024_000)) for (f in sets) {
            val chs = f.map { ScanChannel(it, Demod.NFM, 12_500) }
            assertEquals(oldPlan(chs, rate), planScanWindows(chs, rate).map { w -> w.center to w.channels.map { it.freq } })
            assertEquals(oldPlan(chs, rate).size, countScanWindows(f.size, { f[it] }, rate))
        }
    }

    @Test fun channelsAreGroupedIntoStickWindows() {
        val r = VoiceRange(430_000_000, 440_000_000, 12_500)
        val chs = VoiceRange.channels(r.from, r.to, r.raster).map { ScanChannel(it, Demod.NFM, 12_500) }
        val windows = planScanWindows(chs, NativeSdr.RATE_ANALOG)
        // every channel in exactly one window, many channels per retune
        assertEquals(chs.map { it.freq }.sorted(), windows.flatMap { w -> w.channels.map { it.freq } }.sorted())
        assertTrue("${windows.size} windows for ${chs.size} channels", windows.size in 8..20)
        assertTrue(windows.all { it.channels.isNotEmpty() } && chs.size / windows.size > 40)
        // each channel lies inside its window and away from the centre (DC spike) and the band edges
        for (w in windows) for (c in w.channels) assertTrue(kotlin.math.abs(c.freq - w.center) in 151_000L until 667_000L)
        assertEquals(windows.size, VoiceRange.windows(r))
        // a narrow range needs one window
        assertEquals(1, VoiceRange.windows(VoiceRange(430_000_000, 430_500_000, 12_500)))
    }

    /** A range ending at the top of the tuner: no stick centre above MAX_FREQ_HZ, every channel still in a window. */
    @Test fun windowsNeverTunePastTheTuner() {
        for (from in listOf(VoiceRange.MAX_HZ - 2_000_000, VoiceRange.MAX_HZ - 500_000, VoiceRange.MAX_HZ - 100_000)) {
            val chs = VoiceRange.channels(from, VoiceRange.MAX_HZ, 12_500).map { ScanChannel(it, Demod.NFM, 12_500) }
            val windows = planScanWindows(chs, NativeSdr.RATE_ANALOG)
            assertTrue("centre above the tuner from $from", windows.all { it.center <= VoiceRange.MAX_HZ })
            assertEquals(chs.map { it.freq }, windows.flatMap { w -> w.channels.map { it.freq } }.sorted())
            for (w in windows) for (c in w.channels) assertTrue(kotlin.math.abs(c.freq - w.center) in 151_000L until 667_000L)
        }
        // a fixed band far below keeps its windows (centre 666 kHz above the first channel)
        val low = planScanWindows(listOf(ScanChannel(438_000_000, Demod.NFM, 12_500)), NativeSdr.RATE_ANALOG)
        assertEquals(438_666_000L, low.single().center)
    }

    @Test fun passEstimate() {
        val r = VoiceRange(430_000_000, 440_000_000, 12_500)
        val w = VoiceRange.windows(r)
        assertEquals(w * VoiceRange.WINDOW_MS, VoiceRange.passMs(r, network = false))
        assertEquals(w * VoiceRange.WINDOW_NET_MS, VoiceRange.passMs(r, network = true))
        assertEquals(
            "41 Kanäle · 1 Stick-Fenster · Durchlauf ohne Funde ca. 0,2 s",
            VoiceRange.summary(VoiceRange(430_000_000, 430_500_000, 12_500), network = false),
        )
    }

    @Test fun storedFormRoundTrip() {
        val r = VoiceRange(430_006_250, 430_500_000, 6_250)
        assertEquals(r, VoiceRange.decode(r.encode()))
        assertNull(VoiceRange.decode(null))
        assertNull(VoiceRange.decode(""))
        assertNull(VoiceRange.decode("430000000,abc,12500"))
        assertNull(VoiceRange.decode("430500000,430000000,12500"))  // not searchable: not used
    }

    @Test fun defaultFollowsTheModeAndStaysInRange() {
        assertEquals(VoiceRange(430_000_000, 431_000_000, 12_500), VoiceRange.default(VoiceMode.DMR, 430_000_000))
        assertEquals(6_250, VoiceRange.default(VoiceMode.DPMR, 430_000_000).raster)
        assertEquals(12_500, VoiceRange.default(VoiceMode.M17, 430_000_000).raster)
        for (f in listOf(0L, 10_000_000L, 2_000_000_000L)) {
            val d = VoiceRange.default(VoiceMode.DMR, f)
            assertNull("default from $f", VoiceRange.check(d.from, d.to, d.raster))
        }
    }

    /** «Frei»: no channels and no channel limit, gap-free windows, a pass that is too long is refused on the connection in use. */
    @Test fun freeHasNoChannelLimitButAPassTimeLimit() {
        val wide = VoiceRange(380_000_000, 430_000_000, VoiceRange.FREE)
        assertTrue(wide.free)
        // 50 MHz in 6.25 kHz steps would be 8001 channels: «Frei» counts none
        assertNull(VoiceRange.check(wide.from, wide.to, VoiceRange.FREE))
        assertEquals("Raster wählen.", VoiceRange.check(430_000_000, 430_500_000, 10_000))
        assertEquals(planSearchWindows(wide.from, wide.to, NativeSdr.RATE_ANALOG).size, VoiceRange.windows(wide))
        // DMR outside the bursty bands: 120 ms per window
        val usb = VoiceRange.passMs(wide, network = false, VoiceMode.DMR)
        assertEquals(VoiceRange.windows(wide) * (VoiceRange.FREE_SETTLE_MS + SearchProfile.SHORT_DWELL_MS).toLong(), usb)
        assertNull(VoiceRange.passProblem(wide, network = false, VoiceMode.DMR))
        // over the network 600 ms per retune: 50 MHz is too long, 5 MHz is not; the same limit and text as with a raster
        val net = VoiceRange.passMs(wide, network = true, VoiceMode.DMR)
        assertTrue(net > VoiceRange.MAX_PASS_MS)
        val tooLong = String.format(app.pocketspectra.i18n.I18n.locale, "Ein Durchlauf ohne Funde dauert ca. %.1f s, höchstens 35 s: Bereich kleiner.", net / 1000.0)
        assertEquals(tooLong, VoiceRange.passProblem(wide, network = true, VoiceMode.DMR))
        assertEquals(tooLong, VoiceRange.check(wide.from, wide.to, VoiceRange.FREE, network = true, mode = VoiceMode.DMR))
        assertNull(VoiceRange.check(420_000_000, 425_000_000, VoiceRange.FREE, network = true, mode = VoiceMode.DMR))
        // 420-480 MHz: 1 s per window in 440-470 for DMR (Capacity Plus beacons), the short dwell for D-STAR
        val pmr = VoiceRange(420_000_000, 480_000_000, VoiceRange.FREE)
        assertTrue(VoiceRange.check(pmr.from, pmr.to, VoiceRange.FREE, mode = VoiceMode.DMR) != null)
        assertNull(VoiceRange.check(pmr.from, pmr.to, VoiceRange.FREE, mode = VoiceMode.DSTAR))
        // 146-174 MHz with DMR's 1 s dwell: fits over USB, refused over rtl_tcp
        assertNull(VoiceRange.check(146_000_000, 174_000_000, VoiceRange.FREE, network = false, mode = VoiceMode.DMR))
        assertTrue(VoiceRange.check(146_000_000, 174_000_000, VoiceRange.FREE, network = true, mode = VoiceMode.DMR) != null)
        // stored for D-STAR it reads back for D-STAR, not for DMR
        assertEquals(pmr, VoiceRange.decode(pmr.encode(), VoiceMode.DSTAR))
        assertNull(VoiceRange.decode(pmr.encode(), VoiceMode.DMR))
        // with a raster the mode does not count
        val raster = VoiceRange(430_000_000, 450_000_000, 25_000)
        assertEquals(VoiceRange.passMs(raster, network = true), VoiceRange.passMs(raster, network = true, VoiceMode.DSTAR))
        assertEquals(
            "Frei · 1 Stick-Fenster · Durchlauf ohne Funde ca. 0,2 s",
            VoiceRange.summary(VoiceRange(430_000_000, 430_500_000, VoiceRange.FREE), network = false, VoiceMode.DMR),
        )
        assertEquals(wide, VoiceRange.decode(wide.encode()))
        // the default stays a raster search
        assertTrue(VoiceMode.entries.none { VoiceRange.default(it, 430_000_000).free })
    }
}
