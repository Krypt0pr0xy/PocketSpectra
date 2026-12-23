// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.ui

import app.pocketspectra.sat.Pass
import app.pocketspectra.sdr.isAptPicture
import org.junit.Assert.assertEquals
import org.junit.Test

/** Weather satellites: which pass offers its start (card and dialog alike), which picture has two channels. */
class PassStartTest {
    private val min = 60_000L
    private val pass = Pass(aos = 100 * min, los = 112 * min, tca = 106 * min, maxElevation = 40.0, aosAzimuth = 10.0, losAzimuth = 170.0)

    @Test fun onlyAPassNowOrSoonAndNotDuringAnother() {
        assertEquals("tomorrow's pass", false, passStartable(pass, 0, receiving = false))
        assertEquals("16 minutes before", false, passStartable(pass, 84 * min, receiving = false))
        assertEquals("15 minutes before: waits for the rise", true, passStartable(pass, 85 * min, receiving = false))
        assertEquals("in the sky", true, passStartable(pass, 105 * min, receiving = false))
        assertEquals("over", false, passStartable(pass, 113 * min, receiving = false))
        assertEquals("another pass is being received", false, passStartable(pass, 105 * min, receiving = true))
    }

    @Test fun onlyAptPicturesHaveTwoChannels() {
        assertEquals(true, isAptPicture(2080))
        assertEquals(false, isAptPicture(1568))
    }
}
