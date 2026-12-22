// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.desktop

import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Test

class DisplayScaleTest {
    private fun detect(env: Map<String, String> = emptyMap(), files: Map<String, String> = emptyMap(), xrdb: String? = null) =
        DisplayScale.detect(mapOf("HOME" to "/h") + env, { files[it] }, { if (it.first() == "xrdb") xrdb else null })

    @Test fun nothingSaysSo() = assertNull(detect())

    @Test fun kdeWaylandXwaylandScale() =
        assertEquals(1.5, detect(files = mapOf("/h/.config/kwinrc" to "[Compositing]\nScale=9\n\n[Xwayland]\nScale=1.5\n"))!!, 0.0)

    @Test fun xftDpi() {
        assertEquals(2.0, detect(xrdb = "Xcursor.size:\t24\nXft.dpi:\t192\n")!!, 0.0)
        assertNull(detect(xrdb = "Xft.dpi:\t96\n"))  // 100 %
    }

    @Test fun order() {
        // own choice first, also as percent; then GDK, Qt, KDE, Xft
        assertEquals(1.25, detect(mapOf("POCKETSPECTRA_SCALE" to "125%", "GDK_SCALE" to "2"))!!, 0.0)
        assertNull(detect(mapOf("POCKETSPECTRA_SCALE" to "1"), xrdb = "Xft.dpi: 192"))
        assertEquals(2.0, detect(mapOf("GDK_SCALE" to "2"), xrdb = "Xft.dpi: 144")!!, 0.0)
        assertEquals(1.75, detect(mapOf("QT_SCREEN_SCALE_FACTORS" to "eDP-1=1.75;HDMI-1=1;"))!!, 0.0)
    }

    @Test fun parsers() {
        assertEquals(1.5, DisplayScale.screenFactors("1;1,5")!!, 0.0)
        assertEquals("2", DisplayScale.iniValue("[A]\nScale=1\n[Xwayland]\nScale = 2\n", "Xwayland", "Scale"))
    }
}
