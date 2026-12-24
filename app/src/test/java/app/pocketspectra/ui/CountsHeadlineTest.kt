// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.ui

import org.junit.Assert.assertEquals
import org.junit.Test

/** Iridium and Wireless M-Bus: the card of the counts says "erkannt" only while the function runs. */
class CountsHeadlineTest {
    @Test fun recognitionOnlyWhileRunning() {
        app.pocketspectra.i18n.I18n.setForTest("de", emptyMap())
        assertEquals("Iridium erkannt", countsHeadline(active = true, recognised = true, yes = "Iridium erkannt", no = "Kein Iridium"))
        assertEquals("Kein Iridium", countsHeadline(active = true, recognised = false, yes = "Iridium erkannt", no = "Kein Iridium"))
        assertEquals("after Stop the last state is not shown as live", "Gestoppt", countsHeadline(active = false, recognised = true, yes = "Iridium erkannt", no = "Kein Iridium"))
        assertEquals("Gestoppt", countsHeadline(active = false, recognised = false, yes = "Iridium erkannt", no = "Kein Iridium"))
    }
}
