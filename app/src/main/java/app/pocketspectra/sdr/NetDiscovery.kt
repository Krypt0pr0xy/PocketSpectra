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

/**
 * State of the search: running ([done] of [total] addresses asked), and the servers found so far.
 * [noNetwork]: no WLAN/LAN; [notPrivate]: the network uses public addresses, nothing was asked.
 */
data class DiscoveryState(
    val scanning: Boolean = false,
    val servers: List<FoundServer> = emptyList(),
    val lastScan: Long = 0,
    val noNetwork: Boolean = false,
    val notPrivate: Boolean = false,
    val done: Int = 0,
    val total: Int = 0,
)

/** Which addresses the search may ask: pure, see ScanPlanTest. */
object ScanPlan {
    /** At most one /24: 253 neighbours. */
    const val MAX_HOSTS = 254
    /** Connections open at the same time. */
    const val PARALLEL = 24

    /** RFC 1918 only: 10/8, 172.16/12, 192.168/16. */
    fun isPrivate(a: ByteArray): Boolean {
        val b0 = a[0].toInt() and 0xFF
        val b1 = a[1].toInt() and 0xFF
        return b0 == 10 || (b0 == 172 && b1 in 16..31) || (b0 == 192 && b1 == 168)
    }

    /**
     * The other addresses of the own subnet ([prefix] from the interface), never more than the
     * own /24 (a /16 home network is cut to the own /24), and none at all outside the private
     * ranges. Network and broadcast address and the own address are left out.
     */
    fun hosts(own: ByteArray, prefix: Int): List<String> {
        if (own.size != 4 || !isPrivate(own) || prefix !in 0..32) return emptyList()
        val p = maxOf(prefix, 24)
        val ip = own.fold(0L) { acc, b -> (acc shl 8) or (b.toLong() and 0xFF) }
        val mask = if (p == 0) 0L else (0xFFFFFFFFL shl (32 - p)) and 0xFFFFFFFFL
        val net = ip and mask
        val size = 1L shl (32 - p)
        val range = if (size <= 2) (net until net + size) else (net + 1 until net + size - 1)
        return range.filter { it != ip }.take(MAX_HOSTS)
            .map { "${(it shr 24) and 0xFF}.${(it shr 16) and 0xFF}.${(it shr 8) and 0xFF}.${it and 0xFF}" }
    }
}


/**
 * Finds rtl_tcp servers in the phone's WLAN/LAN: tries the addresses of the own subnet that
 * [ScanPlan] allows (private ranges only, at most the own /24) on the rtl_tcp port and checks the
 * 12-byte greeting ("RTL0", tuner type, gain count). A server that is busy with another client
 * does not greet and is not listed.
 */
object NetDiscovery {
    private val _state = MutableStateFlow(DiscoveryState())
    val state: StateFlow<DiscoveryState> = _state
    private var job: Job? = null

    private const val CONNECT_MS = 350
    private const val READ_MS = 900

    private var autoDone = false

    /** Starts one search unless one runs. Nothing is connected: the servers found are listed. */
    fun scan(ctx: Context, extraPort: Int = 1234) {
        if (job?.isActive == true) return
        searches++
        _state.value = DiscoveryState(scanning = true)
        job = Radio.scope.launch {
            val found = runCatching { search(ctx.applicationContext, extraPort) }.getOrElse {
                if (it is kotlinx.coroutines.CancellationException) throw it
                AppLog.w("Serversuche: ${it.message}"); null
            }
            _state.update { DiscoveryState(false, found?.servers.orEmpty(), System.currentTimeMillis(), noNetwork = found == null, notPrivate = found?.notPrivate == true, done = it.done, total = it.total) }
            if (!found?.servers.isNullOrEmpty()) AppLog.i("Serversuche: ${found!!.servers.size} rtl_tcp-Server gefunden")
        }
    }

    /** The search at a start without a stick: once per process, not again every time the hint appears. */
    fun scanOnce(ctx: Context, extraPort: Int) {
        if (autoDone) return
        autoDone = true
        scan(ctx, extraPort)
    }

    /** Stops a running search; what was found so far stays listed. */
    fun cancel() {
        job?.cancel()
        _state.update { it.copy(scanning = false) }
    }

    /** Number of searches started in this process (tests: nothing searches unasked). */
    @Volatile var searches = 0
        private set

    private class Found(val servers: List<FoundServer>, val notPrivate: Boolean = false)

    /** null = no WLAN/LAN with an IPv4 address. On a network with public addresses nothing is asked. */
    private suspend fun search(ctx: Context, extraPort: Int): Found? {
        val (own, prefix) = localIpv4(ctx) ?: return null
        val hosts = ScanPlan.hosts(own.address, prefix)
        if (hosts.isEmpty()) return Found(emptyList(), notPrivate = true)
        val ports = listOf(1234, extraPort).distinct()
        val sem = Semaphore(ScanPlan.PARALLEL)
        val targets = hosts.flatMap { h -> ports.map { h to it } }
        _state.update { it.copy(total = targets.size, done = 0) }
        return withContext(Dispatchers.IO) {
            coroutineScope {
                targets.map { (h, p) ->
                    async {
                        sem.withPermit { probe(h, p).also { _state.update { s -> s.copy(done = s.done + 1) } } }
                    }
                }.awaitAll().filterNotNull()
            }
        }.sortedBy { it.host.substringAfterLast('.').toIntOrNull() ?: 0 }.let { Found(it) }
    }

    /** IPv4 address and prefix length of the WLAN or LAN. */
    private fun localIpv4(ctx: Context): Pair<Inet4Address, Int>? {
        val cm = ctx.getSystemService(Context.CONNECTIVITY_SERVICE) as ConnectivityManager
        val nets = listOfNotNull(cm.activeNetwork) + cm.allNetworks.toList()
        for (n in nets.distinct()) {
            val caps = cm.getNetworkCapabilities(n) ?: continue
            if (!caps.hasTransport(NetworkCapabilities.TRANSPORT_WIFI) && !caps.hasTransport(NetworkCapabilities.TRANSPORT_ETHERNET)) continue
            val lp = cm.getLinkProperties(n) ?: continue
            lp.linkAddresses.firstOrNull { it.address is Inet4Address && !it.address.isLoopbackAddress }
                ?.let { return (it.address as Inet4Address) to it.prefixLength }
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
