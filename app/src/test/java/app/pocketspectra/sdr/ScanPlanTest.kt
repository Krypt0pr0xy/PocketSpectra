// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.sdr

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

/** Which addresses the rtl_tcp search may ask: only the own private subnet, never more than a /24. */
class ScanPlanTest {
    private fun ip(s: String) = s.split('.').map { it.toInt().toByte() }.toByteArray()

    @Test fun onlyPrivateRanges() {
        for (a in listOf("10.0.0.5", "172.16.1.2", "172.31.255.1", "192.168.1.20")) assertTrue(a, ScanPlan.isPrivate(ip(a)))
        for (a in listOf("8.8.8.8", "172.15.0.1", "172.32.0.1", "192.169.1.1", "100.64.0.1", "169.254.1.1", "11.0.0.1")) assertFalse(a, ScanPlan.isPrivate(ip(a)))
    }

    @Test fun publicNetworkIsNeverAsked() {
        assertEquals(emptyList<String>(), ScanPlan.hosts(ip("81.2.69.10"), 24))
        assertEquals(emptyList<String>(), ScanPlan.hosts(ip("100.64.3.7"), 10))
        assertEquals(emptyList<String>(), ScanPlan.hosts(ip("169.254.10.10"), 16))
    }

    @Test fun ownSlash24WithoutNetworkBroadcastAndSelf() {
        val h = ScanPlan.hosts(ip("192.168.1.20"), 24)
        assertEquals(253, h.size)
        assertEquals("192.168.1.1", h.first())
        assertEquals("192.168.1.254", h.last())
        assertFalse("192.168.1.20" in h)
        assertTrue(h.all { it.startsWith("192.168.1.") })
    }

    @Test fun largerNetworkIsCutToTheOwnSlash24() {
        val h = ScanPlan.hosts(ip("10.4.7.9"), 8)
        assertEquals(253, h.size)
        assertTrue(h.all { it.startsWith("10.4.7.") })
    }

    @Test fun smallerNetworkStaysInside() {
        // 192.168.1.64/26: .65 to .126
        val h = ScanPlan.hosts(ip("192.168.1.70"), 26)
        assertEquals(61, h.size)
        assertEquals("192.168.1.65", h.first())
        assertEquals("192.168.1.126", h.last())
        assertEquals(listOf("192.168.1.11"), ScanPlan.hosts(ip("192.168.1.10"), 31))
        assertEquals(emptyList<String>(), ScanPlan.hosts(ip("192.168.1.10"), 32))
    }

    @Test fun limits() {
        assertTrue(ScanPlan.MAX_HOSTS <= 254)
        assertTrue(ScanPlan.PARALLEL in 1..32)
        assertEquals(emptyList<String>(), ScanPlan.hosts(ip("192.168.1.10"), 40))
        assertEquals(emptyList<String>(), ScanPlan.hosts(byteArrayOf(1, 2, 3), 24))
    }

    @Test fun announcedAndSweptServerIsListedOnce() {
        val nsd = FoundServer("192.168.1.20", 1234, "rtl_tcp", "pi-dachboden")
        val swept = FoundServer("192.168.1.20", 1234, "R828D")
        val other = FoundServer("192.168.1.7", 1234, "R820T")
        val m = ScanPlan.merge(listOf(nsd), listOf(swept, other))
        assertEquals(listOf("192.168.1.7:1234", "192.168.1.20:1234"), m.map { it.address })
        assertEquals("pi-dachboden", m[1].name)
        assertEquals("R828D", m[1].tuner)
    }

    @Test fun announcedServerMustBeInTheSweptSubnet() {
        val own = ip("192.168.1.20")
        assertTrue(ScanPlan.allows(own, 24, ip("192.168.1.7")))
        for (a in listOf("192.168.1.20", "192.168.1.0", "192.168.1.255", "192.168.2.7", "10.0.0.3", "203.0.113.5", "127.0.0.1", "169.254.1.2", "0.0.0.0"))
            assertFalse(a, ScanPlan.allows(own, 24, ip(a)))
        // a /16 home network: only the own /24, as the sweep
        assertTrue(ScanPlan.allows(ip("10.4.7.9"), 16, ip("10.4.7.200")))
        assertFalse(ScanPlan.allows(ip("10.4.7.9"), 16, ip("10.4.8.1")))
        // on a public network nothing
        assertFalse(ScanPlan.allows(ip("81.2.69.10"), 24, ip("81.2.69.11")))
        assertFalse(ScanPlan.allows(own, 24, byteArrayOf(1, 2, 3)))
    }

    @Test fun announcedNamesAreCleaned() {
        assertEquals("pi-dachboden", ScanPlan.displayName("pi-dachboden"))
        assertEquals("Wohnzimmer Pi", ScanPlan.displayName("  Wohnzimmer\t\n  Pi\u0000 "))
        assertEquals("abc", ScanPlan.displayName("a\u202Eb\u200Bc\uE000"))
        assertEquals("Ünïcødé 名前", ScanPlan.displayName("Ünïcødé 名前"))
        assertEquals(null, ScanPlan.displayName("\u0007\u202E "))
        assertEquals(null, ScanPlan.displayName(null))
        val long = ScanPlan.displayName("x".repeat(200))!!
        assertEquals(ScanPlan.NAME_MAX, long.length)
        assertTrue(long.endsWith("…"))
    }

    private fun net(wifi: Boolean = true, ethernet: Boolean = false, vpn: Boolean = false, vararg a: Pair<String, Int>) =
        ScanPlan.Net(wifi, ethernet, vpn, a.map { ip(it.first) to it.second })

    private fun Pair<ByteArray, Int>?.text() = this?.let { (a, p) -> a.joinToString(".") { (it.toInt() and 0xFF).toString() } + "/$p" }

    @Test fun vpnOverWifiSearchesTheWifiSubnet() {
        // the active network is the VPN, which also reports the Wi-Fi transport
        val vpn = net(wifi = true, vpn = true, a = arrayOf("10.8.0.6" to 24))
        val wifi = net(wifi = true, a = arrayOf("192.168.1.20" to 24))
        assertEquals("192.168.1.20/24", ScanPlan.pickLan(listOf(vpn, wifi)).text())
        assertEquals(null, ScanPlan.pickLan(listOf(vpn)))
    }

    @Test fun onlyWifiOrEthernet() {
        val mobile = net(wifi = false, a = arrayOf("10.20.30.40" to 8))
        val lan = net(wifi = false, ethernet = true, a = arrayOf("172.16.5.9" to 16))
        assertEquals(null, ScanPlan.pickLan(listOf(mobile)))
        assertEquals("172.16.5.9/16", ScanPlan.pickLan(listOf(mobile, lan)).text())
        assertEquals(null, ScanPlan.pickLan(emptyList()))
    }

    @Test fun privateAddressIsPreferred() {
        val both = net(a = arrayOf("127.0.0.1" to 8, "81.2.69.10" to 24, "192.168.1.20" to 24))
        assertEquals("192.168.1.20/24", ScanPlan.pickLan(listOf(both)).text())
        val publicFirst = net(a = arrayOf("81.2.69.10" to 24))
        val privateLater = net(ethernet = true, wifi = false, a = arrayOf("10.0.0.7" to 24))
        assertEquals("10.0.0.7/24", ScanPlan.pickLan(listOf(publicFirst, privateLater)).text())
        // only public: still found, so the search can say the network is not private
        assertEquals("81.2.69.10/24", ScanPlan.pickLan(listOf(publicFirst)).text())
    }
}
