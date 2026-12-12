// SPDX-License-Identifier: GPL-2.0-or-later
package android.net

import java.io.File
import java.nio.file.Files
import kotlin.test.Test
import kotlin.test.assertFalse
import kotlin.test.assertTrue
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

    @Test fun halfRoutesOfAVpnAreNoDefaultRoute() {
        // OpenVPN "redirect-gateway def1": 0.0.0.0/1 and 128.0.0.0/1 over the tunnel, the real
        // default route stays on the Wi-Fi
        val route = header +
            "tun0\t00000000\t0100080A\t0003\t0\t0\t0\t00000080\t0\t0\t0\n" +
            "tun0\t00000080\t0100080A\t0003\t0\t0\t0\t00000080\t0\t0\t0\n" +
            "wlan0\t00000000\t0101A8C0\t0003\t0\t0\t600\t00000000\t0\t0\t0\n"
        assertEquals("wlan0", defaultRouteInterface(route))
    }

    @Test fun noDefaultRoute() {
        assertNull(defaultRouteInterface(header + "eth0\t0001A8C0\t00000000\t0001\t0\t0\t100\t00FFFFFF\t0\t0\t0\n"))
        // a route that is not up does not count
        assertNull(defaultRouteInterface(header + "eth0\t00000000\t0101A8C0\t0002\t0\t0\t100\t00000000\t0\t0\t0\n"))
        assertNull(defaultRouteInterface(""))
    }

    /** A /sys/class/net of its own: [links] are "<if>/<entry>" paths, a trailing "/" makes a folder. */
    private fun sysfs(vararg links: String): File {
        val root = Files.createTempDirectory("net").toFile().apply { deleteOnExit() }
        for (l in links) {
            val f = File(root, l.trimEnd('/'))
            if (l.endsWith("/")) f.mkdirs() else { f.parentFile.mkdirs(); f.writeText("") }
        }
        return root
    }

    @Test fun containerNetworksByName() {
        val sys = sysfs()
        for (n in listOf("docker0", "br-3f2a9c1d7e10", "virbr0", "veth1a2b3c", "lxcbr0", "lxdbr0", "vmnet8", "vboxnet0", "podman0", "cni0")) {
            assertTrue(containerLink(n, sys), n)
        }
        for (n in listOf("eth0", "enp3s0", "wlan0", "wlp2s0", "eth0.10", "bond0", "br0", "tun0", "wg0")) {
            assertFalse(containerLink(n, sys), n)
        }
    }

    @Test fun bridgesByTheirPorts() {
        val sys = sysfs(
            // a bridge whose only ports are containers' veths: a container network
            "lan-c/bridge/", "lan-c/brif/vethx", "vethx/",
            // a bridge without ports (libvirt's isolated network under another name)
            "iso/bridge/", "iso/brif/",
            // the LAN on a bridge with the network card as its port
            "br0/bridge/", "br0/brif/enp3s0", "enp3s0/device",
            // a bridge on a VLAN of the card
            "br10/bridge/", "br10/brif/enp3s0.10", "enp3s0.10/lower_enp3s0",
            // a VLAN and a bond: no bridges, kept
            "eth0.20/lower_eth0", "eth0/device", "bond0/lower_eth1", "bond0/bonding/", "eth1/device",
        )
        assertTrue(containerLink("lan-c", sys))
        assertTrue(containerLink("iso", sys))
        assertFalse(containerLink("br0", sys))
        assertFalse(containerLink("br10", sys))
        assertFalse(containerLink("eth0.20", sys))
        assertFalse(containerLink("bond0", sys))
    }

    @Test fun defaultRouteFirstAndNoContainerBridge() {
        val container = setOf("docker0", "virbr0", "lan-c")
        // the JVM lists docker0 before the Wi-Fi: the Wi-Fi is taken, the bridge is gone
        assertEquals(listOf("wlan0", "eth1"), lanOrder(listOf("docker0", "eth1", "wlan0", "virbr0"), "wlan0") { it in container })
        // a container link that carries the default route stays, first
        assertEquals(listOf("lan-c", "eth0"), lanOrder(listOf("eth0", "docker0", "lan-c"), "lan-c") { it in container })
        // without a default route only the others
        assertEquals(listOf("eth0"), lanOrder(listOf("docker0", "eth0"), null) { it in container })
    }
}
