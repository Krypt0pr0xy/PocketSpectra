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
 * unmetered; a request that fails tells otherwise.
 */
class ConnectivityManager {
    private fun interfaces() = runCatching { java.net.NetworkInterface.getNetworkInterfaces().toList() }.getOrDefault(emptyList())
        .filter { it.isUp && !it.isLoopback && !it.isVirtual && it.inetAddresses.toList().isNotEmpty() }
    val activeNetwork: Network? get() = interfaces().firstOrNull()?.let { Network(it.name) } ?: Network("")
    val allNetworks: Array<Network> get() = interfaces().map { Network(it.name) }.toTypedArray()
    fun getNetworkCapabilities(n: Network?): NetworkCapabilities? = NetworkCapabilities.of(n?.name.orEmpty())
    fun getLinkProperties(n: Network?): LinkProperties? {
        val i = runCatching { java.net.NetworkInterface.getByName(n?.name ?: return null) }.getOrNull() ?: return null
        return LinkProperties(i.interfaceAddresses.map { LinkAddress(it.address, it.networkPrefixLength.toInt()) })
    }
    val isActiveNetworkMetered: Boolean get() = false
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
