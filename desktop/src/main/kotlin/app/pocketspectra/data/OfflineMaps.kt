// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.data

import android.content.Context
import app.pocketspectra.AppLog
import java.io.File
import java.net.HttpURLConnection
import java.net.URI
import java.util.concurrent.ConcurrentHashMap
import java.util.concurrent.atomic.AtomicInteger
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.CoroutineStart
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.update
import kotlinx.coroutines.isActive
import kotlinx.coroutines.job
import kotlinx.coroutines.launch

/** The Linux map draws tiles and the built-in base map, not the downloaded street maps: they are not offered. */
internal const val OFFLINE_MAPS_DRAWN = false

/**
 * Linux: offline street maps downloaded over HTTPS into ~/.local/share/pocketspectra/files/maps
 * (as *.part, renamed when complete). Same API as the Android store.
 */
class OfflineMapStore internal constructor(val dir: File, private val scope: CoroutineScope, private val base: String) {
    constructor(ctx: Context, scope: CoroutineScope) : this(File(ctx.filesDir, "maps"), scope, BASE)

    private val attempt = AtomicInteger()

    init {
        dir.mkdirs()
        // left by a run that ended in the middle of a download
        dir.listFiles { f -> f.name.endsWith(".part") }?.forEach { it.delete() }
    }

    private val _installed = MutableStateFlow(scan())
    val installed: StateFlow<List<File>> = _installed
    private val _downloads = MutableStateFlow<Map<String, MapDownload>>(emptyMap())
    val downloads: StateFlow<Map<String, MapDownload>> = _downloads
    private val _sizes = MutableStateFlow<Map<String, Long>>(emptyMap())
    val sizes: StateFlow<Map<String, Long>> = _sizes
    private val jobs = ConcurrentHashMap<String, Job>()

    private fun scan(): List<File> = dir.listFiles { f -> f.name.endsWith(".map") }?.sortedBy { it.name } ?: emptyList()

    fun download(r: MapRegion, wifiOnly: Boolean): Boolean {
        val need = _sizes.value[r.id]
        if (need != null && dir.usableSpace < need + (50L shl 20)) {
            AppLog.w("Offline-Karte ${r.name}: zu wenig Speicher")
            return false
        }
        if (jobs.containsKey(r.id)) return true
        // an own file per attempt: a cancelled download can still be connecting or writing when the
        // next one of the same region runs, and would open (and empty) that one's file
        val part = File(dir, "${r.id}.map.${attempt.incrementAndGet()}.part")
        _downloads.update { it + (r.id to MapDownload(r.id, 0, need ?: 0)) }
        val job = scope.launch(Dispatchers.IO, start = CoroutineStart.LAZY) {
            val ok = runCatching {
                val c = URI(base + r.path).toURL().openConnection() as HttpURLConnection
                c.connectTimeout = 15000; c.readTimeout = 30000
                c.setRequestProperty("User-Agent", "PocketSpectra-Linux")
                val total = c.contentLengthLong
                c.inputStream.use { inp ->
                    part.outputStream().use { out ->
                        val buf = ByteArray(1 shl 16)
                        var done = 0L
                        var shown = 0L
                        while (isActive) {
                            val n = inp.read(buf)
                            if (n < 0) break
                            out.write(buf, 0, n)
                            done += n
                            if (done - shown > (1 shl 20)) { shown = done; _downloads.update { it + (r.id to MapDownload(r.id, done, total)) } }
                        }
                    }
                }
                isActive && (total <= 0 || part.length() == total)
            }.getOrDefault(false)
            // cancelled, and perhaps followed by a new download of the region: its entry in the job
            // list and its progress are not this one's to end
            if (!jobs.remove(r.id, coroutineContext.job)) { part.delete(); return@launch }
            if (ok) {
                part.renameTo(File(dir, "${r.id}.map"))
                AppLog.i("Offline-Karte ${r.name} installiert")
                _downloads.update { it - r.id }
            } else {
                part.delete()
                _downloads.update { if (r.id in it) it + (r.id to MapDownload(r.id, 0, 0, failed = true)) else it }
            }
            _installed.value = scan()
        }
        jobs[r.id] = job
        job.start()
        AppLog.i("Offline-Karte ${r.name}: Download gestartet")
        return true
    }

    fun cancel(r: MapRegion) {
        jobs.remove(r.id)?.cancel()  // the download deletes its own part file when it ends
        _downloads.update { it - r.id }
    }

    fun delete(r: MapRegion) {
        File(dir, "${r.id}.map").delete()
        refresh()
    }

    fun refresh() { _installed.value = scan() }

    fun loadSizes() {
        if (_sizes.value.isNotEmpty()) return
        scope.launch(Dispatchers.IO) {
            for (r in MAP_REGIONS) {
                val len = runCatching {
                    val c = URI(base + r.path).toURL().openConnection() as HttpURLConnection
                    c.requestMethod = "HEAD"; c.connectTimeout = 8000; c.readTimeout = 8000
                    c.setRequestProperty("User-Agent", "PocketSpectra-Linux")
                    try { c.contentLengthLong } finally { c.disconnect() }
                }.getOrDefault(-1L)
                if (len > 0) _sizes.update { it + (r.id to len) }
            }
        }
    }
}
