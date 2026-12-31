// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.screens

import android.content.ClipData
import android.content.ClipboardManager
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.material3.Text
import androidx.compose.runtime.mutableLongStateOf
import androidx.compose.runtime.remember
import androidx.compose.ui.Modifier
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.semantics.SemanticsProperties
import androidx.compose.ui.test.SemanticsMatcher
import androidx.compose.ui.test.assert
import androidx.compose.ui.test.hasSetTextAction
import androidx.compose.ui.test.hasText
import androidx.compose.ui.test.performTextInput
import androidx.compose.ui.test.performTextInputSelection
import androidx.compose.ui.text.TextRange
import app.pocketspectra.ui.MhzTextField
import app.pocketspectra.ui.readoutText
import app.pocketspectra.ui.copyableFrequency
import app.pocketspectra.ui.headerFrequency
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
import org.junit.Assert.assertTrue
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

    @Test fun longPressOnTheUnitOfTheReadoutCopiesTheFrequency() {
        var taps by mutableStateOf(0)
        compose.setContent { PocketSpectraTheme { FrequencyDisplay(145_500_000, onDelta = {}, onTap = { taps++ }) } }

        // "MHz" is the last thing on the right, at the bottom
        compose.onNodeWithContentDescription("145,500 MHz").performTouchInput { longClick(Offset(width - 4f, height - 4f)) }
        compose.waitForIdle()
        // with a point and the unit, for other apps and for the paste of this one
        assertEquals("145.500 MHz", clip())
        // the long press does not open the keypad, a tap still does
        assertEquals(0, taps)
        compose.onNodeWithContentDescription("145,500 MHz").performClick()
        assertEquals(1, taps)
    }

    @Test fun longPressOnADigitCopiesNothingAndASwipeAfterAPauseTunes() {
        var freq by mutableLongStateOf(145_500_000L)
        var taps by mutableStateOf(0)
        compose.setContent { PocketSpectraTheme { FrequencyDisplay(freq, onDelta = { freq += it }, onTap = { taps++ }) } }
        val readout = compose.onNodeWithContentDescription("145,500 MHz")

        // the finger rests on a digit, then swipes up: that digit goes up, nothing is copied
        readout.performTouchInput {
            down(Offset(8f, height / 2f))
            advanceEventTime(1_000)
            moveBy(Offset(0f, -40f))
            moveBy(Offset(0f, -40f))
            moveBy(Offset(0f, -40f))
            up()
        }
        compose.waitForIdle()
        assertTrue("tuned up: $freq", freq > 145_500_000L)
        assertEquals("", clip())
        assertEquals(0, taps)
        // a long press alone on a digit copies nothing
        compose.onNodeWithContentDescription(readoutText(freq)).performTouchInput { longClick(Offset(8f, height / 2f)) }
        compose.waitForIdle()
        assertEquals("", clip())
    }

    @Test fun slowSwipeInsideTheTouchSlopAfterAPauseTunesToo() {
        var freq by mutableLongStateOf(145_500_000L)
        var taps by mutableStateOf(0)
        compose.setContent { PocketSpectraTheme { FrequencyDisplay(freq, onDelta = { freq += it }, onTap = { taps++ }) } }

        // rest 1 s, then creep up in 5 px steps (inside the touch slop for a while), then on
        compose.onNodeWithContentDescription("145,500 MHz").performTouchInput {
            down(Offset(8f, height / 2f))
            advanceEventTime(1_000)
            repeat(30) { moveBy(Offset(0f, -5f), delayMillis = 40) }
            up()
        }
        compose.waitForIdle()
        assertTrue("tuned up: $freq", freq > 145_500_000L)
        assertEquals("", clip())
        assertEquals(0, taps)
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

    @Test fun keypadCopiesTheTypedOrTheSetFrequency() {
        compose.setContent { PocketSpectraTheme { FrequencyKeypadDialog(100_400_000, onDismiss = {}) {} } }

        compose.onNodeWithContentDescription("Frequenz kopieren").performClick()
        assertEquals("100.400 MHz", clip())
        listOf("1", "2", "9").forEach { compose.onNodeWithText(it).performClick() }
        compose.onNodeWithContentDescription("Frequenz kopieren").performClick()
        assertEquals("129.000 MHz", clip())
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

    @Test fun longPressOnARowWithoutTapActionCopies() {
        // like an own preset ("Schnellwahl"): only shown, a long press copies
        compose.setContent {
            PocketSpectraTheme { Column(Modifier.copyableFrequency(145_500_000)) { Text("Anruf 2 m"); Text("145,500 MHz · NFM") } }
        }
        compose.onNodeWithText("Anruf 2 m").performTouchInput { longClick() }
        compose.waitForIdle()
        assertEquals("145.500 MHz", clip())
        val node = compose.onNodeWithText("Anruf 2 m").fetchSemanticsNode()
        assertEquals("Frequenz kopieren", node.config[SemanticsActions.OnLongClick].label)
    }

    @Test fun decoderHeaderCopiesFixedAndTunableFrequencies() {
        var taps by mutableStateOf(0)
        compose.setContent {
            PocketSpectraTheme {
                Column {
                    // a decoder on a fixed frequency: no tap action, a long press copies
                    Box(Modifier.headerFrequency(77_500, tunable = false) { taps++ }) { Text("77,5 kHz") }
                    // a tunable one: a tap opens the keypad, a long press copies
                    Box(Modifier.headerFrequency(433_920_000, tunable = true) { taps++ }) { Text("433,920 MHz") }
                    // no frequency yet: only the tap
                    Box(Modifier.headerFrequency(null, tunable = true) { taps++ }) { Text("–") }
                }
            }
        }
        compose.onNodeWithText("77,5 kHz").performTouchInput { longClick() }
        compose.waitForIdle()
        assertEquals("77.5 kHz", clip())
        compose.onNodeWithText("77,5 kHz").assert(SemanticsMatcher.keyNotDefined(SemanticsActions.OnClick))
        compose.onNodeWithText("433,920 MHz").performTouchInput { longClick() }
        compose.waitForIdle()
        assertEquals("433.920 MHz", clip())
        assertEquals(0, taps)
        compose.onNodeWithText("433,920 MHz").performClick()
        assertEquals(1, taps)
        compose.onNodeWithText("–").performClick()
        assertEquals(2, taps)
        compose.onNodeWithText("–").assert(SemanticsMatcher.keyNotDefined(SemanticsActions.OnLongClick))
    }

    /** The text of the field labelled [label]. */
    private fun fieldText(label: String) =
        compose.onNode(hasSetTextAction() and hasText(label)).fetchSemanticsNode().config[SemanticsProperties.EditableText].text

    @OptIn(androidx.compose.ui.test.ExperimentalTestApi::class)
    @Test fun mhzFieldReadsAPasteOverEverythingAndLeavesTypingAlone() {
        compose.setContent {
            var text by remember { mutableStateOf("144.000") }
            PocketSpectraTheme { MhzTextField(text, { text = it }, label = { Text("von MHz") }) }
        }
        val field = compose.onNode(hasSetTextAction() and hasText("von MHz"))

        // all selected, then a paste: the frequency in MHz with the language's mark
        field.performTextInputSelection(TextRange(0, 7))
        field.performTextInput("Freq: 145.500 MHz")
        assertEquals("145,5", fieldText("von MHz"))
        // typing a space at the end stays as typed
        field.performTextInputSelection(TextRange(5))
        field.performTextInput(" ")
        assertEquals("145,5 ", fieldText("von MHz"))
        // a paste behind what is there stays as it is (the field shows its error)
        field.performTextInputSelection(TextRange(0, 6))
        field.performTextInput("145")
        field.performTextInputSelection(TextRange(3))
        field.performTextInput("7100 kHz")
        assertEquals("1457100 kHz", fieldText("von MHz"))
        // a plain number from a Hz list over everything
        field.performTextInputSelection(TextRange(0, 11))
        field.performTextInput("145500000")
        assertEquals("145,5", fieldText("von MHz"))
    }

    @Test fun mhzFieldUsesItsOwnRange() {
        compose.setContent {
            var text by remember { mutableStateOf("") }
            PocketSpectraTheme { MhzTextField(text, { text = it }, label = { Text("Frequenz (MHz)") }, range = 400_000_000L..406_100_000L) }
        }
        compose.onNode(hasSetTextAction() and hasText("Frequenz (MHz)")).performTextInput("405500")
        assertEquals("405,5", fieldText("Frequenz (MHz)"))
    }
}
