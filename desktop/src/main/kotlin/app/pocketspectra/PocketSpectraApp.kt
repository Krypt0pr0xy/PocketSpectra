// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra

import android.content.Context
import app.pocketspectra.sdr.Radio

/** The edition this is: selects the components of assets/licenses.json. */
const val PLATFORM = "linux"

/** Linux: the same start-up as Android's Application (crash log, log file, language, radio). */
object PocketSpectraApp {
    fun start(ctx: Context) {
        Diagnostics.install(ctx)
        AppLog.init(ctx)
        AppLog.i("App gestartet, Version ${BuildInfo.VERSION} (Linux ${System.getProperty("os.arch")})")
        loadLanguage(ctx)
        Radio.init(ctx)
        // Window closed, Ctrl+C or SIGTERM while receiving: the process ends through exit(), which
        // destroys the engine with its reader and processing threads still running, and C++ then
        // ends the process with std::terminate (SIGABRT, core dump). Stop them first.
        Runtime.getRuntime().addShutdownHook(Thread({
            runCatching { Radio.stop() }
            runCatching { if (app.pocketspectra.sdr.Engine.loaded) app.pocketspectra.sdr.Engine.close() }
        }, "engine-close"))
    }

    /** The language from the settings, else the desktop's (also for the message of a second window, which starts nothing else). */
    fun loadLanguage(ctx: Context) {
        val prefs = app.pocketspectra.data.Prefs(ctx)
        val lang = prefs.language ?: (systemLanguage() ?: app.pocketspectra.i18n.I18n.DEFAULT)
        app.pocketspectra.i18n.I18n.load(ctx, lang)
    }

    /** The desktop's language if the app has it, else null (then the setup asks). */
    private fun systemLanguage(): String? {
        val l = java.util.Locale.getDefault().language
        return l.takeIf { it in setOf("de", "en", "es", "fr", "pt", "zh") }
    }
}
