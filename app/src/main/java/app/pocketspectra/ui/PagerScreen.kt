// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.ui

import app.pocketspectra.i18n.tr

import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ExperimentalLayoutApi
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.lazy.itemsIndexed
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material.icons.filled.Notifications
import androidx.compose.material3.AssistChip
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
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.Modifier
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.unit.dp
import app.pocketspectra.data.formatMhz
import app.pocketspectra.sdr.Function
import app.pocketspectra.sdr.PagerMessage
import app.pocketspectra.sdr.Radio
import java.text.SimpleDateFormat
import java.util.Date
import java.util.Locale

/** A known pager network with its frequency. */
/** A known paging channel: name, who uses it / where, frequency, protocol. */
private data class PagerPreset(val name: String, val hint: String, val freq: Long, val protocol: String)

/**
 * Known public paging channels. Only nationwide fixed frequencies: fire brigade and rescue
 * alerting (BOS) differs from region to region, those frequencies are typed in above.
 */
private val PAGER_PRESETS get() = listOf(
    PagerPreset("DAPNET", tr("Amateurfunk-Funkruf · DE, AT, CH"), 439_987_500, "POCSAG 1200"),
    PagerPreset(tr("e*Message 1"), tr("Funkruf Deutschland (früher Cityruf)"), 465_970_000, "POCSAG"),
    PagerPreset(tr("e*Message 2"), tr("Funkruf Deutschland"), 466_075_000, "POCSAG"),
    PagerPreset(tr("e*Message 3"), tr("Funkruf Deutschland"), 466_230_000, "POCSAG"),
    PagerPreset("P2000", tr("Rettungsdienste Niederlande"), 169_650_000, "FLEX"),
    // regional paging networks (CH): F1–F5
    PagerPreset("F1", tr("Funkruf"), 147_400_000, "POCSAG 512/1200"),
    PagerPreset("F2", tr("Funkruf"), 147_375_000, "POCSAG 1200"),
    PagerPreset("F3", tr("Funkruf · u. a. Sicherheitsdienste"), 147_325_000, "POCSAG 1200"),
    PagerPreset("F4", tr("Funkruf"), 147_300_000, "POCSAG 1200"),
    PagerPreset("F5", tr("Funkruf · u. a. TELEPAGE Security"), 169_700_000, "POCSAG 1200"),
)

/** Pager sub-screen: frequency presets, listen switch, list of received messages. */
@OptIn(ExperimentalLayoutApi::class)
@Composable
fun PagerScreen() {
    val inFrame = LocalDigitalFrame.current  // the digital frame shows frequency and spectrum
    val fn by Radio.function.collectAsState()
    val freq by Radio.pagerFreq.collectAsState()
    val listen by Radio.pagerListen.collectAsState()
    val msgs by Radio.pager.messages.collectAsState()
    val error by Radio.pager.error.collectAsState()
    val sig by Radio.signal.collectAsState()
    val active = fn == Function.PAGER
    var keypad by rememberSaveable { mutableStateOf(false) }
    var filter by rememberSaveable { mutableStateOf(false) }  // only text messages
    val shown = if (filter) msgs.filter { it.text.isNotBlank() } else msgs
    val keys = uniqueKeys(shown) { "${it.time}-${it.address}-${it.text.hashCode()}" }

    LazyColumn(contentPadding = PaddingValues(16.dp), verticalArrangement = Arrangement.spacedBy(8.dp)) {
        item {
            ScreenHeader(
                icon = androidx.compose.material.icons.Icons.Default.Notifications,
                title = tr("Pager"),
                description = tr("Funkrufe nach POCSAG (512/1200/2400 Baud) und FLEX, mit deutschem Zeichensatz."),
                running = active,
                startLabel = tr("Dekodieren"),
                onStart = { Radio.startPager() },
                onStop = { Radio.stop() },
                status = if (active) String.format(app.pocketspectra.i18n.I18n.locale, tr("Signal %.0f dB · %d Funkrufe"), sig.db, msgs.size) else null,
                trailing = { ListenSwitch(listen) { Radio.setPagerListen(it) } },
            ) {
                FrequencyField(formatMhz(freq, 4)) { keypad = true }
            }
        }
        error?.let { item { Text(it, color = Bad) } }
        if (!inFrame) item { PagerSpectrum() }
        item { SectionTitle(tr("Bekannte Kanäle")) }
        items(PAGER_PRESETS, key = { "preset-${it.freq}" }) { p ->
            val sel = freq == p.freq
            Surface(
                onClick = { Radio.setPagerFreq(p.freq) },
                color = if (sel) Selected else Surface1, border = selectedBorder(sel),
                shape = RoundedCornerShape(Corner.M), modifier = Modifier.fillMaxWidth(),
            ) {
                Row(Modifier.padding(horizontal = 12.dp, vertical = 8.dp), verticalAlignment = Alignment.CenterVertically) {
                    Column(Modifier.weight(1f)) {
                        Text(p.name, fontWeight = FontWeight.SemiBold)
                        Text("${p.hint} · ${p.protocol}", color = TextDim, fontSize = Type.Caption)
                    }
                    Text(formatMhz(p.freq, 4), fontSize = Type.Label, color = if (sel) Accent else TextMain, maxLines = 1, softWrap = false)
                }
            }
        }
        item {
            Text(
                tr("Andere Kanäle (z. B. Feuerwehr-Alarmierung) oben eintippen."),
                color = TextDim, fontSize = Type.Hint,
            )
        }
        item {
            Row(verticalAlignment = Alignment.CenterVertically, modifier = Modifier.fillMaxWidth()) {
                SectionTitle(tr("Nachrichten ({0})", shown.size), Modifier.weight(1f))
                AssistChip(onClick = { filter = !filter }, label = { Text(if (filter) tr("Nur Text") else tr("Alle")) })
                if (msgs.isNotEmpty()) TextButton(onClick = { Radio.pager.clear() }) { Text(tr("Löschen")) }
            }
        }
        if (shown.isEmpty()) {
            item {
                Text(
                    if (active) tr("Warte auf Funkrufe …") else tr("Starte die Dekodierung, um Funkrufe zu empfangen."),
                    color = TextDim,
                    fontSize = Type.Body,
                )
            }
        }
        itemsIndexed(shown, key = { i, _ -> keys[i] }) { _, m -> MessageCard(m) }
        item {
            Text(
                tr("Hinweis: Fremde Nachrichten abzuhören, zu lesen oder weiterzugeben ist in vielen Ländern verboten, in Deutschland strafbar (§ 5, § 27 TDDDG). Nachrichten bleiben nur auf diesem Gerät. Mehr: Einstellungen → Über."),
                color = TextDim,
                fontSize = Type.Hint,
                modifier = Modifier.padding(top = 12.dp),
            )
        }
    }

    if (keypad) {
        FrequencyKeypadDialog(freq, onDismiss = { keypad = false }) {
            keypad = false
            Radio.setPagerFreq(it)
        }
    }
}

/** One page: time, protocol, address (RIC), function and text. */
@Composable
private fun MessageCard(m: PagerMessage) {
    Surface(color = Surface1, shape = RoundedCornerShape(Corner.M), modifier = Modifier.fillMaxWidth()) {
        Column(Modifier.padding(12.dp)) {
            Row(verticalAlignment = Alignment.CenterVertically) {
                Badge(m.protocol, Accent)
                Text(
                    "  RIC ${m.address}" + (m.function?.let { " · F$it" } ?: ""),
                    fontFamily = FontFamily.Monospace,
                    fontSize = Type.Label,
                    maxLines = 1,
                    softWrap = false,
                    overflow = androidx.compose.ui.text.style.TextOverflow.Ellipsis,
                    modifier = Modifier.weight(1f),
                )
                Text(SimpleDateFormat("dd.MM. HH:mm", app.pocketspectra.i18n.I18n.locale).format(Date(m.time)), color = TextDim, fontSize = Type.Hint, maxLines = 1)
            }
            if (m.text.isNotBlank()) {
                Text(m.text, fontSize = Type.Lead, modifier = Modifier.padding(top = 6.dp))
            } else {
                Text(m.type, color = TextDim, fontSize = Type.Caption, modifier = Modifier.padding(top = 4.dp))
            }
        }
    }
}

/** The pager channel in the stick's band; a tap or drag tunes. */
@Composable
fun PagerSpectrum() {
    val fn by Radio.function.collectAsState()
    val freq by Radio.pagerFreq.collectAsState()
    val active = fn == Function.PAGER
            val a = Radio.analog.collectAsState().value
            val focus by Radio.focus.collectAsState()
          androidx.compose.foundation.layout.Box {
            SpectrumWaterfall(
                modifier = Modifier.fillMaxWidth().height(130.dp),
                active = active,
                centerHz = if (active) a.center else freq,
                spanHz = a.sampleRate,
                markerHz = freq,
                markerWidthHz = 12_500,
                zoom = if (focus) focusZoom(a.sampleRate, 12_500) else 8f,
                // a tap within 12.5 kHz of a signal takes the signal's strongest bin; then it goes
                // to 2.5 kHz steps from the tuned frequency (pager channels have no common raster,
                // and a tap on the marker of a 6.25 kHz channel leaves it where it is)
                snapToSignal = true,
                snapHz = 2_500,
                snapFromHz = freq,
                onTap = if (active) ({ f -> Radio.setPagerFreq(f) }) else null,
                onDrag = if (active) ({ d -> Radio.setPagerFreq(Radio.pagerFreq.value + d) }) else null,
            )
            Row(Modifier.align(androidx.compose.ui.Alignment.TopEnd).padding(6.dp), horizontalArrangement = Arrangement.spacedBy(6.dp)) {
                if (active) MarkSpurButton(freq, 12_500)
                FocusChip()
            }
          }
        }
