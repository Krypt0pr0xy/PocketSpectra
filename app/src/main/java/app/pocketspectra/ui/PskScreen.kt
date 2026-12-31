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
import androidx.compose.material.icons.filled.Forum
import androidx.compose.material3.FilterChip
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.collectAsState
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.unit.dp
import app.pocketspectra.data.formatFreq
import app.pocketspectra.sdr.Function
import app.pocketspectra.sdr.Radio
import app.pocketspectra.sdr.PskBands
import app.pocketspectra.sdr.PskSettings
import app.pocketspectra.sdr.PskTuning
import app.pocketspectra.sdr.TextRunner
import kotlin.math.roundToLong

/** PSK31 sub-screen: frequency and bands, tuning display, received text, baud rate. */
@OptIn(ExperimentalLayoutApi::class)
@Composable
fun PskScreen() {
    val fn by Radio.function.collectAsState()
    val s by Radio.pskSettings.collectAsState()
    val listen by Radio.pskListen.collectAsState()
    val text by Radio.psk.text.collectAsState()
    val tuning by Radio.psk.tuning.collectAsState()
    val paused by Radio.psk.paused.collectAsState()
    val active = fn == Function.PSK
    var keypad by rememberSaveable { mutableStateOf(false) }
    val ctx = LocalContext.current

    LazyColumn(contentPadding = PaddingValues(16.dp), verticalArrangement = Arrangement.spacedBy(8.dp)) {
        item {
            ScreenHeader(
                icon = Icons.Default.Forum,
                title = "PSK31",
                description = tr("Geschriebene Funkgespräche der Funkamateure auf Kurzwelle, sehr schmal und auch bei schwachem Signal lesbar."),
                running = active,
                startLabel = tr("Empfangen"),
                onStart = { Radio.startPsk() },
                onStop = { Radio.stop() },
                status = if (active) statusText(tuning) else null,
                trailing = { ListenSwitch(listen) { Radio.setPskListen(it) } },
            ) {
                FrequencyField(formatFreq(s.freq), s.freq) { keypad = true }
                Row(horizontalArrangement = Arrangement.spacedBy(6.dp)) {
                    listOf(-100L, -10L, 10L, 100L).forEach { d ->
                        OutlinedButton(onClick = { Radio.setPsk(s.copy(freq = s.freq + d)) }, contentPadding = PaddingValues(horizontal = 8.dp), modifier = Modifier.weight(1f)) {
                            FitText((if (d > 0) "+" else "−") + "${kotlin.math.abs(d)} Hz")
                        }
                    }
                }
                Text(tr("Mitte des Signals. Empfang in USB auf {0} (1 kHz darunter).", formatFreq(TextRunner.dialHz(s.freq))), color = TextDim, fontSize = Type.Hint)
                if (!hfCapable()) {
                    Text(tr("Unter 24 MHz nur mit V4 oder V3 mit Direct Sampling."), color = Warn, fontSize = Type.Hint)
                }
            }
        }
        if (active) {
            item { TuningDisplay(tuning, s) }
        }
        decodedText(ctx, "PSK31", Radio.psk, text, paused, active)
        item { SectionTitle(tr("Bänder")) }
        item {
            FlowRow(horizontalArrangement = Arrangement.spacedBy(8.dp), verticalArrangement = Arrangement.spacedBy(4.dp)) {
                PskBands.HAM.forEach { b ->
                    FilterChip(
                        selected = PskBands.bandAt(s.freq) == b,
                        onClick = { Radio.setPsk(s.copy(freq = PskBands.freqOf(b))) },
                        label = { Text(b.band, maxLines = 1, softWrap = false) },
                    )
                }
            }
        }
        item { SectionTitle(tr("Einstellungen")) }
        item {
            ChipRow(tr("Art"), listOf(31.25, 62.5, 125.0), s.baud, { "PSK" + it.toInt().let { b -> if (b == 62) 63 else b } }) { Radio.setPsk(s.copy(baud = it)) }
        }
        item {
            Text(
                tr("Üblich ist PSK31, in Wettbewerben auch PSK63. Am meisten los ist tagsüber auf 20 m. Der Text bleibt bis zum Schließen der App."),
                color = TextDim,
                fontSize = Type.Hint,
                modifier = Modifier.padding(top = 8.dp),
            )
        }
    }

    if (keypad) {
        FrequencyKeypadDialog(s.freq, onDismiss = { keypad = false }) {
            keypad = false
            Radio.setPsk(s.copy(freq = it))
        }
    }
}

/** Audio spectrum with the place the decoder listens at; tapping a signal tunes to it. */
@Composable
private fun TuningDisplay(t: PskTuning, s: PskSettings) {
    Column(verticalArrangement = Arrangement.spacedBy(4.dp)) {
        AudioSpectrum(t.spectrum, s, { hz -> Radio.setPsk(s.copy(freq = s.freq + PskBands.snap(Radio.psk.tuning.value.spectrum, hz).roundToLong())) }) { x ->
            for (sign in listOf(-1, 1)) {
                val at = x(t.offsetHz + sign * s.baud)
                drawLine(if (t.open) Good else ScaleText, Offset(at, 0f), Offset(at, size.height), strokeWidth = 1.dp.toPx())
            }
        }
        Text(
            if (t.open) tr("Signal {0} Hz neben der Mitte, Güte {1} %", String.format(app.pocketspectra.i18n.I18n.locale, "%+d", t.offsetHz.roundToLong()), (t.quality * 100).toInt())
            else tr("Jede schmale Spitze kann ein Gespräch sein. Tippe darauf, um sie zu lesen."),
            color = TextDim,
            fontSize = Type.Hint,
        )
    }
}

private fun statusText(t: PskTuning): String = when {
    t.open -> tr("Text kommt")
    t.found -> tr("Signal gefunden, warte auf Text …")
    else -> tr("Suche Signal …")
}
