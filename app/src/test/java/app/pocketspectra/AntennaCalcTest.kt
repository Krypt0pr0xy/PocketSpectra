// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra

import app.pocketspectra.data.AntennaCalc
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Test

/** Antenna lengths against hand-calculated values (λ/2 dipole, λ/4 groundplane, coax λ/4) and input parsing. */
class AntennaCalcTest {
    @Test fun wavelength() {
        assertEquals(2.0614, AntennaCalc.wavelength(145.44), 1e-3)
        assertEquals(0.2748, AntennaCalc.wavelength(1090.0), 1e-3)
    }

    @Test fun dipoleAndMonopole() {
        val d = AntennaCalc.designs(100.0, 0.95)
        // λ = 2.998 m -> dipole 1.424 m, arm 0.712 m
        assertEquals(1.424, d[0].parts[0].meters, 1e-3)
        assertEquals(0.712, d[0].parts[1].meters, 1e-3)
        assertEquals(0.712, d[1].parts[0].meters, 1e-3)
        assertEquals(1.780, d[2].parts[0].meters, 1e-3) // 5/8
        // coax stub ignores k: 0.25 * 2.998 * 0.66
        assertEquals(0.4947, d[5].parts[0].meters, 1e-3)
    }

    @Test fun formatting() {
        assertEquals("1,42 m", AntennaCalc.format(1.4241))
        assertEquals("52,1 cm", AntennaCalc.format(0.5213))
        assertEquals("6,5 cm", AntennaCalc.format(0.0653))
        assertEquals("8 mm", AntennaCalc.format(0.008))
    }

    @Test fun parsing() {
        assertEquals(145.5, AntennaCalc.parseMhz("145,5")!!, 1e-9)
        assertEquals(433.92, AntennaCalc.parseMhz(" 433.92 ")!!, 1e-9)
        assertNull(AntennaCalc.parseMhz("abc"))
        assertNull(AntennaCalc.parseMhz("0"))
    }
}
