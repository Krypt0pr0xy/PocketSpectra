// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.screens

import androidx.compose.ui.test.junit4.createComposeRule
import androidx.test.core.app.ApplicationProvider
import app.pocketspectra.fallbackTab
import app.pocketspectra.sdr.DeviceState
import app.pocketspectra.sdr.Function
import app.pocketspectra.sdr.Radio
import app.pocketspectra.ui.DigitalNav
import app.pocketspectra.ui.PocketSpectraTheme
import org.junit.Assert.assertEquals
import org.junit.Before
import org.junit.Rule
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.annotation.Config

/**
 * A favourite taken out of the navigation while its tab is shown: an analog band goes back to
 * Analog, a decoder to Digital with that decoder, and the way back is stored, so starring the
 * item again does not jump to its tab.
 */
@RunWith(RobolectricTestRunner::class)
@Config(sdk = [34], application = android.app.Application::class)
class FavoriteTabTest {
    @get:Rule(order = 0) val activity = ComposeActivityRule()
    @get:Rule(order = 1) val compose = createComposeRule()

    companion object {
        private var ready = false
    }

    private fun set(owner: Any, name: String, value: Any?) {
        val f = owner.javaClass.getDeclaredField(name).apply { isAccessible = true }
        @Suppress("UNCHECKED_CAST")
        (f.get(owner) as kotlinx.coroutines.flow.MutableStateFlow<Any?>).value = value
    }

    @Before fun setUp() {
        if (!ready) {
            app.pocketspectra.Diagnostics.install(ApplicationProvider.getApplicationContext())
            Radio.init(ApplicationProvider.getApplicationContext())
            ready = true
        }
        app.pocketspectra.i18n.I18n.setForTest("de", emptyMap())
        Radio.prefs.onboardingDone = true
        Radio.prefs.digitalMode = "ISM"
        set(Radio, "_device", DeviceState.Connected("RTL-SDR Blog V4", listOf(0, 90, 200, 496)))
        set(Radio, "_function", Function.IDLE)
    }

    @Test fun fallbackOfEachKind() {
        assertEquals("analog" to null, fallbackTab("fav:band:UKW-Rundfunk"))
        assertEquals("digital" to "FAX", fallbackTab("fav:FAX"))
        assertEquals("digital" to null, fallbackTab("fav:GONE"))
        assertEquals("analog" to null, fallbackTab("something"))
    }

    @Test fun removedDecoderFavouriteOpensItInDigital() {
        Radio.prefs.digitalFavorites = listOf("FAX")
        Radio.prefs.mainView = "fav:FAX"
        compose.setContent { PocketSpectraTheme { app.pocketspectra.App() } }
        compose.waitForIdle()
        compose.runOnUiThread { DigitalNav.toggleFavorite("FAX") }
        compose.waitForIdle()
        assertEquals("digital", Radio.prefs.mainView)
        assertEquals("FAX", DigitalNav.mode.value)
        // starred again: it comes back to the navigation, the page stays on Digital
        compose.runOnUiThread { DigitalNav.toggleFavorite("FAX") }
        compose.waitForIdle()
        assertEquals("digital", Radio.prefs.mainView)
        Radio.prefs.digitalFavorites = emptyList()
    }

    @Test fun removedBandFavouriteGoesBackToAnalog() {
        val key = app.pocketspectra.ui.bandFavoriteKey(app.pocketspectra.data.BAND_PRESETS.first())
        Radio.prefs.digitalFavorites = listOf(key)
        Radio.prefs.mainView = "fav:$key"
        compose.setContent { PocketSpectraTheme { app.pocketspectra.App() } }
        compose.waitForIdle()
        compose.runOnUiThread { DigitalNav.toggleFavorite(key) }
        compose.waitForIdle()
        assertEquals("analog", Radio.prefs.mainView)
        Radio.prefs.digitalFavorites = emptyList()
    }

    /** An own quick-select entry (Extras → Schnellwahl) as favourite is an analog band too. */
    @Test fun removedOwnEntryFavouriteGoesBackToAnalog() {
        val own = app.pocketspectra.data.BandPreset("Eigener Testkanal", "", 145_500_000L, app.pocketspectra.data.Demod.NFM, 12_500)
        compose.runOnUiThread { Radio.saveUserPreset(own) }
        val key = app.pocketspectra.ui.bandFavoriteKey(own)
        Radio.prefs.digitalFavorites = listOf(key)
        Radio.prefs.mainView = "fav:$key"
        compose.setContent { PocketSpectraTheme { app.pocketspectra.App() } }
        compose.waitForIdle()
        assertEquals("fav:$key", Radio.prefs.mainView)
        compose.runOnUiThread { DigitalNav.toggleFavorite(key) }
        compose.waitForIdle()
        assertEquals("analog", Radio.prefs.mainView)
        Radio.prefs.digitalFavorites = emptyList()
        compose.runOnUiThread { Radio.deleteUserPreset(own) }
    }
}
