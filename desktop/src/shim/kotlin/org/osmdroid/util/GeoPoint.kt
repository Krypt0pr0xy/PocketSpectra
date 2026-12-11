// SPDX-License-Identifier: GPL-2.0-or-later
package org.osmdroid.util

class GeoPoint(var latitude: Double, var longitude: Double) {
    fun setCoords(lat: Double, lon: Double) { latitude = lat; longitude = lon }
}

class BoundingBox(val latNorth: Double, val lonEast: Double, val latSouth: Double, val lonWest: Double)
