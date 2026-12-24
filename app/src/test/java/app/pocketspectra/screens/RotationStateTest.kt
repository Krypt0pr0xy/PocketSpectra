// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.screens

import android.content.res.Configuration
import androidx.compose.runtime.CompositionLocalProvider
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue
import androidx.compose.ui.platform.LocalConfiguration
import androidx.compose.ui.test.click
import androidx.compose.ui.test.hasAnyAncestor
import androidx.compose.ui.test.hasText
import androidx.compose.ui.test.isDialog
import androidx.compose.ui.test.junit4.createComposeRule
import androidx.compose.ui.test.onAllNodesWithContentDescription
import androidx.compose.ui.test.onAllNodesWithText
import androidx.compose.ui.test.onFirst
import androidx.compose.ui.test.performClick
import androidx.compose.ui.test.performTouchInput
import androidx.test.core.app.ApplicationProvider
import app.pocketspectra.data.Demod
import app.pocketspectra.sdr.AnalogState
import app.pocketspectra.sdr.DeviceState
import app.pocketspectra.sdr.Function
import app.pocketspectra.sdr.Radio
import app.pocketspectra.ui.PocketSpectraTheme
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Before
import org.junit.Rule
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.annotation.Config

/**
 * Turning the phone keeps what is open on the screen. The activity handles the configuration
 * change itself (manifest), so the composition stays and only the window size changes: here the
 * size comes from a LocalConfiguration the test turns.
 */
@RunWith(RobolectricTestRunner::class)
@Config(sdk = [34], application = android.app.Application::class, qualifiers = "w360dp-h640dp")
class RotationStateTest {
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

    private var landscape by mutableStateOf(false)

    @Before fun setUp() {
        if (!ready) {
            app.pocketspectra.Diagnostics.install(ApplicationProvider.getApplicationContext())
            Radio.init(ApplicationProvider.getApplicationContext())
            ready = true
        }
        app.pocketspectra.i18n.I18n.setForTest("de", emptyMap())
        Radio.prefs.onboardingDone = true
        Radio.prefs.digitalFavorites = emptyList()
        set(Radio, "_device", DeviceState.Connected("RTL-SDR Blog V4", listOf(0, 90, 200, 496)))
        set(Radio, "_function", Function.IDLE)
        set(Radio, "_analog", AnalogState(100_400_000, Demod.WFM, 0, 100_000, -100f))
    }

    private fun show(tab: Int) {
        Radio.prefs.lastTab = tab
        compose.setContent {
            val base = LocalConfiguration.current
            val cfg = Configuration(base).apply {
                screenWidthDp = if (landscape) 640 else 360
                screenHeightDp = if (landscape) 360 else 640
                orientation = if (landscape) Configuration.ORIENTATION_LANDSCAPE else Configuration.ORIENTATION_PORTRAIT
            }
            CompositionLocalProvider(LocalConfiguration provides cfg) { PocketSpectraTheme { app.pocketspectra.App() } }
        }
        compose.waitForIdle()
    }

    private fun turn(toLandscape: Boolean) {
        landscape = toLandscape
        compose.waitForIdle()
    }

    private fun inDialog(text: String) = hasText(text) and hasAnyAncestor(isDialog())
    private fun count(m: androidx.compose.ui.test.SemanticsMatcher) = compose.onAllNodes(m).fetchSemanticsNodes().size

    @Test fun keypadKeepsItsDigits() {
        show(0)
        // the readout is one node for a screen reader (its digits and " MHz" are not nodes of their own)
        compose.onAllNodesWithContentDescription(app.pocketspectra.ui.readoutText(100_400_000)).onFirst().performTouchInput { click() }
        compose.waitForIdle()
        listOf("1", "4", "5").forEach { compose.onNode(inDialog(it)).performClick() }
        assertEquals(1, count(inDialog("145")))
        turn(true)   // RadioScreen -> RadioProScreen, bottom bar -> side rail
        assertEquals("keypad lost its digits in landscape", 1, count(inDialog("145")))
        compose.onNode(inDialog("2")).performClick()
        turn(false)
        assertEquals("keypad lost its digits back in portrait", 1, count(inDialog("1452")))
    }

    @Test fun spectrumZoomStays() {
        show(0)
        compose.onNode(hasText("1×", substring = true)).performClick()   // the zoom chip on the spectrum
        compose.waitForIdle()
        assertEquals(1, count(hasText("2×", substring = true)))
        turn(true)
        assertEquals("zoom back to 1× in landscape", 1, count(hasText("2×", substring = true)))
    }

    @Test fun extrasPageStays() {
        show(4)
        compose.onAllNodesWithText("Antennen").onFirst().performClick()
        compose.waitForIdle()
        assertTrue(count(hasText("0,95 Draht")) > 0)
        turn(true)
        assertTrue("Extras went back to its first page", count(hasText("0,95 Draht")) > 0)
    }
}
