// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.ui

import app.pocketspectra.i18n.tr

import android.content.Context
import android.graphics.Canvas
import android.graphics.DashPathEffect
import android.graphics.Paint
import android.graphics.Path
import android.graphics.Point
import android.view.MotionEvent
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ExperimentalLayoutApi
import androidx.compose.foundation.layout.FlowRow
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.toArgb
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.compose.ui.viewinterop.AndroidView
import androidx.lifecycle.Lifecycle
import androidx.lifecycle.LifecycleEventObserver
import androidx.lifecycle.compose.LocalLifecycleOwner
import app.pocketspectra.data.OfflineBaseMap
import app.pocketspectra.data.isOnline
import app.pocketspectra.data.tileUrl
import app.pocketspectra.data.validTileServer
import app.pocketspectra.sdr.Aircraft
import app.pocketspectra.sdr.AircraftInfo
import app.pocketspectra.sdr.RouteInfo
import coil.compose.AsyncImage
import java.io.File
import java.util.Locale
import kotlin.math.hypot
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.delay
import kotlinx.coroutines.withContext
import org.osmdroid.config.Configuration
import org.osmdroid.tileprovider.tilesource.TileSourceFactory
import org.osmdroid.util.GeoPoint
import org.osmdroid.util.MapTileIndex
import org.osmdroid.views.CustomZoomButtonsController
import org.osmdroid.views.MapView
import org.osmdroid.views.overlay.CopyrightOverlay
import org.osmdroid.views.overlay.Overlay

/** OpenStreetMap with all aircraft; tap one to select it. */
@Composable
fun AircraftMap(
    modifier: Modifier,
    aircraft: List<Aircraft>,
    tracks: Map<String, List<Pair<Double, Double>>>,
    home: Pair<Double, Double>?,
    selected: String?,
    onSelect: (String?) -> Unit,
    offlineMaps: List<java.io.File> = emptyList(),
    focus: Pair<Double, Double>? = null,      // centre the map here when [focusKey] changes
    focusKey: Int = 0,
    extra: Overlay? = null,                   // further layer above the aircraft (ships)
    rings: IntArray = intArrayOf(50, 100, 200),
) {
    val ctx = LocalContext.current
    val lifecycle = LocalLifecycleOwner.current.lifecycle
    val overlay = remember { AircraftOverlay(ctx.resources.displayMetrics.density) }
    val base = remember { BaseMapOverlay(ctx.resources.displayMetrics.density) }
    val state = remember { object { var centered = false; var focusKey = 0 } }
    var online by remember { mutableStateOf(isOnline(ctx)) }
    var mode by remember { mutableStateOf("") }
    val tiles = remember { onlineTiles(app.pocketspectra.sdr.Radio.prefs.tileServer) }
    val map = remember {
        configureOsmdroid(ctx)
        MapView(ctx).apply {
            setTileSource(tiles)
            setMultiTouchControls(true)
            zoomController.setVisibility(CustomZoomButtonsController.Visibility.NEVER)
            minZoomLevel = 3.0
            maxZoomLevel = 16.0
            isTilesScaledToDpi = true
            controller.setZoom(8.0)
            controller.setCenter(GeoPoint(51.0, 10.0))
            // normal light street map; missing tiles stay transparent so the built-in base map shows
            overlayManager.tilesOverlay.loadingBackgroundColor = android.graphics.Color.TRANSPARENT
            overlayManager.tilesOverlay.loadingLineColor = android.graphics.Color.TRANSPARENT
            setBackgroundColor(0xFFF2EFE9.toInt())
            overlays.add(base)
            overlays.add(overlay)
            extra?.let { overlays.add(it) }
            overlays.add(CopyrightOverlay(ctx).apply { setTextColor(0xFFB0B8C0.toInt()) })
        }
    }
    // built-in base map (loaded once in the background) and online/offline switching
    LaunchedEffect(Unit) {
        base.data = withContext(Dispatchers.IO) { OfflineBaseMap.get(ctx) }
        map.invalidate()
        while (true) {
            online = isOnline(ctx)
            delay(10_000)
        }
    }
    // tile source: offline street map (Mapsforge) when there is no internet, else OSM tiles
    LaunchedEffect(online, offlineMaps) {
        val useOffline = offlineMaps.isNotEmpty() && !online
        if (useOffline) {
            runCatching {
                val src = org.osmdroid.mapsforge.MapsForgeTileSource.createFromFiles(offlineMaps.toTypedArray())
                map.setTileProvider(
                    org.osmdroid.mapsforge.MapsForgeTileProvider(org.osmdroid.tileprovider.util.SimpleRegisterReceiver(ctx), src, null),
                )
            }.onFailure { app.pocketspectra.AppLog.w("Offline-Karte nicht lesbar: ${it.message}") }
        } else {
            map.setTileProvider(org.osmdroid.tileprovider.MapTileProviderBasic(ctx, tiles))
            map.setUseDataConnection(online)
        }
        base.show = !online && offlineMaps.isEmpty()
        mode = when {
            online -> ""
            useOffline -> tr("Offline-Straßenkarte")
            else -> tr("Offline-Grundkarte (Straßenkarten unter „Karten“ laden)")
        }
        map.invalidate()
    }
    DisposableEffect(lifecycle) {
        val obs = LifecycleEventObserver { _, e ->
            when (e) {
                Lifecycle.Event.ON_RESUME -> map.onResume()
                Lifecycle.Event.ON_PAUSE -> map.onPause()
                else -> {}
            }
        }
        lifecycle.addObserver(obs)
        map.onResume()
        onDispose {
            lifecycle.removeObserver(obs)
            map.onPause()
        }
    }
    Box(modifier) {
    AndroidView(
        factory = { map },
        modifier = Modifier.matchParentSize(),
        update = { mv ->
            overlay.aircraft = aircraft
            overlay.tracks = tracks
            overlay.home = home
            overlay.rings = rings
            overlay.selected = selected
            overlay.onSelect = onSelect
            if (focus != null && focusKey != state.focusKey) {
                state.focusKey = focusKey
                mv.controller.animateTo(GeoPoint(focus.first, focus.second))
            }
            if (!state.centered) {
                val c = home ?: aircraft.firstOrNull { it.lat != null && it.lon != null }?.let { it.lat!! to it.lon!! }
                if (c != null) {
                    mv.controller.setCenter(GeoPoint(c.first, c.second))
                    state.centered = true
                }
            }
            mv.invalidate()
        },
    )
        if (mode.isNotEmpty()) {
            Text(
                mode,
                fontSize = Type.Hint,
                color = TextDim,
                // end padding keeps the note clear of the "Karten" button in the top-right corner
                modifier = Modifier.align(Alignment.TopStart).padding(start = 8.dp, top = 8.dp, end = 104.dp).background(Bg.copy(alpha = 0.75f), RoundedCornerShape(Corner.S))
                    .padding(horizontal = 6.dp, vertical = 2.dp),
            )
        }
    }
}

/** Built-in vector base map (coasts, borders, regions, cities, airports) for use without internet. */
private class BaseMapOverlay(private val density: Float) : Overlay() {
    var data: OfflineBaseMap? = null
    var show = false
    private val gp = GeoPoint(0.0, 0.0)
    private val pt = Point()
    private val path = Path()
    private fun line(color: Int, w: Float) = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        style = Paint.Style.STROKE; this.color = color; strokeWidth = w * density; strokeJoin = Paint.Join.ROUND
    }
    private val states = line(0xFFC9C2B8.toInt(), 0.8f)
    private val lakes = line(0xFF8DB3D6.toInt(), 1f)
    private val coast = line(0xFF5D93C2.toInt(), 1.4f)
    private val border = line(0xFF9A8FA6.toInt(), 1.4f)
    private val city = Paint(Paint.ANTI_ALIAS_FLAG).apply { textSize = 11 * density; color = 0xFF3D4550.toInt() }
    private val airport = Paint(Paint.ANTI_ALIAS_FLAG).apply { textSize = 10 * density; color = 0xFFB0620F.toInt(); isFakeBoldText = true }
    private val dot = Paint(Paint.ANTI_ALIAS_FLAG)

    /** Draws the base map as lines and labels; cities and airports appear by rank depending on the zoom level. */
    @Deprecated("osmdroid API")
    override fun draw(c: Canvas, mv: MapView, shadow: Boolean) {
        if (shadow || !show) return
        val d = data ?: return
        val proj = mv.projection
        val bb = mv.boundingBox
        val zoom = mv.zoomLevelDouble
        fun layer(id: Int, paint: Paint) {
            path.reset()
            for (l in d.layers[id] ?: return) {
                if (l.maxLat < bb.latSouth || l.minLat > bb.latNorth || l.maxLon < bb.lonWest || l.minLon > bb.lonEast) continue
                val co = l.coords
                for (i in 0 until co.size / 2) {
                    gp.setCoords(co[2 * i].toDouble(), co[2 * i + 1].toDouble())
                    proj.toPixels(gp, pt)
                    if (i == 0) path.moveTo(pt.x.toFloat(), pt.y.toFloat()) else path.lineTo(pt.x.toFloat(), pt.y.toFloat())
                }
            }
            c.drawPath(path, paint)
        }
        if (zoom >= 5.5) layer(OfflineBaseMap.STATES_EU, states)
        layer(OfflineBaseMap.LAKES, lakes)
        layer(OfflineBaseMap.COAST_WORLD, coast)
        layer(OfflineBaseMap.COAST_EU, coast)
        layer(OfflineBaseMap.BORDER_WORLD, border)
        layer(OfflineBaseMap.BORDER_EU, border)
        val maxCityRank = when { zoom < 5.5 -> 0; zoom < 7.5 -> 1; else -> 2 }
        for (p in d.places) {
            if (p.lat < bb.latSouth || p.lat > bb.latNorth || p.lon < bb.lonWest || p.lon > bb.lonEast) continue
            if (p.airport) {
                if (zoom < 6 && p.rank > 0 || zoom < 5) continue
            } else if (p.rank > maxCityRank) continue
            gp.setCoords(p.lat, p.lon)
            proj.toPixels(gp, pt)
            dot.color = if (p.airport) airport.color else city.color
            c.drawCircle(pt.x.toFloat(), pt.y.toFloat(), 2 * density, dot)
            c.drawText(p.name, pt.x + 4 * density, pt.y - 3 * density, if (p.airport) airport else city)
        }
    }
}

/** Online tiles: tile.openstreetmap.org, or the server from the settings (own cache folder per server). */
private fun onlineTiles(server: String): org.osmdroid.tileprovider.tilesource.OnlineTileSourceBase {
    if (!validTileServer(server)) return TileSourceFactory.MAPNIK
    return object : org.osmdroid.tileprovider.tilesource.OnlineTileSourceBase("tiles-" + Integer.toHexString(server.hashCode()), 0, 19, 256, ".png", arrayOf(server)) {
        override fun getTileURLString(i: Long) = tileUrl(server, MapTileIndex.getZoom(i), MapTileIndex.getX(i), MapTileIndex.getY(i))
    }
}

/** osmdroid setup: app user agent (OSM tile policy), tile cache in the app's cache folder (max 150 MB). */
private fun configureOsmdroid(ctx: Context) {
    val c = Configuration.getInstance()
    c.userAgentValue = "PocketSpectra-Android"   // OSM tile policy: identify the app
    val base = File(ctx.cacheDir, "osmdroid")
    c.osmdroidBasePath = base
    c.osmdroidTileCache = File(base, "tiles")
    c.tileFileSystemCacheMaxBytes = 150L * 1024 * 1024
    c.tileFileSystemCacheTrimBytes = 120L * 1024 * 1024
}

/** Draws range rings, tracks and aircraft symbols; handles taps. */
private class AircraftOverlay(private val density: Float) : Overlay() {
    var aircraft: List<Aircraft> = emptyList()
    var tracks: Map<String, List<Pair<Double, Double>>> = emptyMap()
    var home: Pair<Double, Double>? = null
    var rings = intArrayOf(50, 100, 200)
    var selected: String? = null
    var onSelect: (String?) -> Unit = {}

    private val pt = Point()
    private val plane = Path().apply {
        // nose up, unit size ~1
        moveTo(0f, -1f); lineTo(0.12f, -0.55f); lineTo(0.12f, -0.2f); lineTo(0.95f, 0.25f); lineTo(0.95f, 0.4f)
        lineTo(0.12f, 0.15f); lineTo(0.1f, 0.65f); lineTo(0.38f, 0.85f); lineTo(0.38f, 0.98f); lineTo(0f, 0.88f)
        lineTo(-0.38f, 0.98f); lineTo(-0.38f, 0.85f); lineTo(-0.1f, 0.65f); lineTo(-0.12f, 0.15f); lineTo(-0.95f, 0.4f)
        lineTo(-0.95f, 0.25f); lineTo(-0.12f, -0.2f); lineTo(-0.12f, -0.55f); close()
    }
    private val fill = Paint(Paint.ANTI_ALIAS_FLAG).apply { style = Paint.Style.FILL }
    private val outline = Paint(Paint.ANTI_ALIAS_FLAG).apply { style = Paint.Style.STROKE; color = 0xFF1B2330.toInt() }
    private val trackPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply { style = Paint.Style.STROKE; strokeCap = Paint.Cap.ROUND }
    private val ringPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        style = Paint.Style.STROKE; color = 0x99207068.toInt(); strokeWidth = 1.2f * density
        pathEffect = DashPathEffect(floatArrayOf(6 * density, 6 * density), 0f)
    }
    private val text = Paint(Paint.ANTI_ALIAS_FLAG).apply { textSize = 11 * density; color = 0xFF1B2330.toInt(); isFakeBoldText = true }
    private val halo = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        textSize = 11 * density; color = 0xE6FFFFFF.toInt(); style = Paint.Style.STROKE; strokeWidth = 3 * density; isFakeBoldText = true
    }

    @Deprecated("osmdroid API")
    override fun draw(c: Canvas, mv: MapView, shadow: Boolean) {
        if (shadow) return
        val proj = mv.projection
        // receiver + range rings
        home?.let { (lat, lon) ->
            proj.toPixels(GeoPoint(lat, lon), pt)
            for (km in rings) {
                val r = proj.metersToPixels(km * 1000f, lat, mv.zoomLevelDouble)
                c.drawCircle(pt.x.toFloat(), pt.y.toFloat(), r, ringPaint)
                c.drawText("$km km", pt.x + 4 * density, pt.y - r - 3 * density, halo)
                c.drawText("$km km", pt.x + 4 * density, pt.y - r - 3 * density, text)
            }
            fill.color = Accent.toArgb()
            c.drawCircle(pt.x.toFloat(), pt.y.toFloat(), 5 * density, fill)
        }
        // tracks: all faint, the selected one bright
        for ((hex, t) in tracks) {
            if (t.size < 2) continue
            val sel = hex == selected
            trackPaint.color = if (sel) 0xFFE8590C.toInt() else 0x66304050
            trackPaint.strokeWidth = (if (sel) 2.5f else 1.2f) * density
            val p = Path()
            t.forEachIndexed { i, (la, lo) ->
                proj.toPixels(GeoPoint(la, lo), pt)
                if (i == 0) p.moveTo(pt.x.toFloat(), pt.y.toFloat()) else p.lineTo(pt.x.toFloat(), pt.y.toFloat())
            }
            c.drawPath(p, trackPaint)
        }
        // aircraft, selected last (on top)
        for (a in aircraft.sortedBy { it.hex == selected }) {
            val lat = a.lat ?: continue
            val lon = a.lon ?: continue
            proj.toPixels(GeoPoint(lat, lon), pt)
            val sel = a.hex == selected
            val size = (if (sel) 15f else 11f) * density
            fill.color = when {
                a.emergency != null -> Bad.toArgb()
                sel -> Warn.toArgb()
                else -> altitudeColor(a.altitudeFt, onLight = true).toArgb()
            }
            // gone quiet: last known position, faded
            if (a.stale && !sel) fill.alpha = 110
            c.save()
            c.translate(pt.x.toFloat(), pt.y.toFloat())
            c.rotate(a.trackDeg?.toFloat() ?: 0f)
            c.scale(size, size)
            outline.strokeWidth = 1.5f / size * density
            c.drawPath(plane, fill)
            c.drawPath(plane, outline)
            c.restore()
            val label = a.callsign ?: a.hex
            val alt = a.altitudeFt?.let { if (a.onGround) tr("Boden") else "FL${it / 100}" } ?: ""
            val x = pt.x + size + 2 * density
            c.drawText(label, x, pt.y.toFloat(), halo)
            c.drawText(label, x, pt.y.toFloat(), text)
            if (alt.isNotEmpty()) {
                c.drawText(alt, x, pt.y + 12 * density, halo)
                c.drawText(alt, x, pt.y + 12 * density, text)
            }
        }
    }

    /** Selects the aircraft nearest to the tap (within a finger's width). */
    override fun onSingleTapConfirmed(e: MotionEvent, mv: MapView): Boolean {
        val proj = mv.projection
        var best: Aircraft? = null
        var bestD = 36 * density
        for (a in aircraft) {
            val lat = a.lat ?: continue
            val lon = a.lon ?: continue  // a position is used only whole
            proj.toPixels(GeoPoint(lat, lon), pt)
            val d = hypot(pt.x - e.x, pt.y - e.y)
            if (d < bestD) { bestD = d; best = a }
        }
        onSelect(best?.hex)
        return best != null
    }
}

/** Flightradar-style card: photo, airline, route, type, registration and live values. */
@OptIn(ExperimentalLayoutApi::class)
@Composable
fun AircraftDetail(a: Aircraft, info: AircraftInfo?, route: RouteInfo?, modifier: Modifier = Modifier) {
    Surface(color = Surface1.copy(alpha = 0.96f), shape = RoundedCornerShape(Corner.L), modifier = modifier.fillMaxWidth()) {
        Column {
            val photo = info?.photoUrl ?: info?.thumbUrl
            if (photo != null) {
                Box {
                    AsyncImage(
                        model = photo,
                        contentDescription = tr("Foto {0}", info?.registration ?: a.hex),
                        contentScale = ContentScale.Crop,
                        modifier = Modifier.fillMaxWidth().height(150.dp).clip(RoundedCornerShape(topStart = 16.dp, topEnd = 16.dp)),
                    )
                    Text(
                        tr("Foto: airport-data.com"),
                        fontSize = Type.Tiny,
                        color = TextMain,
                        modifier = Modifier.align(Alignment.BottomEnd).background(Bg.copy(alpha = 0.75f)).padding(horizontal = 4.dp),
                    )
                }
            }
            Column(Modifier.padding(12.dp)) {
                Row(verticalAlignment = Alignment.CenterVertically) {
                    Text(a.callsign ?: a.hex, fontWeight = FontWeight.Bold, fontSize = Type.Large, fontFamily = FontFamily.Monospace)
                    Text(
                        "  " + listOfNotNull(route?.airline ?: app.pocketspectra.data.Airlines.name(a.callsign) ?: info?.owner).joinToString(),
                        color = TextDim,
                        fontSize = Type.Label,
                        modifier = Modifier.weight(1f),
                        maxLines = 1,
                    )
                    a.emergency?.let { Badge(it.uppercase(), Bad) }
                }
                if (route?.fromCode != null && route.toCode != null) {
                    Row(verticalAlignment = Alignment.CenterVertically, modifier = Modifier.padding(top = 4.dp)) {
                        Column {
                            Text(route.fromCode, fontWeight = FontWeight.Bold, fontSize = Type.Heading)
                            Text(route.fromCity ?: "", color = TextDim, fontSize = Type.Hint, maxLines = 1)
                        }
                        Text("  ✈  ", fontSize = Type.Large, color = Accent)
                        Column {
                            Text(route.toCode, fontWeight = FontWeight.Bold, fontSize = Type.Heading)
                            Text(route.toCity ?: "", color = TextDim, fontSize = Type.Hint, maxLines = 1)
                        }
                    }
                }
                Text(
                    listOfNotNull(info?.type, info?.registration, info?.country, "ICAO ${a.hex}").joinToString(" · "),
                    color = TextDim,
                    fontSize = Type.Caption,
                    modifier = Modifier.padding(top = 4.dp),
                )
                FlowRow(horizontalArrangement = Arrangement.spacedBy(14.dp), modifier = Modifier.padding(top = 6.dp)) {
                    LiveValue(tr("Höhe"), when {
                        a.onGround -> tr("Boden")
                        a.altitudeFt != null -> String.format(app.pocketspectra.i18n.I18n.locale, "%,d m", (a.altitudeFt * 0.3048).toInt())
                        else -> "–"
                    })
                    LiveValue(tr("Tempo"), a.speedKt?.let { String.format(app.pocketspectra.i18n.I18n.locale, "%.0f km/h", it * 1.852) } ?: "–")
                    LiveValue(tr("Kurs"), a.trackDeg?.let { "${it.toInt()}°" } ?: "–")
                    a.verticalRateFpm?.let { v -> if (v > 200 || v < -200) LiveValue(if (v > 0) tr("Steigt") else tr("Sinkt"), String.format(app.pocketspectra.i18n.I18n.locale, "%.1f m/s", kotlin.math.abs(v) * 0.00508)) }
                    a.distanceKm?.let { LiveValue(tr("Entfernung"), String.format(app.pocketspectra.i18n.I18n.locale, "%.0f km", it)) }
                    a.squawk?.let { LiveValue(tr("Squawk"), it) }
                }
            }
        }
    }
}

/** Small label/value pair in the map's info box. */
@Composable
private fun LiveValue(label: String, value: String) {
    Column {
        Text(value, fontSize = Type.Body, fontWeight = FontWeight.SemiBold)
        Text(label, color = TextDim, fontSize = Type.Tiny)
    }
}
