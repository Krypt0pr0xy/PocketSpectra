// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.ui

import app.pocketspectra.i18n.tr
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.Router
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.collectAsState
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import app.pocketspectra.data.formatFreq
import app.pocketspectra.sdr.Function
import app.pocketspectra.sdr.Hdlc4800Modulation
import app.pocketspectra.sdr.Hdlc4800Stats
import app.pocketspectra.sdr.Radio

/**
 * HDLC 4800: recognises 4800 bit/s HDLC data (NRZI, X.25 FCS) on a 12.5 kHz FM channel and shows
 * counts only: frames with a good FCS, frames per second, lengths, the frame grid and the SNR. No
 * frame contents and no address fields.
 */
@Composable
fun Hdlc4800Screen() {
    val inFrame = LocalDigitalFrame.current  // the digital frame shows frequency and spectrum
    val fn by Radio.function.collectAsState()
    val freq by Radio.hdlc4800Freq.collectAsState()
    val st by Radio.hdlc4800.stats.collectAsState()
    val active = fn == Function.HDLC4800
    var keypad by rememberSaveable { mutableStateOf(false) }

    LazyColumn(contentPadding = PaddingValues(16.dp), verticalArrangement = Arrangement.spacedBy(8.dp), modifier = Modifier.fillMaxSize()) {
        item {
            ScreenHeader(
                icon = Icons.Default.Router,
                title = "HDLC 4800",
                description = tr("Erkennt Datenfunk mit 4800 bit/s und HDLC-Rahmen auf einem 12,5-kHz-Kanal und zählt die Rahmen. Liest keine Inhalte und keine Adressen."),
                running = active,
                startLabel = tr("Empfang starten"),
                onStart = { Radio.startHdlc4800() },
                onStop = { Radio.stop() },
                status = when {
                    !active -> null
                    st.recognised -> tr("HDLC-4800-Daten (NRZI, X.25-FCS)")
                    st.sparse -> tr("HDLC-4800-Daten, vereinzelte Rahmen")
                    else -> tr("Keine HDLC-4800-Daten")
                },
            )
        }
        item {
            FrequencyField(formatFreq(freq), freq) { keypad = true }
            Row(horizontalArrangement = Arrangement.spacedBy(6.dp), modifier = Modifier.fillMaxWidth().padding(top = 6.dp)) {
                OutlinedButton(onClick = { Radio.setHdlc4800Freq(freq - 12_500) }, modifier = Modifier.weight(1f)) { Text("−12,5 kHz") }
                OutlinedButton(onClick = { Radio.setHdlc4800Freq(freq + 12_500) }, modifier = Modifier.weight(1f)) { Text("+12,5 kHz") }
            }
        }
        if (!inFrame) item { Hdlc4800Spectrum() }
        if (active || st.frames > 0) item { CountsCard(st) }
    }

    if (keypad) {
        FrequencyKeypadDialog(freq, onDismiss = { keypad = false }) {
            keypad = false
            Radio.setHdlc4800Freq(it)
        }
    }
}

/** Recognition and the counts. */
@Composable
private fun CountsCard(st: Hdlc4800Stats) {
    Surface(color = Surface1, shape = RoundedCornerShape(Corner.L), modifier = Modifier.fillMaxWidth()) {
        Column(Modifier.padding(14.dp), verticalArrangement = Arrangement.spacedBy(6.dp)) {
            Text(
                when {
                    st.recognised -> tr("HDLC-4800-Daten (NRZI, X.25-FCS)")
                    st.sparse -> tr("HDLC-4800-Daten, vereinzelte Rahmen")
                    else -> tr("Keine HDLC-4800-Daten")
                },
                fontSize = Type.Title, fontWeight = FontWeight.SemiBold,
            )
            NetInfoRow(tr("Rahmen mit gültiger FCS"), "${st.frames}")
            NetInfoRow(tr("Rahmen pro Sekunde"), one(st.perSecond))
            if (st.frames > 0) {
                NetInfoRow(tr("Länge in Oktetten (mit FCS)"), "${st.minOctets}–${st.maxOctets}")
                // the most frequent lengths on a line of their own: octets and share of the frames
                Text(
                    st.commonLengths().joinToString("  ·  ") { (octets, n) -> "$octets:\u00a0${100 * n / st.frames}\u00a0%" },
                    color = TextDim, fontSize = Type.Hint, modifier = Modifier.fillMaxWidth(),
                    textAlign = androidx.compose.ui.text.style.TextAlign.End,
                )
                NetInfoRow(tr("Zeitraster"), st.gridMs?.let { one(it) + " ms" } ?: tr("kein festes Raster"))
                NetInfoRow(
                    tr("Modulation"),
                    when (st.modulation) {
                        Hdlc4800Modulation.PHASE -> "PM"
                        Hdlc4800Modulation.FREQUENCY -> "FM"
                        Hdlc4800Modulation.NONE -> "–"
                    },
                )
                st.snrDb?.let { last ->
                    NetInfoRow("SNR", "${one(last)} dB (${one(st.minSnrDb ?: last)} … ${one(st.maxSnrDb ?: last)})")
                }
            }
        }
    }
}

private fun one(v: Float) = String.format(app.pocketspectra.i18n.I18n.locale, "%.1f", v)

/** The channel in the stick's band, on the 12.5 kHz raster. */
@Composable
fun Hdlc4800Spectrum() {
    val active = Radio.function.collectAsState().value == Function.HDLC4800
    val freq by Radio.hdlc4800Freq.collectAsState()
    NetworkSpectrum(active, freq, 12_500, 12_500, { Radio.hdlc4800Freq.value }, focusable = true) { Radio.setHdlc4800Freq(it) }
}
