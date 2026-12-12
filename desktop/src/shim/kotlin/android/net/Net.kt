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
 * The desktop's network interfaces (up, not loopback) as networks, all taken as LAN except
 * tunnels (VPN): online and unmetered; a request that fails tells otherwise.
 */
class ConnectivityManager {
    private fun interfaces() = runCatching { java.net.NetworkInterface.getNetworkInterfaces().toList() }.getOrDefault(emptyList())
        .filter { it.isUp && !it.isLoopback && !it.isVirtual && it.inetAddresses.toList().isNotEmpty() }
    val activeNetwork: Network? get() = interfaces().firstOrNull()?.let { Network(it.name) } ?: Network("")
    val allNetworks: Array<Network> get() = interfaces().map { Network(it.name) }.toTypedArray()
    /** A tunnel (point-to-point, or named like one: tun, tap, wg, ppp) is a VPN; the server search does not take it as LAN. */
    fun getNetworkCapabilities(n: Network?): NetworkCapabilities? {
        val i = n?.name?.takeIf { it.isNotEmpty() }?.let { runCatching { java.net.NetworkInterface.getByName(it) }.getOrNull() }
        val vpn = i != null && (runCatching { i.isPointToPoint }.getOrDefault(false) || VPN_NAME.containsMatchIn(i.name))
        return NetworkCapabilities(vpn)
    }
    fun getLinkProperties(n: Network?): LinkProperties? {
        val i = runCatching { java.net.NetworkInterface.getByName(n?.name ?: return null) }.getOrNull() ?: return null
        return LinkProperties(i.interfaceAddresses.map { LinkAddress(it.address, it.networkPrefixLength.toInt()) })
    }
    val isActiveNetworkMetered: Boolean get() = false

    private companion object {
        val VPN_NAME = Regex("^(tun|tap|wg|ppp)")
    }
}

data class Network(val name: String)
class LinkProperties(val linkAddresses: List<LinkAddress>)
class LinkAddress(val address: java.net.InetAddress, val prefixLength: Int)

class NetworkCapabilities(private val vpn: Boolean = false) {
    fun hasCapability(c: Int) = c != NET_CAPABILITY_NOT_VPN || !vpn
    fun hasTransport(t: Int) = when (t) {
        TRANSPORT_CELLULAR -> false
        TRANSPORT_VPN -> vpn
        else -> true
    }
    companion object {
        const val NET_CAPABILITY_INTERNET = 12
        const val NET_CAPABILITY_VALIDATED = 16
        const val NET_CAPABILITY_NOT_METERED = 11
        const val NET_CAPABILITY_NOT_VPN = 15
        const val TRANSPORT_CELLULAR = 0
        const val TRANSPORT_WIFI = 1
        const val TRANSPORT_ETHERNET = 3
        const val TRANSPORT_VPN = 4
    }
}
