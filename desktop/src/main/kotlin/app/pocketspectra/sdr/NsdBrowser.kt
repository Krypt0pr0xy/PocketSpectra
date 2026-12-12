// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.sdr

import android.content.Context
import java.net.Inet4Address
import java.net.InetAddress
import kotlin.concurrent.thread

/**
 * Linux: DNS-SD browsing for "_rtl_tcp._tcp" through avahi-browse (package avahi-utils), while a
 * search the user started runs. Without avahi-browse only the address scan of [NetDiscovery] finds servers.
 * As on Android, a server is reported only when its address passes [accept] (the own private
 * subnet), with its name cleaned for display ([ScanPlan.displayName]), and nothing after [stop].
 */
class NsdBrowser private constructor(
    private val accept: (Inet4Address) -> Boolean,
    private val onFound: (FoundServer) -> Unit,
) {
    private var proc: Process? = null
    @Volatile private var stopped = false

    fun start() {
        if (proc != null || stopped) return
        val p = runCatching { ProcessBuilder("avahi-browse", "-rp", "-k", SERVICE_TYPE).start() }.getOrNull() ?: return
        proc = p
        thread(name = "avahi-browse", isDaemon = true) {
            runCatching {
                p.inputStream.bufferedReader().forEachLine { l -> if (!stopped) parse(l)?.let(onFound) }
            }
        }
    }

    // =;eth0;IPv4;name;_rtl_tcp._tcp;local;host.local;192.168.1.5;1234;txt
    private fun parse(l: String): FoundServer? {
        val f = l.split(';')
        if (f.size < 9 || f[0] != "=" || f[2] != "IPv4") return null
        val port = f[8].toIntOrNull()?.takeIf { it in 1..65535 } ?: return null
        // a numeric address only, so that getByName starts no name lookup
        if (!IPV4.matches(f[7])) return null
        val addr = runCatching { InetAddress.getByName(f[7]) }.getOrNull() as? Inet4Address ?: return null
        if (!accept(addr)) return null
        return FoundServer(addr.hostAddress, port, "rtl_tcp", ScanPlan.displayName(f[3].replace("\\032", " ")))
    }

    fun stop() {
        stopped = true
        proc?.destroy()
        proc = null
    }

    companion object {
        const val SERVICE_TYPE = "_rtl_tcp._tcp"
        private val IPV4 = Regex("""\d{1,3}(\.\d{1,3}){3}""")

        /** The same entry as on Android, called by [NetDiscovery]. */
        @Suppress("UNUSED_PARAMETER")
        fun create(ctx: Context, accept: (Inet4Address) -> Boolean, onFound: (FoundServer) -> Unit) = NsdBrowser(accept, onFound)
    }
}
