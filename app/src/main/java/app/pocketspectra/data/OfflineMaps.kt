// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.data

import app.pocketspectra.i18n.tr

import android.app.DownloadManager
import android.content.BroadcastReceiver
import android.content.Context
import android.content.Intent
import android.content.IntentFilter
import android.net.Uri
import androidx.core.content.ContextCompat
import app.pocketspectra.AppLog
import java.io.File
import java.net.HttpURLConnection
import java.net.URL
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.update
import kotlinx.coroutines.launch

/** The map draws the downloaded street maps (the Linux edition does not, and does not offer them). */
internal const val OFFLINE_MAPS_DRAWN = true

/**
 * Offline street maps: downloaded once (Android DownloadManager, resumable) into the app's own
 * external files folder, then used without internet. Files are written as *.part and renamed
 * when complete, so a half-finished download is never used as a map.
 */
class OfflineMapStore(private val ctx: Context, private val scope: CoroutineScope) {
    val dir: File = File(ctx.getExternalFilesDir(null) ?: ctx.filesDir, "maps").apply { mkdirs() }
    private val dm = ctx.getSystemService(DownloadManager::class.java)
    private val prefs = ctx.getSharedPreferences("offline_maps", Context.MODE_PRIVATE)

    private val _installed = MutableStateFlow<List<File>>(emptyList())
    val installed: StateFlow<List<File>> = _installed
    private val _downloads = MutableStateFlow<Map<String, MapDownload>>(emptyMap())
    val downloads: StateFlow<Map<String, MapDownload>> = _downloads
    private val _sizes = MutableStateFlow<Map<String, Long>>(emptyMap())
    val sizes: StateFlow<Map<String, Long>> = _sizes

    // regions whose last download failed: shown until the next try (the DownloadManager entry is gone);
    // declared before init, which calls refresh()
    private val failed = java.util.concurrent.ConcurrentHashMap.newKeySet<String>()

    private val receiver = object : BroadcastReceiver() {
        override fun onReceive(c: Context, i: Intent) = refreshLater()
    }

    init {
        ContextCompat.registerReceiver(
            ctx, receiver, IntentFilter(DownloadManager.ACTION_DOWNLOAD_COMPLETE), ContextCompat.RECEIVER_EXPORTED,
        )
        refreshLater()
    }

    /**
     * [refresh] off the main thread: it asks the DownloadManager about every running download and
     * lists the map folder. The store is made at app start, the receiver and the buttons run on the
     * main thread; what a button changes is shown at once by the caller.
     */
    private fun refreshLater() { scope.launch(Dispatchers.IO) { refresh() } }

    /** Installed map files. */
    private fun scan(): List<File> = dir.listFiles { f -> f.name.endsWith(".map") }?.sortedBy { it.name } ?: emptyList()

    /**
     * Starts the download of a region (optionally only over Wi-Fi). False when the storage is too
     * small for it (size from the server plus 50 MB room), then nothing is started.
     */
    fun download(r: MapRegion, wifiOnly: Boolean): Boolean {
        val need = _sizes.value[r.id]
        // what the system can make free for us (includes caches it may clear), not just what is free now
        val free = runCatching {
            val sm = ctx.getSystemService(android.os.storage.StorageManager::class.java)
            sm.getAllocatableBytes(sm.getUuidForPath(dir))
        }.getOrElse { dir.usableSpace }
        if (need != null && free < need + (50L shl 20)) {
            AppLog.w("Offline-Karte ${r.name}: zu wenig Speicher (${free shr 20} MB frei, ${need shr 20} MB nötig)")
            return false
        }
        failed.remove(r.id)
        File(dir, "${r.id}.map.part").delete()
        val req = DownloadManager.Request(Uri.parse(BASE + r.path))
            // else the download manager sends its own agent, which names the Android version and the phone model
            .addRequestHeader("User-Agent", "PocketSpectra-Android")
            .setTitle(tr("Offline-Karte {0}", r.name))
            .setDescription(tr("Pocket Spectra · © OpenStreetMap-Mitwirkende"))
            .setDestinationUri(Uri.fromFile(File(dir, "${r.id}.map.part")))
            .setAllowedOverMetered(!wifiOnly)
            .setAllowedOverRoaming(false)
            .setNotificationVisibility(DownloadManager.Request.VISIBILITY_VISIBLE_NOTIFY_COMPLETED)
        val id = dm.enqueue(req)
        prefs.edit().putLong(r.id, id).apply()
        AppLog.i("Offline-Karte ${r.name}: Download gestartet")
        _downloads.update { it + (r.id to MapDownload(r.id, 0, 0)) }
        refreshLater()
        return true
    }

    /** Cancels a running download and removes the partial file. */
    fun cancel(r: MapRegion) {
        val id = prefs.getLong(r.id, -1)
        if (id >= 0) dm.remove(id)
        failed.remove(r.id)
        prefs.edit().remove(r.id).apply()
        _downloads.update { it - r.id }
        scope.launch(Dispatchers.IO) {
            File(dir, "${r.id}.map.part").delete()
            refresh()
        }
    }

    /** Deletes an installed map. */
    fun delete(r: MapRegion) {
        _installed.update { list -> list.filter { it.name != "${r.id}.map" } }
        scope.launch(Dispatchers.IO) {
            File(dir, "${r.id}.map").delete()
            refresh()
        }
    }

    /** Updates progress of running downloads and installs finished ones. */
    @Synchronized  // from the sheet (IO), the download receiver and the UI
    fun refresh() {
        val out = HashMap<String, MapDownload>()
        for (r in MAP_REGIONS) {
            val id = prefs.getLong(r.id, -1)
            if (id < 0) continue
            dm.query(DownloadManager.Query().setFilterById(id))?.use { c ->
                if (!c.moveToFirst()) {
                    prefs.edit().remove(r.id).apply()
                    return@use
                }
                val status = c.getInt(c.getColumnIndexOrThrow(DownloadManager.COLUMN_STATUS))
                val done = c.getLong(c.getColumnIndexOrThrow(DownloadManager.COLUMN_BYTES_DOWNLOADED_SO_FAR))
                val total = c.getLong(c.getColumnIndexOrThrow(DownloadManager.COLUMN_TOTAL_SIZE_BYTES))
                when (status) {
                    DownloadManager.STATUS_SUCCESSFUL -> {
                        val part = File(dir, "${r.id}.map.part")
                        if (part.exists()) part.renameTo(File(dir, "${r.id}.map"))
                        prefs.edit().remove(r.id).apply()
                        AppLog.i("Offline-Karte ${r.name} installiert")
                    }
                    DownloadManager.STATUS_FAILED -> {
                        AppLog.w("Offline-Karte ${r.name}: Download fehlgeschlagen")
                        failed.add(r.id)
                        dm.remove(id)
                        File(dir, "${r.id}.map.part").delete()
                        prefs.edit().remove(r.id).apply()
                    }
                    else -> out[r.id] = MapDownload(r.id, done, total)
                }
            }
        }
        for (id in failed) if (id !in out) out[id] = MapDownload(id, 0, 0, failed = true)
        _downloads.value = out
        _installed.value = scan()
    }

    /** File sizes from the server (HEAD requests, only when online). */
    fun loadSizes() {
        if (_sizes.value.isNotEmpty() || !isOnline(ctx)) return
        scope.launch(Dispatchers.IO) {
            for (r in MAP_REGIONS) {
                val len = runCatching {
                    val c = URL(BASE + r.path).openConnection() as HttpURLConnection
                    c.requestMethod = "HEAD"
                    c.connectTimeout = 8000
                    c.readTimeout = 8000
                    c.setRequestProperty("User-Agent", "PocketSpectra-Android")
                    try { c.contentLengthLong } finally { c.disconnect() }
                }.getOrDefault(-1L)
                if (len > 0) _sizes.update { it + (r.id to len) }
            }
        }
    }
}
