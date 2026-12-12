// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.ui

import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.CenterFocusStrong
import androidx.compose.material.icons.filled.Panorama
import androidx.compose.material3.Icon
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.collectAsState
import androidx.compose.runtime.getValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.unit.dp
import app.pocketspectra.i18n.tr
import app.pocketspectra.sdr.Radio

/**
 * Zoom of the spectrum in "Fokus" ([Radio.focus]): the channel ([channelHz]) and half a channel on
 * each side, at least 25 kHz, out of [spanHz]. The app tells the tuner filter this part of the band
 * (Radio.spectrumShown), so the filter closes around the signal.
 */
fun focusZoom(spanHz: Int, channelHz: Int): Float =
    (spanHz / maxOf(channelHz * 2f, 25_000f)).coerceIn(1f, MAX_ZOOM)

/**
 * The button over the spectrum of every demodulator: "Spektrum" shows the whole band the stick
 * takes, "Fokus" only the tuned signal, with the stick's input and tuner filter narrowed to it.
 */
@Composable
fun FocusChip(modifier: Modifier = Modifier) {
    val on by Radio.focus.collectAsState()
    val label = if (on) tr("Fokus") else tr("Spektrum")
    Surface(
        onClick = { Radio.setFocus(!on) },
        color = if (on) AccentDim else Bg.copy(alpha = 0.7f),
        shape = RoundedCornerShape(Corner.S),
        modifier = modifier.semantics {
            contentDescription = if (on) tr("Fokus an: nur das eingestellte Signal. Antippen zeigt das ganze Spektrum.")
            else tr("Ganzes Spektrum. Antippen stellt auf das Signal scharf und filtert im Tuner.")
        },
    ) {
        Row(Modifier.padding(horizontal = 8.dp, vertical = 4.dp), verticalAlignment = Alignment.CenterVertically) {
            Icon(
                if (on) Icons.Default.CenterFocusStrong else Icons.Default.Panorama, null, Modifier.size(16.dp),
                tint = if (on) TextMain else TextDim,
            )
            Text(" $label", fontSize = Type.Caption, color = if (on) TextMain else TextDim)
        }
    }
}
