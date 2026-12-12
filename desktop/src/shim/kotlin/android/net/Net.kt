// SPDX-License-Identifier: GPL-2.0-or-later
package android.net

import java.io.File

/** A link or a file. */
class Uri private constructor(private val s: String, val file: File?) {
    override fun toString() = s
    val scheme: String? get() = s.substringBefore(':', "").ifEmpty { null }
    val path: String? get() = file?.absolutePath ?: runCatching { java.net.URI(s).path }.getOrNull()
    val lastPathSegment: String? get() = path?.substringAfterLast('/')

    companion object {
        fun parse(s: String): Uri = Uri(s, if (s.startsWith("file:")) runCatching { File(java.net.URI(s)) }.getOrNull() else null)
        fun fromFile(f: File): Uri = Uri(f.toURI().toString(), f)
    }
}

/**
 * The desktop's network interfaces (up, not loopback) as networks, all taken as LAN: online and
 * unmetered; a request that fails tells otherwise. The interface of the default route comes first
 * (it is the active network); the networks of containers and virtual machines ([containerLink]:
 * docker0, br-…, virbr0, veth…, bridges without a physical port) are left out unless they carry
 * the default route, so that the server search takes the real LAN. VLANs, bonds and bridges with a
 * physical port stay.
 */
class ConnectivityManager {
    private fun interfaces(): List<java.net.NetworkInterface> {
        val up = runCatching { java.net.NetworkInterface.getNetworkInterfaces().toList() }.getOrDefault(emptyList())
            .filter { it.isUp && !it.isLoopback && !it.isVirtual && it.inetAddresses.toList().isNotEmpty() }
        val default = runCatching { defaultRouteInterface(File("/proc/net/route").readText()) }.getOrNull()
        val order = lanOrder(up.map { it.name }, default) { name -> runCatching { containerLink(name) }.getOrDefault(false) }
        return order.mapNotNull { n -> up.firstOrNull { it.name == n } }
    }
    val activeNetwork: Network? get() = interfaces().firstOrNull()?.let { Network(it.name) } ?: Network("")
    val allNetworks: Array<Network> get() = interfaces().map { Network(it.name) }.toTypedArray()
    fun getNetworkCapabilities(n: Network?): NetworkCapabilities? = NetworkCapabilities.of(n?.name.orEmpty())
    fun getLinkProperties(n: Network?): LinkProperties? {
        val i = runCatching { java.net.NetworkInterface.getByName(n?.name ?: return null) }.getOrNull() ?: return null
        return LinkProperties(i.interfaceAddresses.map { LinkAddress(it.address, it.networkPrefixLength.toInt()) })
    }
    val isActiveNetworkMetered: Boolean get() = false
}

/**
 * The interface of the IPv4 default route with the lowest metric in [route] (the text of
 * /proc/net/route); null without one.
 */
internal fun defaultRouteInterface(route: String): String? =
    route.lineSequence().drop(1).map { it.trim().split(Regex("\\s+")) }
        .filter { f -> f.size >= 8 && f[1] == "00000000" && f[7] == "00000000" && ((f[3].toIntOrNull(16) ?: 0) and 1) != 0 }
        .minByOrNull { f -> f[6].toIntOrNull() ?: Int.MAX_VALUE }?.get(0)

/** [names] with [default] first; container links ([containerLink]) only when they are the [default] one. */
internal fun lanOrder(names: List<String>, default: String?, container: (String) -> Boolean): List<String> =
    names.filter { it == default || !container(it) }.sortedByDescending { it == default }

private val CONTAINER_NAMES = Regex("^(docker\\d*|br-[0-9a-f]+|virbr\\d+|veth.*|lxcbr\\d+|lxdbr\\d+|vmnet\\d+|vboxnet\\d+|podman\\d+|cni\\d+)$")

/**
 * Whether [name] is a network of containers or virtual machines on this computer, not a way into
 * the LAN: the usual names of Docker, libvirt, LXC/LXD, VMware, VirtualBox and Podman, and any
 * other bridge ([sys]/<if>/bridge) without a physical port among its members (brif). A port is
 * physical when it has a device, or sits on one (lower_<if>, as a VLAN or a bond member does).
 * VLANs, bonds and bridges with a physical port are not container links.
 */
internal fun containerLink(name: String, sys: File = File("/sys/class/net")): Boolean {
    if (CONTAINER_NAMES.matches(name)) return true
    if (!File(sys, "$name/bridge").isDirectory) return false
    val ports = File(sys, "$name/brif").list().orEmpty()
    return ports.none { physical(it, sys, 0) }
}

private fun physical(name: String, sys: File, depth: Int): Boolean {
    val d = File(sys, name)
    if (File(d, "device").exists()) return true
    if (depth > 4) return false
    return d.list().orEmpty().filter { it.startsWith("lower_") }.any { physical(it.removePrefix("lower_"), sys, depth + 1) }
}

data class Network(val name: String)
class LinkProperties(val linkAddresses: List<LinkAddress>)
class LinkAddress(val address: java.net.InetAddress, val prefixLength: Int)

/** What sysfs tells about an interface: Wi-Fi, a tunnel (VPN) or else wired. */
class NetworkCapabilities(private val wifi: Boolean, private val vpn: Boolean) {
    fun hasCapability(c: Int) = if (c == NET_CAPABILITY_NOT_VPN) !vpn else true
    fun hasTransport(t: Int) = when (t) {
        TRANSPORT_WIFI -> wifi
        TRANSPORT_VPN -> vpn
        TRANSPORT_ETHERNET -> !wifi && !vpn
        else -> false
    }
    companion object {
        fun of(name: String): NetworkCapabilities {
            val d = File("/sys/class/net", name)
            val type = runCatching { File(d, "type").readText().trim().toInt() }.getOrDefault(1)
            // tun/tap, WireGuard (type 65534 = no link layer), PPP (512)
            val vpn = File(d, "tun_flags").exists() || type == 65534 || type == 512 ||
                Regex("^(tun|tap|wg|ppp|vpn|tailscale|zt)").containsMatchIn(name)
            return NetworkCapabilities(wifi = File(d, "wireless").exists() || File(d, "phy80211").exists(), vpn = vpn)
        }
        const val NET_CAPABILITY_NOT_VPN = 15
        const val TRANSPORT_VPN = 4
        const val NET_CAPABILITY_INTERNET = 12
        const val NET_CAPABILITY_VALIDATED = 16
        const val NET_CAPABILITY_NOT_METERED = 11
        const val TRANSPORT_CELLULAR = 0
        const val TRANSPORT_WIFI = 1
        const val TRANSPORT_ETHERNET = 3
    }
}
