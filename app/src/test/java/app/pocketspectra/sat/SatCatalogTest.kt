// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.sat

import java.io.File
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test

/** The satellites of the catalogue file beside the app's own, their downlinks and decoders. */
class SatCatalogTest {
    @Test fun linesGroupedBySatelliteOwnOnesLeftOut() {
        val list = SatCatalog.parse(
            """
            # NORAD	Name	Frequenz	Decoder	Beschreibung
            43017	AO-91	145960000	FM	Mode U/V FM
            40908	LILACSAT 2	144390000	PACKET_1200	APRS Digipeater
            40908	LILACSAT 2	437200000	PACKET_9600	TLM
            25544	ISS	145825000	PACKET_1200	the app's own entry wins
            99999	BAD	notanumber	FM
            12345	UNKNOWN	145000000	TELETEXT
            """.trimIndent(),
        )
        assertEquals(listOf("AO-91", "LILACSAT 2"), list.map { it.name })
        assertEquals(listOf(SatDecoder.PACKET_1200, SatDecoder.PACKET_9600), list[1].links.map { it.decoder })
        assertTrue(list.all { it.fromCatalog && it.active })
    }

    /** The bundled catalogue reads, every satellite in it has bundled elements, none is the app's own. */
    @Test fun bundledCatalogueHasElements() {
        val cat = SatCatalog.parse(File("src/main/assets/satellites.tsv").readText())
        assertTrue("catalogue is empty", cat.isNotEmpty())
        val elements = Tle.parseAll(File("src/main/assets/tle.txt").readText()).map { it.catalog }.toSet()
        val own = BUILT_IN_SATELLITES.map { it.catalog }.toSet()
        for (s in cat) {
            assertTrue("${s.name}: no elements", s.catalog in elements)
            assertTrue("${s.name} is one of the app's own", s.catalog !in own)
            assertTrue("${s.name}: no downlink", s.links.isNotEmpty())
            s.links.forEach { assertTrue("${s.name} ${it.freqHz}", it.freqHz in 24_000_000L..1_766_000_000L) }
        }
    }

    /** The ISS: pictures, packets and voice on its three downlinks; Doppler followed but for LRPT. */
    @Test fun issDownlinksAndDoppler() {
        val iss = BUILT_IN_SATELLITES.first { it.catalog == 25544 }
        assertEquals(listOf(SatDecoder.SSTV, SatDecoder.PACKET_1200, SatDecoder.FM), iss.links.map { it.decoder })
        assertEquals(SatDecoder.SSTV, iss.mode)
        assertTrue(SatDecoder.entries.filter { !it.followsDoppler } == listOf(SatDecoder.LRPT))
    }

    /** Doppler of a pass: approaching at the rise (up), receding at the set (down), a few kHz at 145.8 MHz. */
    @Test fun dopplerAtRiseAndSet() {
        val tle = Tle.parseAll(File("src/main/assets/tle.txt").readText()).first { it.catalog == 25544 }
        val obs = Observer(47.5, 8.7)
        val pass = findPasses(tle, obs, ((tle.epochJd - 2_440_587.5) * 86_400_000).toLong(), hours = 48, minElevation = 30.0).first()
        val sgp = Sgp4(tle)
        val up = lookAngle(sgp, obs, pass.aos).doppler(145_800_000)
        val down = lookAngle(sgp, obs, pass.los).doppler(145_800_000)
        assertTrue("rise $up", up in 2_500.0..3_600.0)
        assertTrue("set $down", down in -3_600.0..-2_500.0)
    }
}
