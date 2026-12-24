// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.sdr

import java.io.File
import java.nio.file.Files
import kotlin.test.Test
import kotlin.test.assertEquals

class UsbDevicesTest {
    private fun entry(sys: File, name: String, vararg files: Pair<String, String>) =
        File(sys, name).apply { mkdirs(); files.forEach { (f, text) -> File(this, f).writeText(text + "\n") } }

    @Test fun readsADevice() {
        val sys = Files.createTempDirectory("sys").toFile()
        entry(sys, "1-2", "idVendor" to "0bda", "idProduct" to "2838", "busnum" to "1", "devnum" to "7", "product" to "RTL2838UHIDIR")
        entry(sys, "usb1")   // an entry that is no device
        val d = usbDevices(sys).single()
        assertEquals(0x0bda, d.vendorId)
        assertEquals(0x2838, d.productId)
        assertEquals("RTL2838UHIDIR", d.productName)
        assertEquals("/dev/bus/usb/001/007", d.node)
    }

    /** A stick pulled while its folder is read: some files are gone already. It threw and ended the watcher thread. */
    @Test fun aDeviceThatVanishesWhileReadIsLeftOut() {
        val sys = Files.createTempDirectory("sys").toFile()
        entry(sys, "1-2", "idVendor" to "0bda")
        entry(sys, "1-3", "idVendor" to "0bda", "idProduct" to "2832")
        entry(sys, "1-4", "idVendor" to "1d6b", "idProduct" to "0002", "busnum" to "1", "devnum" to "1")
        assertEquals(listOf("/dev/bus/usb/001/001"), usbDevices(sys).map { it.node })
    }

    @Test fun aMissingFolderGivesNoDevices() {
        assertEquals(emptyList(), usbDevices(File("/nonexistent/sys")).map { it.node })
    }
}
