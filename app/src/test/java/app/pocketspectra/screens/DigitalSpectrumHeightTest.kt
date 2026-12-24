// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.screens

import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.unit.toSize
import androidx.compose.ui.test.hasContentDescription
import androidx.compose.ui.test.junit4.createComposeRule
import androidx.compose.ui.test.onRoot
import androidx.compose.ui.test.performTouchInput
import androidx.compose.ui.test.swipe
import androidx.compose.ui.test.onAllNodesWithText
import androidx.compose.ui.test.onFirst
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
 * Digital does not scroll: on a small phone the spectrum's handle and the decoder row below it
 * stay on the page, with a height stored too large (another orientation) and after dragging the
 * handle as far down as it goes, also in landscape (SpectrumSizer's maxFraction for Digital).
 */
@RunWith(RobolectricTestRunner::class)
@Config(sdk = [34], application = android.app.Application::class, qualifiers = "w360dp-h640dp")
class DigitalSpectrumHeightTest {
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
        Radio.prefs.digitalMode = "PAGER"
        Radio.prefs.lastTab = 1
        set(Radio, "_function", Function.IDLE)
    }

    private val handle = hasContentDescription("Spektrum kleiner oder größer ziehen", substring = true)

    private fun show(device: DeviceState) {
        set(Radio, "_device", device)
        compose.setContent { PocketSpectraTheme { app.pocketspectra.App() } }
        frames()
    }

    // a few frames: the drag and its stored height settle
    private fun frames() = repeat(5) { compose.mainClock.advanceTimeByFrame(); compose.waitForIdle() }

    /** Where a node is laid out, not clipped by its parents (boundsInRoot would hide an overflow). */
    private val androidx.compose.ui.semantics.SemanticsNode.laidOut get() = androidx.compose.ui.geometry.Rect(positionInRoot, size.toSize())

    /**
     * The handle keeps its height (squeezed out of the page it is laid out 0 high at the bottom)
     * and a chip of the decoder row lies below it, all above [bottom] (the navigation bar).
     */
    private fun assertOnPage(bottom: Float) {
        val h = compose.onNode(handle).fetchSemanticsNode().laidOut
        val chips = compose.onAllNodesWithText("Pager").fetchSemanticsNodes().map { it.laidOut }
        assertTrue("handle squeezed: $h", h.height >= 17f)
        assertTrue("handle $h below $bottom", h.bottom <= bottom)
        assertTrue("no decoder row between the handle $h and $bottom: $chips", chips.any { it.height > 10f && it.top >= h.bottom && it.bottom <= bottom })
    }

    /** Top of the bottom navigation bar (portrait). */
    private fun navTop() = compose.onAllNodesWithText("Extras").onFirst().fetchSemanticsNode().laidOut.top

    /**
     * Portrait, in one composition of the app (each one takes seconds): a stored height that is too
     * large is clamped; the handle dragged up and then as far down as it goes stays on the page;
     * with the stick connected (no hint on the page) it is there too.
     */
    @Test fun storedTooLargeAndDraggedToTheMaximumStayOnThePage() {
        Radio.prefs.setSpectrumHeight("PAGER", 2_000)
        show(DeviceState.NoDevice)
        assertOnPage(navTop())
        compose.onNode(handle).performTouchInput { swipe(center, Offset(center.x, center.y - 100f), 300) }
        frames()
        val smaller = compose.onNode(handle).fetchSemanticsNode().laidOut.top
        compose.onNode(handle).performTouchInput { swipe(center, Offset(center.x, center.y + 3_000f), 300) }
        frames()
        assertTrue("the drag did not move the handle", compose.onNode(handle).fetchSemanticsNode().laidOut.top > smaller)
        assertOnPage(navTop())
        set(Radio, "_device", DeviceState.Connected("RTL-SDR Blog V4", listOf(0, 90, 200, 496)))
        frames()
        assertOnPage(navTop())
    }

    @Test
    @Config(qualifiers = "w640dp-h360dp")
    fun landscapeWithNoStickHint() {
        Radio.prefs.setSpectrumHeight("PAGER", 2_000)
        show(DeviceState.NoDevice)
        compose.onNode(handle).performTouchInput { swipe(center, Offset(center.x, center.y + 3_000f), 300) }
        frames()
        assertOnPage(compose.onRoot().fetchSemanticsNode().laidOut.bottom)
    }
}
