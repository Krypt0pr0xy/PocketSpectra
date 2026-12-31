// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.ui

import app.pocketspectra.i18n.tr

import androidx.compose.foundation.BorderStroke
import androidx.compose.foundation.ExperimentalFoundationApi
import androidx.compose.foundation.combinedClickable
import androidx.compose.foundation.gestures.detectTapGestures
import androidx.compose.foundation.layout.Box
import androidx.compose.material3.Surface
import androidx.compose.material3.minimumInteractiveComponentSize
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.material3.OutlinedTextField
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.text.TextRange
import androidx.compose.ui.text.input.KeyboardType
import androidx.compose.ui.text.input.TextFieldValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.composed
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.Shape
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.platform.ClipboardManager
import androidx.compose.ui.platform.LocalClipboardManager
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.onLongClick
import androidx.compose.ui.semantics.selected
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.AnnotatedString

/*
 * Copy and paste of frequencies: a long press on a shown frequency copies it ("145.500 MHz"), the
 * frequency inputs take a pasted frequency in the usual forms (data/FrequencyText.kt).
 */

/** What a screen reader offers for the long press (its "double tap and hold"). */
internal fun copyFrequencyLabel(): String = tr("Frequenz kopieren")

/**
 * Puts [hz] on the clipboard as [app.pocketspectra.data.frequencyClipText]. Android 13 and later
 * show their own note of the copy; before that (and on Linux) a short message says it.
 */
internal fun copyFrequency(ctx: android.content.Context, clipboard: ClipboardManager, hz: Long) {
    val text = app.pocketspectra.data.frequencyClipText(hz)
    clipboard.setText(AnnotatedString(text))
    if (android.os.Build.VERSION.SDK_INT < 33) {
        android.widget.Toast.makeText(ctx, tr("{0} kopiert", text), android.widget.Toast.LENGTH_SHORT).show()
    }
}

/**
 * A tap does [onClick], a long press copies [hz]. For rows and fields that show one frequency
 * and already react to a tap; [selected] is announced like a selectable row.
 */
@OptIn(ExperimentalFoundationApi::class)
fun Modifier.frequencyClickable(hz: Long, selected: Boolean? = null, role: Role? = null, onClick: () -> Unit): Modifier = this.composed {
    val ctx = LocalContext.current
    val clipboard = LocalClipboardManager.current
    (if (selected != null) semantics { this.selected = selected } else Modifier)
        .combinedClickable(
            role = role,
            onLongClickLabel = copyFrequencyLabel(),
            onLongClick = { copyFrequency(ctx, clipboard, hz) },
            onClick = onClick,
        )
}

/** A long press copies [hz]. For a frequency that is only shown (no tap action). */
fun Modifier.copyableFrequency(hz: Long): Modifier = this.composed {
    val ctx = LocalContext.current
    val clipboard = LocalClipboardManager.current
    pointerInput(hz) { detectTapGestures(onLongPress = { copyFrequency(ctx, clipboard, hz) }) }
        .semantics(mergeDescendants = true) { onLongClick(label = copyFrequencyLabel()) { copyFrequency(ctx, clipboard, hz); true } }
}

/**
 * A list row or field for one frequency: [Surface] with its colour, border and shape, a tap does
 * [onClick], a long press copies [hz]. Same size and look as `Surface(onClick = …)`.
 */
@Composable
fun FrequencySurface(
    hz: Long,
    onClick: () -> Unit,
    color: Color,
    shape: Shape,
    modifier: Modifier = Modifier,
    selected: Boolean? = null,
    border: BorderStroke? = null,
    content: @Composable () -> Unit,
) {
    Surface(color = color, shape = shape, border = border, modifier = modifier.minimumInteractiveComponentSize()) {
        // inside the surface, so the ripple keeps its rounded corners
        Box(Modifier.frequencyClickable(hz, selected, onClick = onClick), propagateMinConstraints = true) { content() }
    }
}

/** The text on the clipboard, or null. */
internal fun clipboardText(clipboard: ClipboardManager): String? = runCatching { clipboard.getText()?.text }.getOrNull()

/**
 * Text field for a frequency in MHz. Typing stays as typed; a paste that replaces the whole field
 * (empty or all selected) with a frequency the field cannot read on its own ("145.500 MHz",
 * "Freq: 145.5", "145500000") becomes MHz with the decimal mark of the app language
 * ([app.pocketspectra.data.pastedFieldText]). [range] is the range the field accepts.
 */
@Composable
internal fun MhzTextField(
    value: String,
    onValueChange: (String) -> Unit,
    label: @Composable () -> Unit,
    modifier: Modifier = Modifier,
    range: LongRange = app.pocketspectra.sdr.MIN_FREQ_HZ..app.pocketspectra.sdr.MAX_FREQ_HZ,
    enabled: Boolean = true,
    isError: Boolean = false,
    supportingText: (@Composable () -> Unit)? = null,
    suffix: (@Composable () -> Unit)? = null,
    singleLine: Boolean = true,
    keyboardOptions: KeyboardOptions = KeyboardOptions(keyboardType = KeyboardType.Decimal),
) {
    // the selection is needed to tell a paste over everything from typing
    var state by remember { mutableStateOf(TextFieldValue(value)) }
    val shown = state.copy(text = value)
    OutlinedTextField(
        value = shown,
        onValueChange = { n ->
            val mark = java.text.DecimalFormatSymbols.getInstance(app.pocketspectra.i18n.I18n.locale).decimalSeparator
            val pasted = app.pocketspectra.data.pastedFieldText(shown.text, shown.selection.start, shown.selection.end, n.text, 6, range, mark)
            state = if (pasted != null) TextFieldValue(pasted, TextRange(pasted.length)) else n
            if (state.text != value) onValueChange(state.text)
        },
        label = label,
        modifier = modifier,
        enabled = enabled,
        isError = isError,
        supportingText = supportingText,
        suffix = suffix,
        singleLine = singleLine,
        keyboardOptions = keyboardOptions,
    )
}
