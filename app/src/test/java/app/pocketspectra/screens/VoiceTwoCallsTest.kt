// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.screens

import androidx.compose.ui.test.hasScrollAction
import androidx.compose.ui.test.hasText
import androidx.compose.ui.test.junit4.createComposeRule
import androidx.compose.ui.test.performScrollToNode
import androidx.test.core.app.ApplicationProvider
import app.pocketspectra.sdr.DeviceState
import app.pocketspectra.sdr.Function
import app.pocketspectra.sdr.Radio
import app.pocketspectra.sdr.VoiceCall
import app.pocketspectra.sdr.VoiceMode
import app.pocketspectra.ui.PocketSpectraTheme
import org.junit.After
import org.junit.Assert.assertEquals
import org.junit.Before
import org.junit.Rule
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.annotation.Config

/**
 * A DMR repeater carries a call on each of its two time slots. Both running calls are on the
 * screen, not only the one that started last (the other showed nowhere until it ended).
 */
@RunWith(RobolectricTestRunner::class)
@Config(sdk = [34], application = android.app.Application::class, qualifiers = "w360dp-h780dp-xxhdpi")
class VoiceTwoCallsTest {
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
        set(Radio, "_device", DeviceState.Connected("RTL-SDR Blog V4", listOf(0, 90, 200, 496)))
        set(Radio, "_voiceMode", VoiceMode.DMR)
        set(Radio, "_function", Function.DIGIVOICE)
    }

    @After fun tearDown() {
        set(Radio, "_function", Function.IDLE)
        set(Radio.voice, "_calls", emptyList<VoiceCall>())
    }

    /** How many nodes show [text], after scrolling the list to the first of them. */
    private fun shown(text: String): Int {
        val m = hasText(text, substring = true)
        val scrollers = compose.onAllNodes(hasScrollAction())
        for (i in scrollers.fetchSemanticsNodes().indices) {
            if (runCatching { scrollers[i].performScrollToNode(m) }.isSuccess) break
        }
        compose.waitForIdle()
        return compose.onAllNodes(m).fetchSemanticsNodes().size
    }

    @Test fun bothTimeSlotsAreShownWhileTheyRun() {
        val t = System.currentTimeMillis()
        // example IDs, newest first as the call log keeps them
        set(Radio.voice, "_calls", listOf(
            VoiceCall(VoiceMode.DMR, t - 2_000, slot = 2, colorCode = 1, source = "1000002", target = "92"),
            VoiceCall(VoiceMode.DMR, t - 9_000, slot = 1, colorCode = 1, source = "1000001", target = "91"),
            VoiceCall(VoiceMode.DMR, t - 60_000, end = t - 50_000, slot = 1, colorCode = 1, source = "1000003", target = "93"),
        ))
        compose.setContent { PocketSpectraTheme { app.pocketspectra.ui.DigitalVoiceScreen() } }
        compose.waitForIdle()
        assertEquals("the call on time slot 2", 1, shown("von 1000002"))
        assertEquals("the call on time slot 1", 1, shown("von 1000001"))
        assertEquals("the ended call, once", 1, shown("von 1000003"))
    }
}
