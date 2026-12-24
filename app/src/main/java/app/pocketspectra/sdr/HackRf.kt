// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.sdr

/**
 * The HackRF boards by their USB IDs, as libhackrf knows them (third_party/hackrf, hackrf.c:
 * hackrf_usb_vid and the product IDs). They are opened with [Engine.openHackRf] (receive only,
 * app/src/main/cpp/hackrf_sdr.h), every other device of res/xml/device_filter.xml as an RTL stick.
 */
object HackRf {
    const val VENDOR = 0x1d50
    private val models = mapOf(0x6089 to "HackRF One", 0xcc15 to "rad1o", 0x604b to "Jawbreaker")

    /** "HackRF One", "rad1o" or "Jawbreaker"; null for every other device, RTL sticks among them. */
    fun model(vendor: Int, product: Int): String? = if (vendor == VENDOR) models[product] else null

    /** Opens the device behind [fd] with the driver its USB IDs call for: [Engine.openHackRf] or [Engine.open]. */
    fun open(vendor: Int, product: Int, fd: Int): Int = if (model(vendor, product) != null) Engine.openHackRf(fd) else Engine.open(fd)
}
