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

/** Digital modes: pager (POCSAG/FLEX), SSTV pictures, weather satellites, AIS ships, ACARS messages, APRS, radiosondes, VDL2, FT8/FT4, weather fax, RTTY text, DCF77 time signal (DMR/dPMR is under Voice). */
@OptIn(androidx.compose.material3.ExperimentalMaterial3Api::class)
@Composable
fun DigitalScreen() {
    val fn by Radio.function.collectAsState()
    // tabs in order, each with the functions it runs
    val tabs = listOf(
        tr("Pager") to setOf(Function.PAGER), "SSTV" to setOf(Function.SSTV), tr("Satelliten") to setOf(Function.WXSAT, Function.LRPT),
        "AIS" to setOf(Function.AIS), "ACARS" to setOf(Function.ACARS), "APRS" to setOf(Function.APRS),
        tr("Sonden") to setOf(Function.SONDE), "VDL2" to setOf(Function.VDL2), "FT8" to setOf(Function.FT8),
        tr("Fax") to setOf(Function.FAX), "RTTY" to setOf(Function.RTTY), "DCF77" to setOf(Function.DCF77),
    )
    var sub by rememberSaveable { mutableIntStateOf(tabs.indexOfFirst { fn in it.second }.coerceAtLeast(0)) }
    Column(Modifier.fillMaxSize()) {
        androidx.compose.material3.SecondaryScrollableTabRow(selectedTabIndex = sub, containerColor = Bg, edgePadding = 8.dp) {
            tabs.forEachIndexed { i, (t, fns) ->
                val running = fn in fns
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
                8 -> Ft8Screen()
                9 -> FaxScreen()
                10 -> RttyScreen()
                else -> Dcf77Screen()
            }
        }
    }
}
