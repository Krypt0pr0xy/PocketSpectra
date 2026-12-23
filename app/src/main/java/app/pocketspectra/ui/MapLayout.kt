// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.ui

import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.BoxScope
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ColumnScope
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.width
import androidx.compose.material3.ExperimentalMaterial3Api
import androidx.compose.material3.Surface
import androidx.compose.runtime.Composable
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.ui.Modifier
import androidx.compose.ui.layout.layout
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
 * high as its sheet's closed part, and the map's buttons lay under the sheet.
 */
internal fun Modifier.leaveRoomBelow(room: Dp): Modifier = layout { measurable, constraints ->
    val max = if (constraints.hasBoundedHeight) (constraints.maxHeight - room.roundToPx()).coerceAtLeast(0) else constraints.maxHeight
    val p = measurable.measure(constraints.copy(minHeight = minOf(constraints.minHeight, max), maxHeight = max))
    layout(p.width, p.height) { p.place(0, 0) }
}

/** Height of the map above its closed sheet that keeps the buttons in its corners free. */
internal val MapMinHeight = 120.dp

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
