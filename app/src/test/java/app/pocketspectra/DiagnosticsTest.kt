// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra

import android.app.ApplicationExitInfo
import app.pocketspectra.i18n.I18n
import org.junit.After
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test
import java.io.File
import java.text.DateFormat
import java.util.Date

/** The "crashed last time" hint follows the app language, in its words and in its date. */
class DiagnosticsTest {
    private val file = File("src/main/assets/${I18n.FILE}").readText()
    private val t = 1_766_000_000_000L

    @After fun german() = I18n.setForTest("de", emptyMap())

    private fun date() = DateFormat.getDateTimeInstance(DateFormat.MEDIUM, DateFormat.SHORT, I18n.locale).format(Date(t))

    @Test fun germanText() {
        I18n.setForTest("de", emptyMap())
        assertEquals("Pocket Spectra ist am ${date()} abgestürzt.", Diagnostics.abnormalExitText(ApplicationExitInfo.REASON_CRASH, t))
        assertEquals("Pocket Spectra ist am ${date()} abgestürzt.", Diagnostics.abnormalExitText(ApplicationExitInfo.REASON_CRASH_NATIVE, t))
        assertEquals("Pocket Spectra hat am ${date()} nicht mehr reagiert.", Diagnostics.abnormalExitText(ApplicationExitInfo.REASON_ANR, t))
        assertNull(Diagnostics.abnormalExitText(ApplicationExitInfo.REASON_USER_REQUESTED, t))
    }

    @Test fun otherLanguages() {
        I18n.setForTest("en", I18n.parse(file, "en"))
        assertEquals("Pocket Spectra crashed on ${date()}.", Diagnostics.abnormalExitText(ApplicationExitInfo.REASON_CRASH, t))
        assertEquals("Pocket Spectra stopped responding on ${date()}.", Diagnostics.abnormalExitText(ApplicationExitInfo.REASON_ANR, t))
        val germanDate = java.text.SimpleDateFormat("dd.MM.yyyy", java.util.Locale.GERMANY).format(Date(t))
        for (lang in listOf("en", "es", "fr", "pt", "zh")) {
            I18n.setForTest(lang, I18n.parse(file, lang))
            for (reason in listOf(ApplicationExitInfo.REASON_CRASH, ApplicationExitInfo.REASON_ANR)) {
                val s = Diagnostics.abnormalExitText(reason, t)!!
                assertFalse("$lang: $s", s.contains("abgestürzt") || s.contains("reagiert"))
                assertTrue("$lang: $s", s.contains(date()))
                if (lang == "en" || lang == "zh") assertFalse("$lang: $s", s.contains(germanDate))
            }
        }
    }
}
