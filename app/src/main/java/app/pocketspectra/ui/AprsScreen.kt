// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.ui

import app.pocketspectra.i18n.tr

import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.horizontalScroll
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
import androidx.compose.material3.FilterChip
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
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
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import app.pocketspectra.sdr.AprsStation
import app.pocketspectra.sdr.Function
import app.pocketspectra.sdr.Radio
import java.text.SimpleDateFormat
import java.util.Date
import java.util.Locale
import kotlin.math.hypot
import org.osmdroid.util.GeoPoint
import org.osmdroid.views.MapView
import org.osmdroid.views.overlay.Overlay

/** APRS frequencies: Europe and North America. */
private val APRS_FREQS get() = listOf(144_800_000L to tr("144,800 (Europa)"), 144_390_000L to "144,390 (USA)")

/**
 * APRS: amateur radio positions (cars, hikers, weather stations, digipeaters) on 144.800 MHz,
 * on the map with tracks and in a list with comment, path and distance.
 */
@OptIn(ExperimentalMaterial3Api::class)
@Composable
fun AprsScreen() {
    val ctx = LocalContext.current
    val fn by Radio.function.collectAsState()
    val stations by Radio.aprs.stations.collectAsState()
    val tracks by Radio.aprs.tracks.collectAsState()
    val packets by Radio.aprs.packets.collectAsState()
    val freq by Radio.aprsFreq.collectAsState()
    val offline by Radio.offlineMaps.installed.collectAsState()
    val active = fn == Function.APRS
    var selected by rememberSaveable { mutableStateOf<String?>(null) }
    var mapsSheet by rememberSaveable { mutableStateOf(false) }
    var focusKey by remember { mutableIntStateOf(0) }
    var focus by remember { mutableStateOf<Pair<Double, Double>?>(null) }
    val layer = remember { AprsOverlay(ctx.resources.displayMetrics.density) }
    val sel = stations.firstOrNull { it.call == selected }
    layer.stations = stations
    layer.tracks = tracks
    layer.selected = selected
    layer.onSelect = { selected = it }

    // the location is only used for the distance; without permission APRS works too
    // the map starts at the first station heard (instead of the home position)
    val firstPos = stations.firstOrNull { it.lat != null && it.lon != null }
    androidx.compose.runtime.LaunchedEffect(firstPos != null) {
        if (firstPos != null && focus == null) { focus = firstPos.lat!! to firstPos.lon!!; focusKey++ }
    }
    val locLauncher = rememberLauncherForActivityResult(ActivityResultContracts.RequestPermission()) { Radio.startAprs() }
    fun start() {
        val granted = ctx.checkSelfPermission(Manifest.permission.ACCESS_COARSE_LOCATION) == PackageManager.PERMISSION_GRANTED
        if (granted) Radio.startAprs() else locLauncher.launch(Manifest.permission.ACCESS_COARSE_LOCATION)
    }

    Column(Modifier.fillMaxSize()) {
        Row(Modifier.padding(start = 16.dp, end = 16.dp, top = 8.dp), verticalAlignment = Alignment.CenterVertically) {
            BigActionButton(if (active) tr("Stopp") else tr("Empfang starten"), active, onClick = { if (active) Radio.stop() else start() })
            Text(
                if (active) "${countOf(stations.size, tr("Station"), tr("Stationen"))} · ${countOf(packets, tr("Paket"), tr("Pakete"))}" else tr("APRS · Amateurfunk-Positionen"),
                fontWeight = FontWeight.SemiBold, fontSize = Type.Lead, maxLines = 1,
                modifier = Modifier.weight(1f).padding(start = 12.dp),
            )
        }
        Row(Modifier.padding(horizontal = 16.dp).horizontalScroll(rememberScrollState()), horizontalArrangement = Arrangement.spacedBy(8.dp)) {
            APRS_FREQS.forEach { (hz, label) ->
                FilterChip(selected = freq == hz, onClick = { Radio.setAprsFreq(hz) }, label = { Text(label, fontSize = Type.Caption, maxLines = 1, softWrap = false) })
            }
        }
        val scaffold = rememberBottomSheetScaffoldState()
        BottomSheetScaffold(
            scaffoldState = scaffold,
            modifier = Modifier.weight(1f),
            sheetPeekHeight = mapSheetPeek(sel != null),
            sheetContainerColor = Surface1,
            containerColor = Bg,
            sheetContent = {
                Column(Modifier.fillMaxWidth().fillMaxHeight(0.92f).padding(horizontal = 12.dp)) {
                    Row(verticalAlignment = Alignment.CenterVertically) {
                        Text(
                            if (stations.isEmpty()) (if (active) tr("Warte auf Stationen … Antenne ca. 50 cm senkrecht") else tr("Empfang starten, um Stationen zu sehen"))
                            else tr("{0} · zuletzt gehört zuerst", countOf(stations.size, tr("Station"), tr("Stationen"))),
                            fontSize = Type.Label, color = TextDim, modifier = Modifier.weight(1f),
                        )
                        if (sel != null) TextButton(onClick = { selected = null }) { Text(tr("Schließen")) }
                    }
                    if (sel != null) StationDetail(sel)
                    LazyColumn(Modifier.fillMaxWidth().weight(1f).padding(top = 6.dp), verticalArrangement = Arrangement.spacedBy(4.dp)) {
                        items(stations, key = { it.call }) { s ->
                            Surface(
                                onClick = {
                                    selected = s.call
                                    if (s.lat != null && s.lon != null) { focus = s.lat to s.lon; focusKey++ }
                                },
                                color = if (s.call == selected) Selected else Surface2, border = selectedBorder(s.call == selected),
                                shape = RoundedCornerShape(Corner.M),
                                modifier = Modifier.fillMaxWidth(),
                            ) {
                                Row(Modifier.padding(horizontal = 10.dp, vertical = 8.dp), verticalAlignment = Alignment.CenterVertically) {
                                    Column(Modifier.weight(1f)) {
                                        Text(s.call, fontWeight = FontWeight.Bold, maxLines = 1)
                                        Text(
                                            listOfNotNull(s.kind, s.comment.takeIf { it.isNotBlank() }).joinToString(" · ").ifEmpty { "–" },
                                            color = TextDim, fontSize = Type.Hint, maxLines = 1, overflow = TextOverflow.Ellipsis,
                                        )
                                    }
                                    Column(horizontalAlignment = Alignment.End) {
                                        Text(SimpleDateFormat("HH:mm", app.pocketspectra.i18n.I18n.locale).format(Date(s.lastSeen)), fontSize = Type.Label)
                                        Text(
                                            s.distanceKm?.let { String.format(app.pocketspectra.i18n.I18n.locale, "%.0f km", it) } ?: if (s.lat == null) tr("ohne Position") else "",
                                            color = TextDim, fontSize = Type.Hint,
                                        )
                                    }
                                }
                            }
                        }
                    }
                }
            },
        ) { pad ->
            Box(Modifier.fillMaxSize().padding(bottom = pad.calculateBottomPadding())) {
                AircraftMap(
                    Modifier.matchParentSize(), emptyList(), emptyMap(), Radio.aprs.home, null,
                    onSelect = { if (it == null) selected = null }, offlineMaps = offline, focus = focus, focusKey = focusKey,
                    extra = layer, rings = intArrayOf(25, 50, 100),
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
}

/** Details of the selected station. */
@Composable
private fun StationDetail(s: AprsStation) {
    Surface(color = Surface2, shape = RoundedCornerShape(Corner.M), modifier = Modifier.fillMaxWidth()) {
        Column(Modifier.padding(horizontal = 10.dp, vertical = 6.dp)) {
            Text(listOfNotNull(s.call, s.kind).joinToString(" · "), fontWeight = FontWeight.Bold, maxLines = 1)
            if (s.comment.isNotBlank()) Text(s.comment, fontSize = Type.Label, maxLines = 2, overflow = TextOverflow.Ellipsis)
            Text(
                listOfNotNull(
                    s.speedKmh?.let { String.format(app.pocketspectra.i18n.I18n.locale, "%.0f km/h", it) },
                    s.course?.let { "$it°" },
                    s.altitudeM?.let { tr("{0} m Höhe", it) },
                    s.distanceKm?.let { String.format(app.pocketspectra.i18n.I18n.locale, tr("%.1f km entfernt"), it) },
                    "${countOf(s.packets, tr("Paket"), tr("Pakete"))}",
                    s.path.takeIf { it.isNotBlank() }?.let { tr("über {0}", it) },
                ).joinToString(" · "),
                color = TextDim, fontSize = Type.Caption, maxLines = 2,
            )
        }
    }
}

/** Colour by kind: moving (vehicles) orange, weather blue, digipeaters/gateways green, others teal. */
private fun stationColor(s: AprsStation): Int = when (s.symbol) {
    '>', '<', 'k', 'u', 'v', 'j', 'R', 'U', 'b', '[', '^', '\'', 'X', 's', 'Y', 'O', 'a', 'f', '!' -> 0xFFF08C00.toInt()
    '_' -> 0xFF4DABF7.toInt()
    '#', '&', 'r', '`' -> 0xFF51CF66.toInt()
    else -> Accent.toArgb()
}

/** Stations as dots with call sign, tracks of moving stations. */
private class AprsOverlay(private val density: Float) : Overlay() {
    var stations: List<AprsStation> = emptyList()
    var tracks: Map<String, List<Pair<Double, Double>>> = emptyMap()
    var selected: String? = null
    var onSelect: (String?) -> Unit = {}
    private val pt = Point()
    private val fill = Paint(Paint.ANTI_ALIAS_FLAG).apply { style = Paint.Style.FILL }
    private val outline = Paint(Paint.ANTI_ALIAS_FLAG).apply { style = Paint.Style.STROKE; color = 0xFF1B2330.toInt(); strokeWidth = 1.2f * density }
    private val trackPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply { style = Paint.Style.STROKE; strokeCap = Paint.Cap.ROUND }
    private val text = Paint(Paint.ANTI_ALIAS_FLAG).apply { textSize = 11 * density; color = 0xFF1B2330.toInt(); isFakeBoldText = true }
    private val halo = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        textSize = 11 * density; color = 0xE6FFFFFF.toInt(); style = Paint.Style.STROKE; strokeWidth = 3 * density; isFakeBoldText = true
    }

    @Deprecated("osmdroid API")
    override fun draw(c: Canvas, mv: MapView, shadow: Boolean) {
        if (shadow) return
        val proj = mv.projection
        for ((call, t) in tracks) {
            if (t.size < 2) continue
            val isSel = call == selected
            trackPaint.color = if (isSel) 0xFFE8590C.toInt() else 0x88F08C00.toInt()
            trackPaint.strokeWidth = (if (isSel) 2.5f else 1.5f) * density
            val p = Path()
            t.forEachIndexed { i, (la, lo) ->
                proj.toPixels(GeoPoint(la, lo), pt)
                if (i == 0) p.moveTo(pt.x.toFloat(), pt.y.toFloat()) else p.lineTo(pt.x.toFloat(), pt.y.toFloat())
            }
            c.drawPath(p, trackPaint)
        }
        val zoom = mv.zoomLevelDouble
        for (s in stations.sortedBy { it.call == selected }) {
            val lat = s.lat ?: continue
            val lon = s.lon ?: continue
            proj.toPixels(GeoPoint(lat, lon), pt)
            val isSel = s.call == selected
            fill.color = if (isSel) Warn.toArgb() else stationColor(s)
            val r = (if (isSel) 7f else 5f) * density
            if (s.isObject) {
                c.drawRect(pt.x - r, pt.y - r, pt.x + r, pt.y + r, fill)
                c.drawRect(pt.x - r, pt.y - r, pt.x + r, pt.y + r, outline)
            } else {
                c.drawCircle(pt.x.toFloat(), pt.y.toFloat(), r, fill)
                c.drawCircle(pt.x.toFloat(), pt.y.toFloat(), r, outline)
            }
            if (zoom >= 9 || isSel) {
                val x = pt.x + r + 3 * density
                c.drawText(s.call, x, pt.y + 4 * density, halo)
                c.drawText(s.call, x, pt.y + 4 * density, text)
            }
        }
    }

    /** Selects the station nearest to the tap. */
    override fun onSingleTapConfirmed(e: MotionEvent, mv: MapView): Boolean {
        val proj = mv.projection
        var best: AprsStation? = null
        var bestD = 32 * density
        for (s in stations) {
            val lat = s.lat ?: continue
            val lon = s.lon ?: continue  // a position is used only whole
            proj.toPixels(GeoPoint(lat, lon), pt)
            val d = hypot(pt.x - e.x, pt.y - e.y)
            if (d < bestD) { bestD = d; best = s }
        }
        if (best != null) onSelect(best.call)
        return best != null
    }
}
