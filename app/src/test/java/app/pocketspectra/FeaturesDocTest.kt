// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra

import app.pocketspectra.data.Demod
import app.pocketspectra.sdr.AutoGain
import app.pocketspectra.sdr.Function
import app.pocketspectra.sdr.GainMode
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test
import java.io.File

/**
 * docs/FEATURES.md, the overview the README links, against itself and the code: its table of
 * contents and links lead somewhere, and what it lists by name or number where the code has the
 * same list (modulations, the gain control's profiles and times) is what the code has. The rest of
 * it is prose and stays a matter of reading; docs/FUNKTIONSLISTE.md has [FeatureListTest].
 */
class FeaturesDocTest {
    private val docs = File("../docs")
    private val text = File(docs, "FEATURES.md").readText()
    private val lines = text.lines()

    /** The anchor GitHub gives a heading: lower case, letters, digits, "-" and "_" kept, spaces to "-". */
    private fun anchor(heading: String) = heading.lowercase().filter { it.isLetterOrDigit() || it == ' ' || it == '-' || it == '_' }.replace(' ', '-')

    /** The one list item that starts with [start] (after "- "). */
    private fun item(start: String): String = lines.filter { it.startsWith("- $start") }.also { assertEquals("items starting with \"$start\"", 1, it.size) }.single()

    @Test fun contentsListEverySectionInOrder() {
        val sections = lines.filter { it.startsWith("## ") }.map { anchor(it.removePrefix("## ")) }
        assertTrue("no sections found", sections.size > 10)
        val contents = Regex("""\]\(#([^)]+)\)""").findAll(lines.single { it.startsWith("**Inhalt:**") }).map { it.groupValues[1] }.toList()
        assertEquals("\"Inhalt\" against the sections", sections, contents)
    }

    @Test fun linksLeadSomewhere() {
        val anchors = lines.filter { it.startsWith("#") }.map { anchor(it.trimStart('#').trim()) }
        val broken = Regex("""\]\(([^)\s]+)\)""").findAll(text).map { it.groupValues[1] }.filter { link ->
            when {
                link.startsWith("http://") || link.startsWith("https://") -> false
                link.startsWith("#") -> link.drop(1) !in anchors
                else -> !File(docs, link.substringBefore('#')).isFile
            }
        }.toList()
        assertTrue("links in FEATURES.md that lead nowhere: $broken", broken.isEmpty())
    }

    @Test fun modulationsAreTheDemodulators() {
        val named = Regex("""Modulationen \*\*([^*]+)\*\*""").find(item("Modulationen"))!!.groupValues[1]
            .split(", ").map { it.substringBefore(" (") }
        assertEquals(Demod.entries.map { it.label }.sorted(), named.sorted())
    }

    /** The gain control's paragraph: its profiles by name, the default of "Gain-Regelung", and its times. */
    @Test fun gainControlTextMatchesTheControl() {
        val own = item("**Eigene Verstärkungsregelung**")
        val named = Regex("""Profil je Signalart \(([^;)]+)""").find(own)!!.groupValues[1].split(", ")
        val profiles = Function.entries.flatMap { f -> listOfNotNull(AutoGain.profileFor(f), AutoGain.profileFor(f, Demod.WFM)) }.map { it.name }.distinct()
        assertEquals("profiles named", profiles.sorted(), named.sorted())

        fun says(what: String) = assertTrue("FEATURES.md, gain control: \"$what\" not found", what in own)
        says("der letzten ${AutoGain.MEMORY_MS / 60_000} Minuten")
        says("bis ${AutoGain.RENEW_DB.toInt()} dB schwächer")
        says("bis ${AutoGain.COST_FULL_TENTH / 10} dB unter der Verstärkung, die das Band sonst hätte, ${AutoGain.MEMORY_MS / 60_000} Minuten")
        says("Haltezeit (meist 1 Minute, DAB+ ${AutoGain.DAB.holdMs / 1000} s, Satelliten ${AutoGain.SAT.holdMs / 1000} s)")
        val others = Function.entries.mapNotNull { AutoGain.profileFor(it) }.distinct().filter { it != AutoGain.DAB && it != AutoGain.SAT }
        assertTrue("profiles whose hold is not the minute the text gives the others: ${others.filter { it.holdMs != 60_000L }.map { it.name }}", others.all { it.holdMs == 60_000L })

        val default = mapOf(GainMode.APP to "App", GainMode.STICK to "Stick").getValue(GainMode.parse(null))
        assertTrue("the default of \"Gain-Regelung\" ($default) is not the one marked \"Standard\"", "„$default“ (Standard" in item("**Verstärkungsregelung, wählbar**"))
    }
}
