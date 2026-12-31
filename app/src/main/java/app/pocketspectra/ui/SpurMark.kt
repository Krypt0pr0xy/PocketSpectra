// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.ui

import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.Close
import androidx.compose.material.icons.filled.FilterAlt
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.unit.dp
import app.pocketspectra.i18n.I18n
import app.pocketspectra.i18n.N
import app.pocketspectra.i18n.tr
import app.pocketspectra.i18n.trCount
import app.pocketspectra.sdr.Radio
import app.pocketspectra.sdr.RetuneResult
import app.pocketspectra.sdr.RetuneVerdict
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch

private fun mhz(hz: Double) = String.format(I18n.locale, "%.4f", hz / 1e6)
private fun khz(hz: Double) = String.format(I18n.locale, "%.1f", hz / 1e3)

/**
 * Button over the spectrum: marks the strongest narrow interference line in the receive channel of
 * [freqHz] and removes it from now on in every mode, also inside the channel (Radio.markSpur; the
 * switch of the automatic search is not touched). In AM, FM and the modes decoded from FM the
 * engine never takes the station's carrier: the strongest line in the channel, wherever it lies, or
 * a line at the tuned frequency (code 6; such a line is marked in CW or USB). The result is shown in a
 * dialog, with "Undo" (removes the mark again) when a line was added, and, in the radio, a retune
 * check of the line found (Radio.checkLine: on the air or made by the receiver?). [channelHz]:
 * channel width, limits the search outside the analog receiver.
 */
@Composable
fun MarkSpurButton(freqHz: Long, channelHz: Int, modifier: Modifier = Modifier) {
    var result by remember { mutableStateOf<Radio.SpurMarkResult?>(null) }
    Surface(
        onClick = { result = Radio.markSpur(freqHz, (channelHz / 2).coerceIn(3000, 15000)) },
        color = Bg.copy(alpha = 0.85f),
        shape = RoundedCornerShape(Corner.S),
        modifier = modifier,
    ) {
        Row(Modifier.padding(horizontal = 8.dp, vertical = 4.dp), verticalAlignment = Alignment.CenterVertically) {
            Icon(Icons.Default.FilterAlt, null, Modifier.size(16.dp), tint = TextDim)
            Text(" " + tr("Störung"), fontSize = Type.Caption, color = TextDim, maxLines = 1, overflow = androidx.compose.ui.text.style.TextOverflow.Ellipsis)
        }
    }
    val r = result ?: return
    val close = { result = null }
    val (title, text) = when (r.code) {
        0 -> tr("Störsignal wird gefiltert") to
            tr("Bei {0} MHz: {1} kHz breit, {2} dB über Rauschen. Wird ab jetzt entfernt („FILTER“, gefülltes Dreieck). Bleibt gespeichert; löschen: Einstellungen → Störungen.",
                mhz(r.hz), khz(r.widthHz), r.promDb.toInt())
        1 -> tr("Kein Störsignal gefunden") to
            tr("Keine schmale Linie deutlich über dem Rauschen im Kanal. Störung in den Kanal legen und nochmal versuchen.")
        2 -> tr("Zu breit zum Filtern") to
            tr("Signal bei {0} MHz ist {1} kHz breit: Sender oder breite Störung – ein Filter würde das Nutzsignal treffen.", mhz(r.hz), khz(r.widthHz))
        4 -> tr("Mitte des Sticks") to
            tr("Hier liegt die Gleichspannungsspitze des Sticks selbst; sie wird schon ausgeblendet.")
        5 -> tr("Schon in der Liste") to tr("Dieses Störsignal wird bereits gefiltert.")
        6 -> tr("Träger des Senders") to
            tr("Bei {0} MHz ist die stärkste Linie im Kanal der Träger des Senders – der wird in AM/FM nie markiert. Ist sie selbst die Störung, markiere sie in CW (genau drauf) oder USB (ca. 1 kHz darunter).", mhz(r.hz))
        else -> tr("Noch kein Spektrum") to tr("Starte den Empfang und warte eine Sekunde, dann nochmal.")
    }
    // a narrow line was found (marked now, marked before, or the station's carrier): it can be checked by retuning
    val checkable = r.code in listOf(0, 5, 6) && r.hz > 0 && Radio.lineCheckPossible()
    var check by remember(r) { mutableStateOf<RetuneResult?>(null) }
    var checking by remember(r) { mutableStateOf(false) }
    val scope = rememberCoroutineScope()
    AlertDialog(
        onDismissRequest = close,
        title = { Text(title) },
        text = {
            Column {
                Text(text)
                if (checking || check != null) {
                    Spacer(Modifier.height(8.dp))
                    Text(tr("Umstimm-Prüfung"), fontSize = Type.Label)
                    Text(check?.let { retuneText(it) } ?: tr("Prüft: der Stick wird kurz um etwa die halbe Bandbreite verstimmt …"), color = TextDim, fontSize = Type.Caption)
                }
            }
        },
        confirmButton = {
            Row {
                if (checkable && check == null) TextButton(
                    onClick = { checking = true; scope.launch { try { check = Radio.checkLine(r.hz) } finally { checking = false } } },
                    enabled = !checking,
                ) { Text(tr("Umstimmen und prüfen")) }
                TextButton(onClick = close) { Text("OK") }
            }
        },
        dismissButton = if (r.ok) ({ TextButton(onClick = { Radio.undoSpurMark(r); close() }) { Text(tr("Rückgängig")) } }) else null,
    )
}

/** What a retune check ([Radio.checkLine]) found, for the dialog. */
private fun retuneText(c: RetuneResult): String = when (c.verdict) {
    RetuneVerdict.STAYS -> tr("Bleibt bei {0} MHz, als der Stick um {1} kHz verstimmt wurde ({2} dB, vorher {3} dB): kein Spiegel und keine Linie, die mit der Mitte des Sticks wandert. Ein Signal von außen, eine Störung aus der Nähe (Netzteil, Ladegerät, Uhr) oder ein Mischprodukt starker Sender.",
        mhz(c.lineHz), kotlin.math.abs(c.shiftHz / 1000).toString(), (c.secondLevelDb ?: 0f).toInt(), c.levelDb.toInt())
    RetuneVerdict.MOVED -> tr("Wandert mit der Mitte des Sticks: eine Linie des Empfängers selbst, kein Signal.")
    RetuneVerdict.GONE, RetuneVerdict.RATE -> tr("Nach dem Umstimmen weg, zurück wieder da: entsteht im Empfänger (Spiegelbild, Übersteuerung oder Mischprodukt), kein Signal.")
    RetuneVerdict.LEVEL -> tr("Bleibt bei {0} MHz, aber mit {1} dB statt {2} dB: nicht eindeutig (eine Übersteuerung ändert ihren Pegel beim Umstimmen).",
        mhz(c.lineHz), (c.secondLevelDb ?: 0f).toInt(), c.levelDb.toInt())
    RetuneVerdict.ENDED -> tr("Nach dem Umstimmen weg und zurück auch: das Signal hat aufgehört. Nochmal prüfen, wenn es wieder da ist.")
    RetuneVerdict.BURSTY -> tr("Kommt und geht: das lässt sich durch Umstimmen nicht beurteilen.")
    RetuneVerdict.NO_LINE -> tr("Keine Linie mindestens 10 dB über dem Rauschen bei {0} MHz.", mhz(c.lineHz))
    RetuneVerdict.NOT_MEASURED -> tr("Nicht gemessen: nur im Radio mit dem Stick (keine Wiedergabe, keine Aufnahme, kein Suchlauf), ab 1 MS/s und über 24 MHz.")
}

/** How the spectrum marks an interference line (Spectrum.kt); not by colour alone. */
enum class SpurShape {
    /** filled triangle: removed from the signal now (hidden in the waterfall) */
    REMOVED,
    /** outlined diamond: marked by hand but not removed now (on the station's carrier, a notch
     *  that cannot hold it, more than four in the channel); it stays visible and audible */
    MARKED_KEPT,
    /** outlined triangle with a dashed line: found automatically, only reported */
    FOUND,
}

/** Filled only while the engine says the line is being removed ([Radio.SpurLine.filtered]). */
fun spurShape(l: Radio.SpurLine): SpurShape = when {
    l.filtered -> SpurShape.REMOVED
    l.manual -> SpurShape.MARKED_KEPT
    else -> SpurShape.FOUND
}

/** Settings: the lines marked by hand, each with a delete button. */
@Composable
fun ManualSpurList() {
    var list by remember { mutableStateOf(Radio.manualSpurs()) }
    if (list.isEmpty()) {
        Text(tr("Eigene Störsignale: keine. Störung in den Kanal legen und „Störung“ tippen."), color = TextDim, fontSize = Type.Caption)
        return
    }
    Column(Modifier.fillMaxWidth()) {
        Text(tr("Eigene Störsignale"), fontSize = Type.Label)
        list.forEach { (hz, w) ->
            Row(verticalAlignment = Alignment.CenterVertically, modifier = Modifier.fillMaxWidth()) {
                Text(tr("{0} MHz · {1} kHz breit", mhz(hz), khz(w.toDouble())), color = TextDim, fontSize = Type.Caption, modifier = Modifier.weight(1f))
                IconButton(onClick = { Radio.removeManualSpur(hz); list = Radio.manualSpurs() }) {
                    Icon(Icons.Default.Close, tr("Störsignal {0} MHz löschen", mhz(hz)), tint = TextDim)
                }
            }
        }
    }
}

/**
 * "FILTER n" beside SQUELCH and AFC while interference lines are removed in the receive channel
 * of [freqHz] (only lines marked by hand are removed there, whatever the switch of the automatic
 * search says); a tap shows them, with the marks to delete: deleting a mark is what stops it.
 */
@Composable
fun SpurFilterBadge(freqHz: Long, bandwidth: Int, active: Boolean) {
    if (!active) return
    var n by remember { mutableStateOf(0) }
    LaunchedEffect(freqHz, bandwidth) {
        while (true) {
            n = Radio.spursInChannel(freqHz, bandwidth)
            delay(1000)
        }
    }
    if (n == 0) return
    var open by remember { mutableStateOf(false) }
    Box(Modifier.clip(RoundedCornerShape(Corner.S)).clickable { open = true }.semantics { contentDescription = tr("Störungen") }) {
        Badge("FILTER $n", Warn)
    }
    if (!open) return
    val close = { open = false }
    AlertDialog(
        onDismissRequest = close,
        title = { Text(tr("Störungen")) },
        text = {
            Column {
                Text(trCount(n, N("{0} von Hand markierte Störlinie wird im Empfangskanal entfernt."), N("{0} von Hand markierte Störlinien werden im Empfangskanal entfernt."), n))
                Spacer(Modifier.height(8.dp))
                Text(tr("Automatisch gefundene Linien bleiben im Empfangskanal. Markierte wieder hören: ✕."), color = TextDim, fontSize = Type.Caption)
                Spacer(Modifier.height(8.dp))
                ManualSpurList()
            }
        },
        confirmButton = { TextButton(onClick = close) { Text("OK") } },
    )
}

