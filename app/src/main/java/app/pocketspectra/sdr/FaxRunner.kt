// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.sdr

import android.content.Context
import android.graphics.Bitmap
import androidx.compose.ui.graphics.ImageBitmap
import androidx.compose.ui.graphics.asImageBitmap
import app.pocketspectra.AppLog
import app.pocketspectra.fax.FaxDecoder
import app.pocketspectra.fax.FaxPicture
import java.io.File
import java.text.SimpleDateFormat
import java.util.Date
import java.util.Locale
import kotlin.math.sqrt
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.ExperimentalCoroutinesApi
import kotlinx.coroutines.Job
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.update
import kotlinx.coroutines.isActive
import kotlinx.coroutines.launch

/** A radiofax station from a published schedule; [freqs] are assigned frequencies in Hz. */
data class FaxStation(val name: String, val freqs: List<Long>)

object FaxStations {
    /**
     * Frequencies as published, all 120 lines per minute, IOC 576:
     * - DWD Hamburg/Pinneberg (DDH3, DDK3, DDK6): Deutscher Wetterdienst, "Faksimile-Ausstrahlung
     *   für die Schifffahrt", sendeplan_fax_092023.pdf (September 2023). F1C, white +425 Hz,
     *   black -425 Hz around the listed frequency, so the listed one is the centre (assigned) frequency.
     * - Northwood (GYA): NOAA/NWS "Worldwide Marine Radiofacsimile Broadcast Schedules",
     *   7 March 2025, section V-4. The document lists assigned frequencies unless a section says
     *   otherwise; this one does not.
     */
    val ALL = listOf(
        FaxStation("DWD", listOf(3_855_000, 7_880_000, 13_882_500)),
        FaxStation("Northwood", listOf(2_618_500, 4_610_000, 8_040_000, 11_086_500)),
    )

    /** The fax subcarrier is centred 1.9 kHz above the USB dial frequency (the "carrier frequency"). */
    const val CENTER_HZ = 1_900L

    /** USB dial frequency for an assigned frequency. */
    fun dialHz(assigned: Long): Long = assigned - CENTER_HZ

    /** Name of the preset with this frequency, or null. */
    fun nameOf(assigned: Long): String? = ALL.firstOrNull { assigned in it.freqs }?.name
}

/** What the fax decoder is doing: [state] is FaxDecoder.IDLE/PHASING/RECEIVING, -1 when it is off. */
data class FaxStatus(val state: Int = -1, val lines: Int = 0, val manual: Boolean = false, val ioc: Int = 576)

/**
 * HF radiofax reception: the USB audio of the analog receiver (48 kHz audio tap, before squelch)
 * goes to [FaxDecoder]. The picture coming in, or the one received last, is shown with the left
 * edge ([phase]) and slant correction ([slant]) applied; changing them on a finished picture saves
 * it again. Pictures are saved as greyscale PNG.
 */
@OptIn(ExperimentalCoroutinesApi::class)
class FaxRunner(ctx: Context, private val scope: CoroutineScope, slantPpm: Float) {
    private val dir = File(ctx.filesDir, "fax").apply { mkdirs() }
    // decoder and pictures are only touched from this one thread
    private val worker = Dispatchers.Default.limitedParallelism(1)
    private val _live = MutableStateFlow<ImageBitmap?>(null)
    val live: StateFlow<ImageBitmap?> = _live
    private val _status = MutableStateFlow(FaxStatus())
    val status: StateFlow<FaxStatus> = _status
    private val _level = MutableStateFlow(0f)
    val level: StateFlow<Float> = _level
    private val _images = MutableStateFlow(loadImages())
    val images: StateFlow<List<SstvImage>> = _images
    private val _phase = MutableStateFlow(0)
    /** Left edge moved by this many samples of a line (-WIDTH/2 .. WIDTH/2). */
    val phase: StateFlow<Int> = _phase
    private val _slant = MutableStateFlow(slantPpm)
    /** Clock error taken out, in ppm; it belongs to the stick and stays from picture to picture. */
    val slant: StateFlow<Float> = _slant
    /** True while the shown picture is a finished one that the sliders still change. */
    private val _adjustable = MutableStateFlow(false)
    val adjustable: StateFlow<Boolean> = _adjustable

    private var job: Job? = null
    private var saveJob: Job? = null
    private var decoder: FaxDecoder? = null
    private var shown: FaxPicture? = null     // the picture on screen
    private var shownImage: SstvImage? = null // its file once it is saved
    var label = "Fax"                          // name for the next picture (station or frequency)

    /** Starts reading the audio tap and decoding. */
    fun start() {
        stop()
        NativeSdr.setAudioTap(true)
        job = scope.launch(worker) {
            val d = FaxDecoder(RATE.toDouble())
            decoder = d
            _status.value = FaxStatus(FaxDecoder.IDLE)
            val buf = FloatArray(BLOCK)
            var lastDraw = 0L
            try {
                while (isActive) {
                    val got = NativeSdr.readAudioTap(buf)
                    if (got == 0) {
                        delay(15)
                        continue
                    }
                    var e = 0f
                    for (i in 0 until got) e += buf[i] * buf[i]
                    _level.value = (sqrt(e / got) * 3f).coerceAtMost(1f)
                    d.process(buf, 0, got)
                    d.takeFinished()?.let { finished(it) }
                    val now = System.currentTimeMillis()
                    if (now - lastDraw > 1000) {
                        lastDraw = now
                        update(d)
                    }
                }
            } finally {
                // stopped: a picture coming in is kept (same thread, nothing suspends here)
                d.stopNow()
                d.takeFinished()?.let { finished(it) }
                if (decoder === d) {
                    decoder = null
                    _status.value = FaxStatus()
                }
            }
        }
    }

    /** Stops decoding and the audio tap; a picture coming in is kept. */
    fun stop() {
        job?.cancel()
        job = null
        NativeSdr.setAudioTap(false)
        _level.value = 0f
    }

    /** Starts a picture now (reception joined in the middle); the left edge is then set by hand. */
    fun startNow() {
        scope.launch(worker) {
            val d = decoder ?: return@launch
            d.takeFinished()?.let { finished(it) }
            d.startNow()
            d.takeFinished()?.let { finished(it) }  // a picture that was coming in ends here
            update(d)
        }
    }

    /** Ends the picture coming in and saves it. */
    fun stopNow() {
        scope.launch(worker) {
            val d = decoder ?: return@launch
            d.stopNow()
            d.takeFinished()?.let { finished(it) }
            update(d)
        }
    }

    /** Moves the left edge of the shown picture. */
    fun setPhase(samples: Int) {
        _phase.value = samples.coerceIn(-FaxDecoder.WIDTH / 2, FaxDecoder.WIDTH / 2)
        redraw()
    }

    /** Sets the slant correction (ppm). */
    fun setSlant(ppm: Float) {
        _slant.value = ppm.coerceIn(-MAX_SLANT, MAX_SLANT)
        redraw()
    }

    /** Saves the shown finished picture again with the current edge and slant. */
    fun saveAdjusted() {
        saveJob?.cancel()
        saveJob = scope.launch(worker) {
            val p = shown ?: return@launch
            val img = shownImage ?: return@launch
            write(p, img.file)
            _images.update { list -> list.map { if (it.file == img.file) it.copy(time = System.currentTimeMillis()) else it } }
        }
    }

    /** Deletes a picture from the gallery and the storage. */
    fun delete(img: SstvImage) {
        img.file.delete()
        _images.update { list -> list.filter { it.file != img.file } }
        scope.launch(worker) {
            if (shownImage?.file == img.file) {
                shown = null
                shownImage = null
                _adjustable.value = false
                _live.value = null
            }
        }
    }

    private fun redraw() {
        scope.launch(worker) {
            shown?.let { _live.value = render(it, 2) }
        }
    }

    /** Status and live picture from the decoder (worker thread). */
    private fun update(d: FaxDecoder) {
        val p = d.picture()
        if (p != null && p !== shown) {  // a new picture: its edge is where the decoder found it
            shown = p
            shownImage = null
            _adjustable.value = false
            _phase.value = 0
        }
        _status.value = FaxStatus(d.state(), p?.lines(0, 0.0) ?: 0, p?.manual ?: false, p?.ioc ?: 576)
        if (p != null) _live.value = render(p, 2)
    }

    /** A picture has ended: saved, and kept on screen for adjusting. */
    private fun finished(p: FaxPicture) {
        if (p !== shown) _phase.value = 0
        shown = p
        val stamp = SimpleDateFormat("yyyyMMdd-HHmmss", Locale.US).format(Date())
        val f = File(dir, "$stamp-${label.replace(' ', '_')}.png")
        write(p, f)
        AppLog.i("Fax-Bild empfangen: ${p.lines(0, 0.0)} Zeilen, IOC ${p.ioc} → ${f.name}")
        val img = SstvImage(f, label, System.currentTimeMillis())
        shownImage = img
        _adjustable.value = true
        _live.value = render(p, 2)
        _images.update { (listOf(img) + it).take(MAX_IMAGES) }
        dir.listFiles()?.sortedByDescending { it.name }?.drop(MAX_IMAGES)?.forEach { it.delete() }
    }

    private fun write(p: FaxPicture, f: File) {
        val bmp = bitmap(p, 1) ?: return
        runCatching { f.outputStream().use { bmp.compress(Bitmap.CompressFormat.PNG, 100, it) } }
            .onFailure { AppLog.w("Fax-Bild nicht gespeichert: ${it.message}") }
    }

    private fun render(p: FaxPicture, div: Int): ImageBitmap? = bitmap(p, div)?.asImageBitmap()

    /** The picture with the current edge and slant, [div] times smaller. */
    private fun bitmap(p: FaxPicture, div: Int): Bitmap? {
        val ph = _phase.value
        val slant = _slant.value.toDouble()
        val rows = p.lines(ph, slant) / div
        if (rows < 1) return null
        val w = p.width() / div
        val px = IntArray(w * rows)
        p.render(px, 0, rows * div, ph, slant, div)
        return Bitmap.createBitmap(px, w, rows, Bitmap.Config.ARGB_8888)
    }

    /** Lists the saved pictures, newest first. */
    private fun loadImages(): List<SstvImage> = dir.listFiles { f -> f.name.endsWith(".png") }
        ?.sortedByDescending { it.name }
        ?.map { f ->
            val name = f.nameWithoutExtension.substringAfter('-').substringAfter('-').replace('_', ' ')
            SstvImage(f, name, f.lastModified())
        } ?: emptyList()

    companion object {
        const val RATE = 48000
        const val BLOCK = 4096
        const val MAX_IMAGES = 300
        const val MAX_SLANT = 400f
    }
}
