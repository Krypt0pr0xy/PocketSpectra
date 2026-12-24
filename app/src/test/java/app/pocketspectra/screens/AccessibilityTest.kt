// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.screens

import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableLongStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.SemanticsActions
import androidx.compose.ui.semantics.SemanticsProperties
import androidx.compose.ui.test.SemanticsMatcher
import androidx.compose.ui.test.assert
import androidx.compose.ui.test.assertContentDescriptionEquals
import androidx.compose.ui.test.assertCountEquals
import androidx.compose.ui.test.assertHasClickAction
import androidx.compose.ui.test.junit4.createComposeRule
import androidx.compose.ui.test.onAllNodesWithText
import androidx.compose.ui.test.onNodeWithContentDescription
import androidx.compose.ui.test.onNodeWithTag
import androidx.compose.ui.test.performClick
import androidx.compose.ui.test.performSemanticsAction
import androidx.test.core.app.ApplicationProvider
import app.pocketspectra.sdr.Function
import app.pocketspectra.sdr.Radio
import app.pocketspectra.ui.FrequencyDisplay
import app.pocketspectra.ui.PocketSpectraTheme
import app.pocketspectra.ui.SPECTRUM_TAG
import app.pocketspectra.ui.SpectrumWaterfall
import app.pocketspectra.ui.radarDescription
import app.pocketspectra.ui.readoutText
import org.junit.Assert.assertEquals
import org.junit.Before
import org.junit.Rule
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.annotation.Config

/**
 * What a screen reader gets from the views that are drawn or built from single characters: the
 * frequency readout is one button with the frequency as its name, and the drawn pictures say
 * what they show.
 */
@RunWith(RobolectricTestRunner::class)
@Config(sdk = [34], application = android.app.Application::class, qualifiers = "w360dp-h780dp-xxhdpi")
class AccessibilityTest {
    @get:Rule(order = 0) val activity = ComposeActivityRule()
    @get:Rule(order = 1) val compose = createComposeRule()

    companion object {
        private var ready = false
    }

    @Before fun setUp() {
        // as the other screen tests: the radio of the process is set up and at rest (the spectrum reads it)
        if (!ready) {
            app.pocketspectra.Diagnostics.install(ApplicationProvider.getApplicationContext())
            Radio.init(ApplicationProvider.getApplicationContext())
            ready = true
        }
        app.pocketspectra.i18n.I18n.setForTest("de", emptyMap())
        val f = Radio.javaClass.getDeclaredField("_function").apply { isAccessible = true }
        @Suppress("UNCHECKED_CAST")
        (f.get(Radio) as kotlinx.coroutines.flow.MutableStateFlow<Function>).value = Function.IDLE
    }

    @Test fun readoutIsOneButtonNamedByItsFrequency() {
        var freq by mutableLongStateOf(100_300_000L)
        var taps by mutableStateOf(0)
        compose.setContent { PocketSpectraTheme { FrequencyDisplay(freq, onDelta = { freq += it }, onTap = { taps++ }) } }

        val readout = compose.onNodeWithContentDescription("100,300 MHz")
        readout.assertHasClickAction()
        readout.assert(SemanticsMatcher.expectValue(SemanticsProperties.Role, Role.Button))
        // the single digits are no longer read one by one
        compose.onAllNodesWithText("0").assertCountEquals(0)
        // what a double tap of the screen reader does
        readout.performSemanticsAction(SemanticsActions.OnClick)
        assertEquals(1, taps)
        assertEquals("Frequenz eingeben", readout.fetchSemanticsNode().config[SemanticsActions.OnClick].label)
        // a tap of a finger still opens the keypad
        readout.performClick()
        assertEquals(2, taps)
    }

    @Test fun readoutOffersTheDigitSwipesAsActions() {
        var freq by mutableLongStateOf(100_300_000L)
        compose.setContent { PocketSpectraTheme { FrequencyDisplay(freq, onDelta = { freq += it }, onTap = {}) } }

        fun actions() = compose.onNodeWithContentDescription(readoutText(freq)).fetchSemanticsNode().config[SemanticsActions.CustomActions]
        assertEquals(
            listOf("1 MHz höher", "1 MHz tiefer", "100 kHz höher", "100 kHz tiefer", "10 kHz höher", "10 kHz tiefer", "1 kHz höher", "1 kHz tiefer"),
            actions().map { it.label },
        )
        actions().first { it.label == "100 kHz höher" }.action()
        compose.waitForIdle()
        assertEquals(100_400_000L, freq)
        actions().first { it.label == "1 kHz tiefer" }.action()
        compose.waitForIdle()
        assertEquals(100_399_000L, freq)
        compose.onNodeWithContentDescription("100,399 MHz").assertExists()
    }

    @Test fun readoutTextKeepsTheHzDigitsOnlyWhenSet() {
        assertEquals("100,300 MHz", readoutText(100_300_000))
        assertEquals("7,100 MHz", readoutText(7_100_000))
        assertEquals("145,612500 MHz", readoutText(145_612_500))
    }

    @Test fun spectrumSaysWhatRangeItShows() {
        compose.mainClock.autoAdvance = false  // the frame loop of the spectrum never idles
        compose.setContent {
            PocketSpectraTheme { SpectrumWaterfall(Modifier, active = false, centerHz = 100_000_000, spanHz = 2_000_000) }
        }
        compose.mainClock.advanceTimeByFrame()
        compose.onNodeWithTag(SPECTRUM_TAG).assertContentDescriptionEquals("Spektrum und Wasserfall, 99,000 MHz bis 101,000 MHz")
    }

    @Test fun radarSaysHowManyAircraftAndTheNearest() {
        assertEquals("Radar: Flugzeuge mit Position: 12, das nächste 8 km entfernt", radarDescription(12, 7.6))
        // without the receiver's place there is no distance to give
        assertEquals("Radar: Flugzeuge mit Position: 3", radarDescription(3, null))
        assertEquals("Radar: Flugzeuge mit Position: 0", radarDescription(0, null))
    }
}
