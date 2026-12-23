// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.update

import android.content.Context
import android.content.Intent
import android.content.pm.PackageInfo
import android.content.pm.PackageManager
import android.os.Build
import androidx.core.content.FileProvider
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.currentCoroutineContext
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.isActive
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import java.io.File
import java.net.URL
import java.security.MessageDigest
import javax.net.ssl.HttpsURLConnection
import kotlin.random.Random

/**
 * The offer from the check at start, kept for the whole process: when the activity is recreated
 * (rotation) while "Update verfügbar" is open, the new screen shows it again. It ends only when the
 * user answers it ("Später", tapping outside, "Installieren" done or cancelled).
 */
class StartOffer {
    private val state = MutableStateFlow<Release?>(null)
    val flow: StateFlow<Release?> = state
    fun offer(r: Release) { state.value = r }
    fun answered() { state.value = null }
}

/**
 * Self update of the "direct" distribution (scripts/publish-apk.sh, branch "apk" on GitHub).
 * Only in that build (src/direct): store and F-Droid builds contain none of this code.
 * Contacts GitHub only when the user taps "Nach Updates suchen", and at start as long as the
 * check at start is switched on (it is until the user switches it off, as the README says).
 * The rules a download must pass are in [UpdateRules].
 */
object Updater {
    const val VERSION_URL = "https://raw.githubusercontent.com/Krypt0pr0xy/PocketSpectra/apk/version.json"
    private const val PREFS = "updater"

    /** Sent instead of Android's default (Android version, device model, build ID), as everywhere in the app. */
    const val USER_AGENT = "PocketSpectra-Android"

    /** HTTPS only, no automatic redirects (UpdateRules follows them within GitHub), timeouts. */
    val httpsFetcher = Fetcher { url ->
        val c = url.openConnection() as? HttpsURLConnection ?: throw UpdateException("not HTTPS")
        c.connectTimeout = 15_000; c.readTimeout = 30_000
        c.instanceFollowRedirects = false; c.useCaches = false
        c.setRequestProperty("User-Agent", USER_AGENT)
        val code = c.responseCode
        val body = if (code == 200) c.inputStream else java.io.ByteArrayInputStream(ByteArray(0))
        Fetched(code, c.getHeaderField("Location"), c.contentLengthLong, body) { c.disconnect() }
    }

    private fun prefs(ctx: Context) = ctx.getSharedPreferences(PREFS, Context.MODE_PRIVATE)

    /** "Beim Start nach Updates suchen". */
    fun checkAtStart(ctx: Context): Boolean = prefs(ctx).getBoolean("check_at_start", true)
    fun setCheckAtStart(ctx: Context, on: Boolean) = prefs(ctx).edit().putBoolean("check_at_start", on).apply()

    /** A version the user answered "Später" for: the check at start does not offer it again. */
    fun declined(ctx: Context): Long = prefs(ctx).getLong("declined", 0)
    fun decline(ctx: Context, code: Long) = prefs(ctx).edit().putLong("declined", code).apply()

    private val startDone = java.util.concurrent.atomic.AtomicBoolean(false)

    /** True only the first time per process: the clean-up and the check at start run once, not on every rotation. */
    fun claimStart(): Boolean = startDone.compareAndSet(false, true)

    /** What the check at start found and the user has not answered yet. */
    val startOffer = StartOffer()
    private val startScope = CoroutineScope(SupervisorJob() + Dispatchers.IO)

    /**
     * Clean-up and, while the switch is on, the check at start: once per process, and outside the
     * screen's lifetime, so a rotation neither cancels it nor loses what it found ([startOffer]).
     * A version the user declined is not offered again; errors stay silent.
     */
    fun startCheck(ctx: Context) {
        if (!claimStart()) return
        val app = ctx.applicationContext
        startScope.launch {
            cleanup(app)
            if (!checkAtStart(app)) return@launch
            val r = runCatching { check(app) }.getOrNull() ?: return@launch
            if (r.versionCode != declined(app)) startOffer.offer(r)
        }
    }

    /**
     * version.json with a random query value: raw.githubusercontent.com is behind a CDN that keeps a
     * file for about five minutes, and a cached copy would answer "Kein Update" right after a release
     * (or name the old checksum for the new APK, which the download then refuses). The value is
     * random and says nothing about the device (it was the device clock before).
     */
    internal fun versionUrl(): URL = URL("$VERSION_URL?n=${Random.nextLong().toULong().toString(36)}")

    fun installed(ctx: Context): ApkIdentity = identity(
        ctx.packageManager.getPackageInfo(ctx.packageName, PackageManager.GET_SIGNING_CERTIFICATES)
    ) ?: throw UpdateException("own signature unreadable")

    /** Release on the server if it is newer than the running app, else null. Throws on errors. */
    suspend fun check(ctx: Context): Release? = withContext(Dispatchers.IO) {
        UpdateRules.check(httpsFetcher, versionUrl(), installed(ctx).versionCode)
    }

    private fun dir(ctx: Context) = File(ctx.cacheDir, "update")

    /** Removes old downloads at start; a recent one may still be needed by the installer ([UpdateRules.KEEP_MS]). */
    fun cleanup(ctx: Context) = UpdateRules.removeStale(dir(ctx), System.currentTimeMillis())

    /** Downloads, checks length, SHA-256, package, version and signature; reports progress 0..1. */
    suspend fun download(ctx: Context, r: Release, progress: (Float) -> Unit): File = withContext(Dispatchers.IO) {
        // a new download replaces every earlier one
        dir(ctx).listFiles()?.forEach { it.delete() }
        val job = currentCoroutineContext()
        val f = UpdateRules.download(httpsFetcher, r, dir(ctx), active = { job.isActive }, progress = progress)
        try {
            @Suppress("DEPRECATION")  // GET_SIGNATURES: needed below Android 11, see archiveFlags
            val info = ctx.packageManager.getPackageArchiveInfo(f.path, UpdateRules.archiveFlags(Build.VERSION.SDK_INT))
            UpdateRules.verifyArchive(installed(ctx), identity(info), r)
        } catch (e: Throwable) { f.delete(); throw e }
        f
    }

    /** Hands the checked APK to the system installer (asks once for "install unknown apps"). */
    fun install(ctx: Context, apk: File) {
        val uri = FileProvider.getUriForFile(ctx, "${ctx.packageName}.files", apk)
        @Suppress("DEPRECATION")
        val i = Intent(Intent.ACTION_INSTALL_PACKAGE).setData(uri)
            .addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION or Intent.FLAG_ACTIVITY_NEW_TASK)
        ctx.startActivity(i)
    }

    private fun sha(b: ByteArray) = MessageDigest.getInstance("SHA-256").digest(b).joinToString("") { "%02x".format(it) }

    /** null when there is no package or it carries no readable signing information (refused). */
    internal fun identity(p: PackageInfo?): ApkIdentity? {
        val s = p?.signingInfo ?: return null
        val multiple = s.hasMultipleSigners()
        val signers = s.apkContentsSigners.orEmpty().map { sha(it.toByteArray()) }.toSet()
        val history = if (multiple) emptySet() else s.signingCertificateHistory.orEmpty().map { sha(it.toByteArray()) }.toSet()
        return ApkIdentity(p.packageName, p.longVersionCode, signers, history, multiple)
    }
}
