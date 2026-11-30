// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.ui

import app.pocketspectra.i18n.tr

import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.material3.Tab
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.collectAsState
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import app.pocketspectra.sdr.Function
import app.pocketspectra.sdr.Radio

/**
 * Voice tab: everything you listen to by ear. "Analog" is the receiver for all bands (AM, FM,
 * SSB, ... with scanner and squelch type), "DMR / dPMR / M17" digital radio speech with channel scan.
 * [wide]: large spectrum layout for the analog receiver.
 */
@OptIn(androidx.compose.material3.ExperimentalMaterial3Api::class)
@Composable
fun VoiceScreen(wide: Boolean) {
    val fn by Radio.function.collectAsState()
    var sub by rememberSaveable { mutableIntStateOf(if (fn == Function.DIGIVOICE) 1 else 0) }
    Column(Modifier.fillMaxSize()) {
        androidx.compose.material3.SecondaryTabRow(selectedTabIndex = sub, containerColor = Bg) {
            listOf(tr("Analog") to Function.RADIO, tr("DMR / dPMR / M17") to Function.DIGIVOICE).forEachIndexed { i, (t, f) ->
                Tab(selected = sub == i, onClick = { sub = i }, text = { Text(if (fn == f) "● $t" else t, maxLines = 1, softWrap = false) })
            }
        }
        Box(Modifier.weight(1f)) {
            if (sub == 0) {
                if (wide) RadioProScreen() else RadioScreen()
            } else DigitalVoiceScreen()
        }
    }
}
