// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.screens

import androidx.compose.ui.geometry.Rect
import androidx.compose.ui.semantics.SemanticsProperties
import androidx.compose.ui.semantics.getOrNull
import androidx.compose.ui.test.assertIsDisplayed
import androidx.compose.ui.test.hasAnyAncestor
import androidx.compose.ui.test.hasContentDescription
import androidx.compose.ui.test.hasScrollAction
import androidx.compose.ui.test.junit4.createComposeRule
import androidx.compose.ui.test.onAllNodesWithText
import androidx.compose.ui.test.onFirst
import androidx.compose.ui.test.onNodeWithContentDescription
import androidx.compose.ui.test.onRoot
import androidx.compose.ui.test.performScrollTo
import androidx.compose.ui.unit.toSize
import androidx.test.core.app.ApplicationProvider
import app.pocketspectra.sdr.DeviceState
import app.pocketspectra.sdr.Function
import app.pocketspectra.sdr.Radio
import app.pocketspectra.ui.PocketSpectraTheme
import org.junit.Assert.assertTrue
import org.junit.Before
import org.junit.Rule
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.annotation.Config

/**
 * Sondes and APRS in Digital, where the spectrum, the decoder row and the screen's own header
 * leave little height: the map is reached by scrolling the screen and is not covered by its
 * closed sheet. Before, the sheet covered the map (on a phone below the open spectrum, and held
 * sideways) and the screen did not scroll.
 */
@RunWith(RobolectricTestRunner::class)
@Config(sdk = [34], application = android.app.Application::class, qualifiers = "w360dp-h780dp")
class MapRoomTest {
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
        Radio.prefs.digitalFavorites = emptyList()
        Radio.prefs.lastTab = 1
        // the decoders' own spectrum heights: Sondes open (120 dp), APRS closed
        Radio.prefs.setSpectrumHeight("SONDE", 120)
        Radio.prefs.setSpectrumHeight("APRS", 0)
        set(Radio, "_function", Function.IDLE)
        set(Radio, "_source", app.pocketspectra.sdr.SourceConfig(false, "", 1234))
        set(Radio, "_device", DeviceState.Connected("RTL-SDR Blog V4", listOf(0, 90, 200, 496)))
        Radio.sonde.clear()
        Radio.aprs.clear()
    }

    private fun showApp(decoder: String) {
        Radio.prefs.digitalMode = decoder
        compose.setContent { PocketSpectraTheme { app.pocketspectra.App() } }
        repeat(5) { compose.mainClock.advanceTimeByFrame(); compose.waitForIdle() }
    }

    private val androidx.compose.ui.semantics.SemanticsNode.laidOut get() = Rect(positionInRoot, size.toSize())
    private fun laidOut(text: String, substring: Boolean) = compose.onAllNodesWithText(text, substring).onFirst().fetchSemanticsNode().laidOut
    private fun locationButton() = compose.onNodeWithContentDescription("Zum eigenen Standort")

    /** Top of the map's sheet: 22 dp above its drag handle. */
    private fun sheetTop() =
        compose.onNode(hasContentDescription("drag handle", substring = true, ignoreCase = true)).fetchSemanticsNode().laidOut.top - 22 * compose.density.density

    /**
     * Scrolls to the map's buttons (top right of the map): "Karten" and the own-position button are
     * then on the screen and above the closed sheet, with at least 80 dp of map from the text
     * "Karten" (about 30 dp below the map's top) to the sheet.
     */
    private fun mapReachable() {
        val scrolls = compose.onAllNodes(hasContentDescription("Zum eigenen Standort") and hasAnyAncestor(hasScrollAction())).fetchSemanticsNodes().isNotEmpty()
        if (scrolls) locationButton().performScrollTo()
        repeat(3) { compose.mainClock.advanceTimeByFrame(); compose.waitForIdle() }
        val d = compose.density.density
        val window = compose.onRoot().fetchSemanticsNode().laidOut
        val maps = laidOut("Karten", substring = false)
        val button = locationButton().fetchSemanticsNode().laidOut
        val sheetTop = sheetTop()
        assertTrue("\"Karten\" $maps outside the window $window", maps.top >= window.top && maps.bottom <= window.bottom)
        // its icon above the sheet: the touch area reaches 8 dp beyond it
        assertTrue("own-position button $button under the sheet (from $sheetTop)", button.height > 0f && button.bottom - 8 * d <= sheetTop)
        assertTrue("only ${(sheetTop - maps.top) / d} dp of map from \"Karten\" to the sheet", sheetTop - maps.top >= 80 * d)
    }

    /** A sonde heard: the sheet shows its values (its closed part is 170 dp high). */
    private fun sondeHeard() {
        set(Radio, "_function", Function.SONDE)
        Radio.sonde.handle("M20|305-2-12345|88|48.950000|9.050000|5300.0|2.00|-9.00|-12.00||2.6|1")
    }

    /** A phone below the open spectrum: the closed sheet covered all but 35 dp of the map. */
    @Test fun sondesOnAPhone() {
        sondeHeard()
        showApp("SONDE")
        mapReachable()
    }

    /** Held sideways the sheet covered the whole map and the "Suchen" button. */
    @Test @Config(qualifiers = "w780dp-h360dp") fun sondesSideways() {
        sondeHeard()
        showApp("SONDE")
        mapReachable()
        compose.onAllNodesWithText("Suchen").onFirst().performScrollTo().assertIsDisplayed()
    }

    /** APRS with its spectrum opened on a phone. */
    @Test fun aprsWithTheSpectrumOpen() {
        Radio.prefs.setSpectrumHeight("APRS", 120)
        showApp("APRS")
        mapReachable()
    }

    /** Held sideways the map was a strip of about 50 dp above the sheet. */
    @Test @Config(qualifiers = "w780dp-h360dp") fun aprsSideways() {
        showApp("APRS")
        mapReachable()
    }

    /** A phone with the spectrum closed (as APRS starts): the map fills the height, nothing scrolls. */
    @Test fun aprsOnAPhoneFillsTheHeight() {
        showApp("APRS")
        mapReachable()
        val d = compose.density.density
        val maps = laidOut("Karten", substring = false)
        val sheetTop = sheetTop()
        assertTrue("only ${(sheetTop - maps.top) / d} dp of map from \"Karten\" to the sheet", sheetTop - maps.top >= 250 * d)
        val ranges = compose.onAllNodes(hasScrollAction()).fetchSemanticsNodes().mapNotNull { it.config.getOrNull(SemanticsProperties.VerticalScrollAxisRange)?.maxValue?.invoke() }
        assertTrue("the screen scrolls: $ranges", ranges.all { it == 0f })
    }
}
