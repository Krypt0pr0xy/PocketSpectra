// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.sdr

import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Test

class AutoGainTest {
    private val gains = listOf(0, 9, 14, 27, 37, 77, 87, 125, 144, 157, 166, 197, 207, 229, 254, 280, 297, 328, 338, 364, 372, 386, 402, 421, 434, 439, 445, 480, 496)

    @Test
    fun everyReceivingFunctionHasAProfile() {
        assertEquals(AutoGain.ADSB, AutoGain.profileFor(Function.ADSB))
        assertEquals(AutoGain.DAB, AutoGain.profileFor(Function.DAB))
        assertEquals(AutoGain.PACKET, AutoGain.profileFor(Function.ISM))
        assertEquals(AutoGain.PACKET, AutoGain.profileFor(Function.AIS))
        assertEquals(AutoGain.DIGITAL, AutoGain.profileFor(Function.TETRA))
        assertEquals(AutoGain.SAT, AutoGain.profileFor(Function.LRPT))
        assertEquals(AutoGain.ANALOG, AutoGain.profileFor(Function.RADIO))
        assertEquals(AutoGain.ANALOG, AutoGain.profileFor(Function.FT8))
        assertNull(AutoGain.profileFor(Function.IDLE))
        for (f in Function.entries) if (f != Function.IDLE) {
            val p = AutoGain.profileFor(f)!!
            assert(p.lowDbfs < p.highDbfs && p.clipUpMax < p.clipDown) { f }
        }
    }

    @Test
    fun clippingLowersTheGain() {
        val p = AutoGain.ADSB
        assertEquals(386, AutoGain.decide(p, 1e-3, -35.0, gains, 402))
        assertEquals(372, AutoGain.decide(p, 1e-2, -35.0, gains, 402))  // heavy: two steps
    }

    @Test
    fun levelWindowIsKept() {
        val p = AutoGain.ADSB
        assertEquals(421, AutoGain.decide(p, 0.0, -40.0, gains, 402))   // noise too low: up
        assertEquals(386, AutoGain.decide(p, 0.0, -20.0, gains, 402))   // too loud: down
        assertEquals(402, AutoGain.decide(p, 0.0, -28.0, gains, 402))   // inside: stay
        assertEquals(402, AutoGain.decide(p, 1e-4, -40.0, gains, 402))  // some clipping: no step up
        assertEquals(496, AutoGain.decide(p, 0.0, -60.0, gains, 496))   // at the top
        assertEquals(0, AutoGain.decide(p, 0.5, -1.0, gains, 0))        // at the bottom
    }

    @Test
    fun dabKeepsTheOfdmMeanNearMinus20() {
        val p = AutoGain.DAB
        assertEquals(297, AutoGain.decide(p, 0.0, -30.0, gains, 280))
        assertEquals(280, AutoGain.decide(p, 0.0, -20.0, gains, 280))
        assertEquals(254, AutoGain.decide(p, 0.0, -12.0, gains, 280))
    }

    @Test
    fun waitsForSettleAndInterval() {
        val ag = AutoGain(AutoGain.ADSB)
        ag.restart(0)
        ag.add(doubleArrayOf(0.1, -10.0, 1e6), 1_000)  // still settling: ignored
        assertNull(ag.next(5_000, gains, 402))
        ag.add(doubleArrayOf(0.0, -40.0, 1e6), 3_000)
        assertNull(ag.next(11_000, gains, 402))        // interval not over
        assertEquals(421, ag.next(12_000, gains, 402))
        assertNull(ag.next(30_000, gains, 421))        // nothing measured since
        ag.add(doubleArrayOf(0.0, -40.0, 0.0), 40_000)  // no samples: ignored
        assertNull(ag.next(50_000, gains, 421))
    }
}
