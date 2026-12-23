// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.ui

import app.pocketspectra.i18n.tr

import androidx.compose.foundation.background
import androidx.compose.foundation.horizontalScroll
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.FilterChip
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import app.pocketspectra.data.BAND_PLAN
import app.pocketspectra.data.Band
import app.pocketspectra.data.BandCategory
import app.pocketspectra.data.formatFreq
import app.pocketspectra.sdr.Radio

/** Browsable band plan (Extras tab): pick a category, tap a band to jump there with the right mode. */
@Composable
fun BandPlanList(currentFreq: Long, onPicked: () -> Unit) {
    var cat by rememberSaveable { mutableStateOf<BandCategory?>(null) }
    val hfOk = hfCapable()
    val list = BAND_PLAN.filter { cat == null || it.category == cat }.sortedBy { it.start }
    LazyColumn(
        Modifier.fillMaxSize(),
        contentPadding = PaddingValues(start = 16.dp, end = 16.dp, top = 8.dp, bottom = 24.dp),
        verticalArrangement = Arrangement.spacedBy(6.dp),
    ) {
        item {
            Text(
                tr("Vereinfachter Bandplan für Deutschland / IARU Region 1. Tippen stellt Frequenz und Modulation im Radio ein."),
                color = TextDim,
                fontSize = Type.Caption,
            )
            Row(
                Modifier.horizontalScroll(rememberScrollState()).padding(vertical = 8.dp),
                horizontalArrangement = Arrangement.spacedBy(6.dp),
            ) {
                FilterChip(selected = cat == null, onClick = { cat = null }, label = { Text(tr("Alle"), maxLines = 1, softWrap = false) })
                BandCategory.entries.forEach { c ->
                    FilterChip(
                        selected = cat == c,
                        onClick = { cat = if (cat == c) null else c },
                        label = { Text(c.label, maxLines = 1, softWrap = false) },
                        leadingIcon = { Box(Modifier.size(10.dp).clip(CircleShape).background(markColor(c.color))) },
                    )
                }
            }
        }
        items(list, key = { "${it.name}-${it.start}" }) { b ->
            BandRow(b, currentFreq in b, hfOk) {
                Radio.tuneBand(b)
                onPicked()
            }
        }
    }
}

/** One band: colour of its service, range, name and note; greyed out below 24 MHz without a HF-capable stick. */
@Composable
private fun BandRow(b: Band, current: Boolean, hfOk: Boolean, onClick: () -> Unit) {
    // the band colours are made readable on the row's own background
    val bg = if (current) Selected else Surface2
    Surface(
        selected = current,  // announced, not only drawn
        onClick = onClick,
        color = bg, border = selectedBorder(current),
        shape = RoundedCornerShape(Corner.M),
        modifier = Modifier.fillMaxWidth(),
    ) {
        Row(Modifier.padding(12.dp), verticalAlignment = Alignment.CenterVertically) {
            Box(Modifier.size(width = 4.dp, height = 36.dp).clip(RoundedCornerShape(Corner.XS)).background(markColor(b.category.color, bg = bg)))
            Column(Modifier.weight(1f).padding(start = 10.dp)) {
                Text(b.name, fontWeight = FontWeight.SemiBold, fontSize = Type.Lead)
                Text(
                    if (b.end - b.start < 10_000) formatFreq(b.freq) else "${formatFreq(b.start)} – ${formatFreq(b.end)}",
                    color = TextDim,
                    fontSize = Type.Caption,
                )
                if (b.note.isNotEmpty()) Text(b.note, color = TextDim, fontSize = Type.Hint)
                if (b.hf && !hfOk) Text(tr("Braucht einen KW-fähigen Stick (V4 oder Direct Sampling)"), color = Warn, fontSize = Type.Hint)
            }
            Badge(b.demod.label, badgeColor(b.category.color, bg = bg))
        }
    }
}
