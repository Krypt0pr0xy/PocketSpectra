// SPDX-License-Identifier: GPL-2.0-or-later
package android.text.format

import java.time.chrono.IsoChronology
import java.time.format.DateTimeFormatterBuilder
import java.util.Locale

object DateFormat {
    /** Field order Java's lookup requires (Android accepts a skeleton in any order). */
    private const val ORDER = "GyQMLwEdBhHjCkKmsvz"

    /**
     * The locale's pattern for the fields in [skeleton] (Java 19+ has the same CLDR lookup). The
     * fields are put in the order Java requires first ("ddMMHHmm" → "MMddHHmm"); without a pattern
     * for them, the medium date and short time of the locale.
     */
    @JvmStatic fun getBestDateTimePattern(locale: Locale, skeleton: String): String {
        fun lookup(sk: String): String? = sk.takeIf { it.isNotEmpty() }?.let {
            runCatching { DateTimeFormatterBuilder.getLocalizedDateTimePattern(it, IsoChronology.INSTANCE, locale) }.getOrNull()
        }
        val runs = Regex("(.)\\1*").findAll(skeleton).map { it.value }.toList()
        val ordered = runs.sortedBy { ORDER.indexOf(it[0]).let { i -> if (i < 0) ORDER.length else i } }
        lookup(ordered.joinToString(""))?.let { return it }
        // Java resolves only the exact widths of its table ("Md", not "MMdd"): ask with the numeric
        // fields one letter wide, then widen them in the answer as asked
        val narrow = ordered.map { r -> if (r.length == 2 && r[0] in "MdHhkKms") r.substring(0, 1) else r }
        lookup(narrow.joinToString(""))?.let { p ->
            var out = p
            for (r in ordered) if (r.length == 2 && r[0] in "Md") out = out.replace(Regex("(?<![${r[0]}'])${r[0]}(?![${r[0]}])"), r)
            return out
        }
        // no pattern for date and time together in this locale: each on its own, joined
        val date = ordered.filter { it[0] in "GyQMLwEd" }.joinToString("")
        val time = ordered.filter { it[0] !in "GyQMLwEd" }.joinToString("")
        val d = if (date.isEmpty()) "" else lookup(date) ?: return skeleton
        val t = if (time.isEmpty()) "" else lookup(time) ?: return skeleton
        return listOf(d, t).filter { it.isNotEmpty() }.joinToString(", ")
    }
}
