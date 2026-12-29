// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.ui

import app.pocketspectra.i18n.I18n
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

/** Extras → Anleitung: every topic is complete, translated in every language, and the search finds it. */
class GuideTest {
    private fun topics() = guideSections().flatMap { it.topics }

    @Test fun topicsAreComplete() {
        val t = topics()
        assertTrue(t.size >= 10)
        assertEquals("keys unique", t.size, t.map { it.key }.toSet().size)
        t.forEach { assertTrue("${it.key} has steps", it.steps.isNotEmpty()) }
    }

    @Test fun everyTextIsTranslated() {
        val text = java.io.File("src/main/assets/i18n.txt").readText()
        try {
            for (lang in listOf("en", "es", "fr", "pt", "zh")) {
                val table = I18n.parse(text, lang)
                I18n.setForTest("de", emptyMap())
                val german = guideSections().flatMap { s -> listOf(s.title) + s.topics.flatMap { listOf(it.title, it.teaser) + it.steps + listOfNotNull(it.tip) } }
                // a text the same in every language ("DX-Cluster") is listed without lines
                val missing = german.filter { it !in table && "\n@ $it\n" !in text }
                assertTrue("$lang missing: $missing", missing.isEmpty())
                I18n.setForTest(lang, table)
                assertFalse(topics().any { it.title == "Stick anschließen" })
            }
        } finally { I18n.setForTest("de", emptyMap()) }
    }

    @Test fun searchNarrowsDown() {
        val t = topics()
        assertEquals(t.size, t.count { it.matches("  ") })
        val sat = t.filter { it.matches("doppler") }.map { it.key }
        assertEquals(listOf("sat"), sat)
        assertTrue(t.first { it.key == "autorec" }.matches("ÜBERSPRINGEN"))
        assertTrue(t.none { it.matches("gibtsnicht") })
    }
}
