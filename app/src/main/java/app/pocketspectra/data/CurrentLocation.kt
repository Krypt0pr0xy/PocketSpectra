// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.data

import android.annotation.SuppressLint
import android.content.Context
import android.content.pm.PackageManager
import android.location.Location
import android.location.LocationManager
import android.os.Build
import android.os.CancellationSignal
import androidx.core.content.ContextCompat
import androidx.core.location.LocationManagerCompat

/** A position with its accuracy in metres (null if the provider gives none). */
data class OwnFix(val lat: Double, val lon: Double, val accuracyM: Float? = null)

/**
 * The phone's position for the own-position button on the maps, with the platform location
 * service only (no Play services) and the coarse permission the manifest already holds. Android
 * only; the Linux edition has a counterpart with the same API and no location service.
 */
object CurrentLocation {
    /** There is a location service on this platform at all (false on Linux). */
    const val SERVICE = true

    private fun lm(ctx: Context) = ctx.getSystemService(Context.LOCATION_SERVICE) as LocationManager

    fun granted(ctx: Context) =
        ctx.checkSelfPermission(android.Manifest.permission.ACCESS_COARSE_LOCATION) == PackageManager.PERMISSION_GRANTED

    /** Location switched on in the system settings. */
    fun enabled(ctx: Context) = LocationManagerCompat.isLocationEnabled(lm(ctx))

    /** The newest last fix of any provider (nothing is measured), or null. */
    @SuppressLint("MissingPermission")
    fun lastKnown(ctx: Context): OwnFix? {
        if (!granted(ctx)) return null
        val lm = lm(ctx)
        return lm.getProviders(true)
            .mapNotNull { runCatching { lm.getLastKnownLocation(it) }.getOrNull() }
            .maxByOrNull { it.time }
            ?.toFix()
    }

    /**
     * One current position, then the request ends (no tracking). Coarse permission: the fused
     * provider (Android 12+) or the network provider; GPS only from Android 12, where coarse
     * apps may use it. [onResult] gets null when no provider answers (the platform gives up
     * after about 30 s). Runs [onResult] on the main thread.
     */
    @SuppressLint("MissingPermission")
    fun requestOnce(ctx: Context, onResult: (OwnFix?) -> Unit) {
        val lm = lm(ctx)
        val on = runCatching { lm.getProviders(true) }.getOrDefault(emptyList())
        val order = if (Build.VERSION.SDK_INT >= 31) listOf(LocationManager.FUSED_PROVIDER, LocationManager.NETWORK_PROVIDER, LocationManager.GPS_PROVIDER)
        else listOf(LocationManager.NETWORK_PROVIDER)
        val provider = order.firstOrNull { it in on }
        if (!granted(ctx) || provider == null) { onResult(null); return }
        runCatching {
            LocationManagerCompat.getCurrentLocation(lm, provider, CancellationSignal(), ContextCompat.getMainExecutor(ctx)) { onResult(it?.toFix()) }
        }.onFailure { onResult(null) }
    }

    private fun Location.toFix() = OwnFix(latitude, longitude, if (hasAccuracy()) accuracy else null)
}
