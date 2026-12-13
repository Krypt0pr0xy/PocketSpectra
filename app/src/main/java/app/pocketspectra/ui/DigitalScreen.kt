// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.ui

import app.pocketspectra.i18n.tr

import android.widget.Toast
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.BoxWithConstraints
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.lazy.LazyRow
import androidx.compose.foundation.lazy.itemsIndexed
import androidx.compose.foundation.lazy.rememberLazyListState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.filled.Chat
import androidx.compose.material.icons.automirrored.filled.Message
import androidx.compose.material.icons.filled.CellTower
import androidx.compose.material.icons.filled.Flight
import androidx.compose.material.icons.filled.FlightTakeoff
import androidx.compose.material.icons.filled.Image
import androidx.compose.material.icons.filled.Keyboard
import androidx.compose.material.icons.filled.Map
import androidx.compose.material.icons.filled.Notifications
import androidx.compose.material.icons.filled.Place
import androidx.compose.material.icons.filled.Public
import androidx.compose.material.icons.filled.Radio
import androidx.compose.material.icons.filled.Satellite
import androidx.compose.material.icons.filled.Schedule
import androidx.compose.material.icons.filled.Sensors
import androidx.compose.material.icons.filled.Star
import androidx.compose.material.icons.filled.StarBorder
import androidx.compose.material.icons.filled.Air
import androidx.compose.material.icons.filled.DirectionsBoat
import androidx.compose.material3.FilterChip
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.CompositionLocalProvider
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.collectAsState
import androidx.compose.runtime.compositionLocalOf
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableFloatStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.produceState
import androidx.compose.runtime.remember
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.vector.ImageVector
import androidx.compose.ui.layout.onSizeChanged
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import app.pocketspectra.data.formatFreq
import app.pocketspectra.sdr.Engine
import app.pocketspectra.sdr.Function
import app.pocketspectra.sdr.Radio
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow

/**
 * True inside the digital frame: the frame above shows the frequency and the spectrum, so a
 * decoder screen leaves out its own frequency field and spectrum.
 */
val LocalDigitalFrame = compositionLocalOf { false }

/**
 * One digital decoder: its chip, the functions that count as it running, how its frequency is
 * changed ([tune], null = fixed channels) and, where it has one, its own tuned spectrum.
 */
class DigitalMode(
    val id: String,
    private val label: () -> String,
    val icon: ImageVector,
    val fns: Set<Function>,
    /** spectrum marker width and zoom of the generic spectrum */
    val channelHz: Int = 0,
    val zoom: Float = 1f,
    val rasterHz: Int = 1,
    val tune: ((Long) -> Unit)? = null,
    val range: LongRange = app.pocketspectra.sdr.MIN_FREQ_HZ..app.pocketspectra.sdr.MAX_FREQ_HZ,
    val spectrum: (@Composable () -> Unit)? = null,
    val screen: @Composable () -> Unit,
) {
    val title: String get() = label()
    val main: Function get() = fns.first()
}

/** All digital decoders in chip order. */
val DIGITAL_MODES: List<DigitalMode> = listOf(
    DigitalMode("ISM", { tr("Sensoren") }, Icons.Default.Sensors, setOf(Function.ISM), spectrum = { IsmSpectrum() }) { IsmScreen() },
    DigitalMode("DAB", { "DAB+" }, Icons.Default.Radio, setOf(Function.DAB), channelHz = 1_536_000) { DabScreen() },
    DigitalMode("ADSB", { "ADS-B" }, Icons.Default.Flight, setOf(Function.ADSB)) { AdsbScreen() },
    DigitalMode(
        "VOICE", { tr("DMR / dPMR / M17") }, Icons.AutoMirrored.Filled.Chat, setOf(Function.DIGIVOICE),
        tune = { Radio.setVoiceFreq(it) }, range = 24_000_000L..1_766_000_000L, spectrum = { VoiceSpectrum() },
    ) { DigitalVoiceScreen() },
    DigitalMode("PAGER", { tr("Pager") }, Icons.Default.Notifications, setOf(Function.PAGER), tune = { Radio.setPagerFreq(it) }, spectrum = { PagerSpectrum() }) { PagerScreen() },
    DigitalMode("SSTV", { "SSTV" }, Icons.Default.Image, setOf(Function.SSTV), channelHz = 3_000, zoom = 8f, tune = { Radio.setSstv(it, Radio.sstvDemod.value) }) { SstvScreen() },
    DigitalMode("FAX", { tr("Fax") }, Icons.Default.Map, setOf(Function.FAX), channelHz = 3_000, zoom = 8f, tune = { Radio.setFax(it) }) { FaxScreen() },
    DigitalMode("RTTY", { "RTTY" }, Icons.Default.Keyboard, setOf(Function.RTTY), channelHz = 3_000, zoom = 8f, tune = { Radio.setRtty(Radio.rttySettings.value.copy(freq = it)) }) { RttyScreen() },
    DigitalMode("SAT", { tr("Satelliten") }, Icons.Default.Satellite, setOf(Function.WXSAT, Function.LRPT), channelHz = 40_000, zoom = 2f) { SatelliteScreen() },
    DigitalMode("AIS", { "AIS" }, Icons.Default.DirectionsBoat, setOf(Function.AIS)) { AisScreen() },
    DigitalMode("ACARS", { "ACARS" }, Icons.Default.FlightTakeoff, setOf(Function.ACARS)) { AcarsScreen() },
    DigitalMode("APRS", { "APRS" }, Icons.Default.Place, setOf(Function.APRS), channelHz = 12_500, zoom = 8f) { AprsScreen() },
    DigitalMode(
        "SONDE", { tr("Sonden") }, Icons.Default.Air, setOf(Function.SONDE), channelHz = 12_500, zoom = 4f,
        tune = { Radio.setSondeFreq(it) }, range = 400_000_000L..406_100_000L,
    ) { SondeScreen() },
    DigitalMode("VDL2", { "VDL2" }, Icons.AutoMirrored.Filled.Message, setOf(Function.VDL2), channelHz = 25_000, zoom = 4f) { Vdl2Screen() },
    DigitalMode("FT8", { "FT8" }, Icons.Default.Public, setOf(Function.FT8), channelHz = 3_000, zoom = 8f, tune = { Radio.setFt8(it, Radio.ft8Mode.value) }) { Ft8Screen() },
    DigitalMode("DCF77", { "DCF77" }, Icons.Default.Schedule, setOf(Function.DCF77), zoom = 8f) { Dcf77Screen() },
    DigitalMode(
        "TETRA", { "TETRA" }, Icons.Default.CellTower, setOf(Function.TETRA), tune = { Radio.setTetraFreq(it) },
        spectrum = { NetworkSpectrum(Radio.function.collectAsState().value == Function.TETRA, Radio.tetraFreq.collectAsState().value, 25_000, 25_000, { Radio.tetraFreq.value }) { Radio.setTetraFreq(it) } },
    ) { TetraScreen() },
    DigitalMode(
        "TETRAPOL", { "Tetrapol" }, Icons.Default.CellTower, setOf(Function.TETRAPOL), tune = { Radio.setTetrapolFreq(it) },
        spectrum = { TetrapolSpectrum() },
    ) { TetrapolScreen() },
    DigitalMode(
        "P25", { "P25" }, Icons.Default.CellTower, setOf(Function.P25), tune = { Radio.setP25Freq(it) },
        spectrum = { P25Spectrum() },
    ) { P25Screen() },
)

fun digitalMode(id: String?): DigitalMode? = DIGITAL_MODES.firstOrNull { it.id == id }

/** Favourite key of an analog band from the quick choice ("band:" and its German name). */
fun bandFavoriteKey(p: app.pocketspectra.data.BandPreset) = "band:" + p.nameDe

/** The quick-choice band a favourite key names, null for a decoder or an unknown band. */
fun bandFavorite(key: String?): app.pocketspectra.data.BandPreset? =
    key?.takeIf { it.startsWith("band:") }?.removePrefix("band:")?.let { n -> app.pocketspectra.data.BAND_PRESETS.firstOrNull { it.nameDe == n } }

/** Which decoder the Digital tab shows; the favourites in the navigation (decoders and analog bands). */
object DigitalNav {
    const val MAX_FAVORITES = 3
    private val _mode = MutableStateFlow(DIGITAL_MODES[0].id)
    val mode: StateFlow<String> = _mode
    private val _favorites = MutableStateFlow<List<String>>(emptyList())
    val favorites: StateFlow<List<String>> = _favorites

    /** At the start of the app: the stored choice, or the decoder that is receiving. */
    fun load(running: Function) {
        _favorites.value = Radio.prefs.digitalFavorites.filter { digitalMode(it) != null || bandFavorite(it) != null }.take(MAX_FAVORITES)
        _mode.value = DIGITAL_MODES.firstOrNull { running in it.fns }?.id ?: digitalMode(Radio.prefs.digitalMode)?.id ?: DIGITAL_MODES[0].id
    }

    fun select(id: String) { _mode.value = id; Radio.prefs.digitalMode = id }

    /** Adds or removes [id]; false when it would be one favourite too many. */
    fun toggleFavorite(id: String): Boolean {
        val f = _favorites.value
        val next = if (id in f) f - id else if (f.size >= MAX_FAVORITES) return false else f + id
        _favorites.value = next
        Radio.prefs.digitalFavorites = next
        return true
    }
}

/**
 * Digital: on top the frequency and the spectrum of the chosen decoder, below the row of
 * decoders, then the decoder itself. [fixedId]: a favourite tab, only that decoder, no row.
 */
@Composable
fun DigitalScreen(fixedId: String? = null) {
    val fn by Radio.function.collectAsState()
    val chosen by DigitalNav.mode.collectAsState()
    val m = digitalMode(fixedId ?: chosen) ?: DIGITAL_MODES[0]
    val density = androidx.compose.ui.platform.LocalDensity.current
    var chipsDp by remember(fixedId) { mutableFloatStateOf(0f) }
    CompositionLocalProvider(LocalDigitalFrame provides true) {
        BoxWithConstraints(Modifier.fillMaxSize()) {
            // the page does not scroll: the frame gets what the chips and a minimum of the decoder leave
            val frameRoom = maxHeight.value - FRAME_TOP_DP - chipsDp - MIN_DECODER_DP
            Column(Modifier.fillMaxSize()) {
                DigitalFrame(m, frameRoom)
                if (fixedId == null) {
                    val list = rememberLazyListState()
                    val index = DIGITAL_MODES.indexOf(m)
                    LaunchedEffect(index) { if (index >= 0) list.animateScrollToItem((index - 1).coerceAtLeast(0)) }
                    LazyRow(
                        state = list,
                        contentPadding = PaddingValues(horizontal = 12.dp),
                        horizontalArrangement = Arrangement.spacedBy(6.dp),
                        modifier = Modifier.onSizeChanged { chipsDp = with(density) { it.height.toDp().value } }.fillMaxWidth().padding(bottom = 4.dp),
                    ) {
                        itemsIndexed(DIGITAL_MODES, key = { _, d -> d.id }) { _, d ->
                            FilterChip(
                                selected = d === m,
                                onClick = { DigitalNav.select(d.id) },
                                label = { Text(if (fn in d.fns) "● ${d.title}" else d.title, maxLines = 1, softWrap = false) },
                            )
                        }
                    }
                }
                Box(Modifier.weight(1f)) { m.screen() }
            }
        }
    }
}

/** Space above the digital frame. */
private const val FRAME_TOP_DP = 4f

/** Height the decoder below the spectrum keeps at least (its first line, a map's corner). */
private const val MIN_DECODER_DP = 96f

/** Frequency (tap: keypad, where the decoder can be tuned), favourite star and spectrum. */
@Composable
private fun DigitalFrame(m: DigitalMode, roomDp: Float) {
    val fn by Radio.function.collectAsState()
    val active = fn in m.fns
    val freq by produceState(Radio.frequencyOf(m.main), m) {
        while (true) { value = Radio.frequencyOf(m.main); delay(250) }
    }
    var keypad by rememberSaveable { mutableStateOf(false) }
    Column(Modifier.fillMaxWidth().padding(start = 12.dp, end = 12.dp, top = FRAME_TOP_DP.dp)) {
        // closed: only a line with the frequency, the decoder (a map, a list) gets the room
        SpectrumSizer(
            key = m.id,
            // ADS-B: the map first, the spectrum opens with the handle
            defaultDp = when (m.id) { "ADSB" -> 0; "DAB" -> 80; else -> 120 },
            closedLabel = freq?.let { formatFreq(it) },
            roomDp = roomDp,
            header = {
                Row(verticalAlignment = Alignment.CenterVertically, modifier = Modifier.padding(bottom = 6.dp)) {
                    Surface(
                        color = Surface2, shape = RoundedCornerShape(Corner.M), modifier = Modifier.weight(1f)
                            .then(if (m.tune != null) Modifier.clickable { keypad = true } else Modifier),
                    ) {
                        Row(Modifier.padding(horizontal = 12.dp, vertical = 8.dp), verticalAlignment = Alignment.CenterVertically) {
                            Text(freq?.let { formatFreq(it) } ?: "–", fontSize = Type.Large, fontFamily = FontFamily.Monospace, fontWeight = FontWeight.SemiBold, maxLines = 1, modifier = Modifier.weight(1f))
                            Text(if (m.tune != null) tr("ändern") else tr("fest"), color = if (m.tune != null) Accent else TextDim, fontSize = Type.Label)
                        }
                    }
                    FavoriteStar(m.id)
                }
            },
        ) { m.spectrum?.invoke() ?: GenericSpectrum(m, active, freq) }
    }
    if (keypad) m.tune?.let { tune ->
        FrequencyKeypadDialog(freq ?: 100_000_000L, onDismiss = { keypad = false }, range = m.range) { keypad = false; tune(it) }
    }
}

/** Star: shows [id] (a decoder, or "band:…" for an analog band) as its own entry in the navigation. */
@Composable
fun FavoriteStar(id: String, modifier: Modifier = Modifier) {
    val favorites by DigitalNav.favorites.collectAsState()
    val context = LocalContext.current
    val fav = id in favorites
    IconButton(modifier = modifier, onClick = {
        if (!DigitalNav.toggleFavorite(id)) Toast.makeText(context, tr("Höchstens {0} Favoriten", DigitalNav.MAX_FAVORITES), Toast.LENGTH_SHORT).show()
    }) {
        Icon(if (fav) Icons.Default.Star else Icons.Default.StarBorder, if (fav) tr("Favorit entfernen") else tr("Als Favorit unten anzeigen"), tint = if (fav) Accent else TextDim)
    }
}

/** The stick's band as the engine delivers it, with the decoder's channel marked. */
@Composable
private fun GenericSpectrum(m: DigitalMode, active: Boolean, freq: Long?) {
    val band by produceState(0L to 0, active) {
        while (active) { value = if (Engine.loaded) Engine.centerFrequency() to Engine.sampleRate() else 0L to 0; delay(300) }
    }
    val span = band.second.takeIf { active && it > 0 } ?: 2_400_000
    val center = band.first.takeIf { active && it > 0 } ?: freq ?: 0L
    val tune = m.tune
    SpectrumWaterfall(
        modifier = Modifier.fillMaxWidth().height(110.dp),
        active = active,
        centerHz = center,
        spanHz = span,
        markerHz = freq?.takeIf { m.channelHz > 0 },
        markerWidthHz = m.channelHz,
        zoom = m.zoom,
        snapHz = m.rasterHz,
        snapToSignal = tune != null,
        snapFromHz = freq ?: 0L,
        onTap = if (active && tune != null) tune else null,
        onDrag = if (active && tune != null) ({ d -> Radio.frequencyOf(m.main)?.let { tune(it + d) } }) else null,
    )
}
