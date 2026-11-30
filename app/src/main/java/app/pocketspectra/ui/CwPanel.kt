// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.ui

import app.pocketspectra.i18n.tr

import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.DeleteSweep
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.Surface
import androidx.compose.material3.Switch
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.collectAsState
import androidx.compose.runtime.getValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import app.pocketspectra.sdr.Radio

/**
 * Morse decoder of the CW mode: switch, speed, clear button and the decoded text, which scrolls
 * with the newest characters at the bottom. [overlay]: on the large spectrum (landscape), where
 * the switch sits in the control column.
 */
@Composable
fun CwPanel(modifier: Modifier = Modifier, overlay: Boolean = false) {
    val cw by Radio.cw.collectAsState()
    Surface(
        color = if (overlay) Bg.copy(alpha = 0.72f) else Surface1,
        shape = RoundedCornerShape(if (overlay) Corner.S else Corner.L),
        modifier = modifier.fillMaxWidth(),
    ) {
        Column(Modifier.padding(start = 12.dp, end = if (overlay) 4.dp else 12.dp, top = 2.dp, bottom = if (cw.on) 10.dp else 2.dp)) {
            Row(verticalAlignment = Alignment.CenterVertically) {
                Text(
                    tr("Morse-Decoder"), fontWeight = FontWeight.SemiBold, fontSize = if (overlay) Type.Caption else Type.Body,
                    maxLines = 1, overflow = TextOverflow.Ellipsis, modifier = Modifier.weight(1f),
                )
                if (cw.on && cw.wpm > 0) Text(tr("{0} WPM", cw.wpm), color = TextDim, fontSize = Type.Caption, maxLines = 1)
                IconButton(onClick = { Radio.clearCwText() }, enabled = cw.text.isNotEmpty(), modifier = Modifier.size(if (overlay) 36.dp else 48.dp)) {
                    Icon(Icons.Default.DeleteSweep, tr("Text löschen"), tint = if (cw.text.isNotEmpty()) TextDim else TextDim.copy(alpha = 0.3f))
                }
                if (!overlay) Switch(checked = cw.on, onCheckedChange = { Radio.setCwDecode(it) })
            }
            if (cw.on) {
                val scroll = rememberScrollState()
                LaunchedEffect(cw.text, scroll.maxValue) { scroll.scrollTo(scroll.maxValue) }
                Box(Modifier.fillMaxWidth().heightIn(max = if (overlay) 60.dp else 104.dp).verticalScroll(scroll)) {
                    if (cw.text.isEmpty()) {
                        Text(tr("Wartet auf Morsezeichen. Den Sender auf 100 Hz genau einstellen."), color = TextDim, fontSize = Type.Caption)
                    } else {
                        Text(cw.text, fontFamily = FontFamily.Monospace, fontSize = Type.Body)
                    }
                }
            }
        }
    }
}
