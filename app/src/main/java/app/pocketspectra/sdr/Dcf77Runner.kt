// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.sdr

import app.pocketspectra.AppLog
import app.pocketspectra.timecode.Dcf77Code
import app.pocketspectra.timecode.Dcf77Decoder
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.isActive
import kotlinx.coroutines.launch

/** DCF77 carrier, Mainflingen (PTB). */
const val DCF77_HZ = 77_500L

/** What the DCF77 screen shows; [cells] holds the second marks of the current minute. */
data class Dcf77State(
    val running: Boolean = false,
    val carrier: Boolean = false,
    val offsetHz: Double = 0.0,
    val snrDb: Double = Double.NaN,
    val locked: Boolean = false,
    val lowLevel: Double = 0.0,
    val minuteSync: Boolean = false,
    val cells: ByteArray = ByteArray(0),
    val quality: FloatArray = FloatArray(0),
    /** Last confirmed minute; the time shown runs on from it. */
    val confirmed: Dcf77Code.Minute? = null,
    /** Decoded UTC time in ms when [wallMs] was the phone's time, null before a confirmation. */
    val utcMs: Long? = null,
    val wallMs: Long = 0,
    /** Minutes since the last confirmed one (0: the current minute was confirmed). */
    val sinceConfirmed: Long = -1,
    /** A decoded minute that waits for the next one to confirm it. */
    val pending: Dcf77Code.Minute? = null,
    /** Decoded time minus phone time in ms (display only), null before a confirmation. */
    val phoneDiffMs: Long? = null,
) {
    // ByteArray/FloatArray compare by reference: equals on the contents so the flow skips equal states
    override fun equals(other: Any?): Boolean = other is Dcf77State && running == other.running && carrier == other.carrier &&
        offsetHz == other.offsetHz && snrDb.equals(other.snrDb) && locked == other.locked && lowLevel == other.lowLevel &&
        minuteSync == other.minuteSync && cells.contentEquals(other.cells) && quality.contentEquals(other.quality) &&
        confirmed === other.confirmed && utcMs == other.utcMs && wallMs == other.wallMs &&
        sinceConfirmed == other.sinceConfirmed && pending === other.pending && phoneDiffMs == other.phoneDiffMs

    override fun hashCode(): Int = cells.contentHashCode() * 31 + (utcMs?.hashCode() ?: 0)
}

/**
 * DCF77 reception: reads the raw audio tap of the analog receiver (CW, carrier at the 700 Hz BFO,
 * before the AGC) and runs [Dcf77Decoder]. Nothing is set on the phone: the decoded time is shown only.
 */
class Dcf77Runner(private val scope: CoroutineScope) {
    private val _state = MutableStateFlow(Dcf77State())
    val state: StateFlow<Dcf77State> = _state
    private var job: Job? = null

    fun start() {
        stop()
        Engine.setAudioTapRaw(true)
        Engine.setAudioTap(true)
        _state.value = Dcf77State(running = true)
        job = scope.launch(Dispatchers.Default) {
            val d = Dcf77Decoder()
            val buf = FloatArray(4800)
            val sym = ByteArray(61)
            val q = FloatArray(61)
            var lastPublish = 0L
            while (isActive) {
                try {
                    val n = Engine.readAudioTap(buf)
                    val now = System.currentTimeMillis()
                    if (n > 0) d.process(buf, 0, n)
                    for (m in d.takeMinutes()) AppLog.i("DCF77: ${m.minute}" + if (m.confirmed) " bestätigt" else "")
                    if (now - lastPublish >= 200) {
                        lastPublish = now
                        val len = d.frame(sym, q)
                        val t = d.timeAtSample(d.samples())
                        _state.value = Dcf77State(
                            running = true,
                            carrier = d.carrier(),
                            offsetHz = d.offsetHz(),
                            snrDb = d.snrDb(),
                            locked = d.locked(),
                            lowLevel = d.lowLevel(),
                            minuteSync = d.minuteSync(),
                            cells = sym.copyOf(len),
                            quality = q.copyOf(len),
                            confirmed = d.confirmed(),
                            utcMs = if (t == Long.MIN_VALUE) null else t,
                            wallMs = now,
                            sinceConfirmed = d.minutesSinceConfirmed(),
                            phoneDiffMs = if (t == Long.MIN_VALUE) null else t - now,
                            pending = d.lastMinute().takeIf { !d.lastConfirmed() && d.secondsSinceLastMinute() in 0..61 },
                        )
                    }
                    if (n < buf.size) delay(20)
                } catch (e: kotlinx.coroutines.CancellationException) {
                    throw e
                } catch (e: Exception) {
                    Radio.loopError("DCF77", e)  // one bad round must not end the decoder
                    delay(100)
                }
            }
        }
    }

    fun stop() {
        job?.cancel()
        job = null
        Engine.setAudioTap(false)
        Engine.setAudioTapRaw(false)
        _state.value = _state.value.copy(running = false)
    }
}
