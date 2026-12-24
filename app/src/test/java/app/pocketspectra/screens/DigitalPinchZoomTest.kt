// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.screens

import android.os.Looper
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.test.click
import androidx.compose.ui.test.hasScrollAction
import androidx.compose.ui.test.hasTestTag
import androidx.compose.ui.test.junit4.createComposeRule
import androidx.compose.ui.test.onFirst
import androidx.compose.ui.test.onNodeWithTag
import androidx.compose.ui.test.performScrollToNode
import androidx.compose.ui.test.performTouchInput
import androidx.compose.ui.test.pinch
import androidx.test.core.app.ApplicationProvider
import app.pocketspectra.sdr.DeviceState
import app.pocketspectra.sdr.Engine
import app.pocketspectra.sdr.EngineApi
import app.pocketspectra.sdr.FakeEngine
import app.pocketspectra.sdr.Radio
import app.pocketspectra.ui.MAX_ZOOM
import app.pocketspectra.ui.MapSheet
import app.pocketspectra.ui.PocketSpectraTheme
import app.pocketspectra.ui.SPECTRUM_TAG
import app.pocketspectra.ui.pinchFactor
import app.pocketspectra.ui.pinchedZoom
import org.junit.After
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Before
import org.junit.Rule
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.Shadows.shadowOf
import org.robolectric.annotation.Config

/**
 * Two fingers zoom the spectrum of the data functions as in the radio (FUNKTIONSLISTE G-28). The
 * stick runs on a fake engine (1.92 MS/s); the spectrum opens on 240 kHz around the channel, so a
 * tap at three quarters of its width lies 60 kHz above the tuned frequency, and nearer once the
 * view is zoomed in.
 */
@RunWith(RobolectricTestRunner::class)
@Config(sdk = [34], application = android.app.Application::class, qualifiers = "w360dp-h780dp-xxhdpi")
class DigitalPinchZoomTest {
    @get:Rule(order = 0) val activity = ComposeActivityRule()
    @get:Rule(order = 1) val compose = createComposeRule()

    private val fake = FakeEngine()
    private var engineBefore: EngineApi? = null

    companion object {
        private var ready = false
    }

    private fun set(owner: Any, name: String, value: Any?) {
        val f = owner.javaClass.getDeclaredField(name).apply { isAccessible = true }
        @Suppress("UNCHECKED_CAST")
        (f.get(owner) as kotlinx.coroutines.flow.MutableStateFlow<Any?>).value = value
    }

    private fun idle() = shadowOf(Looper.getMainLooper()).idle()

    @Before fun setUp() {
        engineBefore = Engine.impl
        Engine.impl = fake.api
        fake.answers["analogTune"] = { it[0] as Long }
        fake.answers["sampleRate"] = { 1_920_000 }
        if (!ready) {
            app.pocketspectra.Diagnostics.install(ApplicationProvider.getApplicationContext())
            Radio.init(ApplicationProvider.getApplicationContext())
            ready = true
        }
        app.pocketspectra.i18n.I18n.setForTest("de", emptyMap())
        Radio.prefs.onboardingDone = true
        Radio.setFocus(false)
        set(Radio, "_device", DeviceState.Connected("fake", listOf(0, 100)))
        // the spectrum's frame loop would keep the test clock busy for ever: frames only on request
        compose.mainClock.autoAdvance = false
    }

    @After fun tearDown() {
        MapSheet.expanded.value = false
        Radio.stop(); idle()
        Radio.setFocus(false)
        engineBefore?.let { Engine.impl = it }
    }

    private fun show(content: @androidx.compose.runtime.Composable () -> Unit) {
        compose.setContent { PocketSpectraTheme { content() } }
        frames()
        compose.onAllNodes(hasScrollAction()).onFirst().performScrollToNode(hasTestTag(SPECTRUM_TAG))
        frames()
    }

    private fun frames() = repeat(3) { compose.mainClock.advanceTimeByFrame() }

    private fun tapAt(fraction: Float) {
        compose.onNodeWithTag(SPECTRUM_TAG).performTouchInput { click(Offset(width * fraction, height * 0.5f)) }
        frames()
    }

    /** Two fingers apart, from 10 % to 40 % of the width on each side of the middle. */
    private fun pinchOut() {
        compose.onNodeWithTag(SPECTRUM_TAG).performTouchInput {
            val y = height * 0.5f
            pinch(Offset(width * 0.45f, y), Offset(width * 0.3f, y), Offset(width * 0.55f, y), Offset(width * 0.7f, y), durationMillis = 400)
        }
        frames()
    }

    @Test fun pagerPinchZoomsIn() {
        Radio.startPager(); idle()
        Radio.setPagerFreq(439_987_500); idle()
        show { app.pocketspectra.ui.PagerScreen() }
        pinchOut()
        assertEquals("the pinch must not tune", 439_987_500L, Radio.pagerFreq.value)
        tapAt(0.75f)
        val moved = Radio.pagerFreq.value - 439_987_500L
        // 240 kHz wide the tap lies 60 kHz above; zoomed in clearly less
        assertTrue("moved $moved", moved in 2_500L..40_000L)
    }

    @Test fun tetraPinchZoomsIn() {
        Radio.startTetra(); idle()
        Radio.setTetraFreq(392_512_500); idle()
        show { app.pocketspectra.ui.TetraScreen() }
        pinchOut()
        assertEquals("the pinch must not tune", 392_512_500L, Radio.tetraFreq.value)
        tapAt(0.75f)
        // 240 kHz wide the tap lands 50 kHz above (two raster steps); zoomed in one step
        assertEquals("zoomed in, the tap lands one raster step above", 25_000L, Radio.tetraFreq.value - 392_512_500L)
    }

    /** The list sheet of a map hides the frame with the spectrum: the zoom is still there when the sheet goes down. */
    @Test fun zoomSurvivesTheListSheet() {
        Radio.startTetra(); idle()
        Radio.setTetraFreq(392_512_500); idle()
        compose.setContent { PocketSpectraTheme { app.pocketspectra.ui.DigitalScreen("TETRA") } }
        frames()
        pinchOut()
        MapSheet.expanded.value = true
        idle(); compose.mainClock.advanceTimeBy(1_000)
        compose.onNodeWithTag(SPECTRUM_TAG).assertDoesNotExist()
        MapSheet.expanded.value = false
        idle(); compose.mainClock.advanceTimeBy(1_000)
        tapAt(0.75f)
        assertEquals("still zoomed in: one raster step, not two", 25_000L, Radio.tetraFreq.value - 392_512_500L)
    }

    @Test fun digitalVoicePinchZoomsIn() {
        set(Radio, "_voiceMode", app.pocketspectra.sdr.VoiceMode.DMR)
        Radio.setVoiceFreq(438_000_000)
        Radio.startDigitalVoice(); idle()
        show { app.pocketspectra.ui.DigitalVoiceScreen() }
        pinchOut()
        assertEquals("the pinch must not tune", 438_000_000L, Radio.voiceFreq.value)
        tapAt(0.75f)
        val moved = Radio.voiceFreq.value - 438_000_000L
        assertTrue("moved $moved", moved in 12_500L..37_500L)
    }

    /** Fokus sets the view itself, as in the radio: two fingers change nothing. */
    @Test fun pagerNoPinchInFocus() {
        Radio.startPager(); idle()
        Radio.setPagerFreq(439_987_500); idle()
        Radio.setFocus(true); idle()
        show { app.pocketspectra.ui.PagerScreen() }
        tapAt(0.75f)
        val plain = Radio.pagerFreq.value - 439_987_500L
        Radio.setPagerFreq(439_987_500); idle(); frames()
        // without a pinch the fingers drag, as in the radio: back to the frequency, and the view settles
        pinchOut()
        Radio.setPagerFreq(439_987_500); idle()
        compose.mainClock.advanceTimeBy(600)
        tapAt(0.75f)
        assertEquals(plain, Radio.pagerFreq.value - 439_987_500L)
    }

    @Test fun pinchIsAFactorOnTheSpectrumsOwnZoom() {
        assertEquals(8f, pinchedZoom(8f, 1f), 0f)
        // pinched from 8x to 4x: half the own zoom, also when that changes (channel search: 1x → 8x)
        val f = pinchFactor(8f, 4f)
        assertEquals(4f, pinchedZoom(8f, f), 0f)
        assertEquals(1f, pinchedZoom(1f, f), 0f)          // never wider than the band
        assertEquals(MAX_ZOOM, pinchedZoom(8f, 4f), 0f)   // never closer than the radio allows
        assertEquals(2f, pinchedZoom(1f, pinchFactor(1f, 2f)), 0f)
    }
}
