// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.ui

import android.Manifest
import android.widget.Toast
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.BoxScope
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.MyLocation
import androidx.compose.material3.ExperimentalMaterial3Api
import androidx.compose.material3.Icon
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.unit.dp
import app.pocketspectra.data.CurrentLocation
import app.pocketspectra.data.OwnFix
import app.pocketspectra.i18n.tr
import app.pocketspectra.sdr.Radio
import kotlinx.coroutines.flow.MutableStateFlow

/** Short message after a tap on the own-position button. */
internal enum class MapHint { NONE, NO_POSITION, OFF_LAST, OFF_NONE, DENIED_LAST, NO_FIX_LAST }

/** What a tap does: centre on [centre] at once (if any), then ask for one current position ([request]), and the message. */
internal data class CentrePlan(val centre: OwnFix?, val request: Boolean, val hint: MapHint)

/**
 * A tap with the location permission (on Linux always): centre at once on the last known
 * position ([immediate]: the phone's last fix, else the stored or entered one), and, where the
 * platform has a location service and it is switched on, ask for one current position.
 */
internal fun planTap(service: Boolean, enabled: Boolean, immediate: OwnFix?): CentrePlan = when {
    !service -> CentrePlan(immediate, false, if (immediate == null) MapHint.NO_POSITION else MapHint.NONE)
    !enabled -> CentrePlan(immediate, false, if (immediate == null) MapHint.OFF_NONE else MapHint.OFF_LAST)
    else -> CentrePlan(immediate, true, MapHint.NONE)
}

/** Permission refused: the stored (entered) position if there is one. */
internal fun planDenied(stored: OwnFix?) = CentrePlan(stored, false, if (stored == null) MapHint.NO_POSITION else MapHint.DENIED_LAST)

/** The answer to the one request: a fix moves the map once more; none leaves it where it is, with a message. */
internal fun hintAfterRequest(fix: OwnFix?, hadImmediate: Boolean) = when {
    fix != null -> MapHint.NONE
    hadImmediate -> MapHint.NO_FIX_LAST
    else -> MapHint.NO_POSITION
}

/** The own position the maps draw (dot with accuracy circle) after a tap on the button; shared by all maps. */
internal object OwnPosition {
    val fix = MutableStateFlow<OwnFix?>(null)
}

/**
 * The buttons in the top-right corner of every map: "Karten" (offline maps) and, below it, the
 * own position as in other map apps: the map moves to the last known position at once, then once
 * more to a current position when the phone has one (one request, no tracking). Without the
 * permission the tap asks for it, like "Bestimmen" on the satellites page. [onCentre] moves the
 * map there (the screens' focus: zoom and selection stay).
 */
@OptIn(ExperimentalMaterial3Api::class)
@Composable
internal fun BoxScope.MapButtons(offlineCount: Int, onMaps: () -> Unit, onCentre: (Pair<Double, Double>) -> Unit) {
    val ctx = LocalContext.current
    fun say(h: MapHint) {
        val text = when (h) {
            MapHint.NONE -> return
            MapHint.NO_POSITION -> tr("Kein Standort bekannt. Eingeben unter Digital → Satelliten → Standort.")
            MapHint.OFF_LAST -> tr("Standort ist ausgeschaltet. Die Karte zeigt den zuletzt bekannten Standort.")
            MapHint.OFF_NONE -> tr("Standort ist ausgeschaltet. Einschalten oder unter Digital → Satelliten → Standort eingeben.")
            MapHint.DENIED_LAST -> tr("Ohne Standort-Erlaubnis zeigt die Karte den zuletzt bekannten Standort.")
            MapHint.NO_FIX_LAST -> tr("Kein aktueller Standort empfangen. Die Karte zeigt den zuletzt bekannten.")
        }
        Toast.makeText(ctx, text, Toast.LENGTH_LONG).show()
    }
    fun show(f: OwnFix) {
        OwnPosition.fix.value = f
        onCentre(f.lat to f.lon)
    }
    // where the app keeps its position (the satellites page and the receivers read it from there)
    fun stored(): OwnFix? = Radio.prefs.obsLat.let { la -> Radio.prefs.obsLon.let { lo -> if (la.isNaN() || lo.isNaN()) null else OwnFix(la, lo) } }
    fun perform(plan: CentrePlan) {
        plan.centre?.let(::show)
        say(plan.hint)
        if (plan.request) CurrentLocation.requestOnce(ctx) { fix ->
            if (fix != null) {
                Radio.prefs.obsLat = fix.lat
                Radio.prefs.obsLon = fix.lon
                show(fix)
            }
            say(hintAfterRequest(fix, plan.centre != null))
        }
    }
    fun tap() = perform(planTap(CurrentLocation.SERVICE, CurrentLocation.enabled(ctx), CurrentLocation.lastKnown(ctx) ?: stored()))
    // the same permission request as "Bestimmen" (coarse, while the app is open)
    val locLauncher = rememberLauncherForActivityResult(ActivityResultContracts.RequestPermission()) { ok ->
        if (ok) tap() else perform(planDenied(stored()))
    }
    Column(
        Modifier.align(Alignment.TopEnd).padding(8.dp),
        horizontalAlignment = Alignment.End,
        verticalArrangement = Arrangement.spacedBy(8.dp),
    ) {
        Surface(
            onClick = onMaps,
            color = Surface1.copy(alpha = 0.92f),
            shape = RoundedCornerShape(Corner.M),
        ) {
            Text(tr("Karten") + if (offlineCount > 0) " ($offlineCount)" else "", fontSize = Type.Label, modifier = Modifier.padding(horizontal = 10.dp, vertical = 6.dp))
        }
        Surface(
            onClick = { if (CurrentLocation.granted(ctx)) tap() else locLauncher.launch(Manifest.permission.ACCESS_COARSE_LOCATION) },
            color = Surface1.copy(alpha = 0.92f),
            shape = RoundedCornerShape(Corner.M),
        ) {
            Icon(Icons.Default.MyLocation, tr("Zum eigenen Standort"), modifier = Modifier.padding(6.dp).size(20.dp))
        }
    }
}
