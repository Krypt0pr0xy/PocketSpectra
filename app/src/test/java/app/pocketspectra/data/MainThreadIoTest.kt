// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.data

import android.content.Context
import androidx.test.core.app.ApplicationProvider
import app.pocketspectra.sdr.PagerRunner
import app.pocketspectra.sdr.Radio
import app.pocketspectra.ui.writeMemoriesExport
import java.io.File
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.SupervisorJob
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Before
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.annotation.Config

/**
 * File and JSON work that left the main thread: the recordings list with what its rows show, the
 * memory export and import in two steps, the pager log read beside the start, the offline maps'
 * state after a button.
 */
@RunWith(RobolectricTestRunner::class)
@Config(sdk = [34], application = android.app.Application::class)
class MainThreadIoTest {
    private lateinit var ctx: Context

    @Before fun setUp() {
        ctx = ApplicationProvider.getApplicationContext()
    }

    private fun waitFor(what: String, ok: () -> Boolean) {
        val end = System.currentTimeMillis() + 10_000
        while (!ok()) {
            assertTrue("timed out: $what", System.currentTimeMillis() < end)
            Thread.sleep(10)
        }
    }

    /** Size, date and length come with the list, so a row asks no file again. */
    @Test fun recordingListCarriesWhatTheRowsShow() {
        val base = File(ctx.cacheDir, "rec-test").apply { deleteRecursively(); mkdirs() }
        val dir = RecordingStore.dir(base)
        // WAV: 44-byte header with the rate at byte 24, then 2 s of 16-bit stereo at 8 kHz
        val wav = File(dir, "PS_Sender_20260101-120000.wav")
        val head = java.nio.ByteBuffer.allocate(44).order(java.nio.ByteOrder.LITTLE_ENDIAN)
        head.position(24); head.putInt(8_000)
        wav.writeBytes(head.array() + ByteArray(2 * 8_000 * 4))
        wav.setLastModified(1_700_000_000_000)
        // raw: the rate is in the name, 2 bytes per sample
        val raw = File(dir, "PS_RADIO_100000000_250000_100100000_20260101-120500.cu8")
        raw.writeBytes(ByteArray(3 * 250_000 * 2))
        raw.setLastModified(1_700_000_300_000)
        File(dir, "notes.txt").writeText("x")

        val list = RecordingStore.listInfo(base)
        assertEquals(listOf(raw.name, wav.name), list.map { it.file.name })  // newest first
        assertEquals(3L, list[0].seconds)
        assertEquals(raw.length(), list[0].sizeBytes)
        assertEquals(1_700_000_300_000, list[0].modified)
        assertEquals(2L, list[1].seconds)
        assertEquals(wav.length(), list[1].sizeBytes)
        assertEquals(1_700_000_000_000, list[1].modified)
        // the values are the ones the recording itself gives
        for (i in list) {
            assertEquals(i.rec.seconds, i.seconds)
            assertEquals(i.rec.sizeBytes, i.sizeBytes)
        }
    }

    @Test fun exportFileIsWrittenIntoTheSharedFolder() {
        val f = writeMemoriesExport(ctx.cacheDir, """[{"id":1}]""")
        assertEquals(File(File(ctx.cacheDir, "exports"), "pocketspectra-kanaele.json"), f)
        assertEquals("""[{"id":1}]""", f.readText())
    }

    /** Reading the file (off the main thread) and adding its channels (on it) give what the one call gave. */
    @Test fun importInTwoSteps() {
        app.pocketspectra.Diagnostics.install(ctx)
        Radio.init(ctx)
        Radio.memories.value.forEach { Radio.deleteMemory(it) }
        val json = memoriesToJson(listOf(
            Memory(1, "A", 145_500_000, Demod.NFM, 12_500, "Test", true),
            Memory(2, "B", 100_400_000, Demod.WFM, 0, Memory.DEFAULT_GROUP, false),
            Memory(3, "zu hoch", 5_000_000_000, Demod.NFM, 12_500, "Test", true),
            Memory(4, "breit", 433_000_000, Demod.NFM, 900_000, "Test", true),
        ))
        var parsed: List<Memory>? = null
        Thread { parsed = Radio.parseMemories(json) }.apply { start(); join() }
        // what the receiver cannot tune is left out, a width out of range becomes the mode's default
        assertEquals(listOf("A", "B", "breit"), parsed!!.map { it.name })
        assertEquals(Demod.NFM.defaultBandwidth, parsed!!.last().bandwidth)
        assertEquals(3, Radio.addMemories(parsed!!))
        // stored by group, then frequency
        assertEquals(listOf("B", "A", "breit"), Radio.memories.value.map { it.name })
        // a second time: all known
        assertEquals(0, Radio.importMemories(json))
        assertTrue(runCatching { Radio.parseMemories("no json") }.isFailure)
        Radio.memories.value.forEach { Radio.deleteMemory(it) }
    }

    /** The log of the last session appears without the constructor reading it; "Löschen" clears it for good. */
    @Test fun pagerLogIsReadBesideTheStart() {
        val log = File(ctx.filesDir, "pager_log.jsonl")
        log.writeText(
            """{"t":1000,"f":466075000,"p":"POCSAG1200","a":"123","fn":0,"ty":"Text","x":"erste"}""" + "\n" +
                "kaputt\n" +
                """{"t":2000,"f":466075000,"p":"FLEX","a":"456","fn":-1,"ty":"ALN","x":"zweite"}""" + "\n",
        )
        val p = PagerRunner(ctx)
        waitFor("log read") { p.messages.value.size == 2 }
        assertEquals(listOf("zweite", "erste"), p.messages.value.map { it.text })  // newest first
        assertEquals(null, p.messages.value[0].function)
        p.clear()
        assertTrue(p.messages.value.isEmpty())
        assertFalse(log.exists())
        // cleared while the log of the start is still being read: nothing comes back
        log.writeText("""{"t":1000,"f":466075000,"p":"POCSAG1200","a":"123","fn":0,"ty":"Text","x":"erste"}""" + "\n")
        val q = PagerRunner(ctx)
        q.clear()
        Thread.sleep(300)
        assertTrue(q.messages.value.isEmpty())
    }

    /** Installed maps are found beside the start; a deleted one leaves the list at once and the folder after. */
    @Test fun offlineMapsAreListedBesideTheStartAndDeletedAtOnce() {
        val scope = CoroutineScope(SupervisorJob() + Dispatchers.Default)
        val dir = File(ctx.getExternalFilesDir(null) ?: ctx.filesDir, "maps").apply { mkdirs() }
        val r = MAP_REGIONS.first()
        val map = File(dir, "${r.id}.map").apply { writeText("map") }
        val store = OfflineMapStore(ctx, scope)
        waitFor("maps listed") { store.installed.value.map { it.name } == listOf(map.name) }
        store.delete(r)
        assertTrue(store.installed.value.isEmpty())
        waitFor("file deleted") { !map.exists() }
        assertTrue(store.installed.value.isEmpty())
    }
}
