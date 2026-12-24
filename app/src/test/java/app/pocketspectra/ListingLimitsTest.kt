// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra

import org.junit.Assert.assertTrue
import org.junit.Test
import java.io.File

/**
 * The store listing under fastlane/metadata/android stays within the limits of both stores, in
 * every language. A text that is too long is refused by the Play Console and cut off by F-Droid.
 *
 * Google Play (https://support.google.com/googleplay/android-developer/answer/9859152, table
 * "Add product details", read 2026-12-23): app name 30, short description 80, full description
 * 4,000 characters; release notes "up to 500 Unicode characters per language"
 * (https://support.google.com/googleplay/android-developer/answer/9859348).
 *
 * F-Droid (https://f-droid.org/docs/All_About_Descriptions_Graphics_and_Screenshots/, read
 * 2026-12-23): title.txt "max 50 chars", short_description.txt "max 80 chars, mandatory",
 * full_description.txt "max 4000 chars, mandatory", changelogs "max 500 chars".
 *
 * Only the title differs; Play's 30 is the stricter one. Counted are Unicode characters (code
 * points) without the line break at the end of the file.
 */
class ListingLimitsTest {
    // unit tests run in app/
    private val locales = File("../fastlane/metadata/android").listFiles { f -> f.isDirectory }.orEmpty().sortedBy { it.name }

    private fun length(f: File) = f.readText().trimEnd('\n', '\r').let { it.codePointCount(0, it.length) }

    private fun check(files: List<File>, max: Int) {
        val over = files.map { it to length(it) }.filter { it.second > max }
        assertTrue("over $max characters:\n" + over.joinToString("\n") { "${it.first.path}: ${it.second}" }, over.isEmpty())
    }

    @Test fun everyLanguageHasTheThreeTexts() {
        assertTrue("no listing found in ${File("../fastlane/metadata/android").absolutePath}", locales.any { it.name == "en-US" })
        val missing = locales.flatMap { l -> listOf("title.txt", "short_description.txt", "full_description.txt").map { File(l, it) } }
            .filter { !it.isFile || length(it) == 0 }
        assertTrue("missing or empty:\n" + missing.joinToString("\n") { it.path }, missing.isEmpty())
    }

    @Test fun title() = check(locales.map { File(it, "title.txt") }, 30)

    @Test fun shortDescription() = check(locales.map { File(it, "short_description.txt") }, 80)

    @Test fun fullDescription() = check(locales.map { File(it, "full_description.txt") }, 4000)

    @Test fun changelogs() {
        val files = locales.flatMap { File(it, "changelogs").listFiles { f -> f.extension == "txt" }.orEmpty().toList() }
        assertTrue("only ${files.size} changelogs found", files.size > 100)
        check(files, 500)
    }
}
