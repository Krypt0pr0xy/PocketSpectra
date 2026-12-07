// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra

import android.content.Context
import android.content.pm.PackageManager
import androidx.test.core.app.ApplicationProvider
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.annotation.Config
import java.io.File
import java.util.zip.ZipFile

/**
 * The store distribution (F-Droid, stores, GitHub releases) contains no updater: no updater
 * class, no update address and no install permission anywhere in its compiled code or manifest.
 */
@RunWith(RobolectricTestRunner::class)
@Config(sdk = [34], application = android.app.Application::class)
class StoreBuildTest {
    private val forbidden = listOf("raw.githubusercontent.com", "REQUEST_INSTALL_PACKAGES", "android.intent.action.INSTALL_PACKAGE")

    @Test fun noUpdaterClasses() {
        for (c in listOf("app.pocketspectra.update.Updater", "app.pocketspectra.update.UpdateRules")) {
            assertTrue("$c is in the store build", runCatching { Class.forName(c) }.isFailure)
        }
    }

    @Test fun noInstallPermission() {
        val ctx = ApplicationProvider.getApplicationContext<Context>()
        @Suppress("DEPRECATION")
        val p = ctx.packageManager.getPackageInfo(ctx.packageName, PackageManager.GET_PERMISSIONS)
        assertFalse(p.requestedPermissions.orEmpty().contains(android.Manifest.permission.REQUEST_INSTALL_PACKAGES))
    }

    /** Every class of the app on the test class path, also those R8 would keep, carries none of the strings. */
    @Test fun noUpdateAddressInTheCode() {
        val own = System.getProperty("java.class.path")!!.split(File.pathSeparator).map(::File)
            .filter { it.exists() && it.absolutePath.contains("${File.separator}app${File.separator}build${File.separator}") && !it.path.contains("UnitTest") }
        assertTrue("no class folders of the app found", own.isNotEmpty())
        val hits = mutableListOf<String>()
        var classes = 0
        fun scan(name: String, bytes: ByteArray) {
            classes++
            val s = String(bytes, Charsets.ISO_8859_1)
            forbidden.filter { it in s }.forEach { hits += "$name: $it" }
        }
        for (f in own) when {
            f.isDirectory -> f.walkTopDown().filter { it.extension == "class" }.forEach { scan(it.path, it.readBytes()) }
            f.extension == "jar" -> ZipFile(f).use { z ->
                z.entries().asSequence().filter { it.name.endsWith(".class") }.forEach { e -> scan("${f.name}!${e.name}", z.getInputStream(e).readBytes()) }
            }
        }
        assertTrue("only $classes classes scanned", classes > 500)
        assertTrue("found in the store build:\n" + hits.joinToString("\n"), hits.isEmpty())
    }
}
