// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.sdr

import android.content.Context
import android.net.nsd.NsdManager
import android.net.nsd.NsdServiceInfo
import android.net.wifi.WifiManager
import android.os.Build
import app.pocketspectra.AppLog
import java.net.Inet4Address
import java.util.concurrent.Executors

/**
 * DNS-SD browsing for rtl_tcp servers that announce themselves as "_rtl_tcp._tcp" (plain rtl_tcp
 * protocol, port 1234 unless the record says otherwise; TXT records are not needed). Runs only
 * while a search the user started is running ([start] .. [stop]); nothing is connected.
 *
 * Local network access: with targetSdk up to 36 it is granted with INTERNET. From targetSdk 37
 * (Android 17) NsdManager discovery and the connections to the found server need the runtime
 * permission ACCESS_LOCAL_NETWORK (group "Nearby devices"); ask for it before raising targetSdk.
 * Before Android 14 the app must hold a multicast lock to receive the mDNS answers itself.
 */
class NsdBrowser(ctx: Context, private val onFound: (FoundServer) -> Unit) {
    private val app = ctx.applicationContext
    private val nsd = app.getSystemService(Context.NSD_SERVICE) as NsdManager
    private var listener: NsdManager.DiscoveryListener? = null
    private var lock: WifiManager.MulticastLock? = null
    private val resolver = Executors.newSingleThreadExecutor()

    fun start() {
        if (listener != null) return
        if (Build.VERSION.SDK_INT < 34) {
            lock = runCatching {
                (app.getSystemService(Context.WIFI_SERVICE) as WifiManager).createMulticastLock("rtl_tcp search").apply {
                    setReferenceCounted(false); acquire()
                }
            }.getOrNull()
        }
        val l = object : NsdManager.DiscoveryListener {
            override fun onDiscoveryStarted(serviceType: String) {}
            override fun onDiscoveryStopped(serviceType: String) {}
            override fun onStartDiscoveryFailed(serviceType: String, errorCode: Int) {
                AppLog.w("DNS-SD: Suche nicht gestartet ($errorCode)")
                listener = null
            }
            override fun onStopDiscoveryFailed(serviceType: String, errorCode: Int) {}
            override fun onServiceLost(service: NsdServiceInfo) {}
            override fun onServiceFound(service: NsdServiceInfo) {
                // one resolve at a time: older Android versions refuse a second one
                resolver.execute { resolve(service) }
            }
        }
        listener = l
        runCatching { nsd.discoverServices(SERVICE_TYPE, NsdManager.PROTOCOL_DNS_SD, l) }
            .onFailure { AppLog.w("DNS-SD: ${it.message}"); listener = null }
    }

    @Suppress("DEPRECATION")
    private fun resolve(service: NsdServiceInfo) {
        val done = java.util.concurrent.CountDownLatch(1)
        runCatching {
            nsd.resolveService(service, object : NsdManager.ResolveListener {
                override fun onResolveFailed(s: NsdServiceInfo, errorCode: Int) { done.countDown() }
                override fun onServiceResolved(s: NsdServiceInfo) {
                    val host = (if (Build.VERSION.SDK_INT >= 34) s.hostAddresses else listOfNotNull(s.host))
                        .firstOrNull { it is Inet4Address }?.hostAddress
                    if (host != null && s.port in 1..65535) onFound(FoundServer(host, s.port, "rtl_tcp", s.serviceName))
                    done.countDown()
                }
            })
        }.onFailure { done.countDown() }
        done.await(5, java.util.concurrent.TimeUnit.SECONDS)
    }

    fun stop() {
        listener?.let { l -> runCatching { nsd.stopServiceDiscovery(l) } }
        listener = null
        lock?.let { runCatching { it.release() } }
        lock = null
        resolver.shutdownNow()
    }

    companion object {
        const val SERVICE_TYPE = "_rtl_tcp._tcp"
    }
}
