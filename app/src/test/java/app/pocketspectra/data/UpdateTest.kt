// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.data

import android.content.Context
import androidx.test.core.app.ApplicationProvider
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Before
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.annotation.Config

/**
 * Updating from older versions keeps the user's data (1.6, E3/E4): stored settings of 1.3,
 * the per-stick correction introduced in 1.4, and the memory export/import round trip.
 */
@RunWith(RobolectricTestRunner::class)
@Config(sdk = [34], application = android.app.Application::class)
class UpdateTest {
    private lateinit var ctx: Context

    @Before fun clean() {
        ctx = ApplicationProvider.getApplicationContext()
        ctx.getSharedPreferences("pocketspectra", Context.MODE_PRIVATE).edit().clear().commit()
    }

    /** Writes preferences the way 1.3 stored them. */
    private fun old13(ppm: Int) = ctx.getSharedPreferences("pocketspectra", Context.MODE_PRIVATE).edit()
        .putInt("ppm", ppm).putInt("bw_WFM", 180_000).putInt("bw_NFM", 25_000).putInt("bw_AM", 8_000)
        .putString("memories", """[{"id":1,"name":"SWR3","freq":100400000,"demod":0,"bw":180000,"group":"Allgemein","scan":true}]""")
        .commit()

    @Test fun wfmWidthOf13BecomesAuto() {
        old13(5)
        val p = Prefs(ctx)
        assertEquals(0, p.bandwidthFor(Demod.WFM))           // fixed 180 kHz no longer exists -> Auto
        assertEquals(25_000, p.bandwidthFor(Demod.NFM))      // valid widths stay
        assertEquals(8_000, p.bandwidthFor(Demod.AM))
        assertEquals(0, Demod.WFM.normalize(p.memories.single().bandwidth))  // memories: same rule when tuned
    }

    @Test fun firstStickKeepsTheOldCorrectionNewSticksStartAtZero() {
        old13(7)
        val p = Prefs(ctx)
        assertEquals(7, p.correctionFor("RTL-SDR Blog V4, Tuner R828D"))
        assertEquals(0, p.correctionFor("rtl_tcp 192.168.1.20:1234, Tuner R820T"))
        p.setPpmFor("rtl_tcp 192.168.1.20:1234, Tuner R820T", -3)
        // after a restart every stick gets its own value back
        val again = Prefs(ctx)
        assertEquals(7, again.correctionFor("RTL-SDR Blog V4, Tuner R828D"))
        assertEquals(-3, again.correctionFor("rtl_tcp 192.168.1.20:1234, Tuner R820T"))
    }

    /**
     * Before 1.18.0 the tab was "lastTab" (Voice, DAB+, ADS-B, 433 MHz, Digital, Extras): DAB+
     * and ADS-B users start in Digital on their decoder, not on the sensors.
     */
    @Test fun oldTabOpensItsDecoderInDigital() {
        val prefs = ctx.getSharedPreferences("pocketspectra", Context.MODE_PRIVATE)
        for ((tab, view, mode) in listOf(
            Triple(0, "analog", "ISM"), Triple(1, "digital", "DAB"), Triple(2, "digital", "ADSB"),
            Triple(3, "digital", "ISM"), Triple(4, "digital", "ISM"), Triple(5, "extras", "ISM"),
        )) {
            prefs.edit().clear().putInt("lastTab", tab).commit()
            val p = Prefs(ctx)
            assertEquals("lastTab $tab", view, p.mainView)
            assertEquals("lastTab $tab", mode, p.digitalMode)
        }
        // 1.18.0 to 1.18.4: "mainTab" (Analog, Digital, DAB+, ADS-B, Extras)
        prefs.edit().clear().putInt("mainTab", 3).putInt("lastTab", 1).commit()
        assertEquals("digital", Prefs(ctx).mainView)
        assertEquals("ADSB", Prefs(ctx).digitalMode)
    }

    /**
     * Digitale Sprache (1.23): a stored voice mode stays as it was, the former NXDN48/NXDN96 are the
     * choice NXDN starting at that rate, Auto Recorder steps keep theirs; a new install is on Auto.
     */
    @Test fun storedVoiceModesStay() {
        val prefs = ctx.getSharedPreferences("pocketspectra", Context.MODE_PRIVATE)
        assertEquals("AUTO", Prefs(ctx).voiceMode)
        assertEquals(app.pocketspectra.sdr.VoiceChoice.AUTO, app.pocketspectra.sdr.VoiceChoice.of(Prefs(ctx).voiceMode))
        for ((stored, choice) in listOf("DMR" to "DMR", "DPMR" to "DPMR", "NXDN48" to "NXDN", "NXDN96" to "NXDN", "DSTAR" to "DSTAR", "YSF" to "YSF", "M17" to "M17")) {
            prefs.edit().clear().putString("voiceMode", stored).commit()
            val p = Prefs(ctx)
            assertEquals(stored, p.voiceMode)  // not rewritten
            assertEquals(stored, choice, app.pocketspectra.sdr.VoiceChoice.of(p.voiceMode)?.name)
        }
        val step = app.pocketspectra.sdr.RecStep(app.pocketspectra.sdr.Function.DIGIVOICE, 438_412_500, mode = "NXDN48")
        assertEquals(app.pocketspectra.sdr.VoiceChoice.NXDN, step.voiceChoice)
        assertEquals("NXDN48", step.mode)
    }

    @Test fun memoriesSurviveExportAndImport() {
        val list = Demod.entries.mapIndexed { i, d ->
            Memory(1000L + i, "Kanal ${d.label} „ä“", 100_000_000L + i * 12_500, d, d.bandwidths.last(), if (i % 2 == 0) "Flugfunk" else "Allgemein", i % 3 != 0)
        }
        val back = memoriesFromJson(memoriesToJson(list))
        assertEquals(list, back)
        val p = Prefs(ctx)
        p.memories = list
        assertEquals(list, Prefs(ctx).memories)
    }

    @Test fun exportOf10WithoutGroupsGetsDefaults() {
        val json = """[{"name":"Tower","freq":118800000,"demod":2,"bw":8330}]"""
        val m = memoriesFromJson(json).single()
        assertEquals(Memory.DEFAULT_GROUP, m.group)
        assertTrue(m.scan)
        assertEquals(Demod.AM, m.demod)
    }

    /** One unreadable entry (no frequency, not an object) must not empty the stored list. */
    @Test fun badEntryDoesNotWipeTheStoredList() {
        val json = """[{"id":1,"name":"SWR3","freq":100400000,"demod":0},{"id":2,"name":"kaputt"},7,{"id":3,"name":"Tower","freq":118800000,"demod":2}]"""
        ctx.getSharedPreferences("pocketspectra", Context.MODE_PRIVATE).edit().putString("memories", json).commit()
        assertEquals(listOf("SWR3", "Tower"), Prefs(ctx).memories.map { it.name })
        assertEquals(listOf("SWR3", "Tower"), memoriesFromJson(json, skipBad = true).map { it.name })
    }

    @Test fun storedTextThatIsNoListReadsAsEmpty() {
        ctx.getSharedPreferences("pocketspectra", Context.MODE_PRIVATE).edit().putString("memories", "kein JSON").commit()
        assertTrue(Prefs(ctx).memories.isEmpty())
    }

    @Test(expected = Exception::class)
    fun badEntryInAnExportIsRejected() {
        memoriesFromJson("""[{"name":"Tower","freq":118800000},{"name":"kaputt"}]""")
    }

    @Test(expected = Exception::class)
    fun brokenFileIsRejected() {
        memoriesFromJson("das ist kein Export")
    }
}
