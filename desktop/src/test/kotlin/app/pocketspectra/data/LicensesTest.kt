// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.data

import android.content.Context
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test

/**
 * The licences screen of the Linux edition: the list is the Linux one, every licence text and
 * notice it names is on the class path (LICENSES/ is a resource folder in build.gradle.kts), and
 * every library on the class path is in the list. A new dependency fails here until it is listed
 * in app/src/main/assets/licenses.json.
 */
class LicensesTest {
    private val ctx = Context()
    private val lic = Licenses.load(ctx)

    @Test fun listIsTheLinuxOne() {
        assertTrue("few entries", lic.components.size > 25)
        assertTrue("components of the APK: ${lic.components.filter { it.platform == "android" }.map { it.id }}", lic.components.none { it.platform == "android" })
        for (id in listOf("openjdk", "compose-multiplatform", "skiko", "org-json", "rtl_433", "libusb")) assertTrue(id, lic.component(id) != null)
    }

    @Test fun textsAndNoticesArePackaged() {
        for (c in lic.components) {
            for (id in c.licenseIds.filterNot { it.startsWith("LicenseRef-") }) {
                val file = lic.texts[id]
                assertTrue("${c.id}: no text for $id", file != null && ctx.assets.open(file).use { it.readBytes().size } > 100)
            }
            c.noticeFile?.let { f -> assertTrue("${c.id}: notice $f", ctx.assets.open(f).use { it.readBytes().size } > 100) }
        }
        assertTrue("text of the app's licence", ctx.assets.open(lic.texts.getValue(lic.projectLicense)).use { it.readBytes().size } > 100)
    }

    /**
     * The jars of the test's class path that come from Gradle's module cache
     * (…/files-2.1/<group>/<name>/<version>/…) are what the package contains, plus the test
     * libraries. Each is covered by a "maven" pattern of the list, and each pattern covers one.
     */
    @Test fun everyLibraryOnTheClassPathIsListed() {
        val testOnly = setOf("junit", "org.hamcrest", "org.opentest4j", "org.apiguardian")
        val modules = System.getProperty("java.class.path").split(java.io.File.pathSeparator)
            .mapNotNull { Regex(""".*/files-2\.1/([^/]+)/([^/]+)/[^/]+/[^/]+/[^/]+\.jar""").matchEntire(it.replace('\\', '/')) }
            .map { it.groupValues[1] to it.groupValues[2] }
            .filter { (group, name) -> group !in testOnly && !group.startsWith("org.junit") && !name.startsWith("kotlin-test") }
            .map { (group, name) -> "$group:$name" }.toSet()
        assertTrue("no libraries found on the class path: ${System.getProperty("java.class.path")}", modules.size >= 20)
        fun matches(pattern: String, module: String) = if (pattern.endsWith("*")) module.startsWith(pattern.dropLast(1)) else module == pattern
        val patterns = lic.components.flatMap { it.maven }
        assertEquals("libraries on the class path that are not in the Linux list of licenses.json", emptyList<String>(), modules.filterNot { m -> patterns.any { matches(it, m) } }.sorted())
        assertEquals("patterns of the Linux list that match no library", emptyList<String>(), patterns.filterNot { p -> modules.any { matches(p, it) } })
    }
}
