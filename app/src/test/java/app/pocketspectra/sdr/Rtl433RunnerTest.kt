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
    /** An rtl_433 stand-in that keeps every start's output handlers, as stopped processes that still write do. */
    private class FakeTool : ToolProcess(ApplicationProvider.getApplicationContext(), "rtl_433") {
        val out = mutableListOf<(String) -> Unit>()
        val err = mutableListOf<(String) -> Unit>()
        var running = false
        override val isRunning: Boolean get() = running
        override fun makeFifo(name: String) = "/cache/$name"
        override fun start(args: List<String>, cwd: java.io.File, onStdout: (String) -> Unit, onStderr: (String) -> Unit, onExit: (String?) -> Unit): String? {
            out += onStdout; err += onStderr; running = true
            return null
        }
        override fun stop() { running = false }
    }

    private fun withFakeEngine(body: () -> Unit) {
        val before = Engine.impl
        Engine.impl = FakeEngine().api
        try { body() } finally { Engine.impl = before }
    }

    /** Lines of the rtl_433 that was stopped arrive after the next start: they are not of this run. */
    @Test fun linesOfTheProcessBeforeAreDropped() = withFakeEngine {
        val tool = FakeTool()
        val r = Rtl433Runner(ApplicationProvider.getApplicationContext(), tool)
        r.start(433_920_000, analyze = true)
        r.start(868_300_000, analyze = true)
        tool.err[0]("Detected OOK package\t@0.1s")
        tool.err[0]("Total count:   25,  width: 51.20 ms")
        tool.err[0]("*** Saving signal to file g001_433.92M_250k.cu8 (100 samples, 131072 bytes)")
        tool.out[0]("""{"model" : "Nexus-TH", "id" : 201, "channel" : 3}""")
        assertEquals("a capture from the process before", 0, r.captures.value.size)
        assertEquals(0, r.devices.value.size)
        tool.err[1]("Detected OOK package\t@0.1s")
        tool.err[1]("Total count:   25,  width: 51.20 ms")
        tool.err[1]("*** Saving signal to file g001_868.3M_250k.cu8 (100 samples, 131072 bytes)")
        tool.out[1]("""{"model" : "Nexus-TH", "id" : 201, "channel" : 3}""")
        assertEquals(868_300_000L, r.captures.value.single().freqHz)
        assertEquals(25, r.captures.value.single().pulses)
        assertEquals(1, r.devices.value.size)
        r.stop()
        r.capturesRoot.deleteRecursively()
    }

    /** "Alle löschen" after the stop also deletes the last session's files; a running analysis keeps its folder. */
    @Test fun clearCapturesDeletesTheLastSession() = withFakeEngine {
        val tool = FakeTool()
        val r = Rtl433Runner(ApplicationProvider.getApplicationContext(), tool)
        r.capturesRoot.deleteRecursively()
        r.start(433_920_000, analyze = true)
        val session = r.capturesRoot.listFiles()!!.single()
        java.io.File(session, "g001_433.92M_250k.cu8").writeText("x")
        r.clearCaptures()
        assertEquals("the running session's folder", true, session.exists())
        r.stop()
        r.clearCaptures()
        assertEquals("files of the last session", 0, r.capturesRoot.listFiles()!!.size)
    }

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
