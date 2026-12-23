// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.sdr

import androidx.test.core.app.ApplicationProvider
import org.junit.Assert.assertEquals
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.annotation.Config

/** rtl_433 JSON lines (as its "-F json -M stats" prints them) -> devices and packet counts. */
@RunWith(RobolectricTestRunner::class)
@Config(sdk = [34], application = android.app.Application::class)
class Rtl433RunnerTest {
    @Test fun countsPacketsOfUnknownDevices() {
        val r = Rtl433Runner(ApplicationProvider.getApplicationContext())
        r.handleJson("""{"time" : "@0.08s", "model" : "Nexus-TH", "id" : 201, "channel" : 3, "temperature_C" : 29.4, "mod" : "ASK"}""")
        assertEquals(1, r.messages.value)
        assertEquals("Nexus-TH", r.devices.value.single().model)
        // a report: 7 packets in 10 s (5 OOK, 2 FSK), one decoded; it is no device
        r.handleJson("""{"time" : "@10s", "enabled" : 342, "since" : "2026-12-10T19:19:12", "frames" : {"count" : 5, "fsk" : 2, "events" : 1}, "stats" : []}""")
        r.handleJson("""{"enabled" : 342, "frames" : {"count" : 3, "fsk" : 0, "events" : 0}, "stats" : []}""")
        r.handleJson("""{"enabled" : 342, "frames" : {"count" : 0, "fsk" : 0, "events" : 0}, "stats" : []}""")
        assertEquals(IsmPackets(10, 1), r.packets.value)
        assertEquals(1, r.devices.value.size)
        r.clear()
        assertEquals(IsmPackets(), r.packets.value)
    }

    /** A frame that two decoders know gives two "events": the unknown packets of other reports still count. */
    @Test fun neverMoreDecodedThanReceived() {
        val r = Rtl433Runner(ApplicationProvider.getApplicationContext())
        r.handleJson("""{"enabled" : 342, "frames" : {"count" : 2, "fsk" : 0, "events" : 4}, "stats" : []}""")
        assertEquals(IsmPackets(2, 2), r.packets.value)
        r.handleJson("""{"enabled" : 342, "frames" : {"count" : 3, "fsk" : 0, "events" : 0}, "stats" : []}""")
        // 3 unknown packets: the line on the 433 MHz screen (received > decoded) stays
        assertEquals(IsmPackets(5, 2), r.packets.value)
    }
}
