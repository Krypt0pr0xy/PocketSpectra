// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.sdr

import android.content.Context
import android.hardware.usb.UsbDevice
import app.pocketspectra.AppLog
import java.io.File
import javax.swing.SwingUtilities
import kotlin.concurrent.thread

/**
 * Linux: finds the stick in /sys/bus/usb/devices and opens its /dev/bus/usb node; the file
 * descriptor goes to the same native open as on Android. Access needs the udev rule the package
 * installs (or membership in the group plugdev); plugging in and out is noticed every 2 s.
 */
class UsbConnector(private val ctx: Context, private val listener: Listener) {
    interface Listener {
        fun onPermissionResult(granted: Boolean)
        fun onDetached()
        fun onAttached()
    }

    val available: Boolean get() = true
    private val knownIds: Set<Pair<Int, Int>> = loadIds()
    // written by the thread that opens and closes the stick, read by the watcher
    @Volatile private var fd = -1
    @Volatile private var device: UsbDevice? = null

    companion object {
        /** No dialog on Linux: access is what the udev rule gives. */
        const val ASKS = false
    }

    init {
        thread(name = "usb-watch", isDaemon = true) {
            var last = runCatching { findDevice()?.node }.getOrNull()
            while (true) {
                Thread.sleep(2000)
                // one pass that fails must not end the watcher: plugging in and out would go
                // unnoticed until the next start
                runCatching {
                    val now = findDevice()?.node
                    if (now != last) {
                        val gone = last != null && last == device?.node
                        last = now
                        SwingUtilities.invokeLater { if (now != null) listener.onAttached() else if (gone) listener.onDetached() }
                    }
                }.onFailure { AppLog.w("USB-Überwachung: ${it.message}") }
            }
        }
    }

    /** Known RTL2832U vendor/product IDs, the same list as Android's device_filter.xml. */
    private fun loadIds(): Set<Pair<Int, Int>> {
        val xml = UsbConnector::class.java.classLoader.getResourceAsStream("device_filter.xml")?.bufferedReader()?.readText() ?: return emptySet()
        return Regex("""vendor-id="(\d+)"\s+product-id="(\d+)"""").findAll(xml).map { it.groupValues[1].toInt() to it.groupValues[2].toInt() }.toSet()
    }

    private fun all(): List<UsbDevice> = usbDevices(File("/sys/bus/usb/devices"))

    fun findDevice(): UsbDevice? = all().firstOrNull { (it.vendorId to it.productId) in knownIds }

    fun hasPermission(d: UsbDevice) = File(d.node).let { it.canRead() && it.canWrite() }

    fun describe(d: UsbDevice) = String.format(java.util.Locale.US, "%04x:%04x %s", d.vendorId, d.productId, d.productName ?: "")

    fun describeAll(): String = all().joinToString { describe(it) }.ifEmpty { "keine" }

    /** No dialog on Linux: access is what the udev rule gives. */
    fun requestPermission(d: UsbDevice) {
        val ok = hasPermission(d)
        if (!ok) AppLog.w("Kein Zugriff auf ${d.node}: udev-Regel fehlt (Paket neu installieren oder Stick neu einstecken)")
        SwingUtilities.invokeLater { listener.onPermissionResult(ok) }
    }

    fun open(d: UsbDevice): Int {
        close()
        val f = app.pocketspectra.desktop.LinuxUsb.openNode(d.node)
        if (f < 0) return -1
        fd = f
        device = d
        return f
    }

    fun close() {
        if (fd >= 0) app.pocketspectra.desktop.LinuxUsb.closeNode(fd)
        fd = -1
        device = null
    }
}

/**
 * The USB devices under [sys] (/sys/bus/usb/devices). A device pulled while its entry is read
 * (the folder goes between listing and reading) is left out; it must not throw into a connect
 * or the watcher.
 */
internal fun usbDevices(sys: File): List<UsbDevice> = sys.listFiles().orEmpty().mapNotNull { d ->
    runCatching {
        val v = File(d, "idVendor").takeIf { it.exists() }?.readText()?.trim()?.toIntOrNull(16) ?: return@runCatching null
        val p = File(d, "idProduct").readText().trim().toIntOrNull(16) ?: return@runCatching null
        val bus = File(d, "busnum").readText().trim().toIntOrNull() ?: return@runCatching null
        val dev = File(d, "devnum").readText().trim().toIntOrNull() ?: return@runCatching null
        val name = File(d, "product").takeIf { it.exists() }?.readText()?.trim()
        UsbDevice(v, p, name, String.format("/dev/bus/usb/%03d/%03d", bus, dev))
    }.getOrNull()
}
