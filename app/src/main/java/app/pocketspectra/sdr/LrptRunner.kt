// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.sdr

import app.pocketspectra.i18n.tr

import android.content.Context
import android.graphics.Bitmap
import android.graphics.BitmapFactory
import app.pocketspectra.AppLog
import java.io.File
import java.text.SimpleDateFormat
import java.util.Date
import java.util.Locale
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.update
import kotlinx.coroutines.Job
import kotlinx.coroutines.launch

/** Live status of meteor_demod: carrier offset, QPSK lock, signal quality. */
data class LrptStatus(
    val running: Boolean = false,
    val carrierHz: Double? = null,
    val locked: Boolean = false,
    val softBytes: Long = 0,
    val message: String = "",
)

/**
 * Meteor-M LRPT: raw 250 kS/s I/Q from the stick -> FIFO -> meteor_demod (QPSK, soft symbols to a
 * file). After the pass meteor_decode turns the symbols into a colour picture (BMP -> PNG), which
 * goes into the weather picture gallery.
 */
class LrptRunner(
    private val ctx: Context, private val scope: CoroutineScope, private val apt: AptRunner,
    private val demod: ToolProcess = ToolProcess(ctx, "meteor_demod"), private val onEnd: () -> Unit = {},
) {
    private val dir = File(ctx.filesDir, "lrpt").apply { mkdirs() }
    private val _status = MutableStateFlow(LrptStatus())
    val status: StateFlow<LrptStatus> = _status
    private var soft: File? = null
    /** The symbol file meteor_decode is reading, null when none is. */
    @Volatile private var decoding: File? = null
    private var title = ""
    private var interleaved = false
    private var progress: Job? = null
    /** From a start that worked until [stop]: also after meteor_demod ended by itself. */
    @Volatile private var active = false

    private val statusLine = Regex("Carrier:\\s*([+-]?[\\d.]+) Hz.*Locked:\\s*(\\w+)")

    /** [symRate] 72000 (normal) or 80000 (interleaved mode). */
    fun start(name: String, symRate: Int, oqpsk: Boolean) {
        stop(decode = false)
        title = name
        interleaved = symRate == 80000
        val fifo = try {
            demod.makeFifo("lrpt.fifo")
        } catch (e: Exception) {
            _status.value = LrptStatus(message = tr("FIFO-Fehler: {0}", e.message))
            return
        }
        val stamp = SimpleDateFormat("yyyyMMdd-HHmmss", Locale.US).format(Date())
        val out = File(dir, "$stamp.s")
        // symbol files are up to 400 MB each: what an earlier pass left behind (interrupted, not
        // decodable, the app ended meanwhile) goes when the next pass starts
        dir.listFiles()?.forEach { if (it != decoding && it.nameWithoutExtension != decoding?.nameWithoutExtension) it.delete() }
        soft = out
        val args = mutableListOf("--bps", "8", "-s", "250000", "-B", "-R", "1000", "-r", symRate.toString(), "-o", out.absolutePath)
        if (oqpsk) args += listOf("-m", "oqpsk")
        args += fifo
        _status.value = LrptStatus(running = true, message = tr("Warte auf Signal …"))
        val err = demod.start(
            args,
            onStdout = { line -> parse(line) },
            onStderr = { AppLog.w("meteor_demod: $it") },
            onExit = { msg ->
                if (msg != null) _status.update { it.copy(running = false, message = msg) }
                // ended by itself: the function ends, and stop() still decodes what was received
                if (active) onEnd()
            },
        )
        if (err != null) {
            _status.value = LrptStatus(message = err)
            return
        }
        Engine.rawSetFifo(fifo)
        active = true
        AppLog.i("LRPT-Empfang gestartet: $name, $symRate sym/s${if (oqpsk) " OQPSK" else ""}")
        // file size as progress indicator; a pass gives about 100 MB, a forgotten reception would
        // fill the storage (about 0.5 GB per hour), so it ends at 400 MB
        progress?.cancel()
        progress = scope.launch {
            while (_status.value.running) {
                val n = out.length()
                _status.update { it.copy(softBytes = n) }
                if (n > 400L shl 20) {
                    AppLog.w("LRPT: 400 MB erreicht, Empfang beendet")
                    onEnd()  // the whole function stops (stick, service), not only the demodulator
                    break
                }
                delay(1000)
            }
        }
    }

    /** Reads carrier frequency and lock state from a status line of meteor_demod. */
    private fun parse(line: String) {
        val m = statusLine.find(line) ?: return
        _status.update {
            it.copy(
                carrierHz = m.groupValues[1].toDoubleOrNull(),
                locked = m.groupValues[2].startsWith("Y", ignoreCase = true),
                message = if (m.groupValues[2].startsWith("Y", true)) tr("Eingerastet, empfange Daten") else tr("Suche Träger …"),
            )
        }
    }

    /** Stops reception; with [decode] the recorded symbols are turned into a picture. */
    fun stop(decode: Boolean = true) {
        if (!active) return
        active = false
        demod.stop()  // first: its end is then not taken for a crash
        Engine.rawSetFifo(null)  // EOF ends meteor_demod
        progress?.cancel()
        progress = null
        val s = soft
        soft = null
        _status.update { it.copy(running = false, message = if (decode) tr("Dekodiere …") else "") }
        if (s == null) return
        if (decode) {
            decoding = s
            scope.launch(Dispatchers.IO) {
                try {
                    delay(2000)  // let meteor_demod flush its output
                    decodeFile(s)
                } finally {
                    decoding = null
                }
            }
        } else {
            s.delete()  // thrown away: meteor_demod may write on for a moment, the space is free when it ends
        }
    }

    /** Runs meteor_decode (normal, then differential decoding) and stores the best picture. */
    private suspend fun decodeFile(s: File) {
        if (s.length() < 200_000) {
            _status.value = LrptStatus(message = tr("Zu wenig Daten empfangen ({0} KB), kein Bild.", s.length() / 1024))
            s.delete()
            return
        }
        val variants = listOf(emptyList(), listOf("-d"))
        for (v in variants) {
            val bmp = File(dir, s.nameWithoutExtension + ".bmp").apply { delete() }
            val args = mutableListOf("-B", "-q", "-o", bmp.absolutePath)
            if (interleaved) args += "-i"
            args += v
            args += s.absolutePath
            val ok = runTool("meteor_decode", args)
            if (ok && bmp.exists() && bmp.length() > 10_000) {
                val image = BitmapFactory.decodeFile(bmp.absolutePath)
                if (image != null && image.height >= 8) {
                    val png = File(File(ctx.filesDir, "wx"), "${s.nameWithoutExtension}-${title.replace(Regex("[^A-Za-z0-9äöüÄÖÜ._-]"), "_").take(40)}.png")
                    png.outputStream().use { image.compress(Bitmap.CompressFormat.PNG, 100, it) }
                    apt.addPicture(png, title)
                    _status.value = LrptStatus(message = tr("Bild fertig: {0}×{1}", image.width, image.height) + if (v.isNotEmpty()) tr(" (differenziell)") else "")
                    AppLog.i("LRPT-Bild: ${png.name} ${image.width}x${image.height}")
                    bmp.delete()
                    s.delete()
                    return
                }
            }
            bmp.delete()
        }
        _status.value = LrptStatus(message = tr("Kein Bild dekodierbar. Signal zu schwach oder anderer Modus (72k/80k)."))
        // the symbol file of this pass stays until the next pass starts (start() drops it)
    }

    /** Runs a bundled tool to completion; true on exit code 0. */
    private fun runTool(lib: String, args: List<String>): Boolean = runCatching {
        val exe = File(ctx.applicationInfo.nativeLibraryDir, "lib$lib.so")
        val p = ProcessBuilder(listOf(exe.absolutePath) + args).redirectErrorStream(true).start()
        p.inputStream.bufferedReader().forEachLine { if (it.isNotBlank()) AppLog.i("$lib: ${it.takeLast(160)}") }
        p.waitFor() == 0
    }.getOrElse { AppLog.w("$lib: ${it.message}"); false }
}
