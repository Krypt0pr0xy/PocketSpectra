// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.mesh

import org.junit.Assert.assertArrayEquals
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.annotation.Config
import java.util.Base64

@RunWith(RobolectricTestRunner::class) @Config(sdk = [34], application = android.app.Application::class)
class MeshDecoderTest {
    private val longFast = LoraSetting(869_525_000, 250_000, 11)
    private fun frame(hex: String, sync: Int, set: LoraSetting = longFast) = LoraFrame(set, 1, sync, true, 5f, 0f, hex.unhex()!!)
    private fun mt(hex: String, vararg c: MeshChannel, set: LoraSetting = longFast) = MeshDecoder.decode(frame(hex, 0x2B, set), c.toList())
    private fun mc(hex: String, vararg c: MeshChannel) = MeshDecoder.decode(frame(hex, 0x12, LoraSetting(869_618_000, 62_500, 8)), c.toList())
    private fun link(hex: String) = "https://meshtastic.org/e/#" + Base64.getUrlEncoder().withoutPadding().encodeToString(hex.unhex()!!)

    @Test fun meshtasticFrequenciesAndHashes() {
        assertEquals(869_525_000L, Meshtastic.freq(Meshtastic.EU_868, 250_000, "LongFast"))
        assertEquals(433_875_000L, Meshtastic.freq(Meshtastic.EU_433, 250_000, "LongFast"))
        assertEquals("the known LongFast slot of the USA", 906_875_000L, Meshtastic.freq(Meshtastic.Region(1, 902_000, 928_000), 250_000, "LongFast"))
        assertEquals(433_375_000L, Meshtastic.freq(Meshtastic.EU_433, 250_000, "LongFast", 2))
        assertNull("500 kHz does not fit into 250", Meshtastic.freq(Meshtastic.EU_868, 500_000, "ShortTurbo"))
        // the values of the Meshtastic Python library's own tests
        assertEquals(8, Meshtastic.channelHash("LongFast", Meshtastic.key(byteArrayOf(1))))
        assertEquals(31, Meshtastic.channelHash("MediumFast", Meshtastic.key(byteArrayOf(1))))
        assertEquals(0, Meshtastic.key(byteArrayOf(0)).size)
        assertEquals(16, Meshtastic.key(ByteArray(5)).size)
        assertEquals(32, Meshtastic.key(ByteArray(20)).size)
    }

    @Test fun meshtasticPublicChannel() {
        val t = mt(MeshVectors.MT_TEXT)
        assertEquals(MeshKind.TEXT, t.kind)
        assertEquals("Hallo Mesh äöü", t.text)
        assertEquals("!da5e1234", t.from)
        assertNull("to everybody", t.to)
        assertEquals("LongFast", t.channel)
        assertEquals(1, t.hops)
        assertFalse(t.viaInternet)
        mt(MeshVectors.MT_NODE).let {
            assertEquals(MeshKind.NODE, it.kind)
            assertEquals("Säntis Relais", it.node!!.name)
            assertEquals("SNT", it.node!!.short)
            assertNotNull("a router", it.node!!.role)
        }
        mt(MeshVectors.MT_POSITION).let {
            assertEquals(47.2493, it.node!!.lat!!, 1e-6)
            assertEquals(9.3433, it.node!!.lon!!, 1e-6)
            assertEquals(2502, it.node!!.altM)
            assertTrue("sent roughly: ${it.text}", "m" in it.text!!.substringAfter(" · "))
        }
        mt(MeshVectors.MT_TELEMETRY).let {
            assertEquals(87, it.node!!.battery)
            assertEquals(4.05f, it.node!!.voltage!!, 0.001f)
        }
        assertTrue("48 %" in mt(MeshVectors.MT_ENV).node!!.sensors!!)
        // the same packet at another preset: the channel has another name there and its hash does not fit
        assertEquals(MeshKind.ENCRYPTED, mt(MeshVectors.MT_TEXT, set = longFast.copy(sf = 9)).kind)
    }

    @Test fun meshtasticOwnChannels() {
        val own = MeshChannel(MeshNet.MESHTASTIC, "Wandern", Bytes(MeshVectors.MT_OWN_KEY.unhex()!!))
        val closed = mt(MeshVectors.MT_OWN)
        assertEquals(MeshKind.ENCRYPTED, closed.kind)
        assertEquals("the header is open", "!0badcafe", closed.from)
        assertNull(closed.text)
        val open = mt(MeshVectors.MT_OWN, own)
        assertEquals("nur fuer uns", open.text)
        assertEquals("Wandern", open.channel)
        assertTrue(open.viaInternet)
        assertEquals(MeshKind.ENCRYPTED, mt(MeshVectors.MT_OWN, own.copy(key = Bytes(ByteArray(32)))).kind)
        mt(MeshVectors.MT_SIMPLE3, MeshChannel(MeshNet.MESHTASTIC, "Test", Bytes(byteArrayOf(3)))).let {
            assertEquals("Variante 3", it.text)
            assertEquals("!da5e1234", it.to)
        }
        assertEquals("ohne Schluessel", mt(MeshVectors.MT_OPEN, MeshChannel(MeshNet.MESHTASTIC, "Offen", Bytes(ByteArray(0)))).text)
    }

    @Test fun meshtasticLinks() {
        val l = Meshtastic.parseLink(link(MeshVectors.MT_LINK))!!
        assertEquals(listOf("", "Wandern"), l.map { it.name })
        assertEquals("MediumFast in the EU", LoraSetting(869_525_000, 250_000, 9), l[0].radio)
        assertArrayEquals(MeshVectors.MT_OWN_KEY.unhex(), l[1].key.b)
        assertEquals("nur fuer uns", mt(MeshVectors.MT_OWN, *l.toTypedArray()).text)
        // own setting, slot 2 of the two 125 kHz places
        assertEquals(LoraSetting(869_587_500, 125_000, 10), Meshtastic.parseLink(link(MeshVectors.MT_LINK_OWN).replace("/e/#", "/e/?add=true#"))!![0].radio)
        assertNull(Meshtastic.parseLink("https://meshtastic.org/e/#%%%"))
        assertNull(Meshtastic.parseLink("https://example.org/e/#CgMSAQE"))
        assertNull(Meshtastic.parseLink("Wandern"))
    }

    @Test fun keysAsPeoplePassThemOn() {
        assertArrayEquals(byteArrayOf(1), Meshtastic.parseKey(""))
        assertArrayEquals(byteArrayOf(1), Meshtastic.parseKey("AQ=="))
        assertArrayEquals(byteArrayOf(0), Meshtastic.parseKey("none"))
        assertArrayEquals(MeshVectors.MT_OWN_KEY.unhex(), Meshtastic.parseKey(" " + Base64.getEncoder().encodeToString(MeshVectors.MT_OWN_KEY.unhex()!!)))
        assertArrayEquals(MeshVectors.MT_OWN_KEY.unhex(), Meshtastic.parseKey(MeshVectors.MT_OWN_KEY))
        assertNull(Meshtastic.parseKey("falsch!"))
        assertNull("a key of 5 bytes", Meshtastic.parseKey("AAAAAAA="))
        assertArrayEquals("the example in MeshCore's documents", "9cd8fcf22a47333b591d96a2b848b73f".unhex(), MeshCore.parseKey("#test", ""))
        assertArrayEquals(MeshCore.PUBLIC.key.b, MeshCore.parseKey("Public", "izOH6cXN6mrJ5e26oRXNcg=="))
        assertNull(MeshCore.parseKey("Wandern", ""))
        assertNull(MeshCore.parseKey("Wandern", "1234"))
        assertEquals(MeshCore.PUBLIC, MeshCore.parseLink("meshcore://channel/add?name=Public&secret=8b3387e9c5cdea6ac9e5edbaa115cd72"))
        assertNull(MeshCore.parseLink("meshcore://contact/add?name=x"))
        assertEquals("a key never gets into a log", "32 Bytes", Bytes(MeshVectors.MT_OWN_KEY.unhex()!!).toString())
    }

    @Test fun meshCore() {
        val t = mc(MeshVectors.MC_PUBLIC)
        assertEquals(MeshNet.MESHCORE, t.net)
        assertEquals("Hallo, wer hört mich?", t.text)
        assertEquals("Anna", t.fromName)
        assertEquals("Public", t.channel)
        assertEquals(3, t.hops)
        val key = Bytes(MeshVectors.MC_TAG_KEY.unhex()!!)
        assertEquals(MeshKind.ENCRYPTED, mc(MeshVectors.MC_TAG).kind)
        mc(MeshVectors.MC_TAG, MeshChannel(MeshNet.MESHCORE, "#test", key)).let {
            assertEquals("Test 1", it.text)
            assertEquals("two bytes per station", 2, it.hops)
        }
        mc(MeshVectors.MC_ADVERT).let {
            assertEquals(MeshKind.NODE, it.kind)
            assertEquals("Zürich HB", it.node!!.name)
            assertEquals(47.3769, it.node!!.lat!!, 1e-6)
            assertEquals(8.5417, it.node!!.lon!!, 1e-6)
            assertEquals(12, it.from!!.length)
        }
        mc(MeshVectors.MC_DIRECT).let {
            assertEquals(MeshKind.ENCRYPTED, it.kind)
            assertEquals("55", it.to)
            assertEquals("a direct packet names the stations still to come", null, it.hops)
        }
        // the same message over another path is the same message
        val h = MeshVectors.MC_PUBLIC
        assertEquals(t.dedupe, mc(h.substring(0, 2) + "01" + "a1" + h.substring(10)).dedupe)
    }

    @Test fun loraAprsAndTheRest() {
        val p = "3cff01" + "DL1ABC-7>APLRG1,WIDE1-1:!4903.50N/00902.10E>unterwegs".toByteArray().hex()
        val d = mc(p)
        assertEquals(MeshNet.LORA_APRS, d.net)
        assertEquals("DL1ABC-7", d.from)
        assertEquals(MeshKind.POSITION, d.kind)
        assertEquals(49.0583, d.node!!.lat!!, 1e-3)
        assertEquals(0, d.hops)
        val m = mc("3cff01" + "DL1ABC>APLRG1,DB0XYZ*,WIDE1-1::HB9ABC   :Hallo{12".toByteArray().hex())
        assertEquals("Hallo", m.text)
        assertEquals("HB9ABC", m.to)
        assertEquals(1, m.hops)
        assertEquals(MeshNet.LORAWAN, MeshDecoder.decode(frame("40112233", 0x34), emptyList()).net)
        assertEquals(MeshNet.OTHER, MeshDecoder.decode(frame("40112233", 0x55), emptyList()).net)
        assertEquals("too short for Meshtastic", MeshNet.OTHER, mt("0011").net)
    }

    /** Broken content must never throw: cut and changed packets, random bytes. */
    @Test fun brokenPackets() {
        val r = java.util.Random(4)
        val own = MeshChannel(MeshNet.MESHTASTIC, "Offen", Bytes(ByteArray(0)))
        val all = listOf(MeshVectors.MT_TEXT, MeshVectors.MT_NODE, MeshVectors.MT_POSITION, MeshVectors.MT_TELEMETRY, MeshVectors.MT_OPEN, MeshVectors.MC_PUBLIC, MeshVectors.MC_TAG, MeshVectors.MC_ADVERT, MeshVectors.MC_DIRECT)
        repeat(20_000) {
            var b = all[r.nextInt(all.size)].unhex()!!
            if (r.nextInt(3) == 0) b = b.copyOf(r.nextInt(b.size + 1))
            if (r.nextInt(4) == 0) b = ByteArray(r.nextInt(255)).also(r::nextBytes)
            repeat(r.nextInt(4)) { if (b.isNotEmpty()) b[r.nextInt(b.size)] = r.nextInt().toByte() }
            for (s in listOf(0x2B, 0x12, 0x34)) MeshDecoder.decode(frame(b.hex(), s), listOf(own))
        }
    }

    @Test fun planAndStorage() {
        val eu = LoraConfig().plan()
        assertTrue(longFast in eu)
        assertTrue("MeshCore's setting in Europe", LoraSetting(869_618_000, 62_500, 8) in eu)
        assertTrue("every setting of a band is within reach of the stick", LoraWindow.entries.all { w -> w.settings(longFast).all { LoraConfig(window = w).covers(it) } })
        assertTrue(LoraSetting(433_775_000, 125_000, 12) in LoraConfig(LoraWindow.EU433).plan())
        val far = MeshChannel(MeshNet.MESHTASTIC, "x", Bytes(byteArrayOf(1)), LoraSetting(906_875_000, 250_000, 11))
        val near = far.copy(radio = LoraSetting(869_050_000, 125_000, 9))
        val c = LoraConfig(LoraWindow.EU868, LoraSetting(868_100_000, 125_000, 7), listOf(far, near, MeshCore.PUBLIC))
        assertFalse(far.radio!! in c.plan())
        assertTrue(near.radio!! in c.plan())
        assertEquals(c, LoraConfig.fromJson(c.toJson()))
        assertEquals(LoraConfig(), LoraConfig.fromJson("{}"))
        assertEquals(1, LoraConfig.fromJson("""{"window":"CUSTOM","hz":5,"channels":[{"net":"?"},{"net":"MESHCORE","name":"a","key":"00"}]}""").channels.size)
    }
}
