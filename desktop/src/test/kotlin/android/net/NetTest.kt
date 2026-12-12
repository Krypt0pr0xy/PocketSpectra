// SPDX-License-Identifier: GPL-2.0-or-later
package android.net

import kotlin.test.Test
import kotlin.test.assertEquals
import kotlin.test.assertNull

class NetTest {
    private val header = "Iface\tDestination\tGateway \tFlags\tRefCnt\tUse\tMetric\tMask\t\tMTU\tWindow\tIRTT\n"

    @Test fun findsTheDefaultRouteWithTheLowestMetric() {
        val route = header +
            "docker0\t000011AC\t00000000\t0001\t0\t0\t0\t0000FFFF\t0\t0\t0\n" +
            "wlan0\t00000000\t0101A8C0\t0003\t0\t0\t600\t00000000\t0\t0\t0\n" +
            "eth0\t00000000\t0101A8C0\t0003\t0\t0\t100\t00000000\t0\t0\t0\n" +
            "eth0\t0001A8C0\t00000000\t0001\t0\t0\t100\t00FFFFFF\t0\t0\t0\n"
        assertEquals("eth0", defaultRouteInterface(route))
    }

    @Test fun noDefaultRoute() {
        assertNull(defaultRouteInterface(header + "eth0\t0001A8C0\t00000000\t0001\t0\t0\t100\t00FFFFFF\t0\t0\t0\n"))
        // a route that is not up does not count
        assertNull(defaultRouteInterface(header + "eth0\t00000000\t0101A8C0\t0002\t0\t0\t100\t00000000\t0\t0\t0\n"))
        assertNull(defaultRouteInterface(""))
    }

    @Test fun defaultRouteFirstAndNoContainerBridge() {
        val virtual = setOf("docker0", "virbr0", "br0", "wg0")
        // the JVM lists docker0 before the Wi-Fi: the Wi-Fi is taken, the bridge is gone
        assertEquals(listOf("wlan0", "eth1"), lanOrder(listOf("docker0", "eth1", "wlan0", "virbr0"), "wlan0") { it in virtual })
        // a bridge that carries the default route (a host whose LAN is bridged) stays, first
        assertEquals(listOf("br0", "eth0"), lanOrder(listOf("eth0", "docker0", "br0"), "br0") { it in virtual })
        // without a default route only the real interfaces
        assertEquals(listOf("eth0"), lanOrder(listOf("docker0", "eth0"), null) { it in virtual })
    }
}
