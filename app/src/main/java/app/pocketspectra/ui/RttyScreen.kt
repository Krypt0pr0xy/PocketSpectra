// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.ui

import app.pocketspectra.i18n.tr

import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ExperimentalLayoutApi
import androidx.compose.foundation.layout.FlowRow
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.Keyboard
import androidx.compose.material3.FilterChip
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.Switch
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.collectAsState
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.unit.dp
import app.pocketspectra.data.formatFreq
import app.pocketspectra.rtty.RttyDecoder
import app.pocketspectra.sdr.Function
import app.pocketspectra.sdr.Radio
import app.pocketspectra.sdr.RttySettings
import app.pocketspectra.sdr.RttyStations
import app.pocketspectra.sdr.RttyTuning
import kotlin.math.roundToLong

/** RTTY sub-screen: frequency and presets, tuning display, received text, decoder settings. */
@OptIn(ExperimentalLayoutApi::class)
@Composable
fun RttyScreen() {
    val fn by Radio.function.collectAsState()
    val s by Radio.rttySettings.collectAsState()
    val listen by Radio.rttyListen.collectAsState()
    val text by Radio.rtty.text.collectAsState()
    val tuning by Radio.rtty.tuning.collectAsState()
    val paused by Radio.rtty.paused.collectAsState()
    val active = fn == Function.RTTY
    var keypad by rememberSaveable { mutableStateOf(false) }
    val ctx = LocalContext.current

    LazyColumn(contentPadding = PaddingValues(16.dp), verticalArrangement = Arrangement.spacedBy(8.dp)) {
        item {
            ScreenHeader(
                icon = Icons.Default.Keyboard,
                title = "RTTY",
                description = tr("Funkfernschreiben (Kurzwelle): Wetter des Deutschen Wetterdienstes und Amateurfunk, 45,45–75 Baud, ITA2."),
                running = active,
                startLabel = tr("Empfangen"),
                onStart = { Radio.startRtty() },
                onStop = { Radio.stop() },
                status = if (active) statusText(tuning) else null,
                trailing = { ListenSwitch(listen) { Radio.setRttyListen(it) } },
            ) {
                FrequencyField(formatFreq(s.freq), s.freq) { keypad = true }
                Row(horizontalArrangement = Arrangement.spacedBy(6.dp)) {
                    listOf(-1000L, -100L, 100L, 1000L).forEach { d ->
                        OutlinedButton(onClick = { Radio.setRtty(s.copy(freq = s.freq + d)) }, contentPadding = PaddingValues(horizontal = 8.dp), modifier = Modifier.weight(1f)) {
                            FitText((if (d > 0) "+" else "−") + if (kotlin.math.abs(d) >= 1000) "${kotlin.math.abs(d) / 1000} kHz" else "${kotlin.math.abs(d)} Hz")
                        }
                    }
                }
                Text(
                    tr("Mitte zwischen den Tönen. Empfang in USB auf {0} (1 kHz darunter).", formatFreq(RttyStations.dialHz(s.freq))) +
                        (RttyStations.stationAt(s.freq)?.let { " DWD ${it.call}." } ?: "") +
                        (RttyStations.segmentAt(s.freq)?.let { " " + tr("Amateurfunk {0}: Digimodes {1} bis {2}.", it.band, formatFreq(it.from), formatFreq(it.to)) } ?: ""),
                    color = TextDim,
                    fontSize = Type.Hint,
                )
                if (!hfCapable()) {
                    Text(tr("Unter 24 MHz nur mit V4 oder V3 mit Direct Sampling."), color = Warn, fontSize = Type.Hint)
                }
            }
        }
        if (active) {
            item { TuningDisplay(tuning, s) }
        }
        decodedText(ctx, "RTTY", Radio.rtty, text, paused, active)
        item { SectionTitle(tr("Sender")) }
        item {
            Column(verticalArrangement = Arrangement.spacedBy(8.dp)) {
                Column(verticalArrangement = Arrangement.spacedBy(2.dp)) {
                    Text(tr("Deutscher Wetterdienst (50 Baud)"), color = TextDim, fontSize = Type.Label)
                    FlowRow(horizontalArrangement = Arrangement.spacedBy(8.dp), verticalArrangement = Arrangement.spacedBy(4.dp)) {
                        RttyStations.DWD.forEach { st ->
                            FilterChip(
                                selected = s.freq == st.freq,
                                onClick = { Radio.setRtty(s.copy(freq = st.freq, baud = st.baud, shift = st.shift)) },
                                label = { Text(formatFreq(st.freq), maxLines = 1, softWrap = false) },
                            )
                        }
                    }
                }
                Column(verticalArrangement = Arrangement.spacedBy(2.dp)) {
                    Text(tr("Amateurfunk (45,45 Baud, 170 Hz)"), color = TextDim, fontSize = Type.Label)
                    FlowRow(horizontalArrangement = Arrangement.spacedBy(8.dp), verticalArrangement = Arrangement.spacedBy(4.dp)) {
                        RttyStations.HAM.forEach { seg ->
                            FilterChip(
                                selected = s.freq in seg.from..seg.to,
                                onClick = { Radio.setRtty(s.copy(freq = seg.from, baud = 45.45, shift = 170)) },
                                label = { Text(seg.band, maxLines = 1, softWrap = false) },
                            )
                        }
                    }
                }
            }
        }
        item { SectionTitle(tr("Einstellungen")) }
        item {
            Column(verticalArrangement = Arrangement.spacedBy(4.dp)) {
                ChipRow(tr("Baud"), listOf(45.45, 50.0, 75.0), s.baud, { if (it == 45.45) app.pocketspectra.data.localDecimal("45,45") else it.toInt().toString() }) { Radio.setRtty(s.copy(baud = it)) }
                ChipRow(tr("Shift"), listOf(85, 170, 450, 850), s.shift, { "$it Hz" }) { Radio.setRtty(s.copy(shift = it)) }
                ChipRow(
                    tr("Polarität"), listOf(RttyDecoder.AUTO, RttyDecoder.NORMAL, RttyDecoder.REVERSE), s.polarity,
                    { when (it) { RttyDecoder.AUTO -> tr("Auto"); RttyDecoder.NORMAL -> tr("Normal"); else -> tr("Umgekehrt") } },
                ) { Radio.setRtty(s.copy(polarity = it)) }
                Row(verticalAlignment = Alignment.CenterVertically) {
                    Column(Modifier.weight(1f)) {
                        Text(tr("Nach Leerzeichen Buchstaben"), fontSize = Type.Label)
                        Text(tr("„Unshift on Space“: Leerzeichen schaltet auf Buchstaben. Aus, falls danach Buchstaben statt Zahlen erscheinen."), color = TextDim, fontSize = Type.Hint)
                    }
                    Switch(checked = s.unshiftOnSpace, modifier = Modifier.padding(start = 12.dp), onCheckedChange = { Radio.setRtty(s.copy(unshiftOnSpace = it)) })
                }
            }
        }
        item {
            Text(
                tr("Normal: Mark ist der höhere Ton. Zeichensatz ITA2 (CCITT). Text bleibt bis zum Schließen."),
                color = TextDim,
                fontSize = Type.Hint,
                modifier = Modifier.padding(top = 8.dp),
            )
        }
    }

    if (keypad) {
        FrequencyKeypadDialog(s.freq, onDismiss = { keypad = false }) {
            keypad = false
            Radio.setRtty(s.copy(freq = it))
        }
    }
}

/**
 * Tuning aid: the audio spectrum of the receiver's passband with the places where the decoder
 * expects the two tones (thin lines) and the tones it found (M, S). Tapping a point tunes there.
 */
@Composable
private fun TuningDisplay(t: RttyTuning, s: RttySettings) {
    Column(verticalArrangement = Arrangement.spacedBy(4.dp)) {
        AudioSpectrum(t.spectrum, s, { hz -> Radio.setRtty(s.copy(freq = s.freq + (hz / 10).roundToLong() * 10)) }) { x ->
            for (sign in listOf(-1, 1)) {
                val at = x(sign * s.shift / 2.0)
                drawLine(ScaleText, Offset(at, 0f), Offset(at, size.height), strokeWidth = 1.dp.toPx())
            }
            for ((hz, c) in listOf(t.markHz to Good, t.spaceHz to Warn)) {
                if (!hz.isNaN()) drawRect(c, Offset(x(hz - RttyDecoder.CENTER) - 2.dp.toPx(), 0f), Size(4.dp.toPx(), 8.dp.toPx()))
            }
        }
        Text(
            if (t.markHz.isNaN()) {
                tr("Keine zwei Töne im Abstand {0} Hz. Tippe auf ein Signal, um es in die Mitte zu holen.", s.shift)
            } else {
                tr("Mark {0} Hz (grün), Space {1} Hz (gelb), Ablage {2} Hz, {3}", t.markHz.roundToLong(), t.spaceHz.roundToLong(),
                    String.format(app.pocketspectra.i18n.I18n.locale, "%+d", t.offsetHz.roundToLong()), if (t.reversed) tr("umgekehrt") else tr("normal"))
            },
            color = TextDim,
            fontSize = Type.Hint,
        )
    }
}

private fun statusText(t: RttyTuning): String = when {
    t.open -> tr("Text kommt")
    !t.markHz.isNaN() -> tr("Töne gefunden, warte auf Text …")
    else -> tr("Suche Signal …")
}
