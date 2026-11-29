// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.data

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

/** Own map tile server (Settings → Karten): which addresses are taken and how a tile address is built. */
class TileServerTest {
    @Test fun addressNeedsHttpsAndThePlaceholders() {
        assertTrue(validTileServer("https://tile.openstreetmap.org/{z}/{x}/{y}.png"))
        assertTrue(validTileServer("https://maps.example.org:8443/styles/basic/{z}/{x}/{y}@2x.webp?key=abc"))
        assertFalse(validTileServer(""))                                           // empty = the default server
        assertFalse(validTileServer("http://192.168.1.20/{z}/{x}/{y}.png"))        // plain http is blocked by Android
        assertFalse(validTileServer("https://maps.example.org/tiles/"))
        assertFalse(validTileServer("https://maps.example.org/{z}/{x}.png"))
        assertFalse(validTileServer("https://maps.example.org/{z}/{x}/{y}.png oops"))
        assertFalse(validTileServer("maps.example.org/{z}/{x}/{y}.png"))
    }

    @Test fun tileAddress() {
        assertEquals("https://maps.example.org/8/134/88.png", tileUrl("https://maps.example.org/{z}/{x}/{y}.png", 8, 134, 88))
        assertEquals("https://maps.example.org/t?x=134&y=88&z=8", tileUrl("https://maps.example.org/t?x={x}&y={y}&z={z}", 8, 134, 88))
    }
}
