// SPDX-License-Identifier: GPL-2.0-or-later
package android.location

/** No position service on the desktop: the app uses the position stored in its settings. */
class LocationManager {
    fun getProviders(enabledOnly: Boolean): List<String> = emptyList()
    fun getLastKnownLocation(provider: String): Location? = null
}

class Location(val latitude: Double, val longitude: Double, val time: Long)
