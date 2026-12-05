// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.sdr

import android.content.Context
import android.net.ConnectivityManager
import android.net.NetworkCapabilities
import app.pocketspectra.AppLog
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.async
import kotlinx.coroutines.awaitAll
import kotlinx.coroutines.coroutineScope
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.update
import kotlinx.coroutines.launch
import kotlinx.coroutines.sync.Semaphore
import kotlinx.coroutines.sync.withPermit
import kotlinx.coroutines.withContext
import java.net.Inet4Address
import java.net.InetSocketAddress
import java.net.Socket

/** An rtl_tcp server found in the local network. */
data class FoundServer(val host: String, val port: Int, val tuner: String) {
    val address: String get() = "$host:$port"
}

/** State of the search: running, and the servers found so far. */
data class DiscoveryState(val scanning: Boolean = false, val servers: List<FoundServer> = emptyList(), val lastScan: Long = 0, val noNetwork: Boolean = false)

/**
 * Finds rtl_tcp servers in the phone's WLAN/LAN: tries every address of the own /24 subnet on the
 * rtl_tcp port and checks the 12-byte greeting ("RTL0", tuner type, gain count). A server that is
 * busy with another client does not greet and is not listed.
 */
object NetDiscovery {
    private val _state = MutableStateFlow(DiscoveryState())
    val state: StateFlow<DiscoveryState> = _state
    private var job: Job? = null

    private const val CONNECT_MS = 350
    private const val READ_MS = 900
    private const val PARALLEL = 48

    /** Starts a search unless one runs (or one finished less than [minAgeMs] ago). */
    fun scan(ctx: Context, extraPort: Int = 1234, minAgeMs: Long = 0) {
        if (job?.isActive == true) return
        if (minAgeMs > 0 && System.currentTimeMillis() - _state.value.lastScan < minAgeMs) return
        job = Radio.scope.launch {
            _state.update { it.copy(scanning = true) }
            val found = runCatching { search(ctx.applicationContext, extraPort) }.getOrElse {
                AppLog.w("Serversuche: ${it.message}"); null
            }
            _state.value = DiscoveryState(false, found ?: emptyList(), System.currentTimeMillis(), noNetwork = found == null)
            if (!found.isNullOrEmpty()) AppLog.i("Serversuche: ${found.size} rtl_tcp-Server gefunden")
        }
    }

    /** null = no WLAN/LAN with an IPv4 address. */
    private suspend fun search(ctx: Context, extraPort: Int): List<FoundServer>? {
        val own = localIpv4(ctx) ?: return null
        val b = own.address
        val ownLast = b[3].toInt() and 0xFF
        val prefix = "${b[0].toInt() and 0xFF}.${b[1].toInt() and 0xFF}.${b[2].toInt() and 0xFF}."
        val ports = listOf(1234, extraPort).distinct()
        val sem = Semaphore(PARALLEL)
        return withContext(Dispatchers.IO) {
            coroutineScope {
                (1..254).filter { it != ownLast }.flatMap { last -> ports.map { "$prefix$last" to it } }.map { (h, p) ->
                    async { sem.withPermit { probe(h, p) } }
                }.awaitAll().filterNotNull()
            }
        }.sortedBy { it.host.substringAfterLast('.').toIntOrNull() ?: 0 }
    }

    private fun localIpv4(ctx: Context): Inet4Address? {
        val cm = ctx.getSystemService(Context.CONNECTIVITY_SERVICE) as ConnectivityManager
        val nets = listOfNotNull(cm.activeNetwork) + cm.allNetworks.toList()
        for (n in nets.distinct()) {
            val caps = cm.getNetworkCapabilities(n) ?: continue
            if (!caps.hasTransport(NetworkCapabilities.TRANSPORT_WIFI) && !caps.hasTransport(NetworkCapabilities.TRANSPORT_ETHERNET)) continue
            val lp = cm.getLinkProperties(n) ?: continue
            lp.linkAddresses.map { it.address }.filterIsInstance<Inet4Address>().firstOrNull { !it.isLoopbackAddress }?.let { return it }
        }
        return null
    }

    /** Connects to [host]:[port] and reads the rtl_tcp greeting; null when it is no (free) rtl_tcp server. */
    private fun probe(host: String, port: Int): FoundServer? = runCatching {
        Socket().use { s ->
            s.connect(InetSocketAddress(host, port), CONNECT_MS)
            s.soTimeout = READ_MS
            val buf = ByteArray(12)
            var n = 0
            val inp = s.getInputStream()
            while (n < 12) {
                val r = inp.read(buf, n, 12 - n)
                if (r < 0) break
                n += r
            }
            if (n < 12 || String(buf, 0, 4, Charsets.US_ASCII) != "RTL0") return@use null
            val tuner = ((buf[4].toInt() and 0xFF) shl 24) or ((buf[5].toInt() and 0xFF) shl 16) or
                ((buf[6].toInt() and 0xFF) shl 8) or (buf[7].toInt() and 0xFF)
            FoundServer(host, port, tunerName(tuner))
        }
    }.getOrNull()

    fun tunerName(t: Int): String = when (t) {
        1 -> "E4000"; 2 -> "FC0012"; 3 -> "FC0013"; 4 -> "FC2580"; 5 -> "R820T"; 6 -> "R828D"
        else -> "RTL-SDR"
    }
}
