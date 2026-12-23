// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.data

import android.content.Context
import androidx.test.core.app.ApplicationProvider
import org.junit.Assert.assertEquals
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.annotation.Config

/** What one start of the app stores, the next start reads: a second [Prefs] on the same file. */
@RunWith(RobolectricTestRunner::class)
@Config(sdk = [34], application = android.app.Application::class)
class PrefsTest {
    private val ctx get() = ApplicationProvider.getApplicationContext<Context>()

    /** The switch of the interference filter and the lines marked by hand survive a restart. */
    @Test fun spurSettingsSurviveARestart() {
        val lines = listOf(433_920_000.0 to 2_000f, 145_500_000.0 to 500f)
        Prefs(ctx).apply {
            spurFilter = false
            setSpurManualFor("stick A", lines)
        }
        val next = Prefs(ctx)
        assertEquals(false, next.spurFilter)
        assertEquals(lines, next.spurManualFor("stick A"))
        assertEquals(emptyList<Pair<Double, Float>>(), next.spurManualFor("stick B"))
    }
}
