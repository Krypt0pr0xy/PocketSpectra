// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.screens

import androidx.compose.runtime.CompositionLocalProvider
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.test.hasClickAction
import androidx.compose.ui.test.hasText
import androidx.compose.ui.test.junit4.createComposeRule
import androidx.compose.ui.test.onAllNodesWithText
import androidx.compose.ui.test.onFirst
import androidx.compose.ui.test.onRoot
import androidx.compose.ui.test.performClick
import androidx.compose.ui.test.performScrollTo
import androidx.compose.ui.unit.Density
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
 * A narrow phone with a large system font: the ADS-B map keeps its height below the online
 * lookup question (its "Karten" button stays above the closed sheet; before, the question took
 * the map's height at 200 % and on shorter phones at 130 %), the antenna calculator's
 * quick picks all lie on the screen, and the RTTY pause hint names the symbol that is shown.
 */
@RunWith(RobolectricTestRunner::class)
@org.robolectric.annotation.GraphicsMode(org.robolectric.annotation.GraphicsMode.Mode.NATIVE)  // real text sizes
@Config(sdk = [34], application = android.app.Application::class, qualifiers = "w360dp-h780dp")
class LargeFontTest {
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
        set(Radio, "_device", DeviceState.Connected("RTL-SDR Blog V4", listOf(0, 90, 200, 496)))
        set(Radio, "_function", Function.IDLE)
    }

    private fun show(fontScale: Float, content: @androidx.compose.runtime.Composable () -> Unit) {
        compose.setContent {
            CompositionLocalProvider(LocalDensity provides Density(LocalDensity.current.density, fontScale)) { PocketSpectraTheme { content() } }
        }
        frames()
    }

    private fun frames() = repeat(5) { compose.mainClock.advanceTimeByFrame(); compose.waitForIdle() }

    /** Where a node is laid out, not clipped by its parents (boundsInRoot would hide an overflow). */
    private val androidx.compose.ui.semantics.SemanticsNode.laidOut get() = androidx.compose.ui.geometry.Rect(positionInRoot, size.toSize())

    private fun laidOut(text: String) = compose.onAllNodesWithText(text).onFirst().fetchSemanticsNode().laidOut

    /** The map keeps at least 100 dp between the question and its closed sheet, with "Karten" on it; the answers can be reached. */
    private fun mapButtonAboveTheSheet(fontScale: Float) {
        Radio.prefs.lastTab = 3
        Radio.prefs.adsbView = 0
        // not answered yet: the question stands above the map
        ApplicationProvider.getApplicationContext<android.content.Context>().getSharedPreferences("pocketspectra", android.content.Context.MODE_PRIVATE).edit().remove("adsbOnline").commit()
        show(fontScale) { app.pocketspectra.App() }
        val d = compose.density.density
        val maps = laidOut("Karten")
        val sheet = laidOut("Empfang starten, um Flugzeuge zu sehen")
        assertTrue("\"Karten\" $maps under the sheet (from ${sheet.top})", maps.height > 10f && maps.bottom <= sheet.top)
        compose.onAllNodesWithText("Einschalten").onFirst().performScrollTo()
        frames()
        val answer = compose.onAllNodesWithText("Einschalten").onFirst().fetchSemanticsNode().boundsInRoot
        assertTrue("answer of the question not on the card: $answer", answer.height > 10f && answer.bottom <= maps.top)
        assertTrue("map only ${(sheet.top - answer.bottom) / d} dp high", sheet.top - answer.bottom >= 100 * d)
    }

    @Test fun adsbMapAt130Percent() = mapButtonAboveTheSheet(1.3f)

    @Test fun adsbMapAt200Percent() = mapButtonAboveTheSheet(2f)

    @Test @Config(qualifiers = "w360dp-h640dp") fun adsbMapOnAShortPhoneAt130Percent() = mapButtonAboveTheSheet(1.3f)

    @Test @Config(qualifiers = "w360dp-h640dp") fun adsbMapOnAShortPhoneAt200Percent() = mapButtonAboveTheSheet(2f)

    @Test @Config(qualifiers = "w320dp-h568dp") fun adsbMapOnASmallPhoneAt130Percent() = mapButtonAboveTheSheet(1.3f)

    @Test fun antennaQuickPicksAllOnTheScreen() {
        Radio.prefs.lastTab = 4
        show(2f) { app.pocketspectra.App() }
        compose.onAllNodesWithText("Antennen").onFirst().performClick()
        frames()
        val width = compose.onRoot().fetchSemanticsNode().laidOut.right
        for (name in listOf("UKW", "Flugfunk", "Wettersat.", "2 m", "AIS", "DAB+", "433 MHz", "868 MHz", "ADS-B")) {
            val chip = compose.onAllNodes(hasText(name) and hasClickAction()).fetchSemanticsNodes().map { it.laidOut }
            assertTrue("$name not whole on the screen ($width wide): $chip", chip.any { it.width > 10f && it.left >= 0f && it.right <= width })
        }
    }

    @Test fun rttyPauseHintNamesWhatIsShown() {
        Radio.rtty.setPaused(true)
        try {
            show(1f) { app.pocketspectra.ui.RttyScreen() }
            // the control is the ▶ symbol; a word in quotation marks would have to be on the screen
            val hint = compose.onAllNodesWithText("Angehalten", substring = true).onFirst().fetchSemanticsNode()
                .config[androidx.compose.ui.semantics.SemanticsProperties.Text].joinToString("") { it.text }
            assertTrue(hint, "▶" in hint)
            Regex("„([^“]+)“").findAll(hint).forEach { q ->
                assertTrue("„${q.groupValues[1]}“ is not on the screen", compose.onAllNodesWithText(q.groupValues[1]).fetchSemanticsNodes().isNotEmpty())
            }
        } finally {
            Radio.rtty.setPaused(false)
        }
    }
}
