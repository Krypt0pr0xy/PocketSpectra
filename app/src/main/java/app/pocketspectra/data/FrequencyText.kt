// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.data

import java.math.BigDecimal

/*
 * Frequencies as text between the app and the clipboard: the form a long press copies, and the
 * reading of what is pasted ("145.500 MHz", "145,5", "1 090,000 MHz", "Freq: 446.00625 MHz").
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

// One number: digits in groups of three with apostrophes ("1'090.000", Swiss), or digits with points
// and commas. Groups by spaces ("1 090,000", French) are joined afterwards, see [chains].
private val NUMBER = Regex("\\d{1,3}(?:['’]\\d{3})+(?:[.,]\\d+)?|\\d+(?:[.,]\\d+)*")
private val UNIT = Regex("\\s*([kmg]?hz)(?!\\p{L})", RegexOption.IGNORE_CASE)
// "145.5 M": a bare capital M after a number with decimals is MHz
private val BARE_M = Regex("\\s?M(?!\\p{L})")
// "7 MHz-Band", "7 MHz band": the name of a band, not a frequency
private val BAND_NAME = Regex("[-\\s]?band(?!\\p{L})", RegexOption.IGNORE_CASE)
// "2 m", "70 cm" after a whole number: a band, not a frequency
private val BAND = Regex("\\s+c?m(?!\\p{L})", RegexOption.IGNORE_CASE)
// "144-146 MHz", "87,5–108 MHz", "430 bis 440 MHz": the unit of the end belongs to the start too
private val RANGE_JOIN = Regex("\\s*[-–—~]\\s*|\\s+(?:bis|to|à|a|até|al|au)\\s+", RegexOption.IGNORE_CASE)
// "Kanal 1 446,00625", "CH 3 446 MHz": a channel number, never the thousands of what follows
private val CHANNEL_WORD = Regex("(?<!\\p{L})(?:kanal|kan|ch|chan|channel|canal|canale|kanaal)\\.?\\s*$", RegexOption.IGNORE_CASE)

// A paste is read up to this length: a long log or table must not hold the main thread.
private const val MAX_TEXT = 2048
// A number longer than this is no frequency (and its readings would cost for nothing).
private const val MAX_DIGITS = 30

/** [re] matches at [index] of [t] (anchored there, not searched for further on). */
private fun Regex.at(t: String, index: Int): MatchResult? = if (index > t.length) null else matchAt(t, index)

/** A channel word right before [index] ("Kanal 1", "CH 16"): looked for in a few characters only. */
private fun channelBefore(t: String, index: Int): Boolean = CHANNEL_WORD.containsMatchIn(t.substring(maxOf(0, index - 12), index))

/** Only white space from [index] to the end of [t]. */
private fun blankFrom(t: String, index: Int): Boolean {
    var i = index
    while (i < t.length) if (t[i++].isWhitespace().not()) return false
    return true
}

/** Decimal places of a unit: GHz 9, MHz 6, kHz 3, Hz 0. */
private fun unitShift(unit: String): Int = when (unit.lowercase()) {
    "ghz" -> 9
    "mhz" -> 6
    "khz" -> 3
    else -> 0
}

/** Full-width forms, narrow and non-breaking spaces, digits of other scripts as ASCII ("１４５．５", "٤٤٦"); U+2212 as a minus. */
private fun normalize(text: String): String =
    java.text.Normalizer.normalize(text, java.text.Normalizer.Form.NFKC).map { c ->
        when {
            c == '−' -> '-'
            c.isDigit() && c !in '0'..'9' -> '0' + Character.digit(c, 10)
            else -> c
        }
    }.joinToString("")

/**
 * A number in the text: where it is and how it is written; [grouped] when spaces grouped its
 * thousands, [parts] the numbers it was joined from.
 */
private class Token(val start: Int, val end: Int, val text: String, val grouped: Boolean = false, val parts: List<Token> = emptyList())

/** The numbers of [t] that are not glued to letters on the left, no time ("12:30") and not negative (an offset). */
private fun tokens(t: String): List<Token> = NUMBER.findAll(t).mapNotNull { m ->
    val s = m.range.first
    val before = t.getOrNull(s - 1)
    val skip = when {
        before == null -> false
        before.isLetter() || before == '.' || before == ',' || before == '\'' || before == '’' -> true
        before == ':' -> t.getOrNull(s - 2)?.isDigit() == true
        before == '-' -> t.getOrNull(s - 2)?.isDigit() != true  // "-0.600", not "144-146"
        else -> false
    }
    if (skip || m.value.length > MAX_DIGITS) null else Token(s, m.range.last + 1, m.value)
}.toList()

/**
 * The tokens with numbers grouped by spaces joined: thousands ("1 090,000": the first group up to
 * three digits, every next one exactly three) and decimals ("446,006 25": groups of three, the last
 * one right before a unit or the end). Not after a channel word ("Kanal 1 446,00625").
 */
private fun chains(t: String, raw: List<Token>): List<Token> {
    val out = mutableListOf<Token>()
    var i = 0
    while (i < raw.size) {
        val first = raw[i]
        val text = StringBuilder(first.text)
        var end = first.end
        var grouped = false
        var j = i + 1
        val canStart = !channelBefore(t, first.start)
        while (canStart && j < raw.size && raw[j].start == end + 1 && t[end] == ' ' && text.length + raw[j].text.length <= MAX_DIGITS) {
            val next = raw[j].text
            val plain = text.all { it.isDigit() }
            val thousands = plain && (grouped || (text.length <= 3 && text[0] != '0')) &&
                next.takeWhile { it.isDigit() }.length == 3 && next.none { it == '\'' || it == '’' }
            val mark = text.lastIndexOfAny(charArrayOf('.', ','))
            val frac = if (mark < 0) 0 else text.length - mark - 1
            val decimals = !plain && text.count { it == '.' || it == ',' } == 1 && frac > 0 && frac % 3 == 0 &&
                next.all { it.isDigit() } && next.length <= 3 &&
                (blankFrom(t, raw[j].end) || UNIT.at(t, raw[j].end) != null)
            if (!thousands && !decimals) break
            if (thousands) grouped = true
            text.append(next)
            end = raw[j].end
            j++
        }
        out += if (j == i + 1) first else Token(first.start, end, text.toString(), grouped, raw.subList(i, j))
        i = j
    }
    return out
}

/**
 * The readings of one number, the likelier first, and whether it has no decimal part. One point
 * or comma is a decimal mark ("145,500" = 145.5), but with three digits behind and no leading zero
 * it may also group thousands ("145,500" = 145500), tried second. Repeated marks group
 * ("145.500.000"); with both, the last is the decimal mark ("1,234.5", "1.234,5"). After groups by
 * spaces or apostrophes a point or comma is the decimal mark.
 */
private fun readings(s: String, spaceGrouped: Boolean): Pair<List<BigDecimal>, Boolean>? {
    val digits = s.filter { it != '\'' && it != '’' }
    val marks = digits.filter { it == '.' || it == ',' }
    val groups = digits.split('.', ',')
    if (spaceGrouped || digits.length != s.length) {
        return when (marks.length) {
            0 -> listOf(BigDecimal(digits)) to true
            1 -> listOf(BigDecimal(groups[0] + "." + groups[1])) to false
            else -> null
        }
    }
    if (marks.isEmpty()) return listOf(BigDecimal(digits)) to true
    if (marks.toSet().size == 2) {
        val dec = marks.last()
        if (marks.count { it == dec } != 1 || groups[0].startsWith('0') || groups.drop(1).dropLast(1).any { it.length != 3 }) return null
        return listOf(BigDecimal(groups.dropLast(1).joinToString("") + "." + groups.last())) to false
    }
    if (marks.length > 1) {
        if (groups[0].length > 3 || groups[0].startsWith('0') || groups.drop(1).any { it.length != 3 }) return null
        return listOf(BigDecimal(groups.joinToString(""))) to true
    }
    val asDecimal = BigDecimal(groups[0] + "." + groups[1])
    return if (groups[1].length == 3 && groups[0].length <= 3 && !groups[0].startsWith('0')) listOf(asDecimal, BigDecimal(groups[0] + groups[1])) to false
    else listOf(asDecimal) to false
}

/** [v] in a unit with [shift] decimal places as whole Hz; null when it is not whole Hz or too large. */
private fun toHz(v: BigDecimal, shift: Int): Long? = runCatching {
    v.movePointRight(shift).let { if (it.stripTrailingZeros().scale() > 0) null else it.longValueExact() }
}.getOrNull()

/** A number that may be the frequency: its readings in Hz, the likelier first (never 0 Hz). */
private class Candidate(val hz: List<Long>, val unit: Int?, val decimal: Boolean)

/** The unit right after the number ending at [end] (GHz/MHz/kHz/Hz, or "M" after decimals), as decimal places. */
private fun unitAt(t: String, end: Int, decimals: Boolean): Int? =
    UNIT.at(t, end)?.let { unitShift(it.groupValues[1]) } ?: if (decimals && BARE_M.at(t, end) != null) 6 else null

/**
 * The candidates among [list]: not followed by letters other than a unit ("10m", "1e6", "145.5abc"),
 * by a band ("2 m", "70 cm", "7 MHz-Band" after a whole number) or by ":" ("Kanal 1:", "12:30"),
 * and no whole number right after a channel word ("Kanal 1 446"). The start of a range
 * ("87,5–108 MHz") takes the unit of its end, and the end is no candidate of its own; a start of 0
 * or outside [range] leaves the end ("0-30 MHz"). Null when the only numbers cannot be read
 * ("1.2.3"): no frequency rather than a guess.
 */
private fun candidates(t: String, list: List<Token>, shift: Int, range: LongRange?): List<Candidate>? {
    val out = mutableListOf<Candidate>()
    var invalid = false
    var skipNext = false
    list.forEachIndexed { i, tok ->
        if (skipNext) { skipNext = false; return@forEachIndexed }
        val read = readings(tok.text, tok.grouped)
        if (read == null) { invalid = true; return@forEachIndexed }
        val (values, whole) = read
        if (whole && channelBefore(t, tok.start)) return@forEachIndexed
        var unit = unitAt(t, tok.end, !whole)
        if (unit != null && whole) {
            // "the 433 MHz band" names a band; "433.92 MHz band" is a frequency in it
            val unitEnd = (UNIT.at(t, tok.end) ?: BARE_M.at(t, tok.end))!!.range.last + 1
            if (BAND_NAME.at(t, unitEnd) != null) return@forEachIndexed
        } else if (unit == null) {
            val after = t.getOrNull(tok.end)
            if (after != null && (after.isLetter() || after == ':')) return@forEachIndexed
            if (whole && BAND.at(t, tok.end) != null) return@forEachIndexed
            val next = list.getOrNull(i + 1)
            val join = next?.let { RANGE_JOIN.at(t, tok.end) }?.takeIf { it.range.last + 1 == next.start }
            if (next != null && join != null) {
                val endUnit = UNIT.at(t, next.end)?.let { unitShift(it.groupValues[1]) }
                if (endUnit != null) {
                    val startHz = values.mapNotNull { toHz(it, endUnit) }.filter { it > 0 }
                    // "0-30 MHz": the start says nothing, the end is the frequency
                    if (startHz.isEmpty() || (range != null && startHz.none { it in range })) return@forEachIndexed
                    unit = endUnit
                    skipNext = true
                }
            }
        }
        val u = unit
        val hz = (if (u != null) values.mapNotNull { toHz(it, u) } else unitless(values, whole, shift, range)).filter { it > 0 }
        if (hz.isEmpty()) invalid = true else out += Candidate(hz, u, !whole)
    }
    return if (out.isEmpty() && invalid) null else out
}

/**
 * Readings of a number without unit: in the field's unit; a whole number that is outside [range]
 * there is taken by its size, from 1 000 000 on as Hz, from 1 000 on as kHz ("145500000" and
 * "145500" in a MHz field are 145.5 MHz). Decimals that are no whole Hz in a kHz field are MHz.
 */
private fun unitless(values: List<BigDecimal>, whole: Boolean, shift: Int, range: LongRange?): List<Long> {
    val own = values.mapNotNull { toHz(it, shift) }
    if (own.isEmpty()) return if (shift < 6) values.mapNotNull { toHz(it, 6) } else own
    if (range == null || own.any { it in range } || !whole) return own
    val v = values.first()
    val bySize = when {
        v >= BigDecimal(1_000_000) -> toHz(v, 0)
        v >= BigDecimal(1_000) && shift > 3 -> toHz(v, 3)
        else -> null
    }
    return listOfNotNull(bySize) + own
}

/** The frequency of [list]: of the numbers with a unit or, without any, of those without. */
private fun pick(list: List<Candidate>, range: LongRange?): Long? {
    fun Candidate.best() = hz.firstOrNull { range == null || it in range } ?: hz.first()
    fun Candidate.inRange() = range == null || best() in range
    val withUnit = list.filter { it.unit != null }
    val chosen = if (withUnit.isNotEmpty()) {
        // kHz, MHz, GHz before Hz: "CTCSS 88.5 Hz 145.500 MHz"
        withUnit.firstOrNull { it.inRange() && it.unit != 0 } ?: withUnit.firstOrNull { it.inRange() }
            ?: withUnit.firstOrNull { it.unit != 0 } ?: withUnit.first()
    } else {
        // a decimal part makes a frequency, not a channel or band number: "4 446.5"
        list.firstOrNull { it.decimal && it.inRange() } ?: list.firstOrNull { it.inRange() }
            ?: list.firstOrNull { it.decimal } ?: list.firstOrNull()
    }
    return chosen?.best()
}

/**
 * The frequency in [text] in Hz, or null when there is none.
 *
 * Numbers with a unit (GHz, MHz, kHz, Hz, any case, with or without a space) come first, kHz and
 * up before Hz; without any unit, a number with a decimal part comes before a whole one. Among
 * those the first inside [range] wins, else the first. Surrounding text is skipped ("Freq:
 * 145.500 MHz"), and so are names ("PMR446", "DCF77"), bands ("2 m", "70cm"), times ("12:30"),
 * channel numbers before ":" or after "Kanal"/"CH", and negative numbers (offsets). Of a range
 * ("87,5–108 MHz", "144-146 MHz", "430 bis 440 MHz") the start is taken.
 *
 * Decimal comma or point; thousands in groups of three by space ("1 090,000 MHz"), apostrophe
 * ("1'090.000 MHz"), points or commas ("145.500.000 Hz"). A number without unit is read in the
 * field's unit, [shift] decimal places (6 for MHz, 3 for kHz), a whole one outside [range] there
 * by its size. Values are whole Hz, never rounded. When nothing is inside [range], the first
 * reading is returned, so the field shows its own range error.
 */
fun parsePastedFrequency(text: String, shift: Int = 6, range: LongRange? = null): Long? {
    val t = normalize(text.take(MAX_TEXT))
    val joined = chains(t, tokens(t))
    val first = candidates(t, joined, shift, range)?.let { pick(it, range) }
    if (first == null || range == null || first in range) return first
    // a group by spaces without unit that leads outside the range may have been two numbers:
    // "4 446.5"; with a unit it stays one ("2 400 MHz" is above the stick, not 400 MHz)
    val split = joined.flatMap { if (it.parts.isNotEmpty() && unitAt(t, it.end, true) == null) it.parts else listOf(it) }
    if (split.size == joined.size) return first
    val second = candidates(t, split, shift, range)?.let { pick(it, range) }
    return if (second != null && second in range) second else first
}

/** [hz] as typed into a field in the unit with [shift] decimal places: "145,5" (MHz, comma), "77.5" (kHz, point). */
fun frequencyFieldText(hz: Long, shift: Int = 6, decimalMark: Char = ','): String =
    BigDecimal(hz).movePointLeft(shift).stripTrailingZeros().toPlainString().replace('.', decimalMark)

/**
 * The text a frequency field shows after a paste, or null to keep the edit as it is. Only a paste
 * that replaces the whole field ([old] empty, or all of it selected from [selStart] to [selEnd])
 * with two or more characters counts; typing, deleting and inserting into what is there stay as
 * they are. A pasted number the field reads by itself inside [range] stays too. Otherwise the
 * frequency found in the pasted text, in the field's unit with [decimalMark]; null when there is
 * none, so the field shows its own error.
 */
fun pastedFieldText(old: String, selStart: Int, selEnd: Int, new: String, shift: Int = 6, range: LongRange? = null, decimalMark: Char = ','): String? {
    val whole = old.isEmpty() || (minOf(selStart, selEnd) == 0 && maxOf(selStart, selEnd) == old.length)
    if (!whole || new.length < 2 || new == old) return null
    val typed = runCatching { toHz(BigDecimal(new.replace(',', '.')), shift) }.getOrNull()
    if (typed != null && (range == null || typed in range)) return null
    val hz = parsePastedFrequency(new, shift, range) ?: return null
    return frequencyFieldText(hz, shift, decimalMark)
}
