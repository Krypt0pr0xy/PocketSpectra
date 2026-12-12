// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.sdr

import java.net.Inet4Address
import kotlin.test.Test
import kotlin.test.assertEquals
import kotlin.test.assertNull

class NsdBrowserTest {
    private val lan: (Inet4Address) -> Boolean = { a -> ScanPlan.allows(byteArrayOf(192.toByte(), 168.toByte(), 1, 20), 24, a.address) }

    private fun line(name: String, addr: String = "192.168.1.5", port: String = "1234") =
        "=;eth0;IPv4;$name;_rtl_tcp._tcp;local;host.local;$addr;$port;"

    @Test fun reportsAServerOfTheOwnNetwork() {
        assertEquals(FoundServer("192.168.1.5", 1234, "rtl_tcp", "Stick im Keller"), NsdBrowser.parse(line("Stick\\032im\\032Keller"), lan))
    }

    @Test fun leavesOutOtherNetworksPortsAndLines() {
        assertNull(NsdBrowser.parse(line("a", addr = "10.0.0.5"), lan))
        assertNull(NsdBrowser.parse(line("a", addr = "8.8.8.8"), lan))
        assertNull(NsdBrowser.parse(line("a", port = "0"), lan))
        assertNull(NsdBrowser.parse(line("a", port = "70000"), lan))
        assertNull(NsdBrowser.parse("+;eth0;IPv4;a;_rtl_tcp._tcp;local", lan))
        assertNull(NsdBrowser.parse(line("a").replace("IPv4", "IPv6"), lan))
    }

    @Test fun takesOnlyANumericAddress() {
        // a host name would make getByName ask the resolver
        assertNull(NsdBrowser.parse(line("a", addr = "printer.local"), lan))
        assertNull(NsdBrowser.parse(line("a", addr = "192.168.1"), lan))
    }

    @Test fun cleansTheNameAsOnAndroid() {
        // umlaut as UTF-8 bytes, a dot, a direction override (U+202E = \226\128\174)
        assertEquals("Küche.2", NsdBrowser.parse(line("K\\195\\188che\\.2\\226\\128\\174"), lan)?.name)
        assertNull(NsdBrowser.parse(line(""), lan)?.name)
        assertNull(NsdBrowser.parse(line("\\032\\009"), lan)?.name)
        assertEquals(ScanPlan.NAME_MAX, NsdBrowser.parse(line("x".repeat(80)), lan)?.name?.length)
    }

    @Test fun unescapesAvahiNames() {
        assertEquals("a b", NsdBrowser.unescape("a\\032b"))
        assertEquals("a\\b", NsdBrowser.unescape("a\\\\b"))
        assertEquals("ä", NsdBrowser.unescape("\\195\\164"))
        assertEquals("ä", NsdBrowser.unescape("ä"))
        // not a three-digit escape: the backslash quotes the next character, a last one stays
        assertEquals("x12", NsdBrowser.unescape("x\\12"))
        assertEquals("x\\", NsdBrowser.unescape("x\\"))
    }
}
