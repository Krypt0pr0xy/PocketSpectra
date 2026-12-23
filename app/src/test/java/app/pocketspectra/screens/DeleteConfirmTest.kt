// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.screens

import androidx.compose.ui.test.assertCountEquals
import androidx.compose.ui.test.hasAnyAncestor
import androidx.compose.ui.test.hasAnyDescendant
import androidx.compose.ui.test.hasText
import androidx.compose.ui.test.junit4.createComposeRule
import androidx.compose.ui.test.onAllNodesWithText
import androidx.compose.ui.test.onNodeWithText
import androidx.compose.ui.test.performClick
import androidx.test.core.app.ApplicationProvider
import app.pocketspectra.data.BandPreset
import app.pocketspectra.data.Demod
import app.pocketspectra.sdr.Radio
import app.pocketspectra.ui.PocketSpectraTheme
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Before
import org.junit.Rule
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.annotation.Config

/** "Löschen" in the dialog of an own quick-select entry asks first; one tap deletes nothing. */
@RunWith(RobolectricTestRunner::class)
@Config(sdk = [34], application = android.app.Application::class)
class DeleteConfirmTest {
    @get:Rule(order = 0) val activity = ComposeActivityRule()
    @get:Rule(order = 1) val compose = createComposeRule()

    companion object {
        private var ready = false
    }

    private val entry = BandPreset("Testeintrag", "", 145_500_000, Demod.NFM, 12_500, custom = true)

    @Before fun setUp() {
        if (!ready) {
            app.pocketspectra.Diagnostics.install(ApplicationProvider.getApplicationContext())
            Radio.init(ApplicationProvider.getApplicationContext())
            ready = true
        }
        app.pocketspectra.i18n.I18n.setForTest("de", emptyMap())
        Radio.userPresets.value.forEach { Radio.deleteUserPreset(it) }
        assertTrue(Radio.saveUserPreset(entry, null))
    }

    /** The button [text] of the question, not the one of the entry's dialog below it. */
    private fun inQuestion(text: String) = hasText(text) and hasAnyAncestor(hasAnyDescendant(hasText("Eintrag löschen?")))

    private fun stored() = Radio.userPresets.value.any { it.nameDe == entry.nameDe }

    @Test fun deletingAnOwnEntryAsksFirst() {
        var closed = false
        compose.setContent { PocketSpectraTheme { app.pocketspectra.ui.UserPresetDialog(entry, entry) { closed = true } } }
        compose.onNodeWithText("Löschen").performClick()
        compose.waitForIdle()
        assertTrue("one tap must not delete", stored())
        compose.onNodeWithText("Eintrag löschen?").assertExists()
        // "Abbrechen" of the question keeps the entry and the dialog below it
        compose.onNode(inQuestion("Abbrechen")).performClick()
        compose.waitForIdle()
        assertTrue(stored())
        assertFalse(closed)
        compose.onAllNodesWithText("Eintrag löschen?").assertCountEquals(0)
        compose.onNodeWithText("Löschen").performClick()
        compose.waitForIdle()
        compose.onNode(inQuestion("Löschen")).performClick()
        compose.waitForIdle()
        assertFalse(stored())
        assertTrue(closed)
    }
}
