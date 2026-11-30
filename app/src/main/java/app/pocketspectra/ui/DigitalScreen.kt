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
import androidx.compose.ui.unit.dp
import app.pocketspectra.sdr.Function
import app.pocketspectra.sdr.Radio

/** Digital modes: pager (POCSAG/FLEX), SSTV pictures, weather satellites, AIS ships, ACARS messages, APRS, radiosondes, VDL2, FT8/FT4 (DMR/dPMR is under Voice). */
@OptIn(androidx.compose.material3.ExperimentalMaterial3Api::class)
@Composable
fun DigitalScreen() {
    val fn by Radio.function.collectAsState()
    var sub by rememberSaveable { mutableIntStateOf(when (fn) { Function.SSTV -> 1; Function.WXSAT, Function.LRPT -> 2; Function.AIS -> 3; Function.ACARS -> 4; Function.APRS -> 5; Function.SONDE -> 6; Function.VDL2 -> 7; Function.FT8 -> 8; else -> 0 }) }
    val titles = listOf(tr("Pager"), "SSTV", tr("Satelliten"), "AIS", "ACARS", "APRS", tr("Sonden"), "VDL2", "FT8")
    Column(Modifier.fillMaxSize()) {
        androidx.compose.material3.SecondaryScrollableTabRow(selectedTabIndex = sub, containerColor = Bg, edgePadding = 8.dp) {
            titles.forEachIndexed { i, t ->
                val running = (i == 0 && fn == Function.PAGER) || (i == 1 && fn == Function.SSTV) ||
                    (i == 2 && (fn == Function.WXSAT || fn == Function.LRPT)) || (i == 3 && fn == Function.AIS) || (i == 4 && fn == Function.ACARS) || (i == 5 && fn == Function.APRS) || (i == 6 && fn == Function.SONDE) || (i == 7 && fn == Function.VDL2) || (i == 8 && fn == Function.FT8)
                Tab(selected = sub == i, onClick = { sub = i }, text = { Text(if (running) "● $t" else t, maxLines = 1, softWrap = false) })
            }
        }
        Box(Modifier.weight(1f)) {
            when (sub) {
                0 -> PagerScreen()
                1 -> SstvScreen()
                2 -> SatelliteScreen()
                3 -> AisScreen()
                4 -> AcarsScreen()
                5 -> AprsScreen()
                6 -> SondeScreen()
                7 -> Vdl2Screen()
                else -> Ft8Screen()
            }
        }
    }
}
