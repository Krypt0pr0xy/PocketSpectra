// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.ui

import app.pocketspectra.i18n.tr
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.SatelliteAlt
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.collectAsState
import androidx.compose.runtime.getValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import app.pocketspectra.sdr.Function
import app.pocketspectra.sdr.IridiumStats
import app.pocketspectra.sdr.Radio

/**
 * Iridium: recognises the bursts of the Iridium satellites at 1624.5-1626.5 MHz by their length,
 * width, the carrier they start with and the 90 ms frame, and shows counts only. Nothing is
 * demodulated: no message, no position.
 */
@Composable
fun IridiumScreen() {
    val fn by Radio.function.collectAsState()
    val st by Radio.iridium.stats.collectAsState()
    val active = fn == Function.IRIDIUM

    LazyColumn(contentPadding = PaddingValues(16.dp), verticalArrangement = Arrangement.spacedBy(8.dp), modifier = Modifier.fillMaxSize()) {
        item {
            ScreenHeader(
                icon = Icons.Default.SatelliteAlt,
                title = "Iridium",
                description = tr("Erkennt die Bursts der Iridium-Satelliten bei 1624,5–1626,5 MHz an Länge, Breite und dem 90-ms-Rahmen und zählt sie. Liest keine Nachrichten und keine Positionen."),
                running = active,
                startLabel = tr("Empfang starten"),
                onStart = { Radio.startIridium() },
                onStop = { Radio.stop() },
                status = when {
                    !active -> null
                    st.recognised -> tr("Iridium erkannt")
                    else -> tr("Kein Iridium")
                },
            )
        }
        if (active || st.bursts > 0 || st.other > 0) item { CountsCard(st, active) }
    }
}

/** Headline of a counts card: the recognition while the function runs, afterwards that these are the last counts. */
internal fun countsHeadline(active: Boolean, recognised: Boolean, yes: String, no: String): String =
    if (!active) tr("Gestoppt") else if (recognised) yes else no

/** Recognition and the counts; after Stop the last counts, without the recognition and the rate. */
@Composable
private fun CountsCard(st: IridiumStats, active: Boolean) {
    Surface(color = Surface1, shape = RoundedCornerShape(Corner.L), modifier = Modifier.fillMaxWidth()) {
        Column(Modifier.padding(14.dp), verticalArrangement = Arrangement.spacedBy(6.dp)) {
            Text(countsHeadline(active, st.recognised, tr("Iridium erkannt"), tr("Kein Iridium")), fontSize = Type.Title, fontWeight = FontWeight.SemiBold)
            NetInfoRow(tr("Bursts in Iridium-Form"), "${st.bursts}")
            if (active) NetInfoRow(tr("Bursts pro Sekunde"), fmt("%.2f", st.perSecond))
            NetInfoRow(tr("Kanäle"), "${st.channels}")
            st.gridFit?.let { NetInfoRow(tr("Im 90-ms-Rahmen"), "${Math.round(100 * it)} %") }
            st.rasterFit?.let { fit ->
                // one offset per satellite (its Doppler): the largest group first
                val offs = listOfNotNull(st.rasterOffsetHz, st.rasterOffset2Hz)
                val off = if (offs.isEmpty()) "" else " · " + offs.joinToString(" / ") { fmt("%+.1f", it / 1000) } + " kHz"
                NetInfoRow(tr("Kanalraster 41,667 kHz"), "${Math.round(100 * fit)} %$off")
            }
            if (st.lastLengthMs != null && st.lastWidthHz != null) {
                NetInfoRow(tr("Letzter Burst"), fmt("%.1f", st.lastLengthMs) + " ms · " + fmt("%.0f", st.lastWidthHz / 1000) + " kHz")
            }
            st.snrDb?.let { last ->
                NetInfoRow("SNR", "${fmt("%.1f", last)} dB (${fmt("%.1f", st.minSnrDb ?: last)} … ${fmt("%.1f", st.maxSnrDb ?: last)})")
            }
            NetInfoRow(tr("Andere Bursts"), "${st.other}")
            Text(tr("Die Ablage vom Kanalraster ist der Doppler der Satelliten und die Abweichung des Sticks. Inhalte werden nicht demoduliert."), color = TextDim, fontSize = Type.Hint)
        }
    }
}

private fun fmt(f: String, v: Float) = String.format(app.pocketspectra.i18n.I18n.locale, f, v)
