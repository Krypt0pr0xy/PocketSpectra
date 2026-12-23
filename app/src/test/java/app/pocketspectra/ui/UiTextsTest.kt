// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.ui

import app.pocketspectra.apt.WavReader
import app.pocketspectra.data.Memory
import app.pocketspectra.data.countOf
import app.pocketspectra.i18n.I18n
import app.pocketspectra.i18n.tr
import app.pocketspectra.sdr.MAX_FREQ_HZ
import app.pocketspectra.sdr.MIN_FREQ_HZ
import app.pocketspectra.sdr.wavErrorText
import org.junit.After
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test
import java.io.ByteArrayInputStream
import java.io.File

/** Texts that were shown in German or with the wrong noun form in the other languages. */
class UiTextsTest {
    private val file = File("src/main/assets/${I18n.FILE}").readText()

    @After fun german() = I18n.setForTest("de", emptyMap())

    private fun english() = I18n.setForTest("en", I18n.parse(file, "en"))

    @Test fun builtInMemoryGroupsAreTranslated() {
        english()
        assertEquals("General", Memory.groupLabel(Memory.DEFAULT_GROUP))
        assertEquals("Scanner finds", Memory.groupLabel(Memory.SCAN_GROUP))
        assertEquals("Flugfunk", Memory.groupLabel("Flugfunk"))
    }

    /** The group field shows the label; what is typed there is stored under the German name again. */
    @Test fun aBuiltInGroupTypedInTheAppLanguageIsThatGroup() {
        english()
        assertEquals(Memory.DEFAULT_GROUP, Memory.groupOfLabel("General"))
        assertEquals(Memory.DEFAULT_GROUP, Memory.groupOfLabel("general "))
        assertEquals(Memory.SCAN_GROUP, Memory.groupOfLabel("Scanner finds"))
        assertEquals("Genera", Memory.groupOfLabel("Genera"))
        assertEquals("Air band", Memory.groupOfLabel("Air band"))
        I18n.setForTest("de", emptyMap())
        assertEquals(Memory.DEFAULT_GROUP, Memory.groupOfLabel("Allgemein"))
    }

    @Test fun oneStationAndOnePage() {
        english()
        assertEquals("1 station", stationCount(1))
        assertEquals("3 stations", stationCount(3))
        assertEquals("1 page", countOf(1, tr("Funkruf||einer"), tr("Funkrufe")))
        assertEquals("2 pages", countOf(2, tr("Funkruf||einer"), tr("Funkrufe")))
        I18n.setForTest("de", emptyMap())
        assertEquals("1 Sender", stationCount(1))
        assertEquals("1 Funkruf", countOf(1, tr("Funkruf||einer"), tr("Funkrufe")))
    }

    /** What WavReader throws is shown in the app language. */
    @Test fun wavErrorsAreTranslated() {
        english()
        val notWav = runCatching { WavReader(ByteArrayInputStream(ByteArray(64))) }.exceptionOrNull()!!
        assertEquals("not a WAV file", wavErrorText(notWav.message))
        // RIFF/WAVE with a fmt chunk of 64 bit and a data chunk: the format is refused at the first sample
        val h = java.nio.ByteBuffer.allocate(52).order(java.nio.ByteOrder.LITTLE_ENDIAN)
        h.put("RIFF".toByteArray()).putInt(44).put("WAVE".toByteArray())
        h.put("fmt ".toByteArray()).putInt(16).putShort(1).putShort(1).putInt(11_025).putInt(88_200).putShort(8).putShort(64)
        h.put("data".toByteArray()).putInt(8).putLong(0)
        val bits = runCatching { WavReader(ByteArrayInputStream(h.array())).use { it.read(FloatArray(4)) } }.exceptionOrNull()!!
        assertEquals("format not supported (64 bit)", wavErrorText(bits.message))
        assertEquals("format not supported (24 bit)", wavErrorText("Format nicht unterstützt (24 Bit)"))
        assertEquals("WAV header incomplete", wavErrorText("WAV-Kopf unvollständig"))
        assertEquals("Permission denied", wavErrorText("Permission denied"))
        assertEquals(null, wavErrorText(null))
    }

    /** Every reason WavReader gives has its translation: the Java file is outside the key collector. */
    @Test fun everyWavReaderReasonIsKnown() {
        english()
        val src = File("src/main/java/app/pocketspectra/apt/WavReader.java").readText()
        val reasons = Regex("new IOException\\(\"([^\"]+)\"").findAll(src).map { it.groupValues[1] }.toList()
        assertTrue(reasons.size >= 4)
        for (r in reasons) {
            val msg = if (r.endsWith("(")) "$r" + "24 Bit)" else r
            assertFalse("no translation for: $r", wavErrorText(msg) == msg)
        }
    }

    /** An own quick-select entry for Analog can only name what the receiver tunes. */
    @Test fun analogEntryRangeIsTheReceivers() {
        assertEquals(MIN_FREQ_HZ..MAX_FREQ_HZ, presetRange(null))
        assertFalse(1_800_000_000L in presetRange(null))
    }

    @Test fun rangeHintForTheEntry() {
        assertEquals("1766", rangeMhz(MAX_FREQ_HZ))
        assertEquals("0,01", rangeMhz(MIN_FREQ_HZ))
        // the keypad shows a point in English: so does the hint below it
        english()
        assertEquals("0.01", rangeMhz(MIN_FREQ_HZ))
    }
}
