// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.data

import android.content.Context
import app.pocketspectra.AppLog
import java.io.File
import java.net.HttpURLConnection
import java.net.URI
import java.util.concurrent.ConcurrentHashMap
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.update
import kotlinx.coroutines.isActive
import kotlinx.coroutines.launch

/**
 * Linux: offline street maps downloaded over HTTPS into ~/.local/share/pocketspectra/files/maps
 * (as *.part, renamed when complete). Same API as the Android store.
 */
class OfflineMapStore(private val ctx: Context, private val scope: CoroutineScope) {
    val dir: File = File(ctx.filesDir, "maps").apply { mkdirs() }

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
        val part = File(dir, "${r.id}.map.part")
        part.delete()
        _downloads.update { it + (r.id to MapDownload(r.id, 0, need ?: 0)) }
        jobs[r.id] = scope.launch(Dispatchers.IO) {
            val ok = runCatching {
                val c = URI(BASE + r.path).toURL().openConnection() as HttpURLConnection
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
            jobs.remove(r.id)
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
        AppLog.i("Offline-Karte ${r.name}: Download gestartet")
        return true
    }

    fun cancel(r: MapRegion) {
        jobs.remove(r.id)?.cancel()
        File(dir, "${r.id}.map.part").delete()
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
                    val c = URI(BASE + r.path).toURL().openConnection() as HttpURLConnection
                    c.requestMethod = "HEAD"; c.connectTimeout = 8000; c.readTimeout = 8000
                    c.setRequestProperty("User-Agent", "PocketSpectra-Linux")
                    try { c.contentLengthLong } finally { c.disconnect() }
                }.getOrDefault(-1L)
                if (len > 0) _sizes.update { it + (r.id to len) }
            }
        }
    }
}
