// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.update

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Assert.fail
import org.junit.Rule
import org.junit.Test
import org.junit.rules.TemporaryFolder
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.annotation.Config
import java.io.ByteArrayInputStream
import java.net.URL
import java.security.MessageDigest

/**
 * The in-app update of the direct distribution refuses everything that is not this app from this
 * developer, before the system installer is opened. No network: a fake fetcher serves the files.
 * (Robolectric only for org.json.)
 */
@RunWith(RobolectricTestRunner::class)
@Config(sdk = [34], application = android.app.Application::class)
class UpdateRulesTest {
    @get:Rule val tmp = TemporaryFolder()

    private val apk = ByteArray(300_000) { (it * 31 + 7).toByte() }
    private val sha = MessageDigest.getInstance("SHA-256").digest(apk).joinToString("") { "%02x".format(it) }
    private val url = "https://raw.githubusercontent.com/Krypt0pr0xy/PocketSpectra/apk/PocketSpectra.apk"
    private val release = Release(11500, "1.15.0", "abc1234", sha, apk.size.toLong(), url)
    private val key = "a".repeat(64)
    private val installed = ApkIdentity("app.pocketspectra", 11403, setOf(key), setOf(key), false)
    private val good = installed.copy(versionCode = 11500)

    private fun json(drop: String? = null, vararg set: Pair<String, Any>): String {
        val m = linkedMapOf<String, Any>("versionCode" to 11500, "versionName" to "1.15.0", "commit" to "abc1234", "sha256" to sha, "size" to apk.size, "url" to url)
        drop?.let { m.remove(it) }
        set.forEach { (k, v) -> m[k] = v }
        return m.entries.joinToString(",", "{", "}") { (k, v) -> "\"$k\":" + if (v is String) "\"$v\"" else v.toString() }
    }

    private fun refused(block: () -> Unit) {
        try { block(); fail("accepted") } catch (_: UpdateException) {}
    }

    /** Serves [files] by URL; anything else is a 404. Records every requested URL. */
    private class FakeFetcher(val files: Map<String, Triple<Int, String?, ByteArray>>) : Fetcher {
        val asked = mutableListOf<String>()
        override fun get(url: URL): Fetched {
            asked += url.toString()
            val (code, loc, body) = files[url.toString()] ?: Triple(404, null, ByteArray(0))
            return Fetched(code, loc, body.size.toLong(), ByteArrayInputStream(body))
        }
    }

    private fun served(body: ByteArray = apk) = FakeFetcher(mapOf(url to Triple(200, null, body)))

    @Test fun completeVersionFileIsRead() {
        assertEquals(release, UpdateRules.parse(json()))
    }

    @Test fun notesArePerLanguageAndOptional() {
        val base = json().trimEnd().removeSuffix("}")
        val r = UpdateRules.parse(base + ""","notes":{"de":"• Neu","en":"• New","xx1":"no","fr":""}}""")
        assertEquals(mapOf("de" to "• Neu", "en" to "• New"), r.notes)
        assertEquals("• Neu", r.notesFor("de"))
        assertEquals("• New", r.notesFor("zh"))  // English when the language has none
        assertEquals(null, UpdateRules.parse(json()).notesFor("de"))
        // a broken notes field does not stop the update
        assertEquals(emptyMap<String, String>(), UpdateRules.parse(base + ""","notes":"x"}""").notes)
        val long = UpdateRules.parse(base + ""","notes":{"de":"${"a".repeat(2000)}"}}""")
        assertEquals(UpdateRules.MAX_NOTES, long.notes["de"]!!.length)
    }

    @Test fun missingOrMalformedFieldsAreErrors() {
        for (k in listOf("versionCode", "versionName", "commit", "sha256", "size", "url")) refused { UpdateRules.parse(json(drop = k)) }
        refused { UpdateRules.parse(json(set = arrayOf("sha256" to ""))) }
        refused { UpdateRules.parse(json(set = arrayOf("sha256" to "1234"))) }
        refused { UpdateRules.parse(json(set = arrayOf("versionName" to "1.0<script>"))) }
        refused { UpdateRules.parse(json(set = arrayOf("size" to UpdateRules.MAX_BYTES + 1))) }
        refused { UpdateRules.parse("not json") }
    }

    @Test fun onlyGithubOverHttps() {
        refused { UpdateRules.parse(json(set = arrayOf("url" to "http://raw.githubusercontent.com/x.apk"))) }
        refused { UpdateRules.parse(json(set = arrayOf("url" to "https://example.com/x.apk"))) }
        refused { UpdateRules.parse(json(set = arrayOf("url" to "https://github.com.example.com/x.apk"))) }
        refused { UpdateRules.parse(json(set = arrayOf("url" to "https://github.com:8443/x.apk"))) }
        assertTrue(UpdateRules.hostAllowed(URL("https://github.com/Krypt0pr0xy/PocketSpectra/raw/apk/PocketSpectra.apk")))
    }

    @Test fun redirectsStayOnGithub() {
        val gh = "https://github.com/Krypt0pr0xy/PocketSpectra/raw/apk/PocketSpectra.apk"
        val ok = FakeFetcher(mapOf(gh to Triple(302, url, ByteArray(0)), url to Triple(200, null, apk)))
        assertTrue(UpdateRules.download(ok, release.copy(url = gh), tmp.root).exists())
        val bad = FakeFetcher(mapOf(gh to Triple(302, "https://evil.example/PocketSpectra.apk", ByteArray(0))))
        refused { UpdateRules.download(bad, release.copy(url = gh), tmp.root) }
        assertFalse("never asked the foreign host", bad.asked.any { "evil" in it })
        val insecure = FakeFetcher(mapOf(gh to Triple(302, "http://raw.githubusercontent.com/x.apk", ByteArray(0))))
        refused { UpdateRules.download(insecure, release.copy(url = gh), tmp.root) }
        val loop = FakeFetcher(mapOf(gh to Triple(302, gh, ByteArray(0))))
        refused { UpdateRules.download(loop, release.copy(url = gh), tmp.root) }
    }

    @Test fun onlyNewerVersionsAreOffered() {
        val vj = "https://raw.githubusercontent.com/Krypt0pr0xy/PocketSpectra/apk/version.json"
        val f = FakeFetcher(mapOf(vj to Triple(200, null, json().toByteArray())))
        assertEquals(release, UpdateRules.check(f, URL(vj), 11403))
        assertNull(UpdateRules.check(f, URL(vj), 11500))
        assertNull(UpdateRules.check(f, URL(vj), 11600))
    }

    @Test fun goodDownloadIsStoredUnderItsFinalName() {
        val f = UpdateRules.download(served(), release, tmp.root)
        assertTrue(f.readBytes().contentEquals(apk))
        assertEquals(listOf(f.name), tmp.root.list()!!.toList())
        UpdateRules.verifyArchive(installed, good, release)
    }

    @Test fun wrongHashIsRefusedAndLeavesNothing() {
        refused { UpdateRules.download(served(), release.copy(sha256 = "0".repeat(64)), tmp.root) }
        assertEquals(0, tmp.root.list()!!.size)
    }

    @Test fun truncatedDownloadIsRefused() {
        refused { UpdateRules.download(served(apk.copyOf(apk.size - 1)), release, tmp.root) }
        // length header honest but the stream ends early
        val short = Fetcher { Fetched(200, null, apk.size.toLong(), ByteArrayInputStream(apk.copyOf(1000))) }
        refused { UpdateRules.download(short, release, tmp.root) }
        assertEquals(0, tmp.root.list()!!.size)
    }

    @Test fun oversizedDownloadIsRefused() {
        refused { UpdateRules.download(served(apk + ByteArray(10)), release, tmp.root) }
        // no length header: stops as soon as more than announced arrives
        var read = 0L
        val endless = Fetcher {
            Fetched(200, null, -1, object : java.io.InputStream() {
                override fun read() = 0
                override fun read(b: ByteArray, off: Int, len: Int): Int { read += len; return len }
            })
        }
        refused { UpdateRules.download(endless, release, tmp.root) }
        assertTrue(read < apk.size + 200_000)
        assertEquals(0, tmp.root.list()!!.size)
    }

    @Test fun cancelledDownloadStopsAndLeavesNothing() {
        refused { UpdateRules.download(served(), release, tmp.root, active = { false }) }
        assertEquals(0, tmp.root.list()!!.size)
    }

    @Test fun wrongPackageIsRefused() {
        refused { UpdateRules.verifyArchive(installed, good.copy(packageName = "app.pocketspectra.fake"), release) }
    }

    @Test fun wrongCertificateIsRefused() {
        refused { UpdateRules.verifyArchive(installed, good.copy(signers = setOf("b".repeat(64)), history = setOf("b".repeat(64))), release) }
        // an extra signer is not the same signer set
        refused { UpdateRules.verifyArchive(installed, good.copy(signers = setOf(key, "b".repeat(64)), history = emptySet(), multipleSigners = true), release) }
        refused { UpdateRules.verifyArchive(installed, good.copy(signers = emptySet()), release) }
        refused { UpdateRules.verifyArchive(installed, null, release) }
    }

    @Test fun keyRotationForwardIsAcceptedBackwardIsNot() {
        val next = "c".repeat(64)
        // new APK signed with a rotated key whose lineage proves the installed key
        UpdateRules.verifyArchive(installed, good.copy(signers = setOf(next), history = setOf(key, next)), release)
        // installed app already rotated; an APK with the old key is a step back
        val rotated = installed.copy(signers = setOf(next), history = setOf(key, next))
        refused { UpdateRules.verifyArchive(rotated, good.copy(signers = setOf(key), history = setOf(key)), release) }
    }

    @Test fun sameOrLowerVersionIsRefused() {
        refused { UpdateRules.verifyArchive(installed, good.copy(versionCode = 11403), release.copy(versionCode = 11403)) }
        refused { UpdateRules.verifyArchive(installed, good.copy(versionCode = 11300), release.copy(versionCode = 11300)) }
        // the file must be the version that was announced
        refused { UpdateRules.verifyArchive(installed, good.copy(versionCode = 11600), release) }
    }

    /** Android 9 and 10 fill signingInfo of an archive only with GET_SIGNATURES as well. */
    @Test fun archiveFlagsPerApiLevel() {
        assertEquals(android.content.pm.PackageManager.GET_SIGNATURES, UpdateRules.GET_SIGNATURES)
        assertEquals(android.content.pm.PackageManager.GET_SIGNING_CERTIFICATES, UpdateRules.GET_SIGNING_CERTIFICATES)
        for (sdk in 28..29) {
            val f = UpdateRules.archiveFlags(sdk)
            assertTrue("API $sdk", f and UpdateRules.GET_SIGNATURES != 0 && f and UpdateRules.GET_SIGNING_CERTIFICATES != 0)
        }
        for (sdk in 30..36) assertEquals("API $sdk", UpdateRules.GET_SIGNING_CERTIFICATES, UpdateRules.archiveFlags(sdk))
    }

    /** No package info or no signing info: no identity, and the update is refused. */
    @Test fun noSigningInfoFailsClosed() {
        assertNull(Updater.identity(null))
        assertNull(Updater.identity(android.content.pm.PackageInfo().apply { packageName = "app.pocketspectra" }))
        refused { UpdateRules.verifyArchive(installed, Updater.identity(null), release) }
    }

    /** The clean-up at start leaves a download the installer may still be reading. */
    @Test fun cleanupKeepsARecentDownload() {
        val dir = tmp.newFolder("update")
        val now = 10L * UpdateRules.KEEP_MS
        val recent = java.io.File(dir, "new.apk").apply { writeBytes(apk); setLastModified(now - 60_000) }
        val old = java.io.File(dir, "old.apk").apply { writeBytes(apk); setLastModified(now - UpdateRules.KEEP_MS - 1_000) }
        UpdateRules.removeStale(dir, now)
        assertTrue(recent.exists())
        assertFalse(old.exists())
    }

    /** The check at start runs once per process, not again on a rotation. */
    @Test fun startCheckOncePerProcess() {
        Updater.claimStart()
        assertFalse(Updater.claimStart())
        assertFalse(Updater.claimStart())
    }
}
