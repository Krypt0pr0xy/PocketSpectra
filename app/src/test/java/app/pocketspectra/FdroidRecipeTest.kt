// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra

import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test
import java.io.File

/**
 * The draft F-Droid recipe (docs/fdroid/app.pocketspectra.yml) agrees with the tree.
 *
 * With "AutoUpdateMode: Version", fdroid checkupdates builds each new tag with a copy of the
 * newest build entry, only versionName, versionCode and commit changed
 * (https://f-droid.org/docs/Build_Metadata_Reference/, read 2027-01-01). So that entry's steps
 * must fit the current tree, not only its own commit: the NDK and CMake of app/build.gradle.kts,
 * the ones CI rebuilds the decoder programs with, the flavour and the paths it deletes or ignores.
 * scripts/build_tools.sh refuses any other NDK. The entry's own version may lag behind the app's.
 */
class FdroidRecipeTest {
    // unit tests run in app/
    private val root = File("..")
    private val recipe = File(root, "docs/fdroid/app.pocketspectra.yml").readLines()
    private val gradle = File("build.gradle.kts").readText()
    private val ci = File(root, ".github/workflows/ci.yml").readText()
    private val buildTools = File(root, "scripts/build_tools.sh").readText()

    /** The lines of the newest build entry (the last "- versionName:" under Builds). */
    private val newest = recipe.drop(recipe.indexOfLast { it.startsWith("  - versionName:") })
        .takeWhile { it.isBlank() || it.startsWith("  ") }

    private fun value(lines: List<String>, key: String) =
        lines.first { it.trimStart().removePrefix("- ").startsWith("$key:") }.substringAfter("$key:").trim()

    /** The items of a list field of the newest entry ("    rm:" and the "      - …" lines below). */
    private fun items(key: String) = newest.dropWhile { it != "    $key:" }.drop(1)
        .takeWhile { it.startsWith("      - ") }.map { it.removePrefix("      - ").trim() }

    private fun find(text: String, re: String) = Regex(re).find(text)?.groupValues?.get(1)

    @Test fun ndkAsInGradleAndCi() {
        val ndk = value(newest, "ndk")
        assertEquals("ndk: of the recipe and ndkVersion", find(gradle, """ndkVersion = "([^"]+)""""), ndk)
        assertEquals("ndk: of the recipe and the NDK CI installs", find(ci, """"ndk;([^"]+)""""), ndk)
    }

    @Test fun cmakeAsInGradleCiAndBuildTools() {
        val cmake = find(value(newest, "prebuild"), """'cmake;([^']+)'""")
        assertEquals("prebuild cmake and externalNativeBuild", find(gradle, """cmake \{\s*path = [^\n]+\s*version = "([^"]+)""""), cmake)
        assertEquals("prebuild cmake and the CMake CI installs", find(ci, """"cmake;([^"]+)""""), cmake)
        assertEquals("prebuild cmake and scripts/build_tools.sh", find(buildTools, """CMAKE:-\${'$'}SDK/cmake/([^/]+)/"""), cmake)
    }

    @Test fun flavourExists() {
        for (f in items("gradle")) assertTrue("flavour $f not in app/build.gradle.kts", gradle.contains("""create("$f")"""))
    }

    @Test fun pathsExist() {
        val paths = items("rm") + items("scanignore") + items("scandelete") + "scripts/build_tools.sh"
        for (p in paths) assertTrue("$p named in the recipe does not exist", File(root, p).exists())
    }

    @Test fun currentVersionIsTheNewestBuild() {
        assertEquals(value(newest, "versionName"), value(recipe, "CurrentVersion"))
        assertEquals(value(newest, "versionCode"), value(recipe, "CurrentVersionCode"))
        val (major, minor, patch) = value(newest, "versionName").split('.').map { it.toInt() }
        assertEquals("versionCode scheme (VersionCodeTest)", major * 10000 + minor * 100 + patch, value(newest, "versionCode").toInt())
    }
}
