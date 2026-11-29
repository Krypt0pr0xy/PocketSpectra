// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra

import org.junit.Assert.assertEquals
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertTrue
import org.junit.Test
import java.io.File

/**
 * versionCode and versionName in app/build.gradle.kts: F-Droid's update check must be able to read
 * them, and they must follow the numbering scheme.
 *
 * F-Droid does not run Gradle to find a new version. It reads the build file of every tag line by
 * line with the two regular expressions below (fdroidserver/common.py, vcsearch_g and vnsearch_g
 * in parse_androidmanifests), skips lines that start with "//" and takes the first match. A
 * computed versionCode (major * 10000 + …) has no number for it to find, so both stay literals
 * and this test checks that they agree.
 *
 * Scheme: versionCode = major * 10000 + minor * 100 + patch, e.g. 1.8.3 -> 10803. The old scheme
 * wrote the digits side by side (1.8.2 -> 182), which makes 1.8.10 (1810) newer than 1.9.0 (190).
 * 1.8.2 is released as 182 and keeps it; every code of the new scheme is larger.
 */
class VersionCodeTest {
    private val vcsearch = Regex("""\b[Vv]ersionCode\s*=?\s*["'(]*([0-9][0-9_]*)["')]*""")
    private val vnsearch = Regex("""\b[Vv]ersionName\s*=?\s*\(?(["'])((?:(?=(\\?))\3.)*?)\1""")
    private val comment = Regex("""[ ]*//.*""")

    private val lines = File("build.gradle.kts").readLines().filterNot { comment.matches(it) }
    private val code = lines.firstNotNullOfOrNull { vcsearch.find(it) }?.groupValues?.get(1)
    private val name = lines.firstNotNullOfOrNull { vnsearch.find(it) }?.groupValues?.get(2)

    @Test fun fdroidCanReadBoth() {
        assertNotNull("versionCode must be a literal number in app/build.gradle.kts", code)
        assertNotNull("versionName must be a literal string in app/build.gradle.kts", name)
        assertTrue("versionName \"$name\" must not be a Gradle variable", !name!!.startsWith("\${"))
    }

    @Test fun codeFollowsName() {
        val m = Regex("""(\d+)\.(\d+)\.(\d+)""").matchEntire(name!!)
        assertNotNull("versionName \"$name\" must be major.minor.patch", m)
        val (major, minor, patch) = m!!.destructured.toList().map { it.toInt() }
        assertTrue("minor and patch must stay below 100: $name", minor < 100 && patch < 100)
        assertEquals("versionCode for versionName $name", expected(major, minor, patch), code!!.replace("_", "").toInt())
    }

    @Test fun schemeOnlyGoesUp() {
        assertEquals(182, expected(1, 8, 2))
        val later = listOf(expected(1, 8, 3), expected(1, 8, 10), expected(1, 9, 0), expected(1, 10, 0), expected(2, 0, 0))
        assertEquals(listOf(10803, 10810, 10900, 11000, 20000), later)
        assertTrue(later.first() > 182 && later == later.sorted())
    }

    private fun expected(major: Int, minor: Int, patch: Int) =
        if (Triple(major, minor, patch) == Triple(1, 8, 2)) 182 else major * 10000 + minor * 100 + patch
}
