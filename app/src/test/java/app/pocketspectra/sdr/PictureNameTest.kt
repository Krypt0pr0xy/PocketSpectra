// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.sdr

import java.io.File
import org.junit.Assert.assertEquals
import org.junit.Test

/** A saved SSTV or fax picture keeps its frequency in the file name; older names still read. */
class PictureNameTest {
    @Test fun frequencyIsKeptInTheName() {
        val name = pictureFileName("20261228-101500", "PD 120", 145_800_000L)
        assertEquals("20261228-101500-PD_120~145800000.png", name)
        val img = pictureFromFile(File(name))
        assertEquals("PD 120", img.mode)
        assertEquals(145_800_000L, img.freqHz)
    }

    @Test fun olderNamesHaveNoFrequency() {
        val img = pictureFromFile(File("20261201-080000-Robot_36.png"))
        assertEquals("Robot 36", img.mode)
        assertEquals(0L, img.freqHz)
        assertEquals("20261201-080000-Martin_1.png", pictureFileName("20261201-080000", "Martin 1", 0))
        // a "~" in a label does not split it
        assertEquals("DWD 7880", pictureFromFile(File(pictureFileName("20261201-080000", "DWD~7880", 7_880_000L))).mode.replace('-', ' '))
    }
}
