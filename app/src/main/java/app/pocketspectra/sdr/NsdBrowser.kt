// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.sdr

import android.content.Context
import android.net.nsd.NsdManager
import android.net.nsd.NsdServiceInfo
import android.net.wifi.WifiManager
import android.os.Build
import app.pocketspectra.AppLog
import java.net.Inet4Address
import java.net.InetAddress
import java.util.concurrent.CountDownLatch
import java.util.concurrent.ExecutorService
import java.util.concurrent.Executors
import java.util.concurrent.RejectedExecutionException
import java.util.concurrent.TimeUnit
import java.util.concurrent.atomic.AtomicBoolean

/** A service resolved by DNS-SD: its announced name, addresses and port. */
class Resolved(val name: String, val addresses: List<InetAddress>, val port: Int)

/** The part of NsdManager that [NsdBrowser] uses; [SystemDnssd] in the app, a fake in NsdBrowserTest. */
interface Dnssd {
    /** Starts browsing for [type]; [found] gets each announced service. False when it did not start. */
    fun browse(type: String, found: (Any) -> Unit, failed: () -> Unit): Boolean
    /** Stops the browsing that [browse] started. */
    fun stopBrowse()
    /** Resolves a service that [browse] reported; [done] is called once, with null when it failed. */
    fun resolve(service: Any, done: (Resolved?) -> Unit)
}

/**
 * DNS-SD browsing for rtl_tcp servers that announce themselves as "_rtl_tcp._tcp" (plain rtl_tcp
 * protocol, port 1234 unless the record says otherwise; TXT records are not read). Runs only
 * while a search the user started is running ([start] .. [stop]); nothing is connected.
 * A server is reported only when one of its IPv4 addresses passes [accept] (the same rule as the
 * address sweep: the own private subnet), with its name cleaned for display
 * ([ScanPlan.displayName]).
 *
 * [stop] may come at any moment, also while a resolve is pending: the browsing is stopped once,
 * no thread is interrupted, nothing is submitted after it, and answers that arrive later are
 * dropped.
 *
 * Local network access: with targetSdk up to 36 it is granted with INTERNET. From targetSdk 37
 * (Android 17) NsdManager discovery and the connections to the found server need the runtime
 * permission ACCESS_LOCAL_NETWORK (group "Nearby devices"); ask for it before raising targetSdk.
 */
class NsdBrowser(
    private val dnssd: Dnssd,
    private val accept: (Inet4Address) -> Boolean,
    private val onFound: (FoundServer) -> Unit,
    private val onStart: () -> Unit = {},
    private val onStop: () -> Unit = {},
) {
    private val started = AtomicBoolean(false)
    private val stopped = AtomicBoolean(false)
    @Volatile private var browsing = false
    @Volatile private var pending: CountDownLatch? = null
    // one resolve at a time: older Android versions refuse a second one
    private val resolver: ExecutorService = Executors.newSingleThreadExecutor { r -> Thread(r, "DNS-SD resolve").apply { isDaemon = true } }

    fun start() {
        if (stopped.get() || !started.compareAndSet(false, true)) return
        onStart()
        browsing = true
        val ok = runCatching {
            dnssd.browse(SERVICE_TYPE, found = { s -> submit(s) }, failed = { AppLog.w("DNS-SD: Suche nicht gestartet"); browsing = false })
        }.onFailure { AppLog.w("DNS-SD: ${it.message}") }.getOrDefault(false)
        if (!ok) browsing = false
    }

    private fun submit(service: Any) {
        if (stopped.get()) return
        try {
            resolver.execute { resolve(service) }
        } catch (_: RejectedExecutionException) {
            // stopped between the check and the submit
        }
    }

    private fun resolve(service: Any) {
        if (stopped.get()) return
        val done = CountDownLatch(1)
        pending = done
        runCatching {
            dnssd.resolve(service) { r ->
                if (r != null && !stopped.get()) report(r)
                done.countDown()
            }
        }.onFailure { done.countDown() }
        try {
            done.await(RESOLVE_MS, TimeUnit.MILLISECONDS)
        } catch (_: InterruptedException) {
            Thread.currentThread().interrupt()
        } finally {
            pending = null
        }
    }

    private fun report(r: Resolved) {
        if (r.port !in 1..65535) return
        val host = r.addresses.filterIsInstance<Inet4Address>().firstOrNull(accept)?.hostAddress ?: return
        onFound(FoundServer(host, r.port, "rtl_tcp", ScanPlan.displayName(r.name)))
    }

    /** Ends the browsing; safe to call more than once and from any thread. */
    fun stop() {
        if (!stopped.compareAndSet(false, true)) return
        if (browsing) {
            browsing = false
            runCatching { dnssd.stopBrowse() }
        }
        if (started.get()) runCatching { onStop() }
        resolver.shutdown()
        pending?.countDown()
    }

    /** Tests: waits until the resolve thread has ended after [stop]. */
    internal fun awaitStopped(ms: Long): Boolean = resolver.awaitTermination(ms, TimeUnit.MILLISECONDS)

    companion object {
        const val SERVICE_TYPE = "_rtl_tcp._tcp"
        private const val RESOLVE_MS = 5_000L

        /**
         * The browser on the system's NsdManager. The mDNS answers are received by the system,
         * but the Wi-Fi chip's multicast filter drops them unless someone holds a multicast lock.
         * The platform's NsdService takes that lock itself for a discovering app in the foreground
         * from Android 15 (Connectivity module, android15-release; not in android14-release), so
         * the app holds its own below that.
         */
        fun create(ctx: Context, accept: (Inet4Address) -> Boolean, onFound: (FoundServer) -> Unit): NsdBrowser {
            val app = ctx.applicationContext
            var lock: WifiManager.MulticastLock? = null
            return NsdBrowser(
                SystemDnssd(app.getSystemService(Context.NSD_SERVICE) as NsdManager), accept, onFound,
                onStart = {
                    if (Build.VERSION.SDK_INT < 35) {
                        lock = runCatching {
                            (app.getSystemService(Context.WIFI_SERVICE) as WifiManager).createMulticastLock("rtl_tcp search").apply {
                                setReferenceCounted(false); acquire()
                            }
                        }.getOrNull()
                    }
                },
                onStop = { lock?.let { runCatching { it.release() } }; lock = null },
            )
        }
    }
}

/** [Dnssd] on Android's NsdManager. */
class SystemDnssd(private val nsd: NsdManager) : Dnssd {
    private var listener: NsdManager.DiscoveryListener? = null

    override fun browse(type: String, found: (Any) -> Unit, failed: () -> Unit): Boolean {
        val l = object : NsdManager.DiscoveryListener {
            override fun onDiscoveryStarted(serviceType: String) {}
            override fun onDiscoveryStopped(serviceType: String) {}
            override fun onStartDiscoveryFailed(serviceType: String, errorCode: Int) {
                AppLog.w("DNS-SD: Fehler $errorCode")
                failed()
            }
            override fun onStopDiscoveryFailed(serviceType: String, errorCode: Int) {}
            override fun onServiceLost(service: NsdServiceInfo) {}
            override fun onServiceFound(service: NsdServiceInfo) = found(service)
        }
        listener = l
        nsd.discoverServices(type, NsdManager.PROTOCOL_DNS_SD, l)
        return true
    }

    override fun stopBrowse() {
        listener?.let { nsd.stopServiceDiscovery(it) }
        listener = null
    }

    @Suppress("DEPRECATION")
    override fun resolve(service: Any, done: (Resolved?) -> Unit) {
        nsd.resolveService(service as NsdServiceInfo, object : NsdManager.ResolveListener {
            override fun onResolveFailed(s: NsdServiceInfo, errorCode: Int) = done(null)
            override fun onServiceResolved(s: NsdServiceInfo) {
                val addrs = if (Build.VERSION.SDK_INT >= 34) s.hostAddresses else listOfNotNull(s.host)
                done(Resolved(s.serviceName.orEmpty(), addrs, s.port))
            }
        })
    }
}
