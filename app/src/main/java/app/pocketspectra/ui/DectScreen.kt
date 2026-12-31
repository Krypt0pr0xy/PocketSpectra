// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.ui

import androidx.compose.foundation.Canvas
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.Phone
import androidx.compose.material3.Icon
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.collectAsState
import androidx.compose.runtime.getValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import app.pocketspectra.data.formatMhz
import app.pocketspectra.i18n.tr
import app.pocketspectra.sdr.DectCarrier
import app.pocketspectra.sdr.DectRunner
import app.pocketspectra.sdr.DectStats
import app.pocketspectra.sdr.DeviceState
import app.pocketspectra.sdr.Function
import app.pocketspectra.sdr.Radio

/**
 * DECT band occupancy (DectRunner, dect.h): how busy the ten European DECT carriers are, from the
 * energy of their bursts only. Counts only: nothing is demodulated, decoded or recorded, and the
 * view starts nothing else (its code calls only Radio.startDect, Radio.stop and the counters).
 * Only a HackRF One or rad1o reaches 1.9 GHz: without one the entry says so and offers no start.
 */
@Composable
fun DectScreen() {
    val fn by Radio.function.collectAsState()
    val dev by Radio.device.collectAsState()
    val st by Radio.dect.stats.collectAsState()
    val active = fn == Function.DECT
    val possible = (dev as? DeviceState.Connected)?.hackRf == true

    LazyColumn(contentPadding = PaddingValues(16.dp), verticalArrangement = Arrangement.spacedBy(8.dp), modifier = Modifier.fillMaxSize()) {
        item {
            if (possible || active) {
                ScreenHeader(
                    icon = Icons.Default.Phone,
                    title = tr("DECT-Belegung"),
                    description = tr("Zeigt, wie belegt die zehn DECT-Kanäle bei 1880–1900 MHz sind: Pegel und Zeitanteil der Bursts und belegte Slots je 10-ms-Rahmen, aus der Energie allein. Nichts wird demoduliert, dekodiert oder aufgenommen: DECT überträgt private Telefonate."),
                    running = active,
                    startLabel = tr("Empfang starten"),
                    onStart = { Radio.startDect() },
                    onStop = { Radio.stop() },
                    status = if (active) st.bandSlots?.let { tr("DECT · {0} Slots belegt", Math.round(it)) } else null,
                )
            } else {
                Surface(color = Surface1, shape = RoundedCornerShape(Corner.L), modifier = Modifier.fillMaxWidth()) {
                    Column(Modifier.padding(14.dp), verticalArrangement = Arrangement.spacedBy(10.dp)) {
                        Row(verticalAlignment = Alignment.CenterVertically) {
                            Icon(Icons.Default.Phone, null, tint = TextDim)
                            Text(tr("DECT-Belegung"), fontSize = Type.Large, fontWeight = FontWeight.Bold, modifier = Modifier.padding(start = 10.dp))
                        }
                        Text(tr("Nur mit HackRF One oder rad1o: RTL-Sticks empfangen bis 1766 MHz, DECT liegt bei 1880–1900 MHz."), color = TextDim, fontSize = Type.Caption)
                    }
                }
            }
        }
        if (active || st.sweeps > 0) {
            item { BandCard(st) }
            item { CarriersCard(st) }
        }
    }
}

/** The whole band: busy slots per frame now and in the last sweeps. */
@Composable
private fun BandCard(st: DectStats) {
    Surface(color = Surface1, shape = RoundedCornerShape(Corner.L), modifier = Modifier.fillMaxWidth()) {
        Column(Modifier.padding(14.dp), verticalArrangement = Arrangement.spacedBy(6.dp)) {
            NetInfoRow(tr("Belegte Slots je Rahmen"), st.bandSlots?.let { tr("{0} von {1}", fmt1(it), DectRunner.CARRIERS * DectRunner.SLOTS) } ?: "–")
            NetInfoRow(tr("Durchläufe"), "${st.sweeps}")
            if (st.history.size >= 2) {
                Text(tr("Verlauf der letzten Minute"), color = TextDim, fontSize = Type.Caption)
                History(st.history)
            }
        }
    }
}

@Composable
private fun History(h: List<Float>) {
    val top = maxOf(4f, h.maxOrNull() ?: 0f)
    val bar = Accent
    val base = Surface2
    Canvas(Modifier.fillMaxWidth().height(40.dp)) {
        val w = size.width / DectRunner.HISTORY
        drawRect(base, Offset.Zero, size)
        h.forEachIndexed { i, v ->
            val hh = size.height * (v / top).coerceIn(0f, 1f)
            drawRect(bar, Offset(i * w + 1f, size.height - hh), Size(maxOf(1f, w - 2f), hh))
        }
    }
}

/** One row per carrier: share of time busy (bar), slots per frame, level of the bursts. */
@Composable
private fun CarriersCard(st: DectStats) {
    Surface(color = Surface1, shape = RoundedCornerShape(Corner.L), modifier = Modifier.fillMaxWidth()) {
        Column(Modifier.padding(14.dp), verticalArrangement = Arrangement.spacedBy(6.dp)) {
            Text(tr("Je Kanal: Zeitanteil belegt · Slots je Rahmen (von 24) · Pegel der Bursts"), color = TextDim, fontSize = Type.Caption)
            st.carriers.forEach { CarrierRow(it) }
            Text(tr("Gezählt wird Energie über dem Rauschboden. Die App stimmt die fünf Fenster aus je zwei Kanälen reihum ab, je 0,25 s; jeder Wert gilt für das letzte Fenster seines Kanals."), color = TextDim, fontSize = Type.Hint)
        }
    }
}

@Composable
private fun CarrierRow(c: DectCarrier) {
    // the bar below the text: the same length for every carrier
    Column(Modifier.fillMaxWidth(), verticalArrangement = Arrangement.spacedBy(4.dp)) {
        Row(verticalAlignment = Alignment.CenterVertically) {
            Column(Modifier.weight(1f)) {
                Text(tr("Kanal {0}", c.index), fontSize = Type.Body, fontWeight = FontWeight.SemiBold)
                Text(formatMhz(c.hz, 3), color = TextDim, fontSize = Type.Hint)
            }
            Text(
                if (c.slotsPerFrame == null) "–"
                else "${Math.round(100 * (c.busyShare ?: 0f))} % · ${fmt1(c.slotsPerFrame)} · " + (c.levelDbfs?.let { "${Math.round(it)} dBFS" } ?: "–"),
                fontSize = Type.Body,
            )
        }
        ShareBar(c.busyShare ?: 0f)
    }
}

@Composable
private fun ShareBar(share: Float) {
    val bar = Accent
    val base = Surface2
    Canvas(Modifier.fillMaxWidth().height(10.dp)) {
        drawRect(base, Offset.Zero, size)
        drawRect(bar, Offset.Zero, Size(size.width * share.coerceIn(0f, 1f), size.height))
    }
}

/**
 * Above the view, in place of a spectrum: the ten carriers as bars, the height their share of time
 * busy in their last window, from 1881.792 MHz (carrier 9) on the left to 1897.344 MHz (carrier 0).
 */
@Composable
fun DectBandBars() {
    val st by Radio.dect.stats.collectAsState()
    val bar = Accent
    val base = Surface2
    Column(Modifier.fillMaxWidth()) {
        Canvas(Modifier.fillMaxWidth().height(90.dp)) {
            drawRect(base, Offset.Zero, size)
            val w = size.width / DectRunner.CARRIERS
            for (k in 0 until DectRunner.CARRIERS) {
                val c = st.carriers[DectRunner.CARRIERS - 1 - k]  // low frequencies on the left
                val hh = size.height * (c.busyShare ?: 0f).coerceIn(0f, 1f)
                drawRect(bar, Offset(k * w + w * 0.15f, size.height - hh), Size(w * 0.7f, hh))
            }
        }
        Row(Modifier.fillMaxWidth()) {
            for (k in 0 until DectRunner.CARRIERS) Text("${DectRunner.CARRIERS - 1 - k}", color = TextDim, fontSize = Type.Hint, modifier = Modifier.weight(1f), textAlign = androidx.compose.ui.text.style.TextAlign.Center)
        }
    }
}

private fun fmt1(v: Float) = String.format(app.pocketspectra.i18n.I18n.locale, "%.1f", v)
