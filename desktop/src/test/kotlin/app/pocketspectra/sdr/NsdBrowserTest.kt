// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.sdr

import java.net.Inet4Address
import java.net.InetAddress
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
        // a resolver that would answer every name with an address of the own network: only the
        // numeric check keeps host names (and short forms like "192.168.1") from being looked up
        val asked = mutableListOf<String>()
        val anything: (String) -> InetAddress? = { asked += it; InetAddress.getByAddress(byteArrayOf(192.toByte(), 168.toByte(), 1, 5)) }
        assertNull(NsdBrowser.parse(line("a", addr = "printer.local"), lan, anything))
        assertNull(NsdBrowser.parse(line("a", addr = "192.168.1"), lan, anything))
        assertEquals(emptyList<String>(), asked)
        assertEquals("192.168.1.5", NsdBrowser.parse(line("a"), lan, anything)?.host)
    }

    @Test fun nothingAfterStop() {
        val found = mutableListOf<FoundServer>()
        lateinit var b: NsdBrowser
        b = NsdBrowser(lan) { found += it; b.stop() }
        // the second line is read after the first report stopped the browser
        b.read(java.io.BufferedReader(java.io.StringReader(line("eins", addr = "192.168.1.5") + "\n" + line("zwei", addr = "192.168.1.6") + "\n")))
        assertEquals(listOf("eins"), found.map { it.name })
        val later = mutableListOf<FoundServer>()
        val stopped = NsdBrowser(lan) { later += it }.apply { stop() }
        stopped.read(java.io.BufferedReader(java.io.StringReader(line("drei") + "\n")))
        assertEquals(emptyList<FoundServer>(), later)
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
