// SPDX-License-Identifier: GPL-2.0-or-later
package android.text.format

import java.text.SimpleDateFormat
import java.util.Locale
import java.util.TimeZone
import kotlin.test.Test
import kotlin.test.assertEquals
import kotlin.test.assertTrue

/** A skeleton in any order gives the locale's pattern, as on Android ("28122238" was shown before). */
class DateFormatTest {
    private fun fmt(skeleton: String, locale: Locale): String {
        val f = SimpleDateFormat(DateFormat.getBestDateTimePattern(locale, skeleton), locale)
        f.timeZone = TimeZone.getTimeZone("UTC")
        return f.format(java.util.Date(1_798_497_480_000L))  // 2026-12-28 22:38 UTC
    }

    @Test fun skeletonInAnyOrder() {
        val de = fmt("ddMMHHmm", Locale.GERMAN)
        assertTrue(de.contains("28.12") && de.contains("22:38"), de)
        assertEquals(fmt("MMddHHmm", Locale.GERMAN), de)
        val en = fmt("ddMMHHmm", Locale.US)
        assertTrue(en.contains("12/28") && en.contains("22:38"), en)
    }
}
