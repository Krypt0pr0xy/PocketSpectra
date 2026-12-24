// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra

import android.content.Context
import androidx.test.core.app.ApplicationProvider
import app.pocketspectra.data.Licenses
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.annotation.Config
import java.io.File

/**
 * assets/licenses.json against what is really built: every directory CMakeLists.txt and
 * scripts/build_tools.sh compile from, every Gradle dependency (of the Android app and of the
 * Linux edition in desktop/) and every bundled data file is in the list, every licence named has
 * its text in LICENSES/ (and in the assets), and the notices are word for word those of the
 * sources. A new library fails here until it is listed. The LicensesTest of desktop/ checks the
 * Linux list against the jars on its class path.
 */
@RunWith(RobolectricTestRunner::class)
@Config(sdk = [34], application = android.app.Application::class)
class LicensesTest {
    private val root = File("..")
    private val assets = File("src/main/assets")
    private val lic = Licenses.parse(File(assets, Licenses.FILE).readText())
    private val android = lic.forPlatform("android")
    private val linux = lic.forPlatform("linux")
    private val paths = lic.components.mapNotNull { it.path }.toSet()

    @Test fun entriesAreComplete() {
        val twice = lic.components.groupBy { it.id }.filter { it.value.size > 1 }.keys
        assertTrue("ids used twice: $twice", twice.isEmpty())
        assertTrue("few entries", lic.components.size > 25)
        for (c in lic.components) {
            assertTrue("${c.id}: kind ${c.kind}", c.kind in Licenses.KINDS)
            assertTrue("${c.id}: platform ${c.platform}", c.platform in setOf(null, "android", "linux"))
            assertTrue("${c.id}: name, version, url", c.name.isNotBlank() && c.version.isNotBlank() && c.url.startsWith("http"))
            assertTrue("${c.id}: path ${c.path} does not exist", c.path == null || File(root, c.path!!).exists())
            assertTrue("${c.id}: a library needs its Maven coordinates", (c.kind == "library") == c.maven.isNotEmpty())
        }
    }

    /** Each licence identifier has a text; "LicenseRef-…" (no text exists) needs a notice that explains it. */
    @Test fun everyLicenceHasItsText() {
        val used = lic.components.flatMap { c -> c.licenseIds.map { c to it } }
        for ((c, id) in used) {
            if (id.startsWith("LicenseRef-")) assertTrue("${c.id}: $id needs a notice", !c.notice.isNullOrBlank())
            else assertTrue("${c.id}: no text for $id", lic.texts[id]?.let { File(root, "LICENSES/$it").length() > 100 } == true)
        }
        assertTrue("no text for the app's licence ${lic.projectLicense}", lic.projectLicense in lic.texts)
        val files = File(root, "LICENSES").list()!!.toSet()
        assertEquals("files in LICENSES/ and texts in licenses.json", files, lic.texts.values.toSet())
        val unused = lic.texts.keys - used.map { it.second }.toSet() - lic.projectLicense
        assertTrue("texts no component uses: $unused", unused.isEmpty())
    }

    /** The file LICENSE in the repository root is the text of the licence the app declares. */
    @Test fun rootLicenseIsTheDeclaredOne() {
        val text = File(root, "LICENSES/${lic.texts[lic.projectLicense]}").readText()
        assertEquals("LICENSE differs from LICENSES/${lic.texts[lic.projectLicense]}", text, File(root, "LICENSE").readText())
    }

    /** The APK really contains the list, the texts and the notices (LICENSES/ is an assets directory in build.gradle.kts). */
    @Test fun textsArePackaged() {
        val ctx = ApplicationProvider.getApplicationContext<Context>()
        val packaged = Licenses.load(ctx)
        assertEquals(android.components, packaged.components)
        for (f in packaged.texts.values.toSet() + packaged.components.mapNotNull { it.noticeFile }) {
            assertTrue("asset $f", ctx.assets.open(f).use { it.readBytes().size } > 100)
        }
    }

    /** third_party directories named in CMakeLists.txt, with the libraries inside welle.io. */
    @Test fun nativeCodeIsListed() {
        val cmake = File("src/main/cpp/CMakeLists.txt").readText()
        val dirs = Regex("""\$\{TP}/([\w.\-]+)""").findAll(cmake).map { "third_party/${it.groupValues[1]}" }.toSet() +
            Regex("""\$\{W}/libs/([\w.\-]+)""").findAll(cmake).map { "third_party/welle.io/src/libs/${it.groupValues[1]}" }
        assertTrue("nothing found in CMakeLists.txt", dirs.size >= 8)
        assertTrue("built by CMakeLists.txt, not in licenses.json: ${dirs - paths}", paths.containsAll(dirs))
        if ("c++_shared" in File("build.gradle.kts").readText()) assertTrue("libc++_shared.so is packaged", lic.component("libcxx") != null)
    }

    /** third_party directories scripts/build_tools.sh builds the five programs from (by name or as a case label). */
    @Test fun toolsAreListed() {
        val sh = File(root, "scripts/build_tools.sh").readText()
        val named = Regex("""third_party/([\w.\-]+)""").findAll(sh).map { it.groupValues[1] }
        val labels = Regex("""^\s+([\w|]+)\)\s*$""", RegexOption.MULTILINE).findAll(sh).flatMap { it.groupValues[1].split("|") }
        val dirs = (named + labels).filter { File(root, "third_party/$it").isDirectory }.map { "third_party/$it" }.toSet()
        assertEquals("programs found in build_tools.sh: $dirs", 5, dirs.size)
        assertTrue("built by build_tools.sh, not in licenses.json: ${dirs - paths}", paths.containsAll(dirs))
        for (d in dirs) assertEquals("$d is a program of its own", "tool", lic.components.first { it.path == d }.kind)
    }

    /** Every dependency of app/build.gradle.kts that goes into the APK matches a "maven" pattern of an entry. */
    @Test fun gradleDependenciesAreListed() {
        val gradle = File("build.gradle.kts").readText()
        val deps = Regex("""(?:implementation\(|platform\()"([\w.\-]+):([\w.\-]+)""").findAll(gradle)
            .filter { m -> gradle.substring(gradle.lastIndexOf('\n', m.range.first) + 1, m.range.first).trim().let { !it.startsWith("test") && !it.startsWith("debug") && !it.startsWith("//") } }
            .map { "${it.groupValues[1]}:${it.groupValues[2]}" }.toSet()
        assertTrue("no dependencies found", deps.size >= 10)
        val missing = deps.filterNot { covered(android, it) }
        assertTrue("dependencies not in licenses.json: $missing", missing.isEmpty())
    }

    private fun covered(l: Licenses, dep: String) =
        l.components.flatMap { it.maven }.any { p -> if (p.endsWith("*")) dep.startsWith(p.dropLast(1)) else dep == p }

    /**
     * The Linux edition (desktop/build.gradle.kts): its dependencies are in the Linux list, with
     * the Java runtime of the package, and the libraries only the APK contains are not.
     */
    @Test fun linuxListIsItsOwn() {
        val gradle = File(root, "desktop/build.gradle.kts").readText()
        val deps = Regex("""^\s*implementation\("([\w.\-]+):([\w.\-]+)""", RegexOption.MULTILINE).findAll(gradle)
            .map { "${it.groupValues[1]}:${it.groupValues[2]}" }.toSet() +
            // the Compose plugin's own names (compose.desktop.currentOs, compose.material3 …) and the Kotlin plugin
            setOf("org.jetbrains.compose.desktop:desktop", "org.jetbrains.skiko:skiko", "org.jetbrains.kotlin:kotlin-stdlib")
        assertTrue("implementation(compose.…) in desktop/build.gradle.kts", "implementation(compose." in gradle)
        assertTrue("no dependencies found in desktop/build.gradle.kts: $deps", deps.size >= 5)
        val missing = deps.filterNot { covered(linux, it) }
        assertTrue("dependencies of desktop/ not in the Linux list of licenses.json: $missing", missing.isEmpty())
        assertTrue("the Java runtime of the Linux package", linux.component("openjdk") != null && android.component("openjdk") == null)
        for (id in listOf("osmdroid", "mapsforge", "coil", "libcxx")) {
            assertTrue("$id is in the APK only", android.component(id) != null && linux.component(id) == null)
        }
        // what both contain: the engine's libraries, the five programs, the data files
        val both = lic.components.filter { it.platform == null }
        assertEquals(both, android.components.filter { it in linux.components })
        assertTrue("the shared part", both.count { it.kind == "tool" } >= 5 && both.any { it.id == "libusb" } && both.none { it.kind == "library" })
    }

    /** Java sources of others (app/src/main/java/xdsopl) and bundled data files have an entry. */
    @Test fun foreignSourcesAndDataAreListed() {
        val foreign = File("src/main/java").list()!!.filter { it != "app" }
        assertEquals("packages of others in src/main/java", listOf("xdsopl"), foreign)
        assertTrue(lic.component("robot36") != null)
        val own = setOf("i18n.txt", Licenses.FILE, "notices")
        val data = assets.list()!!.filter { it !in own }.map { "app/src/main/assets/$it" }
        assertTrue("data files not in licenses.json: ${data - paths}", paths.containsAll(data))
    }

    /**
     * A notice file is a series of excerpts, each under "==> path in the repository". Letters and
     * digits of every excerpt must stand in that file in the same order (comment marks and line
     * breaks do not count), so a notice cannot drift from the source it quotes.
     */
    @Test fun noticesAreWordForWord() {
        fun bare(s: String) = s.filter { it.isLetterOrDigit() }
        val used = lic.components.mapNotNull { it.noticeFile }.toSet()
        assertEquals("notice files and entries that use them", File(assets, "notices").list()!!.map { "notices/$it" }.toSet(), used)
        for (n in used) {
            val blocks = File(assets, n).readText().split(Regex("""^==> """, RegexOption.MULTILINE)).filter { it.isNotBlank() }
            assertTrue("$n: no excerpt", blocks.isNotEmpty())
            for (b in blocks) {
                val path = b.lineSequence().first().substringBefore(' ')
                val text = bare(b.substringAfter('\n'))
                assertTrue("$n: excerpt of $path is empty", text.length > 50)
                assertTrue("$n: not word for word in $path", bare(File(root, path).readText()).contains(text))
            }
        }
    }
}
