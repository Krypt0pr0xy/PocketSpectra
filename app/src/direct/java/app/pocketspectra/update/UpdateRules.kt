// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.update

import org.json.JSONObject
import java.io.Closeable
import java.io.File
import java.io.InputStream
import java.net.URL
import java.security.MessageDigest

/** Any reason to refuse an update; the message is shown to the user. */
class UpdateException(message: String) : Exception(message)

/** A release announced in version.json. Every field is required. */
data class Release(
    val versionCode: Long, val versionName: String, val commit: String, val sha256: String, val size: Long, val url: String,
    /** What is new, per language ("de", "en", ...): optional, plain text, short. */
    val notes: Map<String, String> = emptyMap(),
) {
    /** The notes in [lang], else English, else German; null when there are none. */
    fun notesFor(lang: String): String? = notes[lang] ?: notes["en"] ?: notes["de"]
}

/**
 * What identifies an APK: package, version and signing certificates (SHA-256 of each, hex).
 * [signers]: the current signers; [history]: with a single signer, every certificate of its
 * rotation lineage including the current one (APK Signature Scheme v3), else empty.
 */
data class ApkIdentity(val packageName: String, val versionCode: Long, val signers: Set<String>, val history: Set<String>, val multipleSigners: Boolean)

/** One HTTP response; redirects are not followed by the fetcher, [UpdateRules.download] does that. */
class Fetched(val code: Int, val location: String?, val length: Long, val body: InputStream, private val onClose: () -> Unit = {}) : Closeable {
    override fun close() { runCatching { body.close() }; onClose() }
}

fun interface Fetcher { fun get(url: URL): Fetched }

/**
 * The rules an update must pass before the system installer sees it. Pure logic, no Android
 * calls: the test (UpdateRulesTest) runs it with a fake fetcher and made-up identities.
 */
object UpdateRules {
    const val MAX_BYTES = 100L * 1024 * 1024
    private const val MAX_JSON = 64 * 1024
    /** Longest note shown per language (the store changelogs allow 500). */
    const val MAX_NOTES = 600
    private const val MAX_REDIRECTS = 5
    /** GitHub's own hosts: the branch, its raw files and the CDN hosts GitHub redirects to. */
    val HOSTS = setOf("github.com", "raw.githubusercontent.com", "objects.githubusercontent.com", "release-assets.githubusercontent.com")

    fun hostAllowed(u: URL): Boolean =
        u.protocol == "https" && u.host.lowercase() in HOSTS && (u.port == -1 || u.port == 443) && u.userInfo == null

    /** Parses version.json strictly: a missing, empty or malformed field is an error. */
    fun parse(json: String): Release {
        if (json.length > MAX_JSON) throw UpdateException("version.json too large")
        val j = runCatching { JSONObject(json) }.getOrElse { throw UpdateException("version.json unreadable") }
        fun str(k: String) = j.optString(k, "").takeIf { j.has(k) && it.isNotEmpty() } ?: throw UpdateException("version.json: $k missing")
        fun num(k: String) = (j.opt(k) as? Number)?.toLong()?.takeIf { it > 0 } ?: throw UpdateException("version.json: $k missing")
        // the notes are optional: a version.json without them (or with a bad entry) still works
        val notes = j.optJSONObject("notes")?.let { o ->
            o.keys().asSequence().filter { Regex("[a-z]{2}").matches(it) }
                .mapNotNull { k -> o.optString(k, "").trim().takeIf { it.isNotEmpty() }?.let { k to it.take(MAX_NOTES) } }
                .toMap()
        } ?: emptyMap()
        val r = Release(num("versionCode"), str("versionName"), str("commit"), str("sha256").lowercase(), num("size"), str("url"), notes)
        if (!Regex("[0-9A-Za-z.+-]{1,32}").matches(r.versionName)) throw UpdateException("version.json: versionName malformed")
        if (!Regex("[0-9a-f]{7,40}").matches(r.commit)) throw UpdateException("version.json: commit malformed")
        if (!Regex("[0-9a-f]{64}").matches(r.sha256)) throw UpdateException("version.json: sha256 malformed")
        if (r.size > MAX_BYTES) throw UpdateException("version.json: size too large")
        val u = runCatching { URL(r.url) }.getOrElse { throw UpdateException("version.json: url malformed") }
        if (!hostAllowed(u)) throw UpdateException("version.json: url not on GitHub")
        return r
    }

    /** Fetches [url] (following redirects within GitHub only) and returns the 200 response. */
    fun open(fetcher: Fetcher, url: URL): Fetched {
        var u = url
        repeat(MAX_REDIRECTS + 1) {
            if (!hostAllowed(u)) throw UpdateException("refused host ${u.host}")
            val f = fetcher.get(u)
            when (f.code) {
                200 -> return f
                in 300..399 -> {
                    val loc = f.location; f.close()
                    u = runCatching { URL(u, loc ?: throw UpdateException("redirect without location")) }
                        .getOrElse { throw it as? UpdateException ?: UpdateException("bad redirect") }
                }
                else -> { f.close(); throw UpdateException("HTTP ${f.code}") }
            }
        }
        throw UpdateException("too many redirects")
    }

    /** Reads version.json; null when the release is not newer than [installedCode]. */
    fun check(fetcher: Fetcher, url: URL, installedCode: Long): Release? =
        open(fetcher, url).use { f ->
            parse(String(readAtMost(f.body, MAX_JSON + 1), Charsets.UTF_8)).takeIf { it.versionCode > installedCode }
        }

    private fun readAtMost(inp: InputStream, max: Int): ByteArray {
        val out = java.io.ByteArrayOutputStream()
        val buf = ByteArray(8192)
        while (out.size() < max) {
            val n = inp.read(buf, 0, minOf(buf.size, max - out.size())); if (n < 0) break
            out.write(buf, 0, n)
        }
        return out.toByteArray()
    }

    /**
     * Downloads [r] into [dir] as a ".part" file, checks length and SHA-256, then renames it to its
     * final name in one step. Anything that fails leaves no file behind. [active] is asked after
     * every block, so a cancelled download stops at once.
     */
    fun download(fetcher: Fetcher, r: Release, dir: File, active: () -> Boolean = { true }, progress: (Float) -> Unit = {}): File {
        dir.mkdirs()
        val part = File(dir, "PocketSpectra-${r.versionCode}.apk.part")
        val out = File(dir, "PocketSpectra-${r.versionCode}.apk")
        part.delete(); out.delete()
        var ok = false
        try {
            open(fetcher, URL(r.url)).use { f ->
                if (f.length >= 0 && f.length != r.size) throw UpdateException("size differs from version.json")
                val md = MessageDigest.getInstance("SHA-256")
                var done = 0L
                part.outputStream().use { os ->
                    val buf = ByteArray(64 * 1024)
                    while (true) {
                        if (!active()) throw UpdateException("cancelled")
                        val n = f.body.read(buf); if (n < 0) break
                        done += n
                        if (done > r.size || done > MAX_BYTES) throw UpdateException("file larger than announced")
                        os.write(buf, 0, n); md.update(buf, 0, n)
                        progress(done.toFloat() / r.size)
                    }
                }
                if (done != r.size) throw UpdateException("download incomplete")
                val sha = md.digest().joinToString("") { "%02x".format(it) }
                if (sha != r.sha256) throw UpdateException("SHA-256 differs")
            }
            if (!part.renameTo(out)) throw UpdateException("cannot store the download")
            ok = true
            return out
        } finally {
            if (!ok) { part.delete(); out.delete() }
        }
    }


    /**
     * Downloads younger than this stay at start: the installer may still have to read one, e.g.
     * after it sent the user to "install unknown apps" and the app was opened again meanwhile.
     */
    const val KEEP_MS = 60 * 60 * 1000L

    /** Removes the files in [dir] older than [KEEP_MS] at time [now] (the clean-up at start). */
    fun removeStale(dir: File, now: Long) {
        dir.listFiles()?.filter { now - it.lastModified() > KEEP_MS }?.forEach { it.delete() }
    }

    /** PackageManager.GET_SIGNATURES and GET_SIGNING_CERTIFICATES (constants, so the rules stay testable on the JVM). */
    const val GET_SIGNATURES = 0x00000040
    const val GET_SIGNING_CERTIFICATES = 0x08000000

    /**
     * Flags for PackageManager.getPackageArchiveInfo on API level [sdk]. Android 9 and 10 read an
     * archive's certificates only when GET_SIGNATURES is set (pie-release and android10-release:
     * `if ((flags & GET_SIGNATURES) != 0) collectCertificates`); with GET_SIGNING_CERTIFICATES
     * alone signingInfo stays null. Android 11 reads them for either flag. GET_SIGNING_CERTIFICATES
     * is always set, so signingInfo (lineage included) is filled once they are read.
     */
    fun archiveFlags(sdk: Int): Int = if (sdk < 30) GET_SIGNING_CERTIFICATES or GET_SIGNATURES else GET_SIGNING_CERTIFICATES
    /**
     * The downloaded APK must be this app from this developer: same package, a higher version
     * than the running one and the one announced, and the same signing certificate. A single
     * signer may have rotated its key: then the running app's certificate must be in the new
     * APK's lineage (what Android itself requires); a step back to an older key is refused.
     */
    fun verifyArchive(installed: ApkIdentity, archive: ApkIdentity?, r: Release) {
        if (archive == null) throw UpdateException("not an APK or no signature")
        if (archive.packageName != installed.packageName) throw UpdateException("other app (${archive.packageName})")
        if (archive.versionCode != r.versionCode) throw UpdateException("version differs from version.json")
        if (archive.versionCode <= installed.versionCode) throw UpdateException("not newer than the installed version")
        if (archive.signers.isEmpty() || installed.signers.isEmpty()) throw UpdateException("no signature")
        val same = archive.signers == installed.signers
        val rotated = !archive.multipleSigners && !installed.multipleSigners &&
            installed.signers.size == 1 && installed.signers.first() in archive.history
        if (!same && !rotated) throw UpdateException("signed by someone else")
    }
}
