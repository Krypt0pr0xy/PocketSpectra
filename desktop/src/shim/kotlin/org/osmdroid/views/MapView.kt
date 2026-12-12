// SPDX-License-Identifier: GPL-2.0-or-later
package org.osmdroid.views

import android.graphics.Point
import org.osmdroid.util.GeoPoint

/** Web-Mercator projection of the visible map: what the app's map layers ask of osmdroid. */
class Projection(private val zoom: Double, private val originX: Double, private val originY: Double) {
    fun toPixels(g: GeoPoint, out: Point?): Point {
        val (x, y) = MapView.worldPx(g.latitude, g.longitude, zoom)
        val p = out ?: Point()
        p.x = (x - originX).toInt(); p.y = (y - originY).toInt()
        return p
    }
    fun fromPixels(x: Int, y: Int): GeoPoint = MapView.geo(x + originX, y + originY, zoom)

    /** Pixels for [meters] on the ground at [lat] (Mercator scale). */
    fun metersToPixels(meters: Float, lat: Double, zoom: Double): Float {
        val mPerPx = 156543.03392 * Math.cos(Math.toRadians(lat)) / Math.pow(2.0, zoom)
        return (meters / mPerPx).toFloat()
    }
}

/** The map state handed to the layers: zoom and the projection of the visible area. */
class MapView(val zoomLevelDouble: Double, val projection: Projection, val boundingBox: org.osmdroid.util.BoundingBox) {
    companion object {
        const val TILE = 256.0
        fun worldPx(lat: Double, lon: Double, zoom: Double): Pair<Double, Double> {
            val size = TILE * Math.pow(2.0, zoom)
            val x = (lon + 180.0) / 360.0 * size
            val s = Math.sin(Math.toRadians(lat.coerceIn(-85.05, 85.05)))
            val y = (0.5 - Math.log((1 + s) / (1 - s)) / (4 * Math.PI)) * size
            return x to y
        }
        fun geo(x: Double, y: Double, zoom: Double): GeoPoint {
            val size = TILE * Math.pow(2.0, zoom)
            val lon = x / size * 360.0 - 180.0
            val n = Math.PI - 2.0 * Math.PI * y / size
            val lat = Math.toDegrees(Math.atan(Math.sinh(n)))
            return GeoPoint(lat, lon)
        }
    }
}
