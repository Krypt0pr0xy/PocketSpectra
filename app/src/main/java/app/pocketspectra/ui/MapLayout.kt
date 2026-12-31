// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.ui

import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.BoxScope
import androidx.compose.foundation.layout.BoxWithConstraints
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ColumnScope
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.ExperimentalMaterial3Api
import androidx.compose.material3.Surface
import androidx.compose.runtime.Composable
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.ui.Modifier
import androidx.compose.ui.layout.IntrinsicMeasurable
import androidx.compose.ui.layout.IntrinsicMeasureScope
import androidx.compose.ui.layout.Layout
import androidx.compose.ui.layout.Measurable
import androidx.compose.ui.layout.MeasurePolicy
import androidx.compose.ui.layout.MeasureResult
import androidx.compose.ui.layout.MeasureScope
import androidx.compose.ui.layout.layout
import androidx.compose.ui.unit.Constraints
import androidx.compose.ui.platform.LocalConfiguration
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.dp
import kotlinx.coroutines.launch

/** A map screen in a wide window (tablet held sideways, laptop): the list beside the map, no sheet. */
@Composable
internal fun mapWide(): Boolean = LocalConfiguration.current.let { it.screenWidthDp >= 900 && it.screenWidthDp > it.screenHeightDp }

/**
 * For what stands above a map in a column (a hint card): it takes at most the height that leaves
 * [room] to the map below. With large font on a narrow phone a long card left the map about as
 * high as its sheet's closed part, and the map's buttons lay under the sheet. It is not cut below
 * its smallest height (its min. intrinsic height: a card that squeezes its text with [Squeezable]
 * keeps its title and answers); for that the map may shrink to [least], and where not even that
 * fits (a phone held sideways) the card is left out.
 */
internal fun Modifier.leaveRoomBelow(room: Dp, least: Dp = room): Modifier = layout { measurable, constraints ->
    if (!constraints.hasBoundedHeight) {
        val p = measurable.measure(constraints)
        return@layout layout(p.width, p.height) { p.place(0, 0) }
    }
    val floor = measurable.minIntrinsicHeight(constraints.maxWidth)
    if (floor > constraints.maxHeight - least.roundToPx()) return@layout layout(constraints.minWidth, 0) {}
    val max = (constraints.maxHeight - room.roundToPx()).coerceAtLeast(floor)
    val p = measurable.measure(constraints.copy(minHeight = minOf(constraints.minHeight, max), maxHeight = max))
    layout(p.width, p.height) { p.place(0, 0) }
}

/**
 * [content] that a column may squeeze down to nothing (give it a weight with fill = false and let
 * the content scroll): it adds nothing to the column's smallest height, which [leaveRoomBelow] keeps.
 */
@Composable
internal fun Squeezable(modifier: Modifier = Modifier, content: @Composable () -> Unit) {
    Layout(content, modifier, object : MeasurePolicy {
        override fun MeasureScope.measure(measurables: List<Measurable>, constraints: Constraints): MeasureResult {
            val p = measurables.map { it.measure(constraints) }
            return layout(
                (p.maxOfOrNull { it.width } ?: 0).coerceIn(constraints.minWidth, constraints.maxWidth),
                (p.maxOfOrNull { it.height } ?: 0).coerceIn(constraints.minHeight, constraints.maxHeight),
            ) { p.forEach { it.place(0, 0) } }
        }

        override fun IntrinsicMeasureScope.minIntrinsicHeight(measurables: List<IntrinsicMeasurable>, width: Int) = 0
    })
}

/**
 * A screen with a map and its sheet below what stands above it ([header]: the start button, the
 * frequency, chips). The map takes the height the header leaves, but at least [least] (the
 * sheet's closed part and [MapMinHeight] of map above it). Where that does not fit (in Digital
 * below the open spectrum, a phone held sideways, a large font) the screen scrolls, so the map can
 * be reached; before, the closed sheet covered the map and there was nothing to scroll.
 */
@Composable
internal fun MapBelowHeader(
    least: Dp,
    header: @Composable ColumnScope.() -> Unit,
    map: @Composable ColumnScope.() -> Unit,
) {
    BoxWithConstraints(Modifier.fillMaxSize()) {
        val window = constraints
        val scroll = rememberScrollState()
        Layout(
            content = { Column(content = header); Column(content = map) },
            // only where there is something to scroll: else a drag on the map stays the map's
            modifier = Modifier.fillMaxWidth().verticalScroll(scroll, enabled = scroll.maxValue > 0),
        ) { parts, c ->
            val top = parts[0].measure(c.copy(minHeight = 0, maxHeight = Constraints.Infinity))
            val room = if (window.hasBoundedHeight) window.maxHeight - top.height else 0
            val h = maxOf(room, least.roundToPx())
            val bottom = parts[1].measure(Constraints.fixed(c.maxWidth, h))
            layout(c.maxWidth, top.height + h) { top.place(0, 0); bottom.place(0, top.height) }
        }
    }
}

/** Height of the map above its closed sheet that keeps the buttons in its corners free. */
internal val MapMinHeight = 120.dp

/** Height of the map above its closed sheet that still shows its "Karten" button (top right). */
internal val MapLeastHeight = 56.dp

/**
 * A map with its list (ADS-B, APRS). Narrow: the list in a sheet over the map that is pulled up
 * ([peek] high when closed). Wide ([mapWide]): the list in a column beside the map, always open;
 * it follows the window size. [list] gets whether it is that column ([panel]), whether it is open
 * ([open]: the sheet pulled up, or the column) and [toggle] for the sheet's button.
 */
@OptIn(ExperimentalMaterial3Api::class)
@Composable
internal fun ColumnScope.MapWithList(
    peek: Dp,
    list: @Composable ColumnScope.(panel: Boolean, open: Boolean, toggle: () -> Unit) -> Unit,
    map: @Composable BoxScope.() -> Unit,
) {
    if (mapWide()) {
        ReportMapSheet(false)
        Row(Modifier.weight(1f).fillMaxWidth()) {
            Box(Modifier.weight(1f).fillMaxHeight()) { map() }
            Surface(color = Surface1, modifier = Modifier.width(400.dp).fillMaxHeight()) {
                Column(Modifier.fillMaxSize().padding(start = 12.dp, end = 12.dp, top = 8.dp)) { list(true, true) {} }
            }
        }
        return
    }
    val scaffold = androidx.compose.material3.rememberBottomSheetScaffoldState()
    val scope = rememberCoroutineScope()
    val expanded = scaffold.bottomSheetState.targetValue == androidx.compose.material3.SheetValue.Expanded
    // only once the sheet has settled at the top: hiding the header while the finger still
    // drags made the layout jump
    ReportMapSheet(scaffold.bottomSheetState.currentValue == androidx.compose.material3.SheetValue.Expanded)
    androidx.compose.material3.BottomSheetScaffold(
        scaffoldState = scaffold,
        modifier = Modifier.weight(1f),
        sheetPeekHeight = peek,
        sheetContainerColor = Surface1,
        containerColor = Bg,
        sheetContent = {
            Column(Modifier.fillMaxWidth().fillMaxHeight(0.92f).padding(horizontal = 12.dp)) {
                list(false, expanded) { scope.launch { if (expanded) scaffold.bottomSheetState.partialExpand() else scaffold.bottomSheetState.expand() } }
            }
        },
    ) { pad -> Box(Modifier.fillMaxSize().padding(bottom = pad.calculateBottomPadding())) { map() } }
}
