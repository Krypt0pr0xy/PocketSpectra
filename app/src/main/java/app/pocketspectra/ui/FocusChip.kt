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
import androidx.compose.runtime.mutableFloatStateOf
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.unit.dp
import app.pocketspectra.i18n.tr
import app.pocketspectra.sdr.Radio

/**
 * Zoom of the spectrum in "Fokus" ([Radio.focus]): the channel ([channelHz]) and half a channel on
 * each side, at least 25 kHz, out of [spanHz]. Only the view: the tuner filter follows the function
 * and the input rate (Radio.setFocus), never the zoom.
 */
fun focusZoom(spanHz: Int, channelHz: Int): Float =
    (spanHz / maxOf(channelHz * 2f, 25_000f)).coerceIn(1f, MAX_ZOOM)

/**
 * Pinch zoom for a spectrum that opens at a zoom of its own ([base], e.g. 240 kHz around the
 * channel) and has no zoom button: the zoom to show and the `onZoom` for [SpectrumWaterfall].
 * What two fingers changed is kept as a factor on [base], so the view follows when the base
 * changes (the channel search at another input rate). Kept across a rotation; a new [key]
 * (another decoder) starts at [base] again.
 */
@Composable
fun rememberPinchZoom(base: Float, key: Any? = null): Pair<Float, (Float) -> Unit> {
    var factor by rememberSaveable(key) { mutableFloatStateOf(1f) }
    return pinchedZoom(base, factor) to { z -> factor = pinchFactor(base, z) }
}

/** The zoom shown for a spectrum whose own zoom is [base], pinched by [factor]. */
internal fun pinchedZoom(base: Float, factor: Float): Float = (base.coerceIn(1f, MAX_ZOOM) * factor).coerceIn(1f, MAX_ZOOM)

/** The factor on [base] that shows [zoom] (what the pinch asked for). */
internal fun pinchFactor(base: Float, zoom: Float): Float = zoom / base.coerceIn(1f, MAX_ZOOM)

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
        color = if (on) AccentDim else Bg.copy(alpha = 0.85f),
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
            Text(" $label", fontSize = Type.Caption, color = if (on) TextMain else TextDim, maxLines = 1, softWrap = false)
        }
    }
}
