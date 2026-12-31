// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.ui

import app.pocketspectra.data.BandLayer
import app.pocketspectra.sdr.Radio
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.verticalScroll
import androidx.compose.material.icons.filled.Layers
import androidx.compose.runtime.collectAsState
import androidx.compose.runtime.getValue
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.unit.dp
import app.pocketspectra.i18n.tr
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow

/** Which band plan layers the spectrum shows (stored in the settings). */
object BandLayerState {
    private val _on = MutableStateFlow(load())
    val on: StateFlow<Set<BandLayer>> = _on

    private fun load(): Set<BandLayer> {
        val stored = runCatching { Radio.prefs.bandLayers }.getOrNull()
            ?: return BandLayer.entries.filter { it.defaultOn }.toSet()
        return BandLayer.entries.filter { it.name in stored }.toSet()
    }

    fun set(layer: BandLayer, on: Boolean) {
        val next = if (on) _on.value + layer else _on.value - layer
        _on.value = next
        runCatching { Radio.prefs.bandLayers = next.map { it.name }.toSet() }
    }
}

/** How far the buttons over the spectrum move down so that the layers' names stay visible. */
@androidx.compose.runtime.Composable
fun layersBelow(): androidx.compose.ui.unit.Dp {
    val on by BandLayerState.on.collectAsState()
    return if (on.isEmpty()) 0.dp else 34.dp
}

/** Button beside „Spektrum“ (only the symbol, the row is full): opens the choice of band plan layers. */
@androidx.compose.runtime.Composable
fun LayersChip(modifier: Modifier = Modifier) {
    var open by androidx.compose.runtime.saveable.rememberSaveable { androidx.compose.runtime.mutableStateOf(false) }
    val on by BandLayerState.on.collectAsState()
    androidx.compose.material3.Surface(
        onClick = { open = true },
        color = if (on.isNotEmpty()) AccentDim else Bg.copy(alpha = 0.85f),
        shape = androidx.compose.foundation.shape.RoundedCornerShape(Corner.S),
        modifier = modifier.semantics { contentDescription = tr("Ebenen") },
    ) {
        androidx.compose.material3.Icon(androidx.compose.material.icons.Icons.Default.Layers, null, Modifier.padding(horizontal = 8.dp, vertical = 4.dp).size(16.dp), tint = if (on.isNotEmpty()) TextMain else TextDim)
    }
    if (open) LayersDialog { open = false }
}

@androidx.compose.runtime.Composable
private fun LayersDialog(onDismiss: () -> Unit) {
    val on by BandLayerState.on.collectAsState()
    androidx.compose.material3.AlertDialog(
        onDismissRequest = onDismiss,
        containerColor = Surface1,
        title = { androidx.compose.material3.Text(tr("Ebenen im Spektrum")) },
        text = {
            androidx.compose.foundation.layout.Column(Modifier.verticalScroll(androidx.compose.foundation.rememberScrollState())) {
                for (l in BandLayer.entries) {
                    androidx.compose.foundation.layout.Row(
                        Modifier.fillMaxWidth().clickable { BandLayerState.set(l, l !in on) }.padding(vertical = 4.dp),
                        verticalAlignment = androidx.compose.ui.Alignment.CenterVertically,
                    ) {
                        androidx.compose.material3.Checkbox(checked = l in on, onCheckedChange = { BandLayerState.set(l, it) })
                        androidx.compose.foundation.layout.Column(Modifier.weight(1f)) {
                            androidx.compose.material3.Text(l.label, color = TextMain)
                            androidx.compose.material3.Text(l.note, color = TextDim, fontSize = Type.Hint)
                        }
                    }
                }
                androidx.compose.material3.Text(
                    tr("Die Ebenen zeigen, wofür ein Bereich gedacht ist; verbindlich sind nur die gesetzlichen Zuteilungen."),
                    color = TextDim, fontSize = Type.Hint, modifier = Modifier.padding(top = 6.dp),
                )
            }
        },
        confirmButton = { androidx.compose.material3.TextButton(onClick = onDismiss) { androidx.compose.material3.Text(tr("Fertig")) } },
    )
}
