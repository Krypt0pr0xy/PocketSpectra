// SPDX-License-Identifier: GPL-2.0-or-later
package android.hardware.usb

/** A USB device as Linux lists it under /sys/bus/usb/devices; [node] is its /dev/bus/usb file. */
class UsbDevice(val vendorId: Int, val productId: Int, val productName: String?, val node: String) {
    val deviceName: String get() = node
}
