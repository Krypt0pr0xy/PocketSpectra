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
import androidx.compose.ui.layout.onSizeChanged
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

/** Height of the handle below an open spectrum. */
private const val HANDLE_DP = 18f

/**
 * Highest spectrum: three quarters of the screen, and where the caller knows the room it has
 * ([roomDp], for the whole sizer), that room less what the open sizer shows besides the spectrum
 * ([aroundDp]: header, controls) and the handle, so the handle always stays on the page. Never
 * below the smallest open spectrum.
 */
internal fun maxSpectrumDp(screenHeightDp: Int, roomDp: Float?, aroundDp: Float): Float {
    val screen = screenHeightDp * 0.75f
    return (roomDp?.let { minOf(screen, it - aroundDp - HANDLE_DP) } ?: screen).coerceAtLeast(MIN_DP)
}

/** The height an open spectrum gets: [h] as set (also one stored in another orientation) within [MIN_DP]..[maxDp]; 0 when closed. */
internal fun shownSpectrumDp(h: Float, maxDp: Float): Float = if (h > 0f) h.coerceIn(MIN_DP, maxDp) else 0f

/**
 * A spectrum whose height the user sets per screen ([key]): drag the handle below it, a tap on
 * the handle closes it or opens it again. Closed, only the handle with [closedLabel] remains
 * (and [header] is left out too, so a map or list gets the room). Stored in the settings.
 * [roomDp]: the height the caller has for the whole sizer when it does not scroll (Digital); the
 * spectrum never grows past it, also with a height stored in another orientation.
 */
@Composable
fun SpectrumSizer(
    key: String, defaultDp: Int, closedLabel: String? = null, roomDp: Float? = null,
    header: (@Composable () -> Unit)? = null, content: @Composable () -> Unit,
) {
    val density = LocalDensity.current
    // what the open sizer shows besides the spectrum, as last measured
    var aroundDp by remember(key) { mutableFloatStateOf(0f) }
    val maxDp = maxSpectrumDp(LocalConfiguration.current.screenHeightDp, roomDp, aroundDp)
    var h by remember(key) { mutableFloatStateOf(Radio.prefs.spectrumHeight(key)?.toFloat() ?: defaultDp.toFloat()) }
    var lastOpen by remember(key) { mutableFloatStateOf(reopenDp(h, defaultDp)) }
    val open = h > 0f
    val shown = shownSpectrumDp(h, maxDp)
    Column(Modifier.fillMaxWidth()) {
        if (open) {
            Column(Modifier.fillMaxWidth().onSizeChanged { aroundDp = with(density) { it.height.toDp().value } - shown }) {
                header?.invoke()
                CompositionLocalProvider(LocalSpectrumHeight provides shown.dp) { content() }
            }
        }
        Row(
            Modifier.fillMaxWidth().height(if (open) HANDLE_DP.dp else 30.dp)
                .semantics { contentDescription = if (open) tr("Spektrum kleiner oder größer ziehen, antippen schließt es") else tr("Spektrum öffnen") }
                .clickable {
                    if (open) { lastOpen = shown; h = 0f } else h = lastOpen
                    Radio.prefs.setSpectrumHeight(key, h.toInt())
                }
                .draggable(
                    rememberDraggableState { px -> h = (h.coerceAtMost(maxDp) + with(density) { px.toDp().value }).coerceIn(0f, maxDp) },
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
