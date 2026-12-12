// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.sdr

import android.content.Context
import java.io.ByteArrayOutputStream
import java.net.Inet4Address
import java.net.InetAddress
import kotlin.concurrent.thread

/**
 * Linux: DNS-SD browsing for "_rtl_tcp._tcp" through avahi-browse (package avahi-utils), while a
 * search the user started runs. Without avahi-browse only the address scan of [NetDiscovery] finds servers.
 * As on Android, a server is reported only when its address passes [accept] (the own private
 * subnet), with its name cleaned for display ([ScanPlan.displayName]), and nothing after [stop].
 */
class NsdBrowser internal constructor(private val accept: (Inet4Address) -> Boolean, private val onFound: (FoundServer) -> Unit) {
    private var proc: Process? = null
    @Volatile private var stopped = false

    fun start() {
        if (proc != null || stopped) return
        val p = runCatching {
            ProcessBuilder("avahi-browse", "-rp", "-k", SERVICE_TYPE).redirectError(ProcessBuilder.Redirect.DISCARD).start()
        }.getOrNull() ?: return
        proc = p
        thread(name = "avahi-browse", isDaemon = true) { runCatching { read(p.inputStream.bufferedReader()) } }
    }

    /** Reports the servers in avahi-browse's output [r]; lines read after [stop] are dropped. */
    internal fun read(r: java.io.BufferedReader) = r.forEachLine { l -> if (!stopped) parse(l, accept)?.let(onFound) }

    fun stop() {
        stopped = true
        proc?.destroy()
        proc = null
    }

    companion object {
        const val SERVICE_TYPE = "_rtl_tcp._tcp"
        private val IPV4 = Regex("""\d{1,3}(\.\d{1,3}){3}""")

        fun create(ctx: Context, accept: (Inet4Address) -> Boolean, onFound: (FoundServer) -> Unit) = NsdBrowser(accept, onFound)

        /**
         * One line of `avahi-browse -p` output, e.g.
         * `=;eth0;IPv4;name;_rtl_tcp._tcp;local;host.local;192.168.1.5;1234;txt`: a server only for a
         * resolved IPv4 entry with a numeric address that passes [accept] and a valid port.
         */
        internal fun parse(
            line: String,
            accept: (Inet4Address) -> Boolean,
            resolve: (String) -> InetAddress? = { runCatching { InetAddress.getByName(it) }.getOrNull() },
        ): FoundServer? {
            val f = line.split(';')
            if (f.size < 9 || f[0] != "=" || f[2] != "IPv4") return null
            val port = f[8].toIntOrNull()?.takeIf { it in 1..65535 } ?: return null
            // a numeric address only, so that getByName starts no name lookup
            if (!IPV4.matches(f[7])) return null
            val addr = resolve(f[7]) as? Inet4Address ?: return null
            if (!accept(addr)) return null
            return FoundServer(addr.hostAddress, port, "rtl_tcp", ScanPlan.displayName(unescape(f[3])))
        }

        /**
         * A name as avahi-browse prints it, back to text: other bytes than letters, digits, '-' and
         * '_' come as `\DDD` (decimal, UTF-8 bytes), '.' and '\' as `\.` and `\\`.
         */
        internal fun unescape(s: String): String {
            val out = ByteArrayOutputStream()
            var i = 0
            while (i < s.length) {
                if (s[i] == '\\' && i + 3 < s.length && (1..3).all { s[i + it] in '0'..'9' } && s.substring(i + 1, i + 4).toInt() <= 255) {
                    out.write(s.substring(i + 1, i + 4).toInt())
                    i += 4
                    continue
                }
                if (s[i] == '\\' && i + 1 < s.length) i++
                val end = if (Character.isHighSurrogate(s[i]) && i + 1 < s.length) i + 2 else i + 1
                out.write(s.substring(i, end).toByteArray(Charsets.UTF_8))
                i = end
            }
            return out.toByteArray().toString(Charsets.UTF_8)
        }
    }
}
