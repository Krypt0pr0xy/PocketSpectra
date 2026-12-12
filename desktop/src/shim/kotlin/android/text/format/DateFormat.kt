// SPDX-License-Identifier: GPL-2.0-or-later
package android.text.format

import java.time.chrono.IsoChronology
import java.time.format.DateTimeFormatterBuilder
import java.util.Locale

object DateFormat {
    /** The locale's pattern for the fields in [skeleton] (Java 19+ has the same CLDR lookup). */
    @JvmStatic fun getBestDateTimePattern(locale: Locale, skeleton: String): String = runCatching {
        DateTimeFormatterBuilder.getLocalizedDateTimePattern(skeleton, IsoChronology.INSTANCE, locale)
    }.getOrDefault(skeleton)
}
