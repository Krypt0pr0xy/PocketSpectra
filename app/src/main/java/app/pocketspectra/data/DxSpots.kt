// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.data

import app.pocketspectra.AppLog
import app.pocketspectra.i18n.N
import app.pocketspectra.i18n.tr
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.sync.Mutex
import kotlinx.coroutines.sync.withLock
import kotlinx.coroutines.withContext
import org.json.JSONArray
import java.net.HttpURLConnection
import java.net.URL

/** How a spot is worked, guessed from its comment and the band plan. */
enum class DxMode(private val labelDe: String, val demod: Demod) {
    CW(N("CW"), Demod.CW),
    PHONE(N("Phonie"), Demod.USB),
    DIGITAL(N("Digital"), Demod.USB),
    ;

    val label: String get() = tr(labelDe)
}

/** One DX cluster spot: [dx] heard on [hz] by [spotter], with the spotter's comment. */
data class DxSpot(
    val id: Long,
    val timeMs: Long,
    val hz: Long,
    val dx: String,
    val spotter: String,
    val info: String,
    val country: String,
) {
    val mode: DxMode get() = dxMode(hz, info)
    val band: String? get() = dxBand(hz)
    /** Demodulator to listen with: CW, below 10 MHz lower sideband for voice, else upper. */
    val demod: Demod get() = when {
        mode == DxMode.CW -> Demod.CW
        mode == DxMode.PHONE && hz < 10_000_000L -> Demod.LSB
        else -> Demod.USB
    }
}

private val DIGITAL_WORDS = listOf("FT8", "FT4", "RTTY", "PSK", "JT65", "JT9", "MSK", "Q65", "JS8", "WSPR", "SSTV", "FST4", "OLIVIA", "VARAC", "DIGI")

/** The mode of a spot: its comment first (FT8, CW, SSB ...), else the band plan segment. */
internal fun dxMode(hz: Long, info: String): DxMode {
    val u = info.uppercase()
    if (DIGITAL_WORDS.any { u.contains(it) }) return DxMode.DIGITAL
    if (Regex("\\bCW\\b").containsMatchIn(u)) return DxMode.CW
    if (Regex("\\b(SSB|USB|LSB|AM|FM)\\b").containsMatchIn(u)) return DxMode.PHONE
    if (AMATEUR_DL_MARKS.any { it.kind == MarkKind.FT8 && kotlin.math.abs(it.hz - hz) <= 3_000 }) return DxMode.DIGITAL
    return when (AMATEUR_DL_SEGMENTS.firstOrNull { hz >= it.start && hz < it.end }?.kind) {
        SegmentKind.CW, SegmentKind.BEACON -> DxMode.CW
        SegmentKind.NARROW, SegmentKind.AUTO, SegmentKind.DATA -> DxMode.DIGITAL
        else -> DxMode.PHONE
    }
}

private val DX_BANDS = listOf(
    "2200 m" to 135_700L..137_800L, "630 m" to 472_000L..479_000L, "160 m" to 1_800_000L..2_000_000L,
    "80 m" to 3_500_000L..4_000_000L, "60 m" to 5_250_000L..5_450_000L, "40 m" to 7_000_000L..7_300_000L,
    "30 m" to 10_100_000L..10_150_000L, "20 m" to 14_000_000L..14_350_000L, "17 m" to 18_068_000L..18_168_000L,
    "15 m" to 21_000_000L..21_450_000L, "12 m" to 24_890_000L..24_990_000L, "10 m" to 28_000_000L..29_700_000L,
    "6 m" to 50_000_000L..54_000_000L, "4 m" to 70_000_000L..70_500_000L, "2 m" to 144_000_000L..148_000_000L,
    "70 cm" to 430_000_000L..440_000_000L, "23 cm" to 1_240_000_000L..1_300_000_000L,
)

/** Amateur band of [hz] ("20 m"), or null outside them. */
internal fun dxBand(hz: Long): String? = DX_BANDS.firstOrNull { hz in it.second }?.first

/** The bands in the order of frequency, for the filter. */
internal val DX_BAND_ORDER: List<String> = DX_BANDS.map { it.first }

/**
 * Spots of the DX cluster, read from DX Summit (www.dxsummit.fi). Read only: the app logs in
 * nowhere and sends nothing but the request itself (no call sign, no location). Fetched only while
 * it is switched on and the DX cluster page or the DX spots layer is shown, at most every
 * [PERIOD_MS]; on a busy answer (429, 5xx) as long as the server asks.
 */
object DxSpots {
    const val PERIOD_MS = 120_000L
    const val KEEP_MS = 60 * 60_000L
    private const val URL_SPOTS = "https://www.dxsummit.fi/api/v1/spots?limit=200"

    private val _spots = MutableStateFlow<List<DxSpot>>(emptyList())
    /** Newest first, at most an hour old. */
    val spots: StateFlow<List<DxSpot>> = _spots
    private val _status = MutableStateFlow<Status>(Status.Idle)
    val status: StateFlow<Status> = _status

    sealed interface Status {
        data object Idle : Status
        data object Loading : Status
        data class Ok(val atMs: Long) : Status
        data class Failed(val atMs: Long, val reason: String) : Status
    }

    private val lock = Mutex()
    private var nextAt = 0L

    /** Fetches when the last fetch is [PERIOD_MS] ago (or the server's wait is over). */
    suspend fun refreshIfDue(now: Long = System.currentTimeMillis()) {
        if (now < nextAt) return
        lock.withLock {
            if (now < nextAt) return
            nextAt = now + PERIOD_MS
            _status.value = Status.Loading
            val r = withContext(Dispatchers.IO) { get(URL_SPOTS) }
            when {
                r == null -> _status.value = Status.Failed(now, tr("keine Verbindung"))
                r.code in 200..299 -> runCatching { parseSpots(r.body) }
                    .onSuccess { merge(it, now); _status.value = Status.Ok(now) }
                    .onFailure { _status.value = Status.Failed(now, tr("unerwartete Antwort")) }
                else -> {
                    r.retryAfterS?.let { nextAt = now + it.coerceIn(30, 3600) * 1000L }
                    _status.value = Status.Failed(now, "HTTP ${r.code}")
                }
            }
        }
    }

    /** Forgets the spots (switched off). */
    fun clear() {
        _spots.value = emptyList()
        _status.value = Status.Idle
        nextAt = 0
    }

    internal fun merge(fresh: List<DxSpot>, now: Long) {
        val all = (fresh + _spots.value).distinctBy { it.id }.filter { now - it.timeMs < KEEP_MS }
        _spots.value = all.sortedByDescending { it.timeMs }.take(300)
    }

    /** The spots as marks for the spectrum layer, the newest of each frequency. */
    fun marks(): List<PlanMark> = _spots.value.distinctBy { it.hz / 500 }.map {
        PlanMark(it.hz, MarkKind.DX, plain = it.dx, short = it.dx)
    }

    private class Answer(val code: Int, val body: String, val retryAfterS: Int?)

    private fun get(url: String): Answer? = runCatching {
        val c = URL(url).openConnection() as HttpURLConnection
        c.connectTimeout = 10_000
        c.readTimeout = 10_000
        c.instanceFollowRedirects = false  // only this address, never another the answer names
        c.setRequestProperty("User-Agent", "PocketSpectra-Android (+https://github.com/Krypt0pr0xy/PocketSpectra)")
        c.setRequestProperty("Accept", "application/json")
        try {
            val code = c.responseCode
            val body = if (code in 200..299) c.inputStream.bufferedReader().readText() else ""
            Answer(code, body, c.getHeaderField("Retry-After")?.trim()?.toIntOrNull())
        } finally {
            c.disconnect()
        }
    }.onFailure { AppLog.w("DX-Cluster nicht abrufbar: ${it.message}") }.getOrNull()
}

/** DX Summit's answer: an array of spots, time in UTC without zone, frequency in kHz. */
internal fun parseSpots(json: String): List<DxSpot> {
    val a = JSONArray(json)
    val fmt = java.text.SimpleDateFormat("yyyy-MM-dd'T'HH:mm:ss", java.util.Locale.ROOT).apply {
        timeZone = java.util.TimeZone.getTimeZone("UTC")
    }
    return (0 until a.length()).mapNotNull { i ->
        val o = a.optJSONObject(i) ?: return@mapNotNull null
        val khz = o.optDouble("frequency", Double.NaN)
        val dx = o.optString("dx_call", "").trim()
        val time = runCatching { fmt.parse(o.optString("time", ""))?.time }.getOrNull()
        if (khz.isNaN() || khz <= 0 || dx.isEmpty() || time == null) return@mapNotNull null
        fun s(k: String) = if (o.isNull(k)) "" else o.optString(k, "").trim()
        DxSpot(
            id = o.optLong("id", (khz * 1000).toLong() xor dx.hashCode().toLong() xor time),
            timeMs = time,
            hz = Math.round(khz * 1000),
            dx = dx.take(20),
            spotter = s("de_call").removeSuffix("-@").take(20),
            info = s("info").take(60),
            country = s("dx_country").take(40),
        )
    }
}
