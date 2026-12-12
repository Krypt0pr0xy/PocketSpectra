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
    private var fd = -1
    private var device: UsbDevice? = null

    init {
        thread(name = "usb-watch", isDaemon = true) {
            var last = findDevice()?.node
            while (true) {
                Thread.sleep(2000)
                val now = findDevice()?.node
                if (now != last) {
                    val gone = last != null && last == device?.node
                    last = now
                    SwingUtilities.invokeLater { if (now != null) listener.onAttached() else if (gone) listener.onDetached() }
                }
            }
        }
    }

    /** Known RTL2832U vendor/product IDs, the same list as Android's device_filter.xml. */
    private fun loadIds(): Set<Pair<Int, Int>> {
        val xml = UsbConnector::class.java.classLoader.getResourceAsStream("device_filter.xml")?.bufferedReader()?.readText() ?: return emptySet()
        return Regex("""vendor-id="(\d+)"\s+product-id="(\d+)"""").findAll(xml).map { it.groupValues[1].toInt() to it.groupValues[2].toInt() }.toSet()
    }

    private fun all(): List<UsbDevice> = File("/sys/bus/usb/devices").listFiles().orEmpty().mapNotNull { d ->
        val v = File(d, "idVendor").takeIf { it.exists() }?.readText()?.trim()?.toIntOrNull(16) ?: return@mapNotNull null
        val p = File(d, "idProduct").readText().trim().toIntOrNull(16) ?: return@mapNotNull null
        val bus = File(d, "busnum").readText().trim().toIntOrNull() ?: return@mapNotNull null
        val dev = File(d, "devnum").readText().trim().toIntOrNull() ?: return@mapNotNull null
        val name = File(d, "product").takeIf { it.exists() }?.readText()?.trim()
        UsbDevice(v, p, name, String.format("/dev/bus/usb/%03d/%03d", bus, dev))
    }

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
