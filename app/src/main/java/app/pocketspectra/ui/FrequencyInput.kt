// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.ui

import app.pocketspectra.i18n.tr

import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.gestures.detectTapGestures
import androidx.compose.foundation.gestures.detectVerticalDragGestures
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.filled.Backspace
import androidx.compose.material.icons.filled.ContentCopy
import androidx.compose.material.icons.filled.ContentPaste
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.FilterChip
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberUpdatedState
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.semantics.CustomAccessibilityAction
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.clearAndSetSemantics
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.customActions
import androidx.compose.ui.semantics.onClick
import androidx.compose.ui.semantics.onLongClick
import androidx.compose.ui.semantics.role
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp

/**
 * Large frequency readout "100,300 000 MHz". Tap opens the keypad, swiping a digit
 * up or down changes exactly that digit, a long press on "MHz" copies the frequency.
 */
@Composable
fun FrequencyDisplay(freqHz: Long, onDelta: (Long) -> Unit, onTap: () -> Unit, compact: Boolean = false) {
    // The readout is sized from the available width (independent of the system font size),
    // so the line never wraps or cuts off "MHz", on small phones as on tablets.
    androidx.compose.foundation.layout.BoxWithConstraints(contentAlignment = Alignment.Center) {
        val w = maxWidth.value
        val bigChars = (freqHz / 1_000_000).toString().length + 3 + 1   // MHz digits, kHz digits, comma
        fun width(big: Float, small: Float, unit: Float) = bigChars * big * 0.62f + 3 * small * 0.62f + unit * 2.6f + 6f
        val sizes = listOf(Triple(46f, 26f, 16f), Triple(38f, 22f, 15f), Triple(32f, 19f, 13f), Triple(26f, 16f, 12f), Triple(21f, 13f, 11f))
            .let { if (compact) it.drop(2) else it }
        val (big, small, unit) = sizes.firstOrNull { (b, s, u) -> width(b, s, u) <= w } ?: sizes.last()
        FrequencyDigits(freqHz, onDelta, onTap, big, small, unit)
    }
}

/** The readout as it is read out: "100,300 MHz", with the Hz digits only when they are not zero. */
internal fun readoutText(freqHz: Long): String = app.pocketspectra.data.formatMhz(freqHz, if (freqHz % 1_000 == 0L) 3 else 6)

/** The digit swipes offered to a screen reader as actions: name and size of the step in Hz. */
private val READOUT_STEPS = listOf("1 MHz" to 1_000_000L, "100 kHz" to 100_000L, "10 kHz" to 10_000L, "1 kHz" to 1_000L)

/** Draws the digits; each one reacts to vertical swipes by changing its own decimal place. */
@Composable
private fun FrequencyDigits(freqHz: Long, onDelta: (Long) -> Unit, onTap: () -> Unit, bigDp: Float, smallDp: Float, unitDp: Float) {
    val fs = LocalDensity.current.fontScale
    val bigSp = (bigDp / fs).sp
    val smallSp = (smallDp / fs).sp
    val mhz = (freqHz / 1_000_000).toString()
    val khz = ((freqHz / 1_000) % 1_000).toString().padStart(3, '0')
    val hz = (freqHz % 1_000).toString().padStart(3, '0')
    val curDelta by rememberUpdatedState(onDelta)
    val stepPx = with(LocalDensity.current) { 22.dp.toPx() }

    /** One digit; [place] is its value in Hz (e.g. 1000 for the kHz digit). */
    @Composable
    fun Digit(ch: Char, place: Long, big: Boolean) {
        Text(
            ch.toString(),
            fontSize = if (big) bigSp else smallSp,
            fontFamily = FontFamily.Monospace,
            fontWeight = if (big) FontWeight.SemiBold else FontWeight.Normal,
            color = if (big) MaterialTheme.colorScheme.onBackground else TextDim,
            maxLines = 1,
            softWrap = false,
            modifier = Modifier.pointerInput(place) {
                var acc = 0f
                detectVerticalDragGestures(onDragStart = { acc = 0f }) { change, dy ->
                    change.consume()
                    acc += dy
                    while (acc <= -stepPx) { acc += stepPx; curDelta(place) }
                    while (acc >= stepPx) { acc -= stepPx; curDelta(-place) }
                }
            },
        )
    }

    val ctx = androidx.compose.ui.platform.LocalContext.current
    val clipboard = androidx.compose.ui.platform.LocalClipboardManager.current
    val curFreq by rememberUpdatedState(freqHz)
    val curTap by rememberUpdatedState(onTap)
    Row(
        verticalAlignment = Alignment.Bottom,
        // For a screen reader the readout is one button: it says the frequency instead of single
        // digits, a double tap opens the keypad, and the swipes on the digits are in its actions menu.
        // A long press on "MHz" copies the frequency, not one on the digits: a finger that rests on a
        // digit before it swipes tunes (double tap and hold copies with the screen reader).
        modifier = Modifier
            .pointerInput(Unit) { detectTapGestures { curTap() } }
            .clearAndSetSemantics {
                contentDescription = readoutText(freqHz)
                role = Role.Button
                onClick(label = tr("Frequenz eingeben")) { onTap(); true }
                onLongClick(label = copyFrequencyLabel()) { copyFrequency(ctx, clipboard, freqHz); true }
                customActions = READOUT_STEPS.flatMap { (name, hz) ->
                    listOf(
                        CustomAccessibilityAction(tr("{0} höher", name)) { curDelta(hz); true },
                        CustomAccessibilityAction(tr("{0} tiefer", name)) { curDelta(-hz); true },
                    )
                }
            },
    ) {
        mhz.forEachIndexed { i, c ->
            var place = 1_000_000L
            repeat(mhz.length - 1 - i) { place *= 10 }
            Digit(c, place, true)
        }
        Text(java.text.DecimalFormatSymbols.getInstance(app.pocketspectra.i18n.I18n.locale).decimalSeparator.toString(), fontSize = bigSp, fontFamily = FontFamily.Monospace, color = Accent, maxLines = 1)
        khz.forEachIndexed { i, c ->
            Digit(c, longArrayOf(100_000, 10_000, 1_000)[i], true)
        }
        Spacer(Modifier.width(3.dp))
        Box(Modifier.padding(bottom = (bigDp * 0.13f).dp)) {
            Row {
                hz.forEachIndexed { i, c -> Digit(c, longArrayOf(100, 10, 1)[i], false) }
            }
        }
        Text(
            " MHz",
            fontSize = (unitDp / fs).sp,
            color = TextDim,
            maxLines = 1,
            softWrap = false,
            modifier = Modifier
                .pointerInput(Unit) { detectTapGestures(onLongPress = { copyFrequency(ctx, clipboard, curFreq) }) { curTap() } }
                .padding(bottom = (bigDp * 0.2f).dp),
        )
    }
}

/** Phone-style keypad dialog for entering a frequency. */
@Composable
fun FrequencyKeypadDialog(
    initialHz: Long,
    onDismiss: () -> Unit,
    range: LongRange = app.pocketspectra.sdr.MIN_FREQ_HZ..app.pocketspectra.sdr.MAX_FREQ_HZ,
    onConfirm: (Long) -> Unit,
) {
    var text by rememberSaveable { mutableStateOf("") }
    var unitMhz by rememberSaveable { mutableStateOf(true) }
    val parsed: Long? = remember(text, unitMhz) { parseFrequency(text, if (unitMhz) 6 else 3) }
    val valid = parsed != null && parsed in range
    val ctx = androidx.compose.ui.platform.LocalContext.current
    val clipboard = androidx.compose.ui.platform.LocalClipboardManager.current

    AlertDialog(
        onDismissRequest = onDismiss,
        title = { Text(tr("Frequenz eingeben")) },
        text = {
            // scrolls: a phone held sideways is too low for the display and four rows of keys
            Column(Modifier.verticalScroll(rememberScrollState())) {
                Box(
                    Modifier.fillMaxWidth().clip(RoundedCornerShape(Corner.M)).background(Surface2).padding(14.dp),
                ) {
                    Text(
                        text.replace(',', java.text.DecimalFormatSymbols.getInstance(app.pocketspectra.i18n.I18n.locale).decimalSeparator).ifEmpty { String.format(app.pocketspectra.i18n.I18n.locale, "%.3f", initialHz / 1e6) },
                        fontSize = Type.Keypad,
                        fontFamily = FontFamily.Monospace,
                        color = if (text.isEmpty()) TextDim else MaterialTheme.colorScheme.onBackground,
                        modifier = Modifier.align(Alignment.CenterEnd),
                    )
                }
                Spacer(Modifier.height(8.dp))
                Row(horizontalArrangement = Arrangement.spacedBy(8.dp), verticalAlignment = Alignment.CenterVertically) {
                    FilterChip(selected = unitMhz, onClick = { unitMhz = true }, label = { Text("MHz", maxLines = 1, softWrap = false) })
                    FilterChip(selected = !unitMhz, onClick = { unitMhz = false }, label = { Text("kHz", maxLines = 1, softWrap = false) })
                    Spacer(Modifier.weight(1f))
                    // the frequency typed, else the one set: for another app or another field
                    IconButton(onClick = { copyFrequency(ctx, clipboard, parsed?.takeIf { valid } ?: initialHz) }) {
                        Icon(Icons.Default.ContentCopy, copyFrequencyLabel(), tint = Accent)
                    }
                    // a frequency from another app or a long press in this one: "145.500 MHz", "Freq: 446.00625", "145500 kHz"
                    IconButton(onClick = {
                        val shift = if (unitMhz) 6 else 3
                        val hz = clipboardText(clipboard)?.let { app.pocketspectra.data.parsePastedFrequency(it, shift, range) }
                        if (hz == null) android.widget.Toast.makeText(ctx, tr("Keine Frequenz in der Zwischenablage"), android.widget.Toast.LENGTH_SHORT).show()
                        // the typed form of the keypad (comma); out of the range the hint below says so
                        else text = app.pocketspectra.data.frequencyFieldText(hz, shift, ',')
                    }) { Icon(Icons.Default.ContentPaste, tr("Frequenz einfügen"), tint = Accent) }
                }
                Spacer(Modifier.height(8.dp))
                val keys = listOf("1", "2", "3", "4", "5", "6", "7", "8", "9", ",", "0", "⌫")
                keys.chunked(3).forEach { row ->
                    Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                        row.forEach { k ->
                            Box(
                                Modifier
                                    .weight(1f)
                                    .padding(vertical = 4.dp)
                                    .height(52.dp)
                                    .clip(RoundedCornerShape(Corner.M))
                                    .background(Surface2)
                                    .clickable {
                                        text = when (k) {
                                            "⌫" -> text.dropLast(1)
                                            "," -> if (text.contains(',')) text else text.ifEmpty { "0" } + ","
                                            else -> if (text.length < 12) text + k else text
                                        }
                                    },
                                contentAlignment = Alignment.Center,
                            ) {
                                if (k == "⌫") Icon(Icons.AutoMirrored.Filled.Backspace, tr("Löschen"))
                                else Text(if (k == ",") java.text.DecimalFormatSymbols.getInstance(app.pocketspectra.i18n.I18n.locale).decimalSeparator.toString() else k, fontSize = Type.Hero, textAlign = TextAlign.Center)
                            }
                        }
                    }
                }
                if (text.isNotEmpty() && !valid) {
                    Text(
                        tr("Bereich: {0} – {1} MHz", rangeMhz(range.first), rangeMhz(range.last)),
                        color = Warn,
                        fontSize = Type.Label,
                        modifier = Modifier.padding(top = 6.dp),
                    )
                }
            }
        },
        confirmButton = {
            TextButton(enabled = valid, onClick = { parsed?.let(onConfirm) }) { Text(tr("Abstimmen")) }
        },
        dismissButton = { TextButton(onClick = onDismiss) { Text(tr("Abbrechen")) } },
        containerColor = Surface1,
    )
}

/** Small heading above a group of controls. */
@Composable
fun SectionTitle(text: String, modifier: Modifier = Modifier) {
    Text(
        text.uppercase(),
        color = TextDim,
        fontSize = Type.Caption,
        fontWeight = FontWeight.SemiBold,
        letterSpacing = 1.sp,
        modifier = modifier.padding(top = 18.dp, bottom = 8.dp),
    )
}

/** Small coloured label (e.g. "STEREO", "SQUELCH", "SCAN"). */
@Composable
fun Badge(text: String, color: Color) {
    Text(
        text,
        color = color,
        fontSize = Type.Hint,
        fontWeight = FontWeight.Bold,
        maxLines = 1,
        softWrap = false,  // a badge never breaks; rows of badges scroll instead
        modifier = Modifier
            .clip(RoundedCornerShape(Corner.S))
            .background(color.copy(alpha = 0.15f))
            .padding(horizontal = 6.dp, vertical = 2.dp),
    )
}

/**
 * A typed frequency in Hz, exactly: [text] in MHz ([shift] 6) or kHz ([shift] 3), comma or point.
 * Through a Double, "1.005" MHz came out as 1 004 999 Hz and missed the stored channel.
 */
internal fun parseFrequency(text: String, shift: Int): Long? = runCatching {
    java.math.BigDecimal(text.trim().replace(',', '.')).movePointRight(shift)
        .setScale(0, java.math.RoundingMode.HALF_UP).longValueExact()
}.getOrNull()

/** "0,01" / "1766" for the range hint, with the decimal mark of the app language. */
internal fun rangeMhz(hz: Long): String =
    app.pocketspectra.data.localDecimal(java.math.BigDecimal(hz).movePointLeft(6).stripTrailingZeros().toPlainString().replace('.', ','))

