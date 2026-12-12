// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.sdr

import android.content.Context
import kotlin.concurrent.thread

/**
 * Linux: DNS-SD browsing for "_rtl_tcp._tcp" through avahi-browse (package avahi-utils), while a
 * search the user started runs. Without avahi-browse only the address scan of [NetDiscovery] finds servers.
 */
class NsdBrowser(ctx: Context, private val onFound: (FoundServer) -> Unit) {
    private var proc: Process? = null

    fun start() {
        if (proc != null) return
        val p = runCatching { ProcessBuilder("avahi-browse", "-rp", "-k", SERVICE_TYPE).start() }.getOrNull() ?: return
        proc = p
        thread(name = "avahi-browse", isDaemon = true) {
            runCatching {
                p.inputStream.bufferedReader().forEachLine { l ->
                    // =;eth0;IPv4;name;_rtl_tcp._tcp;local;host.local;192.168.1.5;1234;txt
                    val f = l.split(';')
                    if (f.size >= 9 && f[0] == "=" && f[2] == "IPv4") {
                        val port = f[8].toIntOrNull() ?: return@forEachLine
                        if (port in 1..65535) onFound(FoundServer(f[7], port, "rtl_tcp", f[3].replace("\\032", " ")))
                    }
                }
            }
        }
    }

    fun stop() {
        proc?.destroy()
        proc = null
    }

    companion object {
        const val SERVICE_TYPE = "_rtl_tcp._tcp"
    }
}
