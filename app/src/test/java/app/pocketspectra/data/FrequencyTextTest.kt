// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.data

import app.pocketspectra.sdr.MAX_FREQ_HZ
import app.pocketspectra.sdr.MIN_FREQ_HZ
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Test

/** Frequencies as text for the clipboard: what a long press copies and how pasted text is read. */
class FrequencyTextTest {
    private val stick = MIN_FREQ_HZ..MAX_FREQ_HZ

    @Test fun copiedTextHasItsUnitAndAPoint() {
        assertEquals("145.500 MHz", frequencyClipText(145_500_000))
        // PMR446 channel 1: every digit of a 6.25 kHz channel
        assertEquals("446.00625 MHz", frequencyClipText(446_006_250))
        assertEquals("100.300 MHz", frequencyClipText(100_300_000))
        assertEquals("1090.000 MHz", frequencyClipText(1_090_000_000))
        assertEquals("145.612345 MHz", frequencyClipText(145_612_345))
        // kHz below 30 MHz, as the lists show them
        assertEquals("77.5 kHz", frequencyClipText(77_500))
        assertEquals("7100 kHz", frequencyClipText(7_100_000))
        assertEquals("4209.5 kHz", frequencyClipText(4_209_500))
    }

    @Test fun copiedTextReadsBackToTheSameFrequency() {
        listOf(77_500L, 518_000L, 4_209_500L, 7_030_010L, 29_999_990L, 30_000_000L, 145_500_000L, 446_006_250L, 1_766_000_000L).forEach {
            assertEquals(frequencyClipText(it), it, parsePastedFrequency(frequencyClipText(it), 6, stick))
            assertEquals(frequencyClipText(it), it, parsePastedFrequency(frequencyClipText(it), 3, stick))
            assertEquals(frequencyClipText(it), it, parsePastedFrequency(frequencyClipText(it)))
        }
    }

    @Test fun unitsAreRead() {
        assertEquals(145_500_000L, parsePastedFrequency("145.500 MHz"))
        assertEquals(145_500_000L, parsePastedFrequency("145,500 MHz"))
        assertEquals(145_500_000L, parsePastedFrequency("145500 kHz"))
        assertEquals(145_500_000L, parsePastedFrequency("145500000 Hz"))
        assertEquals(77_500L, parsePastedFrequency("77.5 kHz"))
        assertEquals(77_500L, parsePastedFrequency("77,5 kHz"))
        assertEquals(1_200_000_000L, parsePastedFrequency("1.2 GHz"))
        // any case, no space, a non-breaking space
        assertEquals(145_500_000L, parsePastedFrequency("145.5mhz"))
        assertEquals(145_500_000L, parsePastedFrequency("145.5MHZ"))
        assertEquals(145_500_000L, parsePastedFrequency("145.5\u00A0MHz"))
        // the unit wins over the field's unit
        assertEquals(77_500L, parsePastedFrequency("77.5 kHz", 6))
        assertEquals(145_500_000L, parsePastedFrequency("145.5 MHz", 3))
    }

    @Test fun numberWithoutUnitIsInTheFieldsUnit() {
        assertEquals(145_500_000L, parsePastedFrequency("145.5"))
        assertEquals(145_500_000L, parsePastedFrequency("145,5"))
        assertEquals(446_006_250L, parsePastedFrequency("446.00625"))
        assertEquals(446_006_250L, parsePastedFrequency("446,00625"))
        assertEquals(145_000_000L, parsePastedFrequency("145"))
        // a kHz field
        assertEquals(77_500L, parsePastedFrequency("77.5", 3))
        assertEquals(518_000L, parsePastedFrequency("518", 3, stick))
        // exact, not through a Double ("1.005" MHz was 1 004 999 Hz once)
        assertEquals(1_005_000L, parsePastedFrequency("1.005", 6))
    }

    @Test fun wholeNumberThatCannotBeMeantInTheFieldsUnitIsTriedAsKhzAndHz() {
        assertEquals(145_500_000L, parsePastedFrequency("145500000", 6, stick))
        assertEquals(145_500_000L, parsePastedFrequency("145500", 6, stick))
        assertEquals(145_500_000L, parsePastedFrequency("145500000", 3, stick))
        // without a range there is nothing to judge by: the field's unit
        assertEquals(145_500_000_000_000L, parsePastedFrequency("145500000", 6))
    }

    @Test fun thousandsSeparators() {
        assertEquals(145_500_000L, parsePastedFrequency("145 500 000 Hz"))
        assertEquals(145_500_000L, parsePastedFrequency("145 500 000", 6, stick))
        assertEquals(145_500_000L, parsePastedFrequency("145\u202F500\u202F000 Hz"))
        assertEquals(145_500_000L, parsePastedFrequency("145'500'000 Hz"))
        assertEquals(145_500_000L, parsePastedFrequency("145.500.000 Hz"))
        assertEquals(145_500_000L, parsePastedFrequency("145,500,000 Hz"))
        assertEquals(145_500_000L, parsePastedFrequency("145.500.000", 6, stick))
        // both marks: the last one is the decimal mark
        assertEquals(1_234_500L, parsePastedFrequency("1,234.5 kHz"))
        assertEquals(1_234_500L, parsePastedFrequency("1.234,5 kHz"))
        // one mark with three digits behind is a decimal mark first; grouping only when that is outside the range
        assertEquals(145_500L, parsePastedFrequency("145,500 kHz", 3, stick))
        // neither inside: the first reading, the field says it is outside
        assertEquals(145_500L, parsePastedFrequency("145,500 kHz", 3, 400_000_000L..406_000_000L))
        assertEquals(145_500_000L, parsePastedFrequency("145,500 kHz", 3, 100_000_000L..200_000_000L))
    }

    @Test fun surroundingTextIsSkipped() {
        assertEquals(145_500_000L, parsePastedFrequency("Freq: 145.500 MHz"))
        assertEquals(145_500_000L, parsePastedFrequency("2 m calling 145.500 MHz FM"))
        // the first number with a unit, not a channel number before it
        assertEquals(446_006_250L, parsePastedFrequency("PMR446 Kanal 1: 446.00625 MHz"))
        assertEquals(446_006_250L, parsePastedFrequency("Kanal 1 446,00625 MHz"))
        // names with digits are no numbers
        assertEquals(77_500L, parsePastedFrequency("DCF77 auf 77,5 kHz"))
        assertEquals(446_006_250L, parsePastedFrequency("PMR446: 446.00625"))
        // the first of several frequencies
        assertEquals(144_000_000L, parsePastedFrequency("144.000 MHz – 146.000 MHz"))
        // without any unit, the first number
        assertEquals(145_500_000L, parsePastedFrequency("Freq 145.5, Ton 88.5"))
        // line breaks and tabs from a table
        assertEquals(145_500_000L, parsePastedFrequency("Name\tFrequenz\nAnruf\t145.500 MHz\n"))
    }

    @Test fun noFrequencyGivesNull() {
        assertNull(parsePastedFrequency(""))
        assertNull(parsePastedFrequency("   "))
        assertNull(parsePastedFrequency("MHz"))
        assertNull(parsePastedFrequency("Kein Signal"))
        assertNull(parsePastedFrequency("PMR446"))
        // marks that group nothing
        assertNull(parsePastedFrequency("1.2.3"))
        assertNull(parsePastedFrequency("1,234,56 kHz"))
        // too large for Hz in a Long
        assertNull(parsePastedFrequency("99999999999999999999 GHz"))
    }

    @Test fun outOfRangeIsReturnedSoTheFieldShowsItsError() {
        // the keypad and the fields check the range themselves and say what it is
        assertEquals(3_000_000_000L, parsePastedFrequency("3 GHz", 6, stick))
        assertEquals(5_000L, parsePastedFrequency("5 kHz", 6, stick))
    }

    @Test fun fieldTextInTheFieldsUnitAndMark() {
        assertEquals("145,5", frequencyFieldText(145_500_000))
        assertEquals("145.5", frequencyFieldText(145_500_000, 6, '.'))
        assertEquals("446,00625", frequencyFieldText(446_006_250))
        assertEquals("145", frequencyFieldText(145_000_000))
        assertEquals("77,5", frequencyFieldText(77_500, 3))
        assertEquals("0,0775", frequencyFieldText(77_500, 6))
        assertEquals("1766", frequencyFieldText(1_766_000_000))
    }

    @Test fun fieldKeepsWhatIsTyped() {
        // one character at a time, also when the number is not complete or not in the range yet
        assertEquals("1", frequencyFieldEdit("", "1", 6, stick))
        assertEquals("145,", frequencyFieldEdit("145", "145,", 6, stick))
        assertEquals("17660", frequencyFieldEdit("1766", "17660", 6, stick))
        assertEquals("14", frequencyFieldEdit("145", "14", 6, stick))
        assertEquals("", frequencyFieldEdit("1", "", 6, stick))
        // a pasted number the field reads by itself stays as pasted
        assertEquals("145.500", frequencyFieldEdit("144.000", "145.500", 6, stick, ','))
        assertEquals("145.5", frequencyFieldEdit("", "145.5", 6, stick, ','))
    }

    @Test fun fieldTurnsAPastedFrequencyIntoItsUnit() {
        assertEquals("145,5", frequencyFieldEdit("", "145.500 MHz", 6, stick, ','))
        assertEquals("145.5", frequencyFieldEdit("", "145.500 MHz", 6, stick, '.'))
        assertEquals("145,5", frequencyFieldEdit("", "Freq: 145.500 MHz", 6, stick, ','))
        assertEquals("145,5", frequencyFieldEdit("", "145500 kHz", 6, stick, ','))
        assertEquals("145,5", frequencyFieldEdit("", "145 500 000 Hz", 6, stick, ','))
        assertEquals("446,00625", frequencyFieldEdit("", " 446.00625 ", 6, stick, ','))
        assertEquals("0,0775", frequencyFieldEdit("", "77.5 kHz", 6, stick, ','))
        // a plain number from a Hz list, pasted over the old value
        assertEquals("145,5", frequencyFieldEdit("144.000", "145500000", 6, stick, ','))
    }

    @Test fun fieldKeepsAPasteWithoutFrequency() {
        // the field then shows its own error
        assertEquals("Kein Signal", frequencyFieldEdit("", "Kein Signal", 6, stick, ','))
        assertEquals("1.2.3", frequencyFieldEdit("", "1.2.3", 6, stick, ','))
    }
}
