// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra

import android.app.Application
import app.pocketspectra.sdr.Radio

/** The edition this is: selects the components of assets/licenses.json (the Linux edition has its own value). */
const val PLATFORM = "android"

/** Application: sets up crash handling, the log, offline maps and the [app.pocketspectra.sdr.Radio] controller before any screen opens. */
class PocketSpectraApp : Application(), coil.ImageLoaderFactory {
    /** The image loader of the whole app: only the aircraft photos come from the network, through [photoHostGuard]. */
    override fun newImageLoader(): coil.ImageLoader = coil.ImageLoader.Builder(this)
        .okHttpClient { okhttp3.OkHttpClient.Builder().addNetworkInterceptor(photoHostGuard).build() }
        .build()

    override fun onCreate() {
        super.onCreate()
        Diagnostics.install(this)
        AppLog.init(this)
        org.osmdroid.mapsforge.MapsForgeTileSource.createInstance(this)  // offline street maps
        AppLog.i("App gestartet, Version ${packageManager.getPackageInfo(packageName, 0).versionName}")
        // language: a new installation starts in English (the setup asks), an update keeps German
        val prefs = app.pocketspectra.data.Prefs(this)
        val lang = prefs.language ?: (if (prefs.onboardingDone) "de" else app.pocketspectra.i18n.I18n.DEFAULT).also { if (prefs.onboardingDone) prefs.language = it }
        app.pocketspectra.i18n.I18n.load(this, lang)
        Radio.init(this)
        app.pocketspectra.sdr.AutoRecorder.alarm = AutoRecAlarm(this)
        ReportView.impl = AndroidReportView
        app.pocketspectra.sdr.AutoRecorder.load()
    }
}

/**
 * Every request the image loader sends, also one a redirect leads to, goes only to an address
 * [app.pocketspectra.sdr.photoHostOk] accepts (https, a known photo host): one of those hosts cannot
 * send the app on to another host. Scheme and host are OkHttp's own (parsed already): an address
 * OkHttp sends but java.net.URI would refuse (a "|" in the query) is not turned away.
 */
internal val photoHostGuard = okhttp3.Interceptor { chain ->
    val url = chain.request().url
    if (!app.pocketspectra.sdr.photoHostOk(url.scheme, url.host)) throw java.io.IOException("Foto: Adresse nicht zugelassen (${url.host})")
    chain.proceed(chain.request())
}
