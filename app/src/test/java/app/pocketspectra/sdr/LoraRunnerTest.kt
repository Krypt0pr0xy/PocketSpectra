// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.sdr

import app.pocketspectra.mesh.LoraConfig
import app.pocketspectra.mesh.MeshKind
import app.pocketspectra.mesh.MeshNet
import app.pocketspectra.mesh.MeshVectors
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class LoraRunnerTest {
    private val runner = LoraRunner(CoroutineScope(Dispatchers.Unconfined)) { LoraConfig() }
    private fun rec(hex: String, sync: Int, crc: String = "1", snr: String = "-7.5") =
        listOf("869525000", "250000", "11", "1", "$sync", crc, snr, "-120", hex).joinToString("\u001f")
    private fun answer(vararg r: String) = (listOf("9\u001f8\u001f7\u001f1") + r).joinToString("\u001e")

    @Test fun messagesDevicesAndCopies() {
        runner.handle(answer(rec(MeshVectors.MT_TEXT, 0x2B)), 1000)
        assertEquals("!da5e1234", runner.messages.value.single().from)
        assertNull("no name heard yet", runner.messages.value.single().fromName)
        runner.handle(answer(rec(MeshVectors.MT_NODE, 0x2B), rec(MeshVectors.MT_POSITION, 0x2B), rec(MeshVectors.MT_TELEMETRY, 0x2B)), 2000)
        val n = runner.nodes.value.single()
        assertEquals("Säntis Relais", n.name)
        assertEquals(47.2493, n.lat!!, 1e-6)
        assertEquals(87, n.battery)
        assertEquals(4, n.packets)
        assertEquals(2000L, n.lastSeen)
        // a repeater sends the message again: no second entry
        runner.handle(answer(rec(MeshVectors.MT_TEXT, 0x2B), rec(MeshVectors.MC_PUBLIC, 0x12)), 3000)
        assertEquals(2, runner.messages.value.size)
        assertEquals(2, runner.messages.value.last().copies)
        assertEquals("Anna", runner.messages.value.first().fromName)
        assertEquals("a channel message's sender is a name anyone can choose, no device", 1, runner.nodes.value.size)
        val s = runner.stats.value
        assertEquals(mapOf(MeshNet.MESHTASTIC to 5, MeshNet.MESHCORE to 1), s.nets)
        assertEquals(listOf(9L, 8L, 7L, 1L), listOf(s.starts, s.headers, s.good, s.bad))
    }

    @Test fun oneByteAddressesGetANameOnlyWhenItIsClear() {
        runner.handle(answer(rec(MeshVectors.MC_ADVERT, 0x12), rec(MeshVectors.MC_DIRECT, 0x12)))
        val p = runner.packets.value.first()
        assertEquals(MeshKind.ENCRYPTED, p.kind)
        assertEquals("Zürich HB", p.fromName)
        assertNull(p.toName)
        assertEquals(1, runner.nodes.value.size)
    }

    @Test fun wrongChecksumsAndBrokenRecordsAreLeftOut() {
        runner.handle(answer(rec(MeshVectors.MT_TEXT, 0x2B, crc = "0"), rec(MeshVectors.MT_TEXT, 0x2B, crc = "-1"), "x", "", rec("zz", 0x2B)))
        assertTrue(runner.packets.value.isEmpty())
        runner.handle("")
        runner.handle("1\u001f2")
        assertEquals(7L, runner.stats.value.good)
        runner.handle(answer(rec(MeshVectors.MT_TEXT, 0x2B)))
        runner.clear()
        assertTrue(runner.packets.value.isEmpty() && runner.nodes.value.isEmpty() && runner.messages.value.isEmpty())
    }
}
