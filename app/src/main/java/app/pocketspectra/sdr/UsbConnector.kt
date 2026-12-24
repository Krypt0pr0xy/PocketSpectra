// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.sdr

import android.app.PendingIntent
import android.content.BroadcastReceiver
import android.content.Context
import android.content.Intent
import android.content.IntentFilter
import android.hardware.usb.UsbDevice
import android.hardware.usb.UsbDeviceConnection
import android.hardware.usb.UsbManager
import android.os.Build
import androidx.core.content.ContextCompat
import app.pocketspectra.R
import org.xmlpull.v1.XmlPullParser

/** Finds the RTL-SDR stick, asks for USB permission and hands the file descriptor to native code. */
class UsbConnector(private val ctx: Context, private val listener: Listener) {
    /** Events for [Radio]: permission answered, stick plugged in or pulled out. */
    interface Listener {
        /** The user answered the USB permission dialog. */
        fun onPermissionResult(granted: Boolean)
        /** A stick was unplugged. */
        fun onDetached()
        /** A stick was plugged in. */
        fun onAttached()
    }

    // null on a device without USB host or accessory support (the app does not require USB host):
    // then there is never a stick, only the network source
    private val usb: UsbManager? = ctx.getSystemService(Context.USB_SERVICE) as? UsbManager

    /** False on a device without a USB service: no stick can be found or opened. */
    val available: Boolean get() = usb != null
    private val knownIds: Set<Pair<Int, Int>> = loadIds()
    private var connection: UsbDeviceConnection? = null
    private var device: UsbDevice? = null

    private val receiver = object : BroadcastReceiver() {
        override fun onReceive(c: Context, intent: Intent) {
            when (intent.action) {
                UsbManager.ACTION_USB_DEVICE_ATTACHED -> {
                    val d = intentDevice(intent)
                    if (d != null && (d.vendorId to d.productId) in knownIds) listener.onAttached()
                }
                UsbManager.ACTION_USB_DEVICE_DETACHED -> {
                    val d = intentDevice(intent)
                    if (d != null && d.deviceName == device?.deviceName) listener.onDetached()
                }
            }
        }
    }

    private val permissionReceiver = object : BroadcastReceiver() {
        override fun onReceive(c: Context, intent: Intent) {
            if (intent.action == ACTION_PERMISSION)
                listener.onPermissionResult(intent.getBooleanExtra(UsbManager.EXTRA_PERMISSION_GRANTED, false))
        }
    }

    init {
        if (usb != null) register()
    }

    private fun register() {
        // USB attach/detach come from the system and need an exported receiver. The permission
        // answer comes through our own PendingIntent: a receiver that is not exported, so no
        // other app can send a fake "denied" that would cancel a reconnect.
        val sys = IntentFilter().apply {
            addAction(UsbManager.ACTION_USB_DEVICE_ATTACHED)
            addAction(UsbManager.ACTION_USB_DEVICE_DETACHED)
        }
        ContextCompat.registerReceiver(ctx, receiver, sys, ContextCompat.RECEIVER_EXPORTED)
        ContextCompat.registerReceiver(ctx, permissionReceiver, IntentFilter(ACTION_PERMISSION), ContextCompat.RECEIVER_NOT_EXPORTED)
    }

    /** Known RTL2832U vendor/product IDs from res/xml/device_filter.xml. */
    private fun loadIds(): Set<Pair<Int, Int>> {
        val set = mutableSetOf<Pair<Int, Int>>()
        ctx.resources.getXml(R.xml.device_filter).use { p ->
            while (p.next() != XmlPullParser.END_DOCUMENT) {
                if (p.eventType == XmlPullParser.START_TAG && p.name == "usb-device") {
                    val v = p.getAttributeValue(null, "vendor-id")?.toIntOrNull() ?: continue
                    val pr = p.getAttributeValue(null, "product-id")?.toIntOrNull() ?: continue
                    set += v to pr
                }
            }
        }
        return set
    }

    /** First connected stick with a known ID, or null. */
    fun findDevice(): UsbDevice? = usb?.deviceList.orEmpty().values.firstOrNull { (it.vendorId to it.productId) in knownIds }

    /** True if the app may open [d]. */
    fun hasPermission(d: UsbDevice) = usb?.hasPermission(d) == true

    /** "0bda:2838 RTL2838UHIDIR" for logs and the error report. */
    fun describe(d: UsbDevice) = String.format(java.util.Locale.US, "%04x:%04x %s", d.vendorId, d.productId, d.productName ?: "")

    /** All USB devices (for the log and the error report). */
    fun describeAll(): String = usb?.deviceList.orEmpty().values.joinToString { describe(it) }.ifEmpty { "keine" }

    /** Shows Android's USB permission dialog; the answer arrives as broadcast -> Listener. */
    fun requestPermission(d: UsbDevice) {
        val usb = usb ?: return
        val intent = Intent(ACTION_PERMISSION).setPackage(ctx.packageName)
        val flags = PendingIntent.FLAG_UPDATE_CURRENT or
            (if (Build.VERSION.SDK_INT >= 31) PendingIntent.FLAG_MUTABLE else 0)
        usb.requestPermission(d, PendingIntent.getBroadcast(ctx, 0, intent, flags))
    }

    /** Opens the device; returns the file descriptor or -1. */
    fun open(d: UsbDevice): Int {
        close()
        val c = usb?.openDevice(d) ?: return -1
        connection = c
        device = d
        return c.fileDescriptor
    }

    /** Unregisters the broadcast receiver. */
    fun close() {
        connection?.close()
        connection = null
        device = null
    }

    @Suppress("DEPRECATION")
    private fun intentDevice(i: Intent): UsbDevice? =
        if (Build.VERSION.SDK_INT >= 33) i.getParcelableExtra(UsbManager.EXTRA_DEVICE, UsbDevice::class.java)
        else i.getParcelableExtra(UsbManager.EXTRA_DEVICE)

    companion object {
        const val ACTION_PERMISSION = "app.pocketspectra.USB_PERMISSION"
        /** The system asks the user for access to the stick (Linux: a udev rule gives it, nobody is asked). */
        const val ASKS = true
    }
}
