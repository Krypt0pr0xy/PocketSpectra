// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.sdr

import app.pocketspectra.i18n.tr

import app.pocketspectra.data.countOf

import android.content.Context
import android.graphics.Bitmap
import android.net.Uri
import androidx.compose.ui.graphics.ImageBitmap
import androidx.compose.ui.graphics.asImageBitmap
import app.pocketspectra.AppLog
import app.pocketspectra.apt.AptDecoder
import app.pocketspectra.apt.WavReader
import java.io.File
import java.text.SimpleDateFormat
import java.util.Date
import java.util.Locale
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.update
import kotlinx.coroutines.isActive
import kotlinx.coroutines.launch

/** A saved weather satellite picture (NOAA APT or Meteor LRPT). */
data class WxImage(val file: File, val title: String, val time: Long)

/**
 * True for a picture [width] pixels wide if it is an APT picture: two channels side by side in
 * lines of [AptDecoder.LINE] pixels. Meteor LRPT pictures (one colour picture, 1568 pixels) are not.
 */
fun isAptPicture(width: Int): Boolean = width == AptDecoder.LINE

/**
 * NOAA APT reception: live from the receiver's audio tap (NFM 40 kHz) or from a WAV recording.
 * Pictures are saved as PNG in the app's private storage.
 */
class AptRunner(private val ctx: Context, private val scope: CoroutineScope) {
    private val dir = File(ctx.filesDir, "wx").apply { mkdirs() }
    private val _live = MutableStateFlow<ImageBitmap?>(null)
    val live: StateFlow<ImageBitmap?> = _live
    private val _lines = MutableStateFlow(0)
    val lines: StateFlow<Int> = _lines
    private val _sync = MutableStateFlow(0f)
    val sync: StateFlow<Float> = _sync
    private val _images = MutableStateFlow(load())
    val images: StateFlow<List<WxImage>> = _images
    private val _status = MutableStateFlow<String?>(null)   // import progress / errors
    val status: StateFlow<String?> = _status
    private var job: Job? = null
    private var decoder: AptDecoder? = null
    private var satName = ""
    private var flip = false

    /** Starts live decoding. [northbound] passes come in upside down and are rotated. */
    fun start(name: String, northbound: Boolean) {
        stop(save = false)
        satName = name
        flip = northbound
        _lines.value = 0
        _live.value = null
        Engine.setAudioTap(true)
        val dec = AptDecoder(48000.0)
        decoder = dec
        job = scope.launch(Dispatchers.Default) {
            val buf = FloatArray(4800)
            var lastPreview = 0L
            while (isActive) {
                try {
                    val n = Engine.readAudioTap(buf)
                    if (n == 0) {
                        delay(20)
                        continue
                    }
                    dec.process(buf, 0, n)
                    _lines.value = dec.lineCount()
                    _sync.value = dec.syncQuality()
                    val now = System.currentTimeMillis()
                    if (dec.lineCount() > 0 && now - lastPreview > 3000) {
                        lastPreview = now
                        _live.value = bitmap(dec, flip = false)  // live: newest line at the bottom
                    }
                } catch (e: kotlinx.coroutines.CancellationException) {
                    throw e
                } catch (e: Exception) {
                    Radio.loopError("APT", e)  // one bad round must not end the decoder
                    delay(100)
                }
            }
        }
        AppLog.i("APT-Empfang gestartet: $name")
    }

    /** Stops live decoding; saves the picture if it has enough lines. */
    fun stop(save: Boolean = true) {
        val j = job
        j?.cancel()
        job = null
        Engine.setAudioTap(false)
        val dec = decoder ?: return
        decoder = null
        if (!save) return
        val name = satName
        val rotate = flip
        scope.launch(Dispatchers.IO) {
            j?.join()  // a round still in the decoder adds its lines first: the decoder is not made for two threads
            if (dec.lineCount() >= MIN_LINES) store(dec, name, rotate)
        }
    }

    /** Decodes a WAV recording (demodulated audio, any sample rate). */
    fun importWav(uri: Uri, name: String) {
        scope.launch(Dispatchers.IO) {
            _status.value = tr("Lese {0} …", name)
            try {
                ctx.contentResolver.openInputStream(uri)!!.use { input ->
                    WavReader(input).use { wav ->
                        if (wav.looksLikeIq()) {
                            _status.value = tr("Das ist eine IQ-Aufnahme ({0} kHz, Stereo). Benötigt wird das FM-demodulierte Audio.", wav.sampleRate / 1000)
                            return@launch
                        }
                        val dec = AptDecoder(wav.sampleRate.toDouble())
                        val buf = FloatArray(8192)
                        var n: Int
                        while (wav.read(buf).also { n = it } > 0) {
                            dec.process(buf, 0, n)
                            _status.value = tr("Dekodiere {0} … {1}", name, countOf(dec.lineCount(), tr("Zeile"), tr("Zeilen")))
                        }
                        if (dec.lineCount() < MIN_LINES) {
                            _status.value = tr("Kein APT-Bild gefunden ({0}).", countOf(dec.lineCount(), tr("Zeile"), tr("Zeilen")))
                            return@launch
                        }
                        store(dec, name.substringBeforeLast('.'), false)
                        _status.value = tr("Fertig: {0}", countOf(dec.lineCount(), tr("Zeile"), tr("Zeilen")))
                    }
                }
            } catch (e: Exception) {
                _status.value = tr("Datei nicht lesbar: {0}", wavErrorText(e.message))
            }
        }
    }

    /** Hides the last status message. */
    fun clearStatus() { _status.value = null }

    /** Adds a picture made elsewhere (Meteor LRPT) to the gallery. */
    fun addPicture(f: File, title: String) {
        _images.update { listOf(WxImage(f, title, System.currentTimeMillis())) + it }
    }

    /** Deletes a picture from the gallery and the storage. */
    fun delete(img: WxImage) {
        img.file.delete()
        _images.update { l -> l.filter { it.file != img.file } }
    }

    /** Current picture of the decoder; [flip] rotates by 180° for northbound passes. */
    private fun bitmap(dec: AptDecoder, flip: Boolean): ImageBitmap {
        val px = dec.render(flip)
        return Bitmap.createBitmap(px, AptDecoder.LINE, dec.lineCount(), Bitmap.Config.ARGB_8888).asImageBitmap()
    }

    /** Saves the decoded picture as PNG and adds it to the gallery. */
    private fun store(dec: AptDecoder, title: String, flip: Boolean) {
        val px = dec.render(flip)
        val bmp = Bitmap.createBitmap(px, AptDecoder.LINE, dec.lineCount(), Bitmap.Config.ARGB_8888)
        val stamp = SimpleDateFormat("yyyyMMdd-HHmmss", Locale.US).format(Date())
        val safe = title.replace(Regex("[^A-Za-z0-9äöüÄÖÜ._-]"), "_").take(40)
        val f = File(dir, "$stamp-$safe.png")
        runCatching { f.outputStream().use { bmp.compress(Bitmap.CompressFormat.PNG, 100, it) } }
        AppLog.i("Wetterbild gespeichert: ${f.name} (${countOf(dec.lineCount(), "Zeile", "Zeilen")})")
        _images.update { listOf(WxImage(f, title, System.currentTimeMillis())) + it }
    }

    /** Lists the saved pictures, newest first. */
    private fun load(): List<WxImage> = dir.listFiles { f -> f.name.endsWith(".png") }
        ?.sortedByDescending { it.name }
        ?.map { WxImage(it, it.nameWithoutExtension.substringAfter('-').substringAfter('-').replace('_', ' '), it.lastModified()) }
        ?: emptyList()

    private companion object {
        const val MIN_LINES = 40
    }
}

/** The reasons WavReader (Java, outside the translation tools) gives, in the app language; anything else as it is. */
internal fun wavErrorText(msg: String?): String? = when {
    msg == "keine WAV-Datei" -> tr("keine WAV-Datei")
    msg == "WAV-Kopf unvollständig" -> tr("WAV-Kopf unvollständig")
    msg == "WAV-Abtastrate oder Kanalzahl unplausibel" -> tr("WAV-Abtastrate oder Kanalzahl unplausibel")
    msg != null && msg.startsWith("Format nicht unterstützt (") ->
        tr("Format nicht unterstützt ({0} Bit)", msg.substringAfter('(').substringBefore(' '))
    else -> msg
}
