// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.sdr

import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Test
import java.io.File

/** Issue #58: the details cache is pruned, photo addresses only from known https hosts. */
class AircraftCacheTest {
    @Test fun photoHosts() {
        val ok = "https://www.airport-data.com/images/aircraft/001/234/001234567.jpg"
        assertEquals(ok, photoUrlOk(ok))
        assertNull("plain http", photoUrlOk("http://www.airport-data.com/x.jpg"))
        assertNull("other host", photoUrlOk("https://evil.example/x.jpg"))
        assertNull("look-alike host", photoUrlOk("https://airport-data.com.evil.example/x.jpg"))
        assertNull("no address", photoUrlOk("not a url"))
    }

    /** Addresses dump1090 marks as not ICAO ("~") are not looked up: the services answer 404 for each. */
    @Test fun onlyIcaoAddressesAreLookedUp() {
        assertEquals(true, isIcaoAddress("3C6444"))
        assertEquals(false, isIcaoAddress("~2A1B3C"))
    }

    @Test fun cachePruned() {
        val dir = File(System.getProperty("java.io.tmpdir"), "acdb-" + System.nanoTime()).apply { mkdirs() }
        try {
            val now = 1_000_000_000_000L
            File(dir, "old.json").apply { writeText("{}"); setLastModified(now - 91L * 24 * 3600 * 1000) }
            File(dir, "new.json").apply { writeText("{}"); setLastModified(now - 1000) }
            pruneCache(dir, now)
            assertEquals(listOf("new.json"), dir.list()!!.toList())
        } finally { dir.deleteRecursively() }
    }

    /** Aircraft without a position keep their places in the list, whichever sent last. */
    @Test fun listOrderDoesNotFollowTheLastMessage() {
        fun plane(hex: String, seen: Double) = Aircraft(hex, null, null, false, null, null, null, null, null, null, seen, null, null, 1, null)
        val m = AircraftMemory()
        val first = m.update(listOf(plane("3c0002", 0.2), plane("3c0001", 5.0), plane("3c0003", 1.0)), 100_000, null).map { it.hex }
        val later = m.update(listOf(plane("3c0002", 4.0), plane("3c0001", 0.1), plane("3c0003", 9.0)), 101_000, null).map { it.hex }
        assertEquals(listOf("3c0001", "3c0002", "3c0003"), first)
        assertEquals(first, later)
    }
}
