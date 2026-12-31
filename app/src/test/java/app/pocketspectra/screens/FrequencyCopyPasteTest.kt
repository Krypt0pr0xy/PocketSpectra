// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.screens

import android.content.ClipData
import android.content.ClipboardManager
import androidx.compose.material3.Text
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue
import androidx.compose.ui.semantics.SemanticsActions
import androidx.compose.ui.test.assertIsNotEnabled
import androidx.compose.ui.test.junit4.createComposeRule
import androidx.compose.ui.test.longClick
import androidx.compose.ui.test.onNodeWithContentDescription
import androidx.compose.ui.test.onNodeWithText
import androidx.compose.ui.test.performClick
import androidx.compose.ui.test.performSemanticsAction
import androidx.compose.ui.test.performTouchInput
import androidx.compose.ui.unit.dp
import androidx.test.core.app.ApplicationProvider
import app.pocketspectra.ui.FrequencyDisplay
import app.pocketspectra.ui.FrequencyField
import app.pocketspectra.ui.FrequencyKeypadDialog
import app.pocketspectra.ui.FrequencySurface
import app.pocketspectra.ui.PocketSpectraTheme
import app.pocketspectra.ui.Surface2
import org.junit.Assert.assertEquals
import org.junit.Before
import org.junit.Rule
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.annotation.Config
import org.robolectric.shadows.ShadowToast

/**
 * Copy and paste of frequencies: a long press on the readout, a frequency field or a list row
 * puts the frequency on the clipboard ("145.500 MHz"), and the keypad's paste button fills the
 * entry with what is there, in the usual forms.
 */
@RunWith(RobolectricTestRunner::class)
@Config(sdk = [34], application = android.app.Application::class, qualifiers = "w360dp-h780dp-xxhdpi")
class FrequencyCopyPasteTest {
    @get:Rule(order = 0) val activity = ComposeActivityRule()
    @get:Rule(order = 1) val compose = createComposeRule()

    private val clipboard get() = ApplicationProvider.getApplicationContext<android.content.Context>().getSystemService(ClipboardManager::class.java)
    private fun clip(): String? = clipboard.primaryClip?.getItemAt(0)?.text?.toString()
    private fun putClip(text: String) = clipboard.setPrimaryClip(ClipData.newPlainText("test", text))

    @Before fun setUp() {
        app.pocketspectra.i18n.I18n.setForTest("de", emptyMap())
        putClip("")
    }

    @Test fun longPressOnTheReadoutCopiesTheFrequency() {
        var taps by mutableStateOf(0)
        compose.setContent { PocketSpectraTheme { FrequencyDisplay(145_500_000, onDelta = {}, onTap = { taps++ }) } }

        compose.onNodeWithContentDescription("145,500 MHz").performTouchInput { longClick() }
        compose.waitForIdle()
        // with a point and the unit, for other apps and for the paste of this one
        assertEquals("145.500 MHz", clip())
        // the long press does not open the keypad, a tap still does
        assertEquals(0, taps)
        compose.onNodeWithContentDescription("145,500 MHz").performClick()
        assertEquals(1, taps)
    }

    @Test fun screenReaderOffersTheCopyAsLongPress() {
        compose.setContent { PocketSpectraTheme { FrequencyDisplay(446_006_250, onDelta = {}, onTap = {}) } }

        val readout = compose.onNodeWithContentDescription("446,006250 MHz")
        assertEquals("Frequenz kopieren", readout.fetchSemanticsNode().config[SemanticsActions.OnLongClick].label)
        readout.performSemanticsAction(SemanticsActions.OnLongClick)
        assertEquals("446.00625 MHz", clip())
        // Android 13 and later show their own note of the copy: no second one
        assertEquals(null, ShadowToast.getTextOfLatestToast())
    }

    @Test fun longPressOnAFrequencyFieldAndAListRowCopies() {
        var taps by mutableStateOf(0)
        compose.setContent {
            PocketSpectraTheme {
                androidx.compose.foundation.layout.Column {
                    FrequencyField("77,5 kHz", 77_500) { taps++ }
                    FrequencySurface(446_006_250, onClick = { taps++ }, color = Surface2, shape = androidx.compose.foundation.shape.RoundedCornerShape(8.dp)) {
                        Text("Kanal 1")
                    }
                }
            }
        }

        compose.onNodeWithText("77,5 kHz").performTouchInput { longClick() }
        compose.waitForIdle()
        assertEquals("77.5 kHz", clip())
        compose.onNodeWithText("Kanal 1").performTouchInput { longClick() }
        compose.waitForIdle()
        assertEquals("446.00625 MHz", clip())
        assertEquals(0, taps)
        // a tap keeps its action, and the screen reader names the long press
        compose.onNodeWithText("Kanal 1").performClick()
        assertEquals(1, taps)
        assertEquals("Frequenz kopieren", compose.onNodeWithText("Kanal 1").fetchSemanticsNode().config[SemanticsActions.OnLongClick].label)
    }

    @Test fun pasteFillsTheKeypadEntry() {
        var tuned: Long? = null
        putClip("Freq: 446.00625 MHz")
        compose.setContent { PocketSpectraTheme { FrequencyKeypadDialog(100_000_000, onDismiss = {}) { tuned = it } } }

        compose.onNodeWithContentDescription("Frequenz einfügen").performClick()
        // in the keypad's own form, with the decimal mark of the language
        compose.onNodeWithText("446,00625").assertExists()
        compose.onNodeWithText("Abstimmen").performClick()
        assertEquals(446_006_250L, tuned)
    }

    @Test fun pastedNumberWithoutUnitIsReadInTheChosenUnit() {
        var tuned: Long? = null
        putClip("77,5")
        compose.setContent { PocketSpectraTheme { FrequencyKeypadDialog(100_000_000, onDismiss = {}) { tuned = it } } }

        compose.onNodeWithText("kHz").performClick()
        compose.onNodeWithContentDescription("Frequenz einfügen").performClick()
        compose.onNodeWithText("Abstimmen").performClick()
        assertEquals(77_500L, tuned)
    }

    @Test fun pastedFrequencyOutsideTheRangeGetsTheKeypadsRangeHint() {
        putClip("145.500 MHz")
        compose.setContent {
            PocketSpectraTheme { FrequencyKeypadDialog(403_000_000, onDismiss = {}, range = 400_000_000L..406_100_000L) {} }
        }

        compose.onNodeWithContentDescription("Frequenz einfügen").performClick()
        compose.onNodeWithText("145,5").assertExists()
        compose.onNodeWithText("Bereich: 400 – 406,1 MHz").assertExists()
        compose.onNodeWithText("Abstimmen").assertIsNotEnabled()
    }

    @Test fun clipboardWithoutFrequencySaysSo() {
        putClip("Kein Signal")
        compose.setContent { PocketSpectraTheme { FrequencyKeypadDialog(100_000_000, onDismiss = {}) {} } }

        compose.onNodeWithContentDescription("Frequenz einfügen").performClick()
        assertEquals("Keine Frequenz in der Zwischenablage", ShadowToast.getTextOfLatestToast())
        compose.onNodeWithText("Abstimmen").assertIsNotEnabled()
    }
}
