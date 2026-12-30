// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.sdr

import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

/**
 * Engine record (as built by jni.cpp tetraPoll) -> cell, statistics, the list of seen cells with
 * their carriers, and the quality history of the tuned carrier.
 */
class TetraRunnerTest {
    /** The counters of the station checks, in record order (burstSlots .. bnchBad, then evm). */
    private data class Counts(
        val burstSlots: Long = 2100, val syncDue: Long = 8, val syncHit: Long = 7, val bschBlocks: Long = 8, val bschBad: Long = 1,
        val bnchBlocks: Long = 8, val bnchBad: Long = 2, val evm: String = "0.0420",
    )

    private fun record(
        valid: Int, mcc: Int, mnc: Int, cc: Int, sysinfo: Int, bs: Int, la: Int = 4711, dlHz: Long = 392_512_500L, bursts: Long = 2000,
        k: Counts = Counts(), sec: List<Int> = listOf(1, 1, 0, 1),
    ) =
        (
            listOf(valid, mcc, mnc, cc, 3, 0, 2, 2, 1, 1, 18, 42, sysinfo, dlHz, la, bs, 2, 5, 0, 4660, 7, 120, 3, bursts, 1, "-412", "0.93", "BTTT") +
                // band, carrier, offset, duplex, reverse, secondary control channels, access parameter, downlink timeout,
                // then extended services, authentication, class 1, class 3
                listOf(3, 3700, 1, 0, 0, 1, 7, 2) + sec +
                listOf(k.burstSlots, k.syncDue, k.syncHit, k.bschBlocks, k.bschBad, k.bnchBlocks, k.bnchBad, k.evm)
            ).joinToString("\u001f")

    @Test fun parsesCellAndStats() {
        val r = TetraRunner(CoroutineScope(Dispatchers.Unconfined))
        r.handle(record(1, 262, 1001, 17, 1, 0xEE2), 1000)
        val c = r.cell.value
        assertTrue(c.valid && c.sysinfo)
        assertEquals(262, c.mcc); assertEquals(1001, c.mnc); assertEquals(17, c.colour); assertEquals(4711, c.la)
        assertEquals(392_512_500L, c.dlHz)
        assertTrue(c.encrypted)                       // bit 1 of 0xEE2
        assertTrue(c.service(TetraService.REGISTRATION.bit) && c.service(TetraService.VOICE.bit) && c.service(TetraService.SYSTEM_WIDE.bit))
        assertFalse(c.service(TetraService.PACKET_DATA.bit))
        assertFalse(c.service(TetraService.ADVANCED_LINK.bit))
        assertEquals(-115, c.rxlevMinDbm)             // code 2: -125 + 2 x 5
        assertEquals(35, c.txMaxDbm)                  // code 5: 35 dBm
        val st = r.stats.value
        assertEquals(7L, st.syncs); assertEquals(120L, st.sysinfos); assertEquals(3L, st.crcErrors)
        assertEquals(-412, st.freqErrHz); assertEquals("BTTT", st.slots)
        assertTrue(st.locked)
    }

    @Test fun keepsOneEntryPerCellAndFrequency() {
        val r = TetraRunner(CoroutineScope(Dispatchers.Unconfined))
        r.handle(record(1, 262, 1001, 17, 0, 0), 1000)           // SYNC only: not listed yet
        assertTrue(r.seen.value.isEmpty())
        r.handle(record(1, 262, 1001, 17, 1, 0x002), 2000)
        r.handle(record(1, 262, 1001, 17, 1, 0x002, la = 4712), 5000)
        assertEquals(1, r.seen.value.size)
        assertEquals(5000L, r.seen.value[0].last)
        assertEquals(4712, r.seen.value[0].la)
        r.handle(record(1, 232, 5, 42, 1, 0), 6000)                // another network: new entry first
        assertEquals(2, r.seen.value.size)
        assertEquals(232, r.seen.value[0].mcc)
        assertFalse(r.seen.value[0].encrypted)
        r.clear()
        assertTrue(r.seen.value.isEmpty())
    }

    @Test fun ignoresShortRecords() {
        val r = TetraRunner(CoroutineScope(Dispatchers.Unconfined))
        r.handle("1\u001f262", 1000)
        assertFalse(r.cell.value.valid)
        assertNull(TetraCell(txMax = 0).txMaxDbm)
    }

    @Test fun readsAnnouncedParametersAndSecurity() {
        val r = TetraRunner(CoroutineScope(Dispatchers.Unconfined))
        r.handle(record(1, 262, 1001, 17, 1, 0x002), 1000)
        val c = r.cell.value
        assertEquals(3, c.band); assertEquals(3700, c.carrier); assertEquals(6250, c.offsetHz)
        assertEquals(10_000_000L, c.duplexHz)                     // band 3, code 0: 10 MHz
        assertEquals(382_512_500L, c.ulHz)                        // below the downlink (no reverse operation)
        assertEquals(400_512_500L, c.copy(reverse = true, duplex = 3).ulHz)  // band 3, code 3: 8 MHz above
        assertNull(c.copy(duplex = 6).ulHz)                       // reserved code
        assertEquals(1, c.secondaryCch)
        assertEquals(-39, c.accessDbm)                            // -53 + 7 x 2
        assertEquals(2 * 144 * TETRA_SLOT_S, c.dlTimeoutS!!, 1e-4f)
        assertNull(c.copy(dlTimeout = 0).dlTimeoutS)
        // encryption offered, extended services: authentication required, class 1 not admitted, class 3
        assertTrue(c.encrypted && c.extServices && c.authRequired && !c.class1 && c.class3)
        assertEquals(3, c.securityClass)
        assertEquals(2, c.copy(class3 = false).securityClass)
        assertNull(c.copy(extServices = false).securityClass)    // offered, class not announced
        assertEquals(1, c.copy(bsService = 0).securityClass)     // no air interface encryption offered
        assertNull(c.copy(sysinfo = false).securityClass)
    }

    @Test fun mainCarrierAnnouncedButNotSeenIsMarked() {
        val r = TetraRunner(CoroutineScope(Dispatchers.Unconfined))
        // received on a secondary carrier 392.5375 MHz; the cell announces 392.5125 MHz as its main carrier
        r.retune(392_537_500)
        r.handle(record(1, 262, 1001, 17, 1, 0x002, dlHz = 392_512_500L), 1000)
        var cells = tetraCellsOnAir(r.seen.value)
        assertEquals(1, cells.size)
        assertFalse(cells[0].mainSeen)
        assertFalse(r.cell.value.isMainCarrier(392_537_500))
        assertFalse(cells[0].isMain(cells[0].carriers[0]))
        // then the main carrier itself (tuned on the 25 kHz raster 6.25 kHz beside it): the mark goes
        r.retune(392_506_250)
        r.handle(record(1, 262, 1001, 17, 1, 0x002, dlHz = 392_512_500L), 2000)
        cells = tetraCellsOnAir(r.seen.value)
        assertEquals(1, cells.size)
        assertTrue(cells[0].mainSeen)
        assertEquals(listOf(392_506_250L, 392_537_500L), cells[0].carriers.map { it.tunedHz })  // main carrier first
        // another cell of the same network (other colour code, other main carrier) is a cell of its own
        r.retune(391_037_500)
        r.handle(record(1, 262, 1001, 21, 1, 0, dlHz = 391_037_500L), 3000)
        cells = tetraCellsOnAir(r.seen.value)
        assertEquals(listOf(21, 17), cells.map { it.colour })
        assertTrue(cells[0].mainSeen)
        assertFalse(cells[0].encrypted)
    }

    @Test fun qualityHistoryPerWindow() {
        val r = TetraRunner(CoroutineScope(Dispatchers.Unconfined))
        r.retune(392_512_500)
        val c0 = Counts(burstSlots = 100, syncDue = 2, syncHit = 2, bschBlocks = 2, bschBad = 0, bnchBlocks = 2, bnchBad = 0, evm = "0.0300")
        r.handle(record(1, 262, 1001, 17, 1, 0x002, bursts = 100, k = c0), 1000, -40f, 25f)
        assertTrue(r.quality.value.isEmpty())                      // the window starts here
        r.handle(record(1, 262, 1001, 17, 1, 0x002, bursts = 200, k = c0.copy(burstSlots = 200)), 2000, -42f, 23f)
        assertTrue(r.quality.value.isEmpty())                      // not 2 s yet
        // 2 s on: 142 slots, 140 bursts; 2 SYNC positions, 1 hit; 1 BSCH and 1 BNCH, 1 of them bad
        val c1 = Counts(burstSlots = 242, syncDue = 4, syncHit = 3, bschBlocks = 3, bschBad = 1, bnchBlocks = 3, bnchBad = 0, evm = "0.0800")
        r.handle(record(1, 262, 1001, 17, 1, 0x002, bursts = 240, k = c1), 3000, -44f, 21f)
        val q = r.quality.value.single()
        assertEquals(-42f, q.levelDb!!, 1e-4f)                     // mean over the window's polls
        assertEquals(23f, q.snrDb!!, 1e-4f)
        assertEquals(0.08f, q.evm!!, 1e-6f)
        assertEquals(21.94f, q.merDb!!, 0.01f)
        assertEquals(140f / 142f, q.burstRate!!, 1e-6f)
        assertEquals(0.5f, q.syncRate!!, 1e-6f)
        assertEquals(0.5f, q.crcRate!!, 1e-6f)
        // the carrier's entry in the list keeps the last measurement
        val e = r.seen.value.single()
        assertEquals(-42f, e.levelDb!!, 1e-4f); assertEquals(0.08f, e.evm!!, 1e-6f); assertEquals(0.5f, e.syncRate!!, 1e-6f)
        // nothing counted in a window (no carrier): no rates, no EVM, the level still there
        r.handle(record(0, 0, 0, 0, 0, 0, bursts = 240, k = c1), 5000, -90f, null)
        val empty = r.quality.value.last()
        assertNull(empty.evm); assertNull(empty.burstRate); assertNull(empty.syncRate); assertNull(empty.crcRate)
        assertEquals(-90f, empty.levelDb!!, 1e-4f); assertNull(empty.snrDb)
        // a retune starts the history afresh, and it keeps at most two minutes
        r.retune(392_537_500)
        assertTrue(r.quality.value.isEmpty())
        for (n in 0..70) r.handle(record(1, 262, 1001, 17, 1, 0x002, bursts = 240L + n, k = c1.copy(burstSlots = 242L + n)), 10_000L + n * 2_000L)
        assertEquals(TetraRunner.HISTORY, r.quality.value.size)
    }

    /**
     * The record carries the cell's broadcast and the decoder's counts only: nothing of calls,
     * addresses or short data. Every C++ member written is one of the cell or the statistics, and
     * neither has a member for a subscriber or group identity, call set-up or message content.
     */
    @Test fun recordHoldsNoCallOrMessageContent() {
        val jni = java.io.File("src/main/cpp/jni.cpp").readText()
        val body = jni.substringAfter("FN(tetraPoll)(").substringBefore("\nJNIEXPORT")
        val args = body.substringAfter("snprintf(").substringBefore(");").split(',').map { it.trim() }.filter { it.startsWith("c.") || it.startsWith("st.") }
        assertTrue(args.size >= 40)
        val header = java.io.File("src/main/cpp/tetra.h").readText()
        val members = header.substringAfter("struct Cell {").substringBefore("};") + header.substringAfter("struct Stats {").substringBefore("};")
        val code = members.lines().joinToString("\n") { it.substringBefore("//") }.lowercase()
        for (word in listOf("ssi", "gssi", "issi", "address", "call", "sds", "status", "voice", "speech", "audio", "text", "message", "key")) {
            assertFalse("tetra.h Cell/Stats has a member with \"$word\"", Regex("\\b\\w*$word\\w*\\b").containsMatchIn(code.replace("sysinfo", "")))
        }
        // and the decoder has no audio or other output than its two state structures
        val tetra = java.io.File("src/main/cpp/tetra.cpp").readText() + header
        for (word in listOf("AudioOut", "VoiceOut", "audio", "fifo", "fopen", "write(")) assertFalse(word, tetra.contains(word))
    }

    /**
     * The spectrum search starts the decoder on one carrier after the other. A read of the carrier
     * before that is still in the engine when the next start resets the state must not land in it
     * (it would give the next carrier the neighbour's cell).
     */
    @Test fun lateRecordOfTheCarrierBeforeIsDropped() {
        val fake = FakeEngine()
        val engineBefore = Engine.impl
        val inRead = java.util.concurrent.CountDownLatch(1)
        val release = java.util.concurrent.CountDownLatch(1)
        val first = java.util.concurrent.atomic.AtomicBoolean(true)
        fake.answers["tetraPoll"] = { _ ->
            if (first.getAndSet(false)) {
                inRead.countDown()
                release.await(2, java.util.concurrent.TimeUnit.SECONDS)
                record(1, 262, 1001, 17, 1, 0x002).toByteArray(Charsets.ISO_8859_1)
            } else {
                ByteArray(0)
            }
        }
        Engine.impl = fake.api
        try {
            val r = TetraRunner(CoroutineScope(Dispatchers.Default))
            r.start(392_500_000, 20)
            assertTrue("first read not started", inRead.await(2, java.util.concurrent.TimeUnit.SECONDS))
            r.start(392_525_000, 20)  // the next carrier, the first one's read still running
            release.countDown()
            Thread.sleep(300)
            assertFalse("the carrier before's cell", r.cell.value.valid)
            assertFalse(r.stats.value.locked)
            assertTrue(r.seen.value.isEmpty())
            r.stop()
        } finally {
            Engine.impl = engineBefore
        }
    }

    /**
     * The search confirms a cell at the carrier's measured centre and then tunes its listed
     * frequency a few hundred Hz away: one entry, at the frequency tuned last. The same cell on the
     * next carrier (25 kHz away) is another carrier of it.
     */
    @Test fun oneEntryPerCellAndCarrier() {
        val r = TetraRunner(CoroutineScope(Dispatchers.Unconfined))
        r.retune(392_512_900)
        r.handle(record(1, 262, 1001, 17, 1, 0x002), 1000)
        r.retune(392_512_500)
        r.handle(record(1, 262, 1001, 17, 1, 0x002), 2000)
        assertEquals(listOf(392_512_500L), r.seen.value.map { it.tunedHz })
        assertEquals(1000L, r.seen.value.single().first)
        assertEquals(2000L, r.seen.value.single().last)
        r.retune(392_537_500)
        r.handle(record(1, 262, 1001, 17, 1, 0x002), 3000)
        assertEquals(listOf(392_537_500L, 392_512_500L), r.seen.value.map { it.tunedHz })
        assertEquals(1, tetraCellsOnAir(r.seen.value).size)
    }
}
