// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.sdr

import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test
import java.io.File

/**
 * Records of the DECT view (as DectRx::record builds them for jni.cpp dectPoll) -> per-carrier
 * values of the last window, the band's busy slots and the history; and that the view's code is
 * energy only: it reads no field of a burst, calls no decoder and starts no recording.
 */
class DectRunnerTest {
    /** frames, bins, busy bins, slots, bursts, most slots in a frame, power sum, floor per carrier */
    private data class C(val frames: Long = 0, val bins: Long = 0, val busy: Long = 0, val slots: Long = 0, val bursts: Long = 0, val max: Int = 0, val power: Double = 0.0, val floor: String = "-")

    private fun record(cs: List<C>, dwells: Int = 0, window: Int = -1) =
        "$dwells\u001f$window" + cs.joinToString("") { c ->
            "\u001e${c.frames}\u001f${c.bins}\u001f${c.busy}\u001f${c.slots}\u001f${c.bursts}\u001f${c.max}\u001f${c.power}\u001f${c.floor}"
        }

    private fun empty() = List(10) { C() }

    @Test fun carriersAndWindowsAreEtsis() {
        assertEquals(1_897_344_000L, DectRunner.carrierHz(0))
        assertEquals(1_881_792_000L, DectRunner.carrierHz(9))
        for (w in 0 until DectRunner.WINDOWS) {
            assertEquals(DectRunner.carrierHz(2 * w) - 864_000, DectRunner.windowHz(w))
            assertEquals(DectRunner.carrierHz(2 * w + 1) + 864_000, DectRunner.windowHz(w))
        }
        assertEquals((DectRunner.carrierHz(0) + DectRunner.carrierHz(9)) / 2, DectRunner.BAND_CENTER_HZ)
    }

    @Test fun valuesOfTheLastWindow() {
        val r = DectRunner(CoroutineScope(Dispatchers.Unconfined))
        val first = empty().toMutableList()
        // window 1 watched 20 frames: carrier 2 a call (2 slots a frame, 7.4 % busy, -20 dBFS), carrier 3 a beacon
        first[2] = C(20, 21_600, 1_600, 40, 40, 2, 1600 * 0.01, "-49.5")
        first[3] = C(20, 21_600, 800, 20, 20, 1, 800 * 10.0.pow(-3.5), "-49.1")
        r.handle(record(first, 1, 1), sweepDone = false)
        var st = r.stats.value
        assertEquals(2f, st.carriers[2].slotsPerFrame!!, 1e-6f)
        assertEquals(1600f / 21_600, st.carriers[2].busyShare!!, 1e-6f)
        assertEquals(-20f, st.carriers[2].levelDbfs!!, 1e-3f)
        assertEquals(-35f, st.carriers[3].levelDbfs!!, 1e-3f)
        assertEquals(-49.5f, st.carriers[2].floorDbfs!!, 1e-6f)
        assertNull("not watched yet", st.carriers[0].slotsPerFrame)
        assertNull("a band value needs every carrier", st.bandSlots)
        // the next window (2): carriers 2 and 3 keep the values of their last window
        val second = first.toMutableList()
        second[4] = C(20, 21_600, 0, 0, 0, 0, 0.0, "-49.0")
        second[5] = C(20, 21_600, 0, 0, 0, 0, 0.0, "-49.2")
        r.handle(record(second, 2, 2), sweepDone = false)
        st = r.stats.value
        assertEquals(2f, st.carriers[2].slotsPerFrame!!, 1e-6f)
        assertEquals(0f, st.carriers[4].slotsPerFrame!!, 1e-6f)
        assertNull("no burst: no level", st.carriers[4].levelDbfs)
        // carrier 2 again, a quieter window: only its new frames count
        val third = second.toMutableList()
        third[2] = C(40, 43_200, 2_000, 50, 50, 2, 1600 * 0.01 + 400 * 0.001, "-49.4")
        r.handle(record(third, 6, 1), sweepDone = false)
        st = r.stats.value
        assertEquals(0.5f, st.carriers[2].slotsPerFrame!!, 1e-6f)
        assertEquals(400f / 21_600, st.carriers[2].busyShare!!, 1e-6f)
        assertEquals(2_000f / 43_200, st.carriers[2].busyShareAll!!, 1e-6f)
        assertEquals(-30f, st.carriers[2].levelDbfs!!, 1e-3f)
    }

    @Test fun bandSlotsAndHistoryPerSweep() {
        val r = DectRunner(CoroutineScope(Dispatchers.Unconfined))
        var acc = empty()
        for (sweep in 1..3) for (w in 0 until 5) {
            acc = acc.mapIndexed { i, c -> if (i / 2 == w) C(c.frames + 20, c.bins + 21_600, c.busy + 20 * (i + 1), c.slots + 20L * (i % 3), c.bursts, 2, c.power + 1.0, "-49") else c }
            r.handle(record(acc, sweep * 5 + w, w), sweepDone = w == 4)
        }
        val st = r.stats.value
        assertEquals(3, st.sweeps)
        // slots per frame of the carriers: 0,1,2,0,1,2,0,1,2,0 = 9
        assertEquals(9f, st.bandSlots!!, 1e-5f)
        assertEquals(listOf(9f, 9f, 9f), st.history)
    }

    @Test fun historyIsShortAndBadRecordsAreIgnored() {
        val r = DectRunner(CoroutineScope(Dispatchers.Unconfined))
        var acc = empty()
        repeat(DectRunner.HISTORY + 10) { k ->
            acc = acc.map { c -> C(c.frames + 20, c.bins + 21_600, c.busy, c.slots + 20, c.bursts + 20, 1, c.power, "-49") }
            r.handle(record(acc, k, 4), sweepDone = true)
        }
        assertEquals(DectRunner.HISTORY, r.stats.value.history.size)
        val before = r.stats.value
        r.handle("", sweepDone = true)
        r.handle("1\u001f2\u001e1\u001f2", sweepDone = true)
        assertEquals(before, r.stats.value)
    }

    /**
     * Energy only, in the code itself: the runner and the screen use the counters (dectPoll), tune
     * (setHwFrequency) and start or stop the function; nothing demodulates, decodes, records or
     * exports. The native side has the same check (tests/dect/dect_test.cpp).
     */
    @Test fun theViewReadsNoBurstAndRecordsNothing() {
        val files = listOf("src/main/java/app/pocketspectra/sdr/Dect.kt", "src/main/java/app/pocketspectra/ui/DectScreen.kt").map { File(it) }
        for (f in files) {
            val code = f.readText().lines().filterNot { it.trimStart().startsWith("*") || it.trimStart().startsWith("//") || it.trimStart().startsWith("/**") }
                .joinToString("\n").replace(Regex("""/\*\*.*?\*/""", RegexOption.DOT_MATCHES_ALL), "")
                .replace(Regex(""""(?:[^"\\]|\\.)*""""), "\"\"")  // the texts (German words such as «demoduliert») are no code
            for (w in listOf("record", "Record", "Decoder", "decode", "demod", "Demod", "Fifo", "export", "ACTION_SEND", "Intent", "File(", "write")) {
                assertTrue("${f.name} uses «$w»", !code.contains(w))
            }
            // the only engine calls: the counters and the tuning
            val engine = Regex("""Engine\.(\w+)""").findAll(code).map { it.groupValues[1] }.toSet()
            assertTrue("${f.name}: engine calls $engine", engine.all { it == "dectPoll" || it == "setHwFrequency" })
            // the only Radio calls that act: its own start and stop
            val radio = Regex("""Radio\.(\w+)\(""").findAll(code).map { it.groupValues[1] }.toSet()
            assertTrue("${f.name}: Radio calls $radio", radio.all { it == "startDect" || it == "stop" })
        }
    }

    private fun Double.pow(e: Double) = Math.pow(this, e)
}
