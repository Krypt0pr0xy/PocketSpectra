// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.ui

import app.pocketspectra.i18n.tr

import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ExperimentalLayoutApi
import androidx.compose.foundation.layout.FlowRow
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.foundation.verticalScroll
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.DeleteSweep
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.FilterChip
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.collectAsState
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.input.KeyboardCapitalization
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import app.pocketspectra.data.formatMhz
import app.pocketspectra.sdr.Radio
import app.pocketspectra.sdr.ToneEntry
import app.pocketspectra.sdr.ToneSystem
import app.pocketspectra.sdr.ToneCallState
import app.pocketspectra.sdr.normalizeToneCall
import app.pocketspectra.sdr.toneCallPossible
import java.text.SimpleDateFormat
import java.util.Date

/** The chosen tone systems, short: "Aus", "DTMF", "DTMF, ZVEI1", "DTMF, ZVEI1 +2". */
fun toneSystemsLabel(s: Set<ToneSystem>): String {
    val names = ToneSystem.entries.filter { it in s }.map { it.label }
    return when {
        names.isEmpty() -> tr("Aus")
        names.size <= 2 -> names.joinToString(", ")
        else -> names.take(2).joinToString(", ") + " +${names.size - 2}"
    }
}

/**
 * Tone signalling of the NFM radio: which systems are decoded (DTMF, five-tone selcall, dual
 * tones; a tap opens the choice) and the decoded sequences, newest first, with time, channel and
 * system. [overlay]: the list on the large spectrum (landscape), the choice is then in the control
 * column ([ToneSystemsChip]).
 */
@Composable
fun ToneSignalsPanel(modifier: Modifier = Modifier, overlay: Boolean = false) {
    val on by Radio.toneSystems.collectAsState()
    val log by Radio.toneSignals.log.collectAsState()
    val error by Radio.toneSignals.error.collectAsState()
    val call by Radio.toneCall.collectAsState()
    val callState by Radio.toneCallState.collectAsState()
    val receiving = Radio.function.collectAsState().value == app.pocketspectra.sdr.Function.RADIO
    var pick by rememberSaveable { mutableStateOf(false) }
    Surface(
        color = if (overlay) Bg.copy(alpha = 0.72f) else Surface1,
        shape = RoundedCornerShape(if (overlay) Corner.S else Corner.L),
        modifier = modifier.fillMaxWidth(),
    ) {
        Column(Modifier.padding(start = 12.dp, end = 4.dp, top = 2.dp, bottom = if (on.isNotEmpty()) 10.dp else 2.dp)) {
            Row(verticalAlignment = Alignment.CenterVertically) {
                Text(
                    tr("Tonsignale"), fontWeight = FontWeight.SemiBold, fontSize = if (overlay) Type.Caption else Type.Body,
                    maxLines = 2, overflow = TextOverflow.Ellipsis, modifier = Modifier.weight(1f),
                )
                if (!overlay) TextButton(onClick = { pick = true }, modifier = Modifier.widthIn(max = 150.dp)) {
                    Text(toneSystemsLabel(on), maxLines = 1, overflow = TextOverflow.Ellipsis)
                }
                IconButton(onClick = { Radio.clearToneLog() }, enabled = log.isNotEmpty(), modifier = Modifier.size(if (overlay) 36.dp else 48.dp)) {
                    Icon(Icons.Default.DeleteSweep, tr("Liste löschen"), tint = if (log.isNotEmpty()) TextDim else TextDim.copy(alpha = 0.3f))
                }
            }
            if (on.isNotEmpty()) {
                error?.let { Text(it, color = Bad, fontSize = Type.Caption) }
                if (call.isNotEmpty() && receiving && callState != ToneCallState.OFF) {
                    // selcall/DTMF squelch: silent until the own call, open for the rest of it; open
                    // when it cannot work (a decoder failed: the error above says which)
                    Text(
                        when (callState) {
                            ToneCallState.OPEN -> tr("Ruf {0} empfangen: Ton offen", call)
                            ToneCallState.NO_MATCH -> tr("Ruf {0} kann mit den gewählten Normen nicht kommen: Ton offen", call)
                            ToneCallState.NO_DECODER -> tr("Ohne laufenden Decoder bleibt der Ton offen.")
                            else -> tr("Ton stumm bis Ruf {0}", call)
                        },
                        color = if (callState == ToneCallState.WAITING) Warn else Good, fontSize = Type.Caption,
                    )
                }
                Box(Modifier.fillMaxWidth().heightIn(max = if (overlay) 72.dp else 132.dp).verticalScroll(rememberScrollState())) {
                    if (log.isEmpty()) {
                        if (receiving && callState == ToneCallState.OFF) Text(tr("Wartet auf Tonfolgen. Der Ton läuft weiter."), color = TextDim, fontSize = Type.Caption)
                    } else {
                        Column(verticalArrangement = Arrangement.spacedBy(2.dp)) { log.forEach { ToneRow(it) } }
                    }
                }
            }
        }
    }
    if (pick) ToneSystemsPicker(onDismiss = { pick = false })
}

/** Control column of the large spectrum: the chosen systems on one chip, a tap opens the choice. */
@Composable
fun ToneSystemsChip() {
    val on by Radio.toneSystems.collectAsState()
    var pick by rememberSaveable { mutableStateOf(false) }
    FilterChip(
        selected = on.isNotEmpty(),
        onClick = { pick = true },
        label = { Text(tr("Tonsignale: {0}", toneSystemsLabel(on)), fontSize = Type.Caption, maxLines = 1, overflow = TextOverflow.Ellipsis) },
    )
    if (pick) ToneSystemsPicker(onDismiss = { pick = false })
}

/** One sequence: time, channel, system, digits (repeat tone expanded); what does not fit goes to the next line (narrow screen, large font). */
@OptIn(ExperimentalLayoutApi::class)
@Composable
private fun ToneRow(e: ToneEntry) {
    FlowRow(horizontalArrangement = Arrangement.spacedBy(6.dp)) {
        Text(
            SimpleDateFormat("HH:mm:ss", app.pocketspectra.i18n.I18n.locale).format(Date(e.time)) + " · " + formatMhz(e.freqHz, 4).removeSuffix(" MHz"),
            color = TextDim, fontSize = Type.Caption, maxLines = 1, softWrap = false,
        )
        Text(e.system.label, color = Accent, fontSize = Type.Caption, fontWeight = FontWeight.SemiBold, maxLines = 1, softWrap = false)
        Text(e.digits, fontFamily = FontFamily.Monospace, fontSize = Type.Label)
    }
}

/** Choice of the tone systems: none (off) or any number of them; the own call that opens the speaker. */
@OptIn(ExperimentalLayoutApi::class)
@Composable
private fun ToneSystemsPicker(onDismiss: () -> Unit) {
    val on by Radio.toneSystems.collectAsState()
    val call by Radio.toneCall.collectAsState()
    var editCall by rememberSaveable { mutableStateOf(false) }
    AlertDialog(
        onDismissRequest = onDismiss,
        containerColor = Surface1,
        title = { Text(tr("Tonsignale")) },
        text = {
            Column(Modifier.verticalScroll(rememberScrollState()), verticalArrangement = Arrangement.spacedBy(8.dp)) {
                FlowRow(horizontalArrangement = Arrangement.spacedBy(6.dp)) {
                    FilterChip(selected = on.isEmpty(), onClick = { Radio.setToneSystems(emptySet()) }, label = { Text(tr("Aus"), maxLines = 1, softWrap = false) })
                    ToneSystem.entries.forEach { s ->
                        FilterChip(
                            selected = s in on,
                            onClick = { Radio.setToneSystems(if (s in on) on - s else on + s) },
                            label = { Text(s.label, maxLines = 1, softWrap = false) },
                        )
                    }
                }
                Text(
                    tr("Liest DTMF, Fünftonfolgen und Doppeltöne neben dem Ton mit, nur bei NFM. Mehrere gleichzeitig sind möglich: ZVEI1, ZVEI2, ZVEI3 und PZVEI haben dieselben Ziffertöne, eine Folge steht dann bei jedem davon. A bis F sind die Sondertöne der Norm (z. B. Wiederholton)."),
                    color = TextDim, fontSize = Type.Hint,
                )
                // selcall/DTMF squelch: the own call in a dialog of its own
                TextButton(onClick = { editCall = true }) {
                    Text(tr("Ton erst bei Ruf") + ": " + call.ifEmpty { tr("Aus") }, maxLines = 1, overflow = TextOverflow.Ellipsis)
                }
            }
        },
        confirmButton = { TextButton(onClick = onDismiss) { Text(tr("Schließen")) } },
    )
    if (editCall) ToneCallEditor(onDismiss = { editCall = false })
}

/** The own selcall address or DTMF code: the speaker stays silent until it is heard; empty = off. */
@Composable
private fun ToneCallEditor(onDismiss: () -> Unit) {
    var draft by rememberSaveable { mutableStateOf(Radio.toneCall.value) }
    val on by Radio.toneSystems.collectAsState()
    // a code none of the chosen systems can decode would never open the speaker: not taken
    val possible = draft.isEmpty() || toneCallPossible(on, draft)
    AlertDialog(
        onDismissRequest = onDismiss,
        containerColor = Surface1,
        title = { Text(tr("Ton erst bei Ruf")) },
        text = {
            Column(verticalArrangement = Arrangement.spacedBy(8.dp)) {
                OutlinedTextField(
                    draft, { draft = normalizeToneCall(it) }, singleLine = true, isError = !possible,
                    keyboardOptions = KeyboardOptions(capitalization = KeyboardCapitalization.Characters),
                )
                if (!possible) Text(tr("Ruf {0} kann mit den gewählten Normen nicht kommen: Ton offen", draft), color = Bad, fontSize = Type.Caption)
                Text(
                    tr("Eigene Adresse (z. B. 12345) oder DTMF-Code: der Ton bleibt stumm, bis diese Folge empfangen wird, und schließt 2 s nach dem Ende des Trägers wieder. Leer: Ton immer an."),
                    color = TextDim, fontSize = Type.Hint,
                )
            }
        },
        confirmButton = { TextButton(onClick = { Radio.setToneCall(draft); onDismiss() }, enabled = possible) { Text(tr("Übernehmen")) } },
        dismissButton = { TextButton(onClick = onDismiss) { Text(tr("Abbrechen")) } },
    )
}
