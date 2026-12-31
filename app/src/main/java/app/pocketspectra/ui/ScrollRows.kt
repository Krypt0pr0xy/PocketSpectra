// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.ui

import androidx.compose.foundation.ScrollState
import androidx.compose.foundation.horizontalScroll
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.RowScope
import androidx.compose.foundation.rememberScrollState
import androidx.compose.runtime.Composable
import androidx.compose.runtime.CompositionLocalProvider
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.compositionLocalOf
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.drawWithContent
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.graphics.BlendMode
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.CompositingStrategy
import androidx.compose.ui.graphics.graphicsLayer
import androidx.compose.ui.layout.onPlaced
import androidx.compose.ui.layout.positionInParent
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.unit.dp

/** Width of the soft edge of a row that scrolls on. */
private val FADE = 20.dp

/**
 * Lets the content fade out at a side where the row scrolls on ([left], [right]), instead of cutting
 * a chip in half beside the next element.
 */
internal fun Modifier.fadingEdges(left: () -> Boolean, right: () -> Boolean): Modifier =
    graphicsLayer { compositingStrategy = CompositingStrategy.Offscreen }.drawWithContent {
        drawContent()
        val w = FADE.toPx().coerceAtMost(size.width / 2)
        if (left()) drawRect(Brush.horizontalGradient(listOf(Color.Transparent, Color.Black), 0f, w), Offset.Zero, Size(w, size.height), blendMode = BlendMode.DstIn)
        if (right()) drawRect(
            Brush.horizontalGradient(listOf(Color.Black, Color.Transparent), size.width - w, size.width),
            Offset(size.width - w, 0f), Size(w, size.height), blendMode = BlendMode.DstIn,
        )
    }

private val LocalRowScroll = compositionLocalOf<ScrollState?> { null }

/** A row that scrolls sideways, with soft edges; the chip marked with [keepVisible] is scrolled into view. */
@Composable
internal fun ScrollRow(
    modifier: Modifier = Modifier,
    horizontalArrangement: Arrangement.Horizontal = Arrangement.spacedBy(8.dp),
    verticalAlignment: Alignment.Vertical = Alignment.CenterVertically,
    content: @Composable RowScope.() -> Unit,
) {
    val scroll = rememberScrollState()
    Row(
        modifier.fadingEdges({ scroll.canScrollBackward }, { scroll.canScrollForward }).horizontalScroll(scroll),
        horizontalArrangement, verticalAlignment,
    ) {
        CompositionLocalProvider(LocalRowScroll provides scroll) { content() }
    }
}

/** For the direct children of a [ScrollRow]: when [selected], the row scrolls until the chip is fully visible. */
@Composable
internal fun Modifier.keepVisible(selected: Boolean): Modifier {
    val scroll = LocalRowScroll.current ?: return this
    var place by remember { mutableStateOf<Pair<Int, Int>?>(null) }  // left and right edge in the row
    val fade = with(LocalDensity.current) { FADE.roundToPx() }
    LaunchedEffect(selected, place, scroll.viewportSize) {
        val (l, r) = place ?: return@LaunchedEffect
        val to = if (selected) scrollFor(l, r, scroll.value, scroll.viewportSize, fade) else scroll.value
        if (to != scroll.value) scroll.scrollTo(to)
    }
    return onPlaced { c -> val x = c.positionInParent().x.toInt(); place = x to x + c.size.width }
}

/** Scroll position that shows [left]..[right] clear of the soft edges; unchanged when it already does. */
internal fun scrollFor(left: Int, right: Int, at: Int, viewport: Int, fade: Int): Int = when {
    viewport <= 0 -> at
    left - fade < at -> (left - fade).coerceAtLeast(0)
    right + fade > at + viewport -> minOf(right + fade - viewport, left - fade).coerceAtLeast(0)
    else -> at
}
