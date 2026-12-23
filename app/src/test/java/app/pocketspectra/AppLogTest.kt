// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Test

/** The error report must not contain the rtl_tcp server address. */
class AppLogTest {
    @Test
    fun serverAddressIsRemoved() {
        assertEquals(
            "Stick verbunden: rtl_tcp (Server), Tuner R828D",
            AppLog.redact("Stick verbunden: rtl_tcp 192.168.1.20:1234, Tuner R828D"),
        )
        assertEquals("rtl_tcp (Server), Tuner R820T", AppLog.redact("rtl_tcp beaglebone.local:1234, Tuner R820T"))
        // native line of older versions
        assertFalse(AppLog.redact("N I PocketSpectra: rtl_tcp: connected to 10.0.0.7:1234, tuner 6").contains("10.0.0.7"))
    }

    @Test
    fun serverNameAndIpv6AreRemoved() {
        AppLog.serverHost = "radio.example.org"
        try {
            assertFalse(AppLog.redact("Server radio.example.org nicht erreichbar").contains("example"))
            assertFalse(AppLog.redact("connect to [fd00::12]:1234 failed").contains("fd00"))
            AppLog.serverHost = "fd00::12"
            assertFalse(AppLog.redact("Server fd00::12 nicht erreichbar").contains("fd00"))
        } finally {
            AppLog.serverHost = null
        }
    }

    @Test
    fun otherTextStays() {
        val s = "UKW 100,400 MHz · Pegel -42 dB · Version 1.6.0"
        assertEquals(s, AppLog.redact(s))
    }

    /** A file over the limit keeps its newest part; a small one is left alone. */
    @Test
    fun longFileKeepsItsEnd() {
        val f = java.io.File.createTempFile("pocketspectra", ".log")
        try {
            f.writeText("alt\n".repeat(300) + "neu\n")
            AppLog.trim(f, max = 10_000, keep = 400)
            assertEquals(f.readText(), "alt\n".repeat(300) + "neu\n")
            AppLog.trim(f, max = 1_000, keep = 400)
            assertEquals(400L, f.length())
            assertEquals("neu\n", f.readText().takeLast(4))
        } finally {
            f.delete()
        }
    }
}
