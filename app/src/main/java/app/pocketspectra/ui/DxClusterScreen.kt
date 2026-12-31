// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.ui

import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.FilterChip
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.collectAsState
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableLongStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import app.pocketspectra.data.BandLayer
import app.pocketspectra.data.DX_BAND_ORDER
import app.pocketspectra.data.DxMode
import app.pocketspectra.data.DxSpot
import app.pocketspectra.data.DxSpots
import app.pocketspectra.data.formatFreq
import app.pocketspectra.i18n.tr
import app.pocketspectra.sdr.Radio
import kotlinx.coroutines.delay

/**
 * Extras → DX-Cluster: the latest spots (who is heard where), filtered by band and mode; a tap
 * tunes the radio. Read only and off until switched on: then fetched while this page is open
 * (and while the DX spots layer is shown), every two minutes.
 */
@Composable
fun DxClusterScreen(onPicked: () -> Unit) {
    var on by rememberSaveable { mutableStateOf(Radio.prefs.dxOnline) }
    val spots by DxSpots.spots.collectAsState()
    val status by DxSpots.status.collectAsState()
    val layers by BandLayerState.on.collectAsState()
    var band by rememberSaveable { mutableStateOf<String?>(null) }
    var mode by rememberSaveable { mutableStateOf<DxMode?>(null) }
    var now by remember { mutableLongStateOf(System.currentTimeMillis()) }
    LaunchedEffect(on) {
        while (on) {
            DxSpots.refreshIfDue()
            now = System.currentTimeMillis()
            delay(10_000)
        }
    }
    val bands = DX_BAND_ORDER.filter { b -> spots.any { it.band == b } }
    val shown = spots.filter { (band == null || it.band == band) && (mode == null || it.mode == mode) }
    LazyColumn(
        Modifier.fillMaxSize(),
        contentPadding = PaddingValues(start = 16.dp, end = 16.dp, top = 8.dp, bottom = 24.dp),
        verticalArrangement = Arrangement.spacedBy(6.dp),
    ) {
        item {
            Text(
                tr("Spots aus dem DX-Cluster: wer gerade auf welcher Frequenz gehört wird, gemeldet von Funkamateuren weltweit. Nur lesen: die App meldet sich nirgends an und sendet nichts außer dem Abruf selbst (dabei sieht der Server deine IP-Adresse)."),
                color = TextDim, fontSize = Type.Caption,
            )
            SwitchRow(
                tr("Spots abrufen"),
                tr("Von dxsummit.fi, alle 2 Minuten, solange diese Seite oder die Ebene „DX-Spots“ zu sehen ist"),
                on,
            ) { v ->
                on = v
                Radio.prefs.dxOnline = v
                if (!v) DxSpots.clear()
            }
            if (on) SwitchRow(
                tr("Im Spektrum zeigen"),
                tr("Ebene „DX-Spots“: Rufzeichen an der Frequenz"),
                BandLayer.DX_SPOTS in layers,
            ) { v -> BandLayerState.set(BandLayer.DX_SPOTS, v) }
            if (on) {
                Text(statusText(status, spots.size), color = if (status is DxSpots.Status.Failed) Warn else TextDim, fontSize = Type.Caption, modifier = Modifier.padding(top = 4.dp))
                ScrollRow(Modifier.padding(top = 8.dp), horizontalArrangement = Arrangement.spacedBy(6.dp)) {
                    FilterChip(selected = band == null, modifier = Modifier.keepVisible(band == null), onClick = { band = null }, label = { Text(tr("Alle"), maxLines = 1, softWrap = false) })
                    bands.forEach { b -> FilterChip(selected = band == b, modifier = Modifier.keepVisible(band == b), onClick = { band = if (band == b) null else b }, label = { Text(b, maxLines = 1, softWrap = false) }) }
                }
                ScrollRow(Modifier.padding(bottom = 4.dp), horizontalArrangement = Arrangement.spacedBy(6.dp)) {
                    FilterChip(selected = mode == null, modifier = Modifier.keepVisible(mode == null), onClick = { mode = null }, label = { Text(tr("Alle Betriebsarten"), maxLines = 1, softWrap = false) })
                    DxMode.entries.forEach { m -> FilterChip(selected = mode == m, modifier = Modifier.keepVisible(mode == m), onClick = { mode = if (mode == m) null else m }, label = { Text(m.label, maxLines = 1, softWrap = false) }) }
                }
            }
        }
        if (on) items(shown, key = { it.id }) { s ->
            SpotRow(s, now) {
                Radio.applyPreset(s.hz, s.demod, s.demod.defaultStep, s.demod.defaultBandwidth)
                onPicked()
            }
        }
        item {
            Text(
                tr("Daten: DX Summit (dxsummit.fi, OH8X). Antippen stellt Frequenz und Modulation im Radio ein; auf Kurzwelle braucht es einen KW-fähigen Stick."),
                color = TextDim, fontSize = Type.Hint, modifier = Modifier.padding(top = 8.dp),
            )
        }
    }
}

private fun statusText(s: DxSpots.Status, n: Int): String = when (s) {
    DxSpots.Status.Idle -> tr("Noch nicht abgerufen")
    DxSpots.Status.Loading -> tr("Wird abgerufen …")
    is DxSpots.Status.Ok -> tr("{0} Spots der letzten Stunde, abgerufen {1}", n, clock(s.atMs))
    is DxSpots.Status.Failed -> tr("Abruf um {0} fehlgeschlagen ({1}); neuer Versuch später", clock(s.atMs), s.reason)
}

private fun clock(ms: Long): String = java.text.DateFormat.getTimeInstance(java.text.DateFormat.SHORT, app.pocketspectra.i18n.I18n.locale).format(java.util.Date(ms))

@Composable
private fun SpotRow(s: DxSpot, now: Long, onClick: () -> Unit) {
    FrequencySurface(s.hz, onClick = onClick, color = Surface2, shape = RoundedCornerShape(Corner.M), modifier = Modifier.fillMaxWidth()) {
        Row(Modifier.padding(horizontal = 12.dp, vertical = 8.dp), verticalAlignment = Alignment.CenterVertically) {
            Column(Modifier.weight(1f)) {
                Row(verticalAlignment = Alignment.CenterVertically) {
                    Text(s.dx, fontWeight = FontWeight.SemiBold, fontSize = Type.Lead, fontFamily = FontFamily.Monospace)
                    if (s.country.isNotEmpty()) Text("  " + s.country, color = TextDim, fontSize = Type.Caption, maxLines = 1, overflow = TextOverflow.Ellipsis)
                }
                Text(formatFreq(s.hz) + (s.band?.let { " · $it" } ?: ""), color = TextDim, fontSize = Type.Caption)
                val minutes = ((now - s.timeMs) / 60_000).coerceAtLeast(0)
                Text(
                    listOfNotNull(s.info.takeIf { it.isNotEmpty() }, tr("von {0}, vor {1} min", s.spotter, minutes)).joinToString(" · "),
                    color = TextDim, fontSize = Type.Hint, maxLines = 2, overflow = TextOverflow.Ellipsis,
                )
            }
            Badge(s.mode.label, badgeColor(app.pocketspectra.data.MarkKind.DX.color, bg = Surface2))
        }
    }
}
