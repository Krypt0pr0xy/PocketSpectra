// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.sdr

import kotlinx.coroutines.runBlocking
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test
import kotlin.math.PI
import kotlin.math.abs
import kotlin.math.cos
import kotlin.math.ln
import kotlin.math.log10
import kotlin.math.pow
import kotlin.math.roundToInt
import kotlin.math.sin
import kotlin.math.sqrt
import kotlin.random.Random

/**
 * The carrier search (CarrierSearch.kt) and the Tetrapol, TETRA and P25 checks: which signals of a
 * window are checked, how the list is built, when the checks decide; and one pass per system over
 * a synthetic band of its carriers (on and off the raster, weak and strong, close neighbours) with
 * an unmodulated spur, signals of the other systems' widths and a carrier outside the range,
 * against a decoder that knows the band.
 */
class CarrierSearchTest {
    private val profile = SearchProfile.TETRAPOL

    private fun sig(offHz: Double, widthHz: Double, snrDb: Float) = FoundSignal(offHz, widthHz, snrDb, false)

    @Test fun windowCandidatesAreTetrapolWidthsInRangeStrongestFirst() {
        val centre = 420_000_000L
        val signals = listOf(
            sig(-400_000.0, 6_500.0, 12f),     // candidate
            sig(-200_000.0, 900.0, 30f),       // a line: no check
            sig(250_000.0, 24_000.0, 25f),     // too wide (TETRA, broadcast)
            sig(300_000.0, 7_000.0, 20f),      // candidate
            sig(302_000.0, 5_000.0, 8f),       // the same carrier, weaker: one check
            sig(450_000.0, 7_000.0, 15f),      // outside the range
            sig(-300_000.0, 7_000.0, 18f),     // listed already from the window before
        )
        val known = listOf(FoundCarrier<Unit>(419_700_500, 419_700_500, 18f, CarrierState.IN_SYNC))
        val c = windowCandidates(signals, centre, profile, 419_500_000, 420_400_000, known)
        assertEquals(listOf(420_300_000L to 20f, 419_600_000L to 12f), c.map { it.hz to it.levelDb })
    }

    /** A carrier on an end of the range measures a little beside it: checked within half a channel, not beyond. */
    @Test fun windowCandidatesAllowHalfAChannelAtTheRangeEnds() {
        val centre = 420_000_000L
        val signals = listOf(
            sig(-500_400.0, 7_000.0, 12f),    // 400 Hz below the start
            sig(-506_300.0, 7_000.0, 12f),    // 6.3 kHz below: the neighbour channel
            sig(400_350.0, 7_000.0, 12f),     // 350 Hz above the end
            sig(406_300.0, 7_000.0, 12f),     // 6.3 kHz above
        )
        val c = windowCandidates(signals, centre, profile, 419_500_000, 420_400_000)
        assertEquals(listOf(419_499_600L, 420_400_350L), c.map { it.hz }.sorted())
        assertEquals(6_250L, rangeToleranceHz(profile))
        assertEquals(5_000L, rangeToleranceHz(profile.copy(rasterHz = 10_000)))
    }

    /** Two carriers 3 kHz apart are one (the stronger checked), 3.001 kHz apart two; the same against one listed before. */
    @Test fun mergeBoundaryIsThreeKilohertz() {
        val centre = 420_000_000L
        fun pair(apart: Double) = windowCandidates(listOf(sig(100_000.0, 7_000.0, 20f), sig(100_000.0 + apart, 7_000.0, 10f)), centre, profile, 419_000_000, 421_000_000)
        assertEquals(listOf(420_100_000L), pair(3_000.0).map { it.hz })
        assertEquals(listOf(420_100_000L, 420_103_001L), pair(3_001.0).map { it.hz })
        fun known(atHz: Long) = windowCandidates(listOf(sig(100_000.0, 7_000.0, 20f)), centre, profile, 419_000_000, 421_000_000, listOf(FoundCarrier<Unit>(atHz, atHz, 9f, CarrierState.IN_SYNC)))
        assertEquals(0, known(420_103_000).size)
        assertEquals(1, known(420_103_001).size)
    }

    /** The host test `tetrapol` measures the check against the same times as the app uses. */
    @Test fun hostTestUsesTheCheckTimes() {
        val src = java.io.File("../tests/tetrapol/tetrapol_test.cpp").readText()
        val m = Regex("""kCheckLockMs = (\d+), kCheckBchMs = (\d+), kCheckCellMs = (\d+);""").find(src)
        val t = TetrapolCheckTiming()
        assertEquals(listOf(t.lockMs, t.bchMs, t.cellMs), m!!.groupValues.drop(1).map { it.toLong() })
    }

    /** A window that cannot be measured is skipped and counted; the pass goes on and ends. */
    @Test fun unmeasuredWindowIsCounted() = runBlocking {
        val band = SyntheticBand(seed = 5)
        band.carriers += SyntheticBand.Carrier(420_300_000, SyntheticBand.Kind.GMSK, 25.0)
        val windows = planSearchWindows(420_000_000, 422_000_000, band.rate)
        var last: CarrierSearchProgress? = null
        val host = object : CarrierSearch.Host<Unit> {
            override suspend fun look(centerHz: Long, dwellMs: Int) = if (centerHz == windows[1]) null else band.searchSpectrum(centerHz, dwellMs)
            override suspend fun check(hz: Long) = CarrierCheck<Unit>(CarrierState.IN_SYNC)
            override fun update(progress: CarrierSearchProgress, carriers: List<FoundCarrier<Unit>>) { last = progress }
            override fun now(): Long = 0
        }
        val list = CarrierSearch(profile, host).run(420_000_000, 422_000_000, band.rate)
        assertEquals(CarrierSearchProgress(windows.size, windows.size, done = true, skipped = 1), last)
        assertEquals(1, list.size)
    }

    @Test fun addCarrierTakesTheDecodersFrequencyAndTheRaster() {
        var list = emptyList<FoundCarrier<Unit>>()
        // off the raster: listed where the decoder found it, to 100 Hz
        list = addCarrier(list, CarrierCandidate(420_233_830, 30f), CarrierCheck(CarrierState.CONTROL, Unit, -330), profile)
        assertEquals(420_233_500L, list.single().freqHz)
        assertEquals(420_233_830L, list.single().measuredHz)
        // within 1 kHz of a 12.5 kHz raster position: named by it
        list = addCarrier(list, CarrierCandidate(420_311_900, 12f), CarrierCheck(CarrierState.IN_SYNC, null, 150), profile)
        assertEquals(420_312_500L, list.last().freqHz)
        // no sync: the decoder's offset means nothing, the measured centre stays
        list = addCarrier(list, CarrierCandidate(420_206_340, 9f), CarrierCheck(CarrierState.NO_SYNC, null, 900), profile)
        assertEquals(420_206_300L, list.first().freqHz)
        // an offset beyond what the spectrum could be off: not taken
        list = addCarrier(list, CarrierCandidate(420_600_040, 9f), CarrierCheck(CarrierState.IN_SYNC, null, 4_000), profile)
        assertEquals(listOf(420_206_300L, 420_233_500L, 420_312_500L, 420_600_000L), list.map { it.freqHz })
        assertEquals(listOf(CarrierState.NO_SYNC, CarrierState.CONTROL, CarrierState.IN_SYNC, CarrierState.IN_SYNC), list.map { it.state })
    }

    @Test fun bestCarrierPrefersAControlChannelWithItsIdentity() {
        fun c(hz: Long, level: Float, state: CarrierState, info: String? = null) = FoundCarrier(hz, hz, level, state, info)
        assertNull(bestCarrier(listOf(c(1, 40f, CarrierState.NO_SYNC))))
        assertEquals(2L, bestCarrier(listOf(c(1, 40f, CarrierState.NO_SYNC), c(2, 10f, CarrierState.IN_SYNC)))?.freqHz)
        assertEquals(3L, bestCarrier(listOf(c(2, 30f, CarrierState.IN_SYNC), c(3, 10f, CarrierState.CONTROL)))?.freqHz)
        assertEquals(4L, bestCarrier(listOf(c(3, 30f, CarrierState.CONTROL), c(4, 10f, CarrierState.CONTROL, "cell"), c(5, 5f, CarrierState.CONTROL, "cell")))?.freqHz)
    }

    @Test fun tetrapolCheckDecidesAsSoonAsItCan() {
        val t = TetrapolCheckTiming(lockMs = 800, bchMs = 2_500, cellMs = 2_500)
        val none = TetrapolStats()
        val locked = TetrapolStats(frames = 10, syncs = 10, locked = true, freqErrHz = -240)
        val bch = locked.copy(sysinfos = 1, superframe = true)
        val cell = TetrapolCell(valid = true, countryCode = 9, network = 5, bnId = 3, rswId = 1, bsId = 2)
        // nothing: no sync after lockMs, not before
        TetrapolCheck(t).let { k ->
            assertNull(k.step(700, none, TetrapolCell()))
            assertEquals(CarrierState.NO_SYNC, k.step(800, none, TetrapolCell())?.state)
        }
        // in sync, never a broadcast: a traffic channel, bchMs after the lock (not after the start)
        TetrapolCheck(t).let { k ->
            assertNull(k.step(300, locked, TetrapolCell()))
            assertNull(k.step(2_700, locked, TetrapolCell()))
            val r = k.step(2_800, locked, TetrapolCell())
            assertEquals(CarrierState.IN_SYNC, r?.state)
            assertEquals(-240, r?.freqErrHz)
        }
        // a lock seen late is still a lock (the poll before it said nothing)
        TetrapolCheck(t).let { k ->
            assertNull(k.step(700, none, TetrapolCell()))
            assertNull(k.step(790, locked, TetrapolCell()))
            assertNull(k.step(3_000, locked, TetrapolCell()))
            assertEquals(CarrierState.IN_SYNC, k.step(3_300, locked, TetrapolCell())?.state)
        }
        // a broadcast, then the confirmed cell: control channel with its identity at once
        TetrapolCheck(t).let { k ->
            assertNull(k.step(300, locked, TetrapolCell()))
            assertNull(k.step(1_800, bch, TetrapolCell()))
            val r = k.step(3_900, bch.copy(sysinfos = 2), cell)
            assertEquals(CarrierState.CONTROL, r?.state)
            assertEquals(cell, r?.info)
        }
        // a broadcast that is not confirmed in time: control channel without an identity
        TetrapolCheck(t).let { k ->
            assertNull(k.step(300, locked, TetrapolCell()))
            assertNull(k.step(2_700, bch, TetrapolCell()))   // past bchMs after the lock, but the broadcast came
            assertNull(k.step(5_100, bch, TetrapolCell()))
            val r = k.step(5_200, bch, TetrapolCell())
            assertEquals(CarrierState.CONTROL, r?.state)
            assertNull(r?.info)
        }
    }

    @Test fun hostTestsUseTheTetraAndP25CheckTimes() {
        val tetra = Regex("""kCheckLockMs = (\d+), kCheckCellMs = (\d+), kCheckInfoMs = (\d+);""").find(java.io.File("../tests/tetra/tetra_test.cpp").readText())
        val t = TetraCheckTiming()
        assertEquals(listOf(t.lockMs, t.cellMs, t.infoMs), tetra!!.groupValues.drop(1).map { it.toLong() })
        val p25 = Regex("""kCheckLockMs = (\d+), kCheckTsduMs = (\d+), kCheckSiteMs = (\d+);""").find(java.io.File("../tests/p25/p25_test.cpp").readText())
        val p = P25CheckTiming()
        assertEquals(listOf(p.lockMs, p.tsduMs, p.siteMs), p25!!.groupValues.drop(1).map { it.toLong() })
    }

    /** TETRA and P25 stay only on a control channel: a carrier in sync without one can carry calls. */
    @Test fun bestCarrierWithoutInSync() {
        fun c(hz: Long, level: Float, state: CarrierState, info: String? = null) = FoundCarrier(hz, hz, level, state, info)
        assertNull(bestCarrier(listOf(c(1, 40f, CarrierState.NO_SYNC), c(2, 30f, CarrierState.IN_SYNC)), inSync = false))
        assertEquals(3L, bestCarrier(listOf(c(2, 30f, CarrierState.IN_SYNC), c(3, 10f, CarrierState.CONTROL)), inSync = false)?.freqHz)
    }

    @Test fun tetraCheckDecidesAsSoonAsItCan() {
        val t = TetraCheckTiming(lockMs = 1_000, cellMs = 1_500, infoMs = 1_200)
        val none = TetraStats()
        val bursts = TetraStats(bursts = 40, locked = true, freqErrHz = 310)
        val sync = TetraCell(valid = true, mcc = 901, mnc = 77, colour = 5)
        val cell = sync.copy(sysinfo = true, la = 12, dlHz = 425_512_500)
        // nothing: no bursts after lockMs, not before
        TetraCheck(t).let { k ->
            assertNull(k.step(900, none, TetraCell()))
            assertEquals(CarrierState.NO_SYNC, k.step(1_000, none, TetraCell())?.state)
        }
        // bursts, never a cell: cellMs after the bursts (not after the start)
        TetraCheck(t).let { k ->
            assertNull(k.step(800, bursts, TetraCell()))
            assertNull(k.step(2_200, bursts, TetraCell()))
            val r = k.step(2_300, bursts, TetraCell())
            assertEquals(CarrierState.IN_SYNC, r?.state)
            assertNull(r?.info)
            assertEquals(310, r?.freqErrHz)
        }
        // the cell with its SYSINFO: at once, with it
        TetraCheck(t).let { k ->
            assertNull(k.step(300, bursts, TetraCell()))
            assertNull(k.step(1_300, bursts, sync))
            val r = k.step(1_600, bursts, cell)
            assertEquals(CarrierState.CONTROL, r?.state)
            assertEquals(cell, r?.info)
        }
        // a cell whose SYSINFO does not come: infoMs after the cell, with what the SYNC gave
        TetraCheck(t).let { k ->
            assertNull(k.step(300, bursts, sync))
            assertNull(k.step(1_400, bursts, sync))
            val r = k.step(1_500, bursts, sync)
            assertEquals(CarrierState.CONTROL, r?.state)
            assertEquals(sync, r?.info)
        }
    }

    @Test fun p25CheckDecidesAsSoonAsItCan() {
        val t = P25CheckTiming(lockMs = 500, tsduMs = 800, siteMs = 2_000)
        val none = P25Stats()
        val voice = P25Stats(syncs = 5, du = listOf(1L, 0L, 4L, 0L, 0L, 0L), freqErrHz = -120)
        val control = P25Stats(syncs = 20, du = listOf(0L, 0L, 0L, 20L, 0L, 0L), locked = true, freqErrHz = 75)
        val site = P25Site(valid = true, nac = 0x293, wacn = 0xBEE07, sysid = 0x3A1, rfss = 4, site = 17)
        // nothing: no sync after lockMs, not before
        P25Check(t).let { k ->
            assertNull(k.step(400, none, P25Site()))
            assertEquals(CarrierState.NO_SYNC, k.step(500, none, P25Site())?.state)
        }
        // a voice carrier: frames, never trunking data, tsduMs after the first frame
        P25Check(t).let { k ->
            assertNull(k.step(300, voice, P25Site(nac = 0x2A5)))
            assertNull(k.step(1_000, voice, P25Site(nac = 0x2A5)))
            val r = k.step(1_100, voice, P25Site(nac = 0x2A5))
            assertEquals(CarrierState.IN_SYNC, r?.state)
            assertNull("nothing of a voice carrier is kept", r?.info)
            assertEquals(-120, r?.freqErrHz)
        }
        // a control channel: the site at once when shown
        P25Check(t).let { k ->
            assertNull(k.step(100, control, P25Site(nac = 0x293)))
            val r = k.step(2_100, control, site)
            assertEquals(CarrierState.CONTROL, r?.state)
            assertEquals(site, r?.info)
        }
        // trunking data, the site not shown in time: control channel without one, siteMs after the first TSDU
        P25Check(t).let { k ->
            assertNull(k.step(100, voice, P25Site()))
            assertNull(k.step(300, control, P25Site(nac = 0x293)))
            assertNull(k.step(2_200, control, P25Site(nac = 0x293)))
            val r = k.step(2_300, control, P25Site(nac = 0x293))
            assertEquals(CarrierState.CONTROL, r?.state)
            assertNull(r?.info)
        }
    }

    /** What the decoder says on a carrier of the band: control channels carry a name. */
    private data class OnAir(val hz: Long, val snrDb: Double, val name: String?)

    /**
     * One pass over 420.0-422.0 MHz. The band: Tetrapol carriers off the raster (2.6 to 6.3 kHz
     * from the nearest 12.5 kHz position) and on it, from 8 to 33 dB; two of them 12.5 kHz apart; an unmodulated spur,
     * a 22 kHz wide signal and a Tetrapol carrier just outside the range. The fake decoder is in
     * sync within 1.5 kHz of a carrier of 8 dB or more and names the control channels.
     */
    @Test fun passOverASyntheticBandListsEveryCarrierOnce() = runBlocking {
        val tetrapol = listOf(
            OnAir(420_233_700, 30.0, "A"),       // control channel, off the raster
            OnAir(420_581_200, 11.0, null),      // traffic, off the raster
            OnAir(420_906_900, 8.0, null),       // weak
            OnAir(421_118_000, 16.0, null),      // neighbours 12.5 kHz apart
            OnAir(421_130_500, 12.0, null),
            OnAir(421_402_600, 33.0, null),
            OnAir(421_787_500, 20.0, "B"),       // control channel on the raster
        )
        val band = SyntheticBand(seed = 7)
        tetrapol.forEach { band.carriers += SyntheticBand.Carrier(it.hz, SyntheticBand.Kind.GMSK, it.snrDb) }
        band.carriers += SyntheticBand.Carrier(420_700_000, SyntheticBand.Kind.CW, 25.0)
        band.carriers += SyntheticBand.Carrier(421_600_000, SyntheticBand.Kind.WIDE, 25.0)
        band.carriers += SyntheticBand.Carrier(422_060_000, SyntheticBand.Kind.GMSK, 25.0)
        val from = 420_000_000L
        val to = 422_000_000L
        val looks = mutableListOf<Long>()
        val checks = mutableListOf<Long>()
        var lastProgress: CarrierSearchProgress? = null
        val host = object : CarrierSearch.Host<String> {
            override suspend fun look(centerHz: Long, dwellMs: Int): Pair<FloatArray, FloatArray> {
                assertEquals(SearchProfile.SHORT_DWELL_MS, dwellMs)
                looks += centerHz
                return band.searchSpectrum(centerHz, dwellMs, looks.size)
            }

            override suspend fun check(hz: Long): CarrierCheck<String> {
                checks += hz
                val near = tetrapol.filter { abs(it.hz - hz) <= 1_500 }.minByOrNull { abs(it.hz - hz) } ?: return CarrierCheck(CarrierState.NO_SYNC)
                return CarrierCheck(if (near.name != null) CarrierState.CONTROL else CarrierState.IN_SYNC, near.name, (near.hz - hz).toInt())
            }

            override fun update(progress: CarrierSearchProgress, carriers: List<FoundCarrier<String>>) { lastProgress = progress }
            override fun now(): Long = 0
        }
        val list = CarrierSearch(profile, host).run(from, to, band.rate)
        assertEquals("every window looked at once", planSearchWindows(from, to, band.rate), looks)
        assertTrue("finished: $lastProgress", lastProgress?.done == true)
        // every Tetrapol carrier in the range listed once, where it is, with what the decoder said
        for (t in tetrapol) {
            val found = list.filter { abs(it.freqHz - t.hz) <= 1_000 }
            assertEquals("${t.hz}: ${list.map { it.freqHz }}", 1, found.size)
            val f = found.single()
            assertEquals("${t.hz} listed at", (t.hz + 50) / 100 * 100, f.freqHz)
            assertTrue("${t.hz} measured at ${f.measuredHz}", abs(f.measuredHz - t.hz) <= 1_000)
            assertEquals(if (t.name != null) CarrierState.CONTROL else CarrierState.IN_SYNC, f.state)
            assertEquals(t.name, f.info)
        }
        // nothing else: not the spur, the wide signal or the carrier outside the range, nothing twice
        assertEquals(list.map { it.freqHz }.toString(), tetrapol.size, list.size)
        assertEquals("one check per carrier: $checks", tetrapol.size, checks.size)
        // the levels follow the carriers' strength
        val level = { hz: Long -> list.first { abs(it.freqHz - hz) <= 1_000 }.levelDb }
        assertTrue(level(421_402_600) > level(421_118_000) && level(421_118_000) > level(420_906_900))
        assertEquals("A", bestCarrier(list)?.info)
    }

    /**
     * One pass of [profile] over [from]..[to] against a fake decoder that is in sync within 1.5 kHz
     * of a carrier of [onAir] and names the control channels; returns the list and the checks.
     */
    private fun pass(profile: SearchProfile, band: SyntheticBand, onAir: List<OnAir>, from: Long, to: Long): Pair<List<FoundCarrier<String>>, List<Long>> = runBlocking {
        val checks = mutableListOf<Long>()
        var looks = 0
        val host = object : CarrierSearch.Host<String> {
            override suspend fun look(centerHz: Long, dwellMs: Int) = band.searchSpectrum(centerHz, dwellMs, ++looks)
            override suspend fun check(hz: Long): CarrierCheck<String> {
                checks += hz
                val near = onAir.filter { abs(it.hz - hz) <= 1_500 }.minByOrNull { abs(it.hz - hz) } ?: return CarrierCheck(CarrierState.NO_SYNC)
                return CarrierCheck(if (near.name != null) CarrierState.CONTROL else CarrierState.IN_SYNC, near.name, (near.hz - hz).toInt())
            }
            override fun update(progress: CarrierSearchProgress, carriers: List<FoundCarrier<String>>) {}
            override fun now(): Long = 0
        }
        CarrierSearch(profile, host).run(from, to, band.rate) to checks
    }

    /** Every carrier of [onAir] listed once at [listed], with what the decoder said; nothing else, one check each. */
    private fun assertListed(list: List<FoundCarrier<String>>, checks: List<Long>, onAir: List<OnAir>, listed: (Long) -> Long) {
        for (t in onAir) {
            val found = list.filter { abs(it.freqHz - t.hz) <= 1_000 }
            assertEquals("${t.hz}: ${list.map { it.freqHz }}", 1, found.size)
            assertEquals("${t.hz} listed at", listed(t.hz), found.single().freqHz)
            assertTrue("${t.hz} measured at ${found.single().measuredHz}", abs(found.single().measuredHz - t.hz) <= 1_000)
            assertEquals(if (t.name != null) CarrierState.CONTROL else CarrierState.IN_SYNC, found.single().state)
            assertEquals(t.name, found.single().info)
        }
        assertEquals(list.map { it.freqHz }.toString(), onAir.size, list.size)
        assertEquals("one check per carrier: $checks", onAir.size, checks.size)
    }

    /**
     * TETRA over 425.0-427.0 MHz: carriers with each offset of the 6.25 kHz grid and beside it,
     * from 10 to 30 dB, two neighbours in adjacent channels (one 8 dB stronger); a Tetrapol and a P25
     * carrier (too narrow), a line, and a TETRA carrier just outside the range. Every TETRA carrier
     * once, named on the 6.25 kHz grid; the narrow ones and the line are not checked.
     */
    @Test fun tetraPassListsEveryTetraCarrierOnce() {
        val tetra = listOf(
            OnAir(425_212_500, 25.0, "A"),       // a 25 kHz channel with +12.5 kHz offset
            OnAir(425_500_000, 22.0, "B"),       // neighbours 25 kHz apart
            OnAir(425_525_000, 14.0, null),      // a second carrier of B
            OnAir(426_106_250, 18.0, "C"),       // +6.25 kHz offset
            OnAir(426_437_500, 10.0, null),      // weak
            OnAir(426_734_400, 30.0, "D"),       // off the grid (3.1 kHz from it)
        )
        val band = SyntheticBand(seed = 11)
        tetra.forEach { band.carriers += SyntheticBand.Carrier(it.hz, SyntheticBand.Kind.TETRA, it.snrDb) }
        band.carriers += SyntheticBand.Carrier(425_800_000, SyntheticBand.Kind.GMSK, 25.0)
        band.carriers += SyntheticBand.Carrier(425_900_000, SyntheticBand.Kind.C4FM, 25.0)
        band.carriers += SyntheticBand.Carrier(426_000_000, SyntheticBand.Kind.CW, 25.0)
        band.carriers += SyntheticBand.Carrier(427_080_000, SyntheticBand.Kind.TETRA, 25.0)
        val (list, checks) = pass(SearchProfile.TETRA, band, tetra, 425_000_000, 427_000_000)
        assertListed(list, checks, tetra) { hz -> if (hz % 6_250 == 0L) hz else (hz + 50) / 100 * 100 }
    }

    /**
     * P25 over 851.0-853.0 MHz: C4FM carriers on and off the 12.5 kHz raster, from 10 to 30 dB, two
     * 12.5 kHz apart; a TETRA carrier (too wide), a line, and a P25 carrier just outside the range.
     */
    @Test fun p25PassListsEveryP25CarrierOnce() {
        val p25 = listOf(
            OnAir(851_312_500, 26.0, "S1"),      // control channel on the raster
            OnAir(851_612_500, 18.0, null),      // neighbours 12.5 kHz apart (voice carriers)
            OnAir(851_625_000, 12.0, null),
            OnAir(852_003_900, 22.0, "S2"),      // off the raster
            OnAir(852_437_500, 10.0, null),      // weak
        )
        val band = SyntheticBand(seed = 13)
        p25.forEach { band.carriers += SyntheticBand.Carrier(it.hz, SyntheticBand.Kind.C4FM, it.snrDb) }
        band.carriers += SyntheticBand.Carrier(851_900_000, SyntheticBand.Kind.TETRA, 25.0)
        band.carriers += SyntheticBand.Carrier(852_200_000, SyntheticBand.Kind.CW, 25.0)
        band.carriers += SyntheticBand.Carrier(853_060_000, SyntheticBand.Kind.C4FM, 25.0)
        val (list, checks) = pass(SearchProfile.P25, band, p25, 851_000_000, 853_000_000)
        assertListed(list, checks, p25) { hz -> if (hz % 12_500 == 0L) hz else (hz + 50) / 100 * 100 }
        assertEquals("S1", bestCarrier(list, inSync = false)?.info)
    }
}

/**
 * A band of synthetic carriers as a stick window shows it, and the searches' spectrum of it as
 * search_spectrum.cpp computes it (4096-point Hann, every sample of the dwell, mean and maximum,
 * same scale; the host test `search` checks the C++ class, SearchComparisonTest has the same port).
 * For the carrier searches' tests: continuous carriers at absolute frequencies, the window centre
 * chosen per look.
 */
internal class SyntheticBand(val rate: Int = 1_920_000, private val seed: Int = 1) {
    enum class Kind {
        /** Tetrapol: GMSK 8 kbit/s, ±2 kHz (h = 0.5), each transition smoothed over a bit. */
        GMSK,
        /** An unmodulated line (a spur, a bare carrier). */
        CW,
        /** About 22 kHz wide (TETRA-like): 4-level FSK at 18 ksym/s, ±3 and ±9 kHz. */
        WIDE,
        /** TETRA: pi/4-DQPSK at 18 ksym/s with root raised cosine pulses (roll-off 0.35), about 22 kHz at -10 dB. */
        TETRA,
        /** P25 phase 1: C4FM, 4800 sym/s at ±600 and ±1800 Hz, each transition smoothed over a symbol; about 8 kHz. */
        C4FM,
    }

    /** One carrier: [snrDb] in 12.5 kHz of noise. */
    data class Carrier(val hz: Long, val kind: Kind, val snrDb: Double)

    val carriers = mutableListOf<Carrier>()

    private val sigma = 0.04  // noise per component, full scale 1 (about 5 LSB)

    /** cu8-like samples (rounded, clipped) of [samples] at a stick centred on [centerHz], as floats like cu8ToComplex. */
    fun render(centerHz: Long, samples: Int, look: Int = 0): Pair<FloatArray, FloatArray> {
        val re = DoubleArray(samples)
        val im = DoubleArray(samples)
        val rnd = Random(seed * 1_000_003 + look)
        for (c in carriers) {
            val off = (c.hz - centerHz).toDouble()
            if (kotlin.math.abs(off) > rate / 2.0) continue
            val amp = sqrt(10.0.pow(c.snrDb / 10) * 2 * sigma * sigma * 12_500 / rate)
            if (c.kind == Kind.TETRA) { linear(off, amp, rnd, re, im); continue }
            val (symRate, devs) = when (c.kind) {
                Kind.GMSK -> 8000.0 to doubleArrayOf(-2000.0, 2000.0)
                Kind.CW -> 1.0 to doubleArrayOf(0.0)
                Kind.WIDE -> 18_000.0 to doubleArrayOf(-9000.0, -3000.0, 3000.0, 9000.0)
                Kind.C4FM -> 4800.0 to doubleArrayOf(-1800.0, -600.0, 600.0, 1800.0)
                Kind.TETRA -> error("linear")
            }
            val sps = rate / symRate
            var ph = rnd.nextDouble() * 2 * PI
            var prev = devs[rnd.nextInt(devs.size)]
            var cur = prev
            var nextSym = rnd.nextDouble() * sps
            var symStart = nextSym - sps
            for (i in 0 until samples) {
                if (i >= nextSym) { prev = cur; cur = devs[rnd.nextInt(devs.size)]; symStart = nextSym; nextSym += sps }
                val t = (i - symStart) / sps
                val dev = if (t >= 1) cur else prev + (cur - prev) * (0.5 - 0.5 * cos(PI * t))
                ph += 2 * PI * (off + dev) / rate
                re[i] += amp * cos(ph)
                im[i] += amp * sin(ph)
            }
        }
        val g = Random(seed * 7919 + look * 31 + 1)
        fun gauss() = sqrt(-2 * ln(g.nextDouble().coerceAtLeast(1e-300))) * cos(2 * PI * g.nextDouble())
        fun q(v: Double): Float = ((127.4 + 128 * v + 128 * sigma * gauss()).roundToInt().coerceIn(0, 255) - 127.4f) / 128f
        return FloatArray(samples) { q(re[it]) } to FloatArray(samples) { q(im[it]) }
    }

    /**
     * A TETRA carrier at [off] into [re]/[im]: pi/4-DQPSK symbols at 18 ksym/s, each a root raised
     * cosine pulse (roll-off 0.35, 4 symbols to each side) of mean power [amp]².
     */
    private fun linear(off: Double, amp: Double, rnd: Random, re: DoubleArray, im: DoubleArray) {
        val sps = rate / 18_000.0
        val span = 4
        val first = -span - 1
        val count = (re.size / sps).toInt() + 2 * span + 2
        var ph = rnd.nextDouble() * 2 * PI
        val sr = DoubleArray(count)
        val si = DoubleArray(count)
        for (k in 0 until count) {
            ph += (2 * rnd.nextInt(4) + 1) * PI / 4
            sr[k] = cos(ph); si[k] = sin(ph)
        }
        val t0 = rnd.nextDouble() * sps
        val a = 0.35
        fun rrc(t: Double): Double = when {
            abs(t) < 1e-9 -> 1 - a + 4 * a / PI
            abs(abs(t) - 1 / (4 * a)) < 1e-6 -> a / sqrt(2.0) * ((1 + 2 / PI) * sin(PI / (4 * a)) + (1 - 2 / PI) * cos(PI / (4 * a)))
            else -> (sin(PI * t * (1 - a)) + 4 * a * t * cos(PI * t * (1 + a))) / (PI * t * (1 - 16 * a * a * t * t))
        }
        // the pulse in steps of 1/16 sample, the nearest one taken
        val res = 16
        val table = DoubleArray((2 * span + 1) * sps.toInt() * res + 2 * res) { rrc((it.toDouble() / res - (span + 0.5) * sps) / sps) }
        for (i in re.indices) {
            val pos = (i - t0) / sps                 // symbol time of this sample
            val k0 = kotlin.math.floor(pos).toInt()
            var vr = 0.0
            var vi = 0.0
            for (k in k0 - span..k0 + span) {
                val idx = k - first
                if (idx !in 0 until count) continue
                val d = (pos - k) * sps + (span + 0.5) * sps   // samples from the table's start
                val ti = (d * res).roundToInt()
                if (ti !in table.indices) continue
                vr += sr[idx] * table[ti]
                vi += si[idx] * table[ti]
            }
            val w = 2 * PI * off * i / rate
            val cw = cos(w)
            val sw = sin(w)
            re[i] += amp * (vr * cw - vi * sw)
            im[i] += amp * (vr * sw + vi * cw)
        }
    }

    /** The searches' spectrum of a window centred on [centerHz] over [dwellMs]: mean and maximum in dB, DC in the middle. */
    fun searchSpectrum(centerHz: Long, dwellMs: Int, look: Int = 0): Pair<FloatArray, FloatArray> {
        val n = NativeSdr.SEARCH_BINS
        val frames = kotlin.math.ceil(dwellMs * rate / 1000.0 / n).toInt()
        val (re, im) = render(centerHz, frames * n, look)
        val sum = DoubleArray(n)
        val mx = DoubleArray(n)
        val p = DoubleArray(n)
        for (f in 0 until frames) {
            power(re, im, f * n, p)
            for (k in 0 until n) { sum[k] += p[k]; if (p[k] > mx[k]) mx[k] = p[k] }
        }
        return shiftDb(sum, 1.0 / frames) to shiftDb(mx, 1.0)
    }

    private val n = NativeSdr.SEARCH_BINS
    private val cosT = DoubleArray(n / 2) { cos(-2 * PI * it / n) }
    private val sinT = DoubleArray(n / 2) { sin(-2 * PI * it / n) }
    // Hann window normalised to a sum of 1, as in search_spectrum.cpp
    private val window = DoubleArray(n) { 0.5 - 0.5 * cos(2 * PI * it / (n - 1)) }.let { w -> val s = w.sum(); DoubleArray(n) { w[it] / s } }

    private fun shiftDb(p: DoubleArray, scale: Double) = FloatArray(p.size) { (10 * log10(p[(it + p.size / 2) % p.size] * scale + 1e-12)).toFloat() }

    /** |X|^2 per bin of the windowed frame starting at sample [start] (natural order). */
    private fun power(re0: FloatArray, im0: FloatArray, start: Int, out: DoubleArray) {
        val re = DoubleArray(n) { re0[start + it] * window[it] }
        val im = DoubleArray(n) { im0[start + it] * window[it] }
        var j = 0
        for (i in 1 until n) {
            var bit = n shr 1
            while (j and bit != 0) { j = j xor bit; bit = bit shr 1 }
            j = j or bit
            if (i < j) { var t = re[i]; re[i] = re[j]; re[j] = t; t = im[i]; im[i] = im[j]; im[j] = t }
        }
        var len = 2
        while (len <= n) {
            val step = n / len
            for (i in 0 until n step len) for (k in 0 until len / 2) {
                val c = cosT[k * step]; val s = sinT[k * step]
                val a = i + k; val b = a + len / 2
                val xr = re[b] * c - im[b] * s; val xi = re[b] * s + im[b] * c
                re[b] = re[a] - xr; im[b] = im[a] - xi
                re[a] += xr; im[a] += xi
            }
            len = len shl 1
        }
        for (k in 0 until n) out[k] = re[k] * re[k] + im[k] * im[k]
    }
}
