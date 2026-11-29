// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.ui

import app.pocketspectra.i18n.tr

import app.pocketspectra.data.countOf

import android.Manifest
import android.content.pm.PackageManager
import android.graphics.Canvas
import android.graphics.Paint
import android.graphics.Path
import android.graphics.Point
import android.view.MotionEvent
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.BottomSheetScaffold
import androidx.compose.material3.ExperimentalMaterial3Api
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.material3.rememberBottomSheetScaffoldState
import androidx.compose.runtime.Composable
import androidx.compose.runtime.collectAsState
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.toArgb
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import app.pocketspectra.data.formatMhz
import app.pocketspectra.sdr.Function
import app.pocketspectra.sdr.Radio
import app.pocketspectra.sdr.Sonde
import java.text.SimpleDateFormat
import java.util.Date
import java.util.Locale
import kotlin.math.hypot
import org.osmdroid.util.GeoPoint
import org.osmdroid.views.MapView
import org.osmdroid.views.overlay.Overlay


/**
 * Radiosondes (weather balloons, Vaisala RS41) on 400-406 MHz: position, height, climb rate on the
 * map with the flight path; while it falls, a rough landing point (straight on with the current
 * wind) to go and look for it.
 */
@OptIn(ExperimentalMaterial3Api::class)
@Composable
fun SondeScreen() {
    val ctx = LocalContext.current
    val fn by Radio.function.collectAsState()
    val sondes by Radio.sonde.sondes.collectAsState()
    val tracks by Radio.sonde.tracks.collectAsState()
    val freq by Radio.sondeFreq.collectAsState()
    val offline by Radio.offlineMaps.installed.collectAsState()
    val active = fn == Function.SONDE
    var selected by rememberSaveable { mutableStateOf<String?>(null) }
    var mapsSheet by rememberSaveable { mutableStateOf(false) }
    var keypad by rememberSaveable { mutableStateOf(false) }
    var focusKey by remember { mutableIntStateOf(0) }
    var focus by remember { mutableStateOf<Pair<Double, Double>?>(null) }
    val layer = remember { SondeOverlay(ctx.resources.displayMetrics.density) }
    val sel = sondes.firstOrNull { it.serial == selected } ?: sondes.firstOrNull()
    layer.sondes = sondes
    layer.tracks = tracks
    layer.selected = sel?.serial
    layer.onSelect = { selected = it }

    // the map starts at the first station heard (instead of the home position)
    val firstPos = sondes.firstOrNull { it.lat != null && it.lon != null }
    androidx.compose.runtime.LaunchedEffect(firstPos != null) {
        if (firstPos != null && focus == null) { focus = firstPos.lat!! to firstPos.lon!!; focusKey++ }
    }
    val locLauncher = rememberLauncherForActivityResult(ActivityResultContracts.RequestPermission()) { Radio.startSonde() }
    fun start() {
        val granted = ctx.checkSelfPermission(Manifest.permission.ACCESS_COARSE_LOCATION) == PackageManager.PERMISSION_GRANTED
        if (granted) Radio.startSonde() else locLauncher.launch(Manifest.permission.ACCESS_COARSE_LOCATION)
    }

    Column(Modifier.fillMaxSize()) {
        Row(Modifier.padding(start = 16.dp, end = 16.dp, top = 8.dp), verticalAlignment = Alignment.CenterVertically) {
            BigActionButton(if (active) tr("Stopp") else tr("Empfang starten"), active, onClick = { if (active) Radio.stop() else start() })
            Text(
                if (active && sondes.isNotEmpty()) (if (sondes.size == 1) tr("1 Sonde") else "${countOf(sondes.size, tr("Sonde"), tr("Sonden"))}") else tr("Radiosonden"),
                fontWeight = FontWeight.SemiBold, fontSize = Type.Lead, maxLines = 1,
                modifier = Modifier.weight(1f).padding(start = 12.dp),
            )
        }
        Row(Modifier.padding(start = 16.dp, end = 16.dp, top = 4.dp), verticalAlignment = Alignment.CenterVertically) {
            Text(tr("Wetterballons, Vaisala RS41 · Frequenz antippen zum Ändern"), color = TextDim, fontSize = Type.Caption, modifier = Modifier.weight(1f))
            Surface(onClick = { keypad = true }, color = Surface2, shape = RoundedCornerShape(Corner.M)) {
                Text(formatMhz(freq, 3), fontSize = Type.Lead, fontWeight = FontWeight.SemiBold, modifier = Modifier.padding(horizontal = 10.dp, vertical = 6.dp))
            }
        }
        val scaffold = rememberBottomSheetScaffoldState()
        BottomSheetScaffold(
            scaffoldState = scaffold,
            modifier = Modifier.weight(1f).padding(top = 6.dp),
            sheetPeekHeight = mapSheetPeek(sel != null),
            sheetContainerColor = Surface1,
            containerColor = Bg,
            sheetContent = {
                Column(Modifier.fillMaxWidth().fillMaxHeight(0.92f).padding(horizontal = 12.dp)) {
                    if (sel == null) {
                        Text(
                            if (active) tr("Warte auf eine Sonde … Die Frequenz steht z. B. auf radiosondy.info oder sondehub.org; Starts meist um 0, 6, 12 und 18 Uhr (UTC).")
                            else tr("Frequenz oben antippen, dann Empfang starten. Antenne ca. 17 cm senkrecht."),
                            fontSize = Type.Label, color = TextDim,
                        )
                    } else {
                        SondeDetail(sel)
                    }
                    LazyColumn(Modifier.fillMaxWidth().weight(1f).padding(top = 6.dp), verticalArrangement = Arrangement.spacedBy(4.dp)) {
                        items(sondes, key = { it.serial }) { s ->
                            Surface(
                                onClick = {
                                    selected = s.serial
                                    if (s.lat != null && s.lon != null) { focus = s.lat to s.lon; focusKey++ }
                                },
                                color = if (s.serial == sel?.serial) Selected else Surface2, border = selectedBorder(s.serial == sel?.serial),
                                shape = RoundedCornerShape(Corner.M),
                                modifier = Modifier.fillMaxWidth(),
                            ) {
                                Row(Modifier.padding(horizontal = 10.dp, vertical = 8.dp), verticalAlignment = Alignment.CenterVertically) {
                                    Text(s.serial, fontWeight = FontWeight.Bold, modifier = Modifier.weight(1f))
                                    Text(s.altM?.let { String.format(app.pocketspectra.i18n.I18n.locale, "%,.0f m", it) } ?: tr("ohne Position"), fontSize = Type.Label)
                                }
                            }
                        }
                    }
                }
            },
        ) { pad ->
            Box(Modifier.fillMaxSize().padding(bottom = pad.calculateBottomPadding())) {
                AircraftMap(
                    Modifier.matchParentSize(), emptyList(), emptyMap(), Radio.sonde.home, null,
                    onSelect = { }, offlineMaps = offline, focus = focus, focusKey = focusKey,
                    extra = layer, rings = intArrayOf(50, 100, 200),
                )
                Surface(
                    onClick = { mapsSheet = true },
                    color = Surface1.copy(alpha = 0.92f),
                    shape = RoundedCornerShape(Corner.M),
                    modifier = Modifier.align(Alignment.TopEnd).padding(8.dp),
                ) {
                    Text(tr("Karten") + if (offline.isNotEmpty()) " (${offline.size})" else "", fontSize = Type.Label, modifier = Modifier.padding(horizontal = 10.dp, vertical = 6.dp))
                }
            }
        }
    }
    if (mapsSheet) OfflineMapsSheet { mapsSheet = false }
    // radiosondes send between 400 and 406.1 MHz: the dialog says so instead of ignoring the input
    if (keypad) FrequencyKeypadDialog(freq, onDismiss = { keypad = false }, range = 400_000_000L..406_100_000L) {
        keypad = false
        Radio.setSondeFreq(it)
    }
}

/** Values of the selected sonde. */
@Composable
private fun SondeDetail(s: Sonde) {
    Surface(color = Surface2, shape = RoundedCornerShape(Corner.M), modifier = Modifier.fillMaxWidth()) {
        Column(Modifier.padding(horizontal = 10.dp, vertical = 6.dp)) {
            Text(
                listOfNotNull(
                    s.serial,
                    s.altM?.let { String.format(app.pocketspectra.i18n.I18n.locale, "%,.0f m", it) },
                    s.climb?.let { String.format(app.pocketspectra.i18n.I18n.locale, "%+.1f m/s", it) },
                ).joinToString(" · "),
                fontWeight = FontWeight.Bold, maxLines = 1,
            )
            Text(
                listOfNotNull(
                    if (s.descending) tr("fällt") else if ((s.climb ?: 0.0) > 1) tr("steigt") else null,
                    s.speed?.let { String.format(app.pocketspectra.i18n.I18n.locale, "%.0f km/h", it * 3.6) },
                    s.course?.let { tr("nach {0}°", it) },
                    s.distanceKm?.let { String.format(app.pocketspectra.i18n.I18n.locale, tr("%.1f km entfernt"), it) },
                    "${countOf(s.sats, tr("Satellit"), tr("Satelliten"))}",
                    String.format(app.pocketspectra.i18n.I18n.locale, tr("Batterie %.1f V"), s.batteryV),
                    tr("zuletzt ") + SimpleDateFormat("HH:mm:ss", app.pocketspectra.i18n.I18n.locale).format(Date(s.lastSeen)),
                ).joinToString(" · "),
                color = TextDim, fontSize = Type.Caption, maxLines = 2,
            )
            if (s.landing != null) {
                Text(
                    tr("Landung ca. in {0} min", s.landingMin ?: 0) + (Radio.sonde.home?.let { h ->
                        String.format(app.pocketspectra.i18n.I18n.locale, tr(", %.0f km von dir"), app.pocketspectra.sdr.AprsParser.distKm(h.first, h.second, s.landing.first, s.landing.second))
                    } ?: "") + tr(" (grob, ohne Gelände)"),
                    color = Warn, fontSize = Type.Caption,
                )
            }
        }
    }
}

/** Sondes as balloons with label, flight path and the predicted landing point. */
private class SondeOverlay(private val density: Float) : Overlay() {
    var sondes: List<Sonde> = emptyList()
    var tracks: Map<String, List<Pair<Double, Double>>> = emptyMap()
    var selected: String? = null
    var onSelect: (String?) -> Unit = {}
    private val pt = Point()
    private val pt2 = Point()
    private val fill = Paint(Paint.ANTI_ALIAS_FLAG).apply { style = Paint.Style.FILL }
    private val outline = Paint(Paint.ANTI_ALIAS_FLAG).apply { style = Paint.Style.STROKE; color = 0xFF1B2330.toInt(); strokeWidth = 1.2f * density }
    private val trackPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply { style = Paint.Style.STROKE; strokeCap = Paint.Cap.ROUND; strokeWidth = 2f * density }
    private val dash = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        style = Paint.Style.STROKE; strokeWidth = 1.5f * density; color = Warn.toArgb()
        pathEffect = android.graphics.DashPathEffect(floatArrayOf(8 * density, 6 * density), 0f)
    }
    private val text = Paint(Paint.ANTI_ALIAS_FLAG).apply { textSize = 11 * density; color = 0xFF1B2330.toInt(); isFakeBoldText = true }
    private val halo = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        textSize = 11 * density; color = 0xE6FFFFFF.toInt(); style = Paint.Style.STROKE; strokeWidth = 3 * density; isFakeBoldText = true
    }

    @Deprecated("osmdroid API")
    override fun draw(c: Canvas, mv: MapView, shadow: Boolean) {
        if (shadow) return
        val proj = mv.projection
        for ((serial, t) in tracks) {
            if (t.size < 2) continue
            trackPaint.color = if (serial == selected) 0xFFE8590C.toInt() else 0xAA4DABF7.toInt()
            val p = Path()
            t.forEachIndexed { i, (la, lo) ->
                proj.toPixels(GeoPoint(la, lo), pt)
                if (i == 0) p.moveTo(pt.x.toFloat(), pt.y.toFloat()) else p.lineTo(pt.x.toFloat(), pt.y.toFloat())
            }
            c.drawPath(p, trackPaint)
        }
        for (s in sondes) {
            val lat = s.lat ?: continue
            val lon = s.lon ?: continue
            proj.toPixels(GeoPoint(lat, lon), pt)
            s.landing?.let { (la, lo) ->
                proj.toPixels(GeoPoint(la, lo), pt2)
                c.drawLine(pt.x.toFloat(), pt.y.toFloat(), pt2.x.toFloat(), pt2.y.toFloat(), dash)
                fill.color = Warn.toArgb()
                val r = 6 * density
                c.drawLine(pt2.x - r, pt2.y - r, pt2.x + r, pt2.y + r, dash)
                c.drawLine(pt2.x - r, pt2.y + r, pt2.x + r, pt2.y - r, dash)
            }
            val isSel = s.serial == selected
            fill.color = if (isSel) Warn.toArgb() else 0xFF4DABF7.toInt()
            val r = (if (isSel) 8f else 6f) * density
            c.drawCircle(pt.x.toFloat(), pt.y - r, r, fill)
            c.drawCircle(pt.x.toFloat(), pt.y - r, r, outline)
            val label = s.serial + (s.altM?.let { String.format(app.pocketspectra.i18n.I18n.locale, " %,.0f m", it) } ?: "")
            c.drawText(label, pt.x + r + 3 * density, pt.y - r + 4 * density, halo)
            c.drawText(label, pt.x + r + 3 * density, pt.y - r + 4 * density, text)
        }
    }

    override fun onSingleTapConfirmed(e: MotionEvent, mv: MapView): Boolean {
        val proj = mv.projection
        var best: Sonde? = null
        var bestD = 32 * density
        for (s in sondes) {
            val lat = s.lat ?: continue
            val lon = s.lon ?: continue  // a position is used only whole
            proj.toPixels(GeoPoint(lat, lon), pt)
            val d = hypot(pt.x - e.x, pt.y - e.y)
            if (d < bestD) { bestD = d; best = s }
        }
        if (best != null) onSelect(best.serial)
        return best != null
    }
}
