// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.data

import java.math.BigDecimal
import java.math.RoundingMode

/*
 * Frequencies as text between the app and the clipboard: the form a long press copies, and the
 * reading of what is pasted ("145.500 MHz", "145,5", "145 500 000 Hz", "Freq: 446.00625 MHz").
 * Pure Kotlin, no locale: the decimal mark of a field is passed in.
 */

/**
 * The text a long press copies: kHz below 30 MHz as the app shows it ("77.5 kHz", "7100 kHz"),
 * MHz above with at least three decimals ("145.500 MHz", "446.00625 MHz"). Always a decimal
 * point, which other apps read and [parsePastedFrequency] reads back to the same Hz.
 */
fun frequencyClipText(hz: Long): String =
    if (hz < 30_000_000) "${BigDecimal(hz).movePointLeft(3).stripTrailingZeros().toPlainString()} kHz"
    else BigDecimal(hz).movePointLeft(6).stripTrailingZeros().let { if (it.scale() < 3) it.setScale(3) else it }.toPlainString() + " MHz"

// A number not glued to letters or other digits ("PMR446", "DCF77" are names), then an optional unit.
// The first form is an integer in groups of three with spaces or apostrophes ("145 500 000",
// "145'500'000"); it is not taken when a decimal part follows, so "Kanal 1 446.5" stays two numbers.
private val NUMBER = Regex(
    "(?<![\\p{L}\\d.,'’])" +
        "(\\d{1,3}(?:[ \\u00A0\\u202F'’]\\d{3})+(?!\\d|[.,]\\d)|\\d+(?:[.,]\\d+)*)" +
        "(?:[ \\u00A0\\u202F]*([kmg]?hz)(?!\\p{L}))?",
    RegexOption.IGNORE_CASE,
)

/** Decimal places of a unit: GHz 9, MHz 6, kHz 3, Hz 0. */
private fun unitShift(unit: String): Int = when (unit.lowercase()) {
    "ghz" -> 9
    "mhz" -> 6
    "khz" -> 3
    else -> 0
}

/**
 * The readings of one number, the likelier first, and whether it has no decimal part. One point
 * or comma is a decimal mark ("145,500" = 145.5), but with three digits behind it may also group
 * thousands ("145,500" = 145500), tried second. Repeated marks group ("145.500.000"); with both,
 * the last is the decimal mark ("1,234.5", "1.234,5").
 */
private fun readings(s: String): Pair<List<BigDecimal>, Boolean>? {
    val digits = s.filter { it.isDigit() || it == '.' || it == ',' }
    if (digits.length != s.length) return listOf(BigDecimal(s.filter { it.isDigit() })) to true  // spaces or apostrophes group
    val marks = digits.filter { it == '.' || it == ',' }
    if (marks.isEmpty()) return listOf(BigDecimal(digits)) to true
    val groups = digits.split('.', ',')
    if (marks.toSet().size == 2) {
        val dec = marks.last()
        if (marks.count { it == dec } != 1 || groups.drop(1).dropLast(1).any { it.length != 3 }) return null
        return listOf(BigDecimal(groups.dropLast(1).joinToString("") + "." + groups.last())) to false
    }
    if (marks.length > 1) {
        if (groups.drop(1).any { it.length != 3 }) return null
        return listOf(BigDecimal(groups.joinToString(""))) to true
    }
    val asDecimal = BigDecimal(groups[0] + "." + groups[1])
    return if (groups[1].length == 3 && groups[0].length <= 3) listOf(asDecimal, BigDecimal(groups[0] + groups[1])) to false
    else listOf(asDecimal) to false
}

private fun toHz(v: BigDecimal, shift: Int): Long? =
    runCatching { v.movePointRight(shift).setScale(0, RoundingMode.HALF_UP).longValueExact() }.getOrNull()

/**
 * The first frequency in [text] in Hz, or null when there is no number in it.
 *
 * Takes the first number with a unit (GHz, MHz, kHz, Hz, any case, with or without a space) and,
 * when no number has one, the first number; surrounding text is skipped ("Freq: 145.500 MHz").
 * Decimal comma or point, thousands in groups of three by space, apostrophe, point or comma.
 * A number without unit is read in the field's unit, [shift] decimal places (6 for MHz, 3 for kHz).
 * When [range] is given, a reading inside it is preferred: "145,500 kHz" is 145.5 kHz, but a
 * whole number without unit that cannot be meant in the field's unit is tried as kHz and as Hz
 * ("145500000" in a MHz field is 145.5 MHz). When nothing is inside, the first reading is
 * returned, so the field shows its own range error.
 */
fun parsePastedFrequency(text: String, shift: Int = 6, range: LongRange? = null): Long? {
    val found = NUMBER.findAll(text).toList()
    val m = found.firstOrNull { it.groups[2] != null } ?: found.firstOrNull() ?: return null
    val (values, whole) = readings(m.groupValues[1]) ?: return null
    val unit = m.groups[2]?.value
    val shifts = when {
        unit != null -> listOf(unitShift(unit))
        whole && range != null -> listOf(shift, 3, 0).distinct()
        else -> listOf(shift)
    }
    val all = shifts.flatMap { sh -> values.mapNotNull { toHz(it, sh) } }
    return (if (range != null) all.firstOrNull { it in range } else null) ?: all.firstOrNull()
}

/** [hz] as typed into a field in the unit with [shift] decimal places: "145,5" (MHz, comma), "77.5" (kHz, point). */
fun frequencyFieldText(hz: Long, shift: Int = 6, decimalMark: Char = ','): String =
    BigDecimal(hz).movePointLeft(shift).stripTrailingZeros().toPlainString().replace('.', decimalMark)

/**
 * The new text of a frequency field after a change from [old] to [new]. Typing one character
 * stays as it is; a paste that the field cannot read on its own ("145.500 MHz", "Freq: 145.5",
 * "145500000" in a MHz field) becomes the frequency in the field's unit. A paste without any
 * frequency stays as it is, so the field shows its own error.
 */
fun frequencyFieldEdit(old: String, new: String, shift: Int = 6, range: LongRange? = null, decimalMark: Char = ','): String {
    val plain = new.all { it.isDigit() || it == '.' || it == ',' }
    if (plain) {
        if (singleEdit(old, new)) return new
        val typed = runCatching { toHz(BigDecimal(new.replace(',', '.')), shift) }.getOrNull()
        if (typed != null && (range == null || typed in range)) return new
    }
    val hz = parsePastedFrequency(new, shift, range) ?: return new
    return frequencyFieldText(hz, shift, decimalMark)
}

/** [new] is [old] with one character typed or deleted. */
private fun singleEdit(old: String, new: String): Boolean {
    if (kotlin.math.abs(old.length - new.length) > 1) return false
    val p = old.commonPrefixWith(new).length
    val s = old.drop(p).commonSuffixWith(new.drop(p)).length
    return maxOf(old.length, new.length) - p - s <= 1
}
