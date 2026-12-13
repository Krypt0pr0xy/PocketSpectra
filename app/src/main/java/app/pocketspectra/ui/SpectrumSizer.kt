// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.ui

import app.pocketspectra.i18n.tr

import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.gestures.Orientation
import androidx.compose.foundation.gestures.draggable
import androidx.compose.foundation.gestures.rememberDraggableState
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.ExpandMore
import androidx.compose.material3.Icon
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.CompositionLocalProvider
import androidx.compose.runtime.compositionLocalOf
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableFloatStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalConfiguration
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.dp
import app.pocketspectra.sdr.Radio

/** Height of the spectrum chosen with [SpectrumSizer]; null = the caller's own. */
val LocalSpectrumHeight = compositionLocalOf<Dp?> { null }

/** Below this the spectrum closes when the finger lifts. */
private const val MIN_DP = 50f

/** Height a tap opens to when there is no open height to go back to (the decoders' default). */
internal const val OPEN_DP = 120

/**
 * Height a tap on the closed handle opens to: the stored height when it is a usable one, else
 * [defaultDp], or [OPEN_DP] when that is closed too (ADS-B starts closed).
 */
internal fun reopenDp(storedDp: Float, defaultDp: Int): Float = when {
    storedDp >= MIN_DP -> storedDp
    defaultDp >= MIN_DP -> defaultDp.toFloat()
    else -> OPEN_DP.toFloat()
}

/**
 * A spectrum whose height the user sets per screen ([key]): drag the handle below it, a tap on
 * the handle closes it or opens it again. Closed, only the handle with [closedLabel] remains
 * (and [header] is left out too, so a map or list gets the room). Stored in the settings.
 */
@Composable
fun SpectrumSizer(key: String, defaultDp: Int, closedLabel: String? = null, header: (@Composable () -> Unit)? = null, content: @Composable () -> Unit) {
    val maxDp = LocalConfiguration.current.screenHeightDp * 0.75f
    var h by remember(key) { mutableFloatStateOf(Radio.prefs.spectrumHeight(key)?.toFloat() ?: defaultDp.toFloat()) }
    var lastOpen by remember(key) { mutableFloatStateOf(reopenDp(h, defaultDp)) }
    val density = LocalDensity.current
    val open = h > 0f
    Column(Modifier.fillMaxWidth()) {
        if (open) {
            header?.invoke()
            CompositionLocalProvider(LocalSpectrumHeight provides h.coerceAtLeast(MIN_DP).dp) { content() }
        }
        Row(
            Modifier.fillMaxWidth().height(if (open) 18.dp else 30.dp)
                .semantics { contentDescription = if (open) tr("Spektrum kleiner oder größer ziehen, antippen schließt es") else tr("Spektrum öffnen") }
                .clickable {
                    if (open) { lastOpen = h.coerceAtLeast(MIN_DP); h = 0f } else h = lastOpen
                    Radio.prefs.setSpectrumHeight(key, h.toInt())
                }
                .draggable(
                    rememberDraggableState { px -> h = (h + with(density) { px.toDp().value }).coerceIn(0f, maxDp) },
                    Orientation.Vertical,
                    onDragStopped = {
                        if (h < MIN_DP) h = 0f else lastOpen = h
                        Radio.prefs.setSpectrumHeight(key, h.toInt())
                    },
                ),
            verticalAlignment = Alignment.CenterVertically,
            horizontalArrangement = androidx.compose.foundation.layout.Arrangement.Center,
        ) {
            if (!open && closedLabel != null) Text(closedLabel, color = TextDim, fontSize = Type.Caption, modifier = Modifier.padding(end = 8.dp))
            if (open) Box(Modifier.width(40.dp).height(4.dp).background(TextDim.copy(alpha = 0.6f), RoundedCornerShape(2.dp)))
            else Icon(Icons.Default.ExpandMore, null, Modifier.size(18.dp), tint = TextDim)
        }
    }
}
