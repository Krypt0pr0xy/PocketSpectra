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
import androidx.compose.material.icons.filled.Speed
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.collectAsState
import androidx.compose.runtime.getValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import app.pocketspectra.sdr.Function
import app.pocketspectra.sdr.Radio
import app.pocketspectra.sdr.WmbusStats

/**
 * Wireless M-Bus: recognises the telegrams of smart meters (EN 13757-4, modes T1 and C1 at
 * 868.95 MHz) and shows counts only. Meter numbers, manufacturers and readings are personal data:
 * the app never reads them out.
 */
@Composable
fun WmbusScreen() {
    val fn by Radio.function.collectAsState()
    val st by Radio.wmbus.stats.collectAsState()
    val active = fn == Function.WMBUS

    LazyColumn(contentPadding = PaddingValues(16.dp), verticalArrangement = Arrangement.spacedBy(8.dp), modifier = Modifier.fillMaxSize()) {
        item {
            ScreenHeader(
                icon = Icons.Default.Speed,
                title = "Wireless M-Bus",
                description = tr("Erkennt Funk-Zähler (Wasser, Wärme, Strom) auf 868,95 MHz, Modus T1 und C1, und zählt ihre Telegramme. Zählernummern, Hersteller und Zählerstände liest die App nicht."),
                running = active,
                startLabel = tr("Empfang starten"),
                onStart = { Radio.startWmbus() },
                onStop = { Radio.stop() },
                status = when {
                    !active -> null
                    st.recognised -> tr("Wireless M-Bus erkannt")
                    else -> tr("Kein Wireless M-Bus")
                },
            )
        }
        if (active || st.synced > 0) item { CountsCard(st, active) }
    }
}

/** Recognition and the counts; after Stop the last counts, without the recognition and the rate. */
@Composable
private fun CountsCard(st: WmbusStats, active: Boolean) {
    Surface(color = Surface1, shape = RoundedCornerShape(Corner.L), modifier = Modifier.fillMaxWidth()) {
        Column(Modifier.padding(14.dp), verticalArrangement = Arrangement.spacedBy(6.dp)) {
            Text(
                countsHeadline(active, st.recognised, tr("Wireless M-Bus erkannt"), tr("Kein Wireless M-Bus")),
                fontSize = Type.Title, fontWeight = FontWeight.SemiBold,
            )
            NetInfoRow(tr("Telegramme mit gültiger CRC"), "${st.good}")
            if (active) NetInfoRow(tr("Telegramme pro Sekunde"), String.format(app.pocketspectra.i18n.I18n.locale, "%.2f", st.perSecond))
            NetInfoRow(
                tr("Modus"),
                when {
                    st.modeT > 0 && st.modeC > 0 -> "T1 ${st.modeT} · C1 ${st.modeC}"
                    st.modeT > 0 -> "T1"
                    st.modeC > 0 -> "C1"
                    else -> "–"
                },
            )
            st.crcGoodPercent?.let { NetInfoRow(tr("CRC gültig"), "$it % (${st.good}/${st.synced})") }
            st.snrDb?.let { last ->
                NetInfoRow("SNR", "${one(last)} dB (${one(st.minSnrDb ?: last)} … ${one(st.maxSnrDb ?: last)})")
            }
            Text(tr("Zählernummern, Hersteller und Zählerstände werden nicht gelesen, gespeichert oder angezeigt."), color = TextDim, fontSize = Type.Hint)
        }
    }
}

private fun one(v: Float) = String.format(app.pocketspectra.i18n.I18n.locale, "%.1f", v)
