// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.ui

import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.compositeOver
import androidx.compose.ui.graphics.luminance
import org.junit.Assert.assertTrue
import org.junit.Test

/**
 * Every theme (style x light/dark) is readable: text, dimmed text, accent, status colours and the
 * drawing colours of the spectrum reach WCAG contrast on every surface they are used on
 * (4.5:1 for text, 3:1 for large text, icons and lines).
 */
class ThemeContrastTest {
    private fun ratio(a: Color, b: Color): Double {
        val la = a.luminance() + 0.05; val lb = b.luminance() + 0.05
        return maxOf(la, lb) / minOf(la, lb)
    }

    @Test fun allThemesReadable() {
        val bad = mutableListOf<String>()
        for (style in ThemeStyle.entries) for (dark in listOf(true, false)) {
            val p = AppTheme.palette(style, dark)
            val name = "${style.name}-${if (dark) "dunkel" else "hell"}"
            fun need(what: String, fg: Color, bg: Color, min: Double) {
                val r = ratio(fg, bg)
                if (r < min) bad += "$name: $what %.2f:1 (< %.1f)".format(r, min)
            }
            assertTrue("$name: dark flag", p.dark == dark)
            val surfaces = listOf("Hintergrund" to p.bg, "Fläche 1" to p.surface1, "Fläche 2" to p.surface2, "Auswahl" to p.selected)
            for ((sn, s) in surfaces) {
                need("Text auf $sn", p.text, s, 4.5)
                need("gedimmter Text auf $sn", p.textDim, s, 4.5)
                need("Akzent auf $sn", p.accent, s, if (sn == "Fläche 2" || sn == "Auswahl") 3.0 else 4.5)
                for ((cn, c) in listOf("Gut" to p.good, "Warnung" to p.warn, "Fehler" to p.bad))
                    need("$cn auf $sn", c, s, if (sn == "Fläche 2" || sn == "Auswahl") 3.0 else 4.5)
            }
            need("Text auf Akzent", p.onAccent, p.accent, 4.5)
            need("Text auf gefüllter Taste", p.onAccentDim, p.accentDim, 4.5)
            need("Text auf gewähltem Chip", p.onSecondaryContainer, p.secondaryContainer, 4.5)
            need("Text auf Spektrum", p.text, p.canvas, 4.5)
            need("Skala auf Spektrum", p.textDim, p.canvas, 4.5)
            need("Kurve auf Spektrum", p.accent, p.canvas, 3.0)
            need("Rahmen auf Hintergrund", p.outline, p.bg, 1.5)
            // colours that are not the theme's own: band plan (text on its badge, dot/bar) and the
            // aircraft altitude colours on the radar canvas
            // a band row is Surface2, the current one Selected; the filter chips' dots sit on Surface1
            for (c in app.pocketspectra.data.BandCategory.entries) for ((sn, s) in listOf("Fläche 1" to p.surface1, "Fläche 2" to p.surface2, "Auswahl" to p.selected)) {
                val t = badgeColor(c.color, p, s)
                need("Bandplan ${c.name} als Text auf $sn", t, t.copy(alpha = 0.15f).compositeOver(s), 4.5)
                need("Bandplan ${c.name} als Punkt auf $sn", markColor(c.color, p, s), s, 3.0)
            }
            for (ft in listOf(null, 1000, 10_000, 25_000, 40_000)) need("Höhenfarbe $ft ft auf dem Radar", altitudeColor(ft, onLight = !p.dark), p.canvas, 3.0)
        }
        assertTrue("Kontrast zu gering:\n" + bad.joinToString("\n"), bad.isEmpty())
    }

    @Test fun standardDarkIsTheOriginalLook() {
        // the default theme keeps the colours the app had before themes existed
        val p = AppTheme.palette(ThemeStyle.STANDARD, true)
        assertTrue(p.accent == Color(0xFF4FD1C5) && p.bg == Color(0xFF0E1116) && p.surface1 == Color(0xFF161B22) &&
            p.surface2 == Color(0xFF1E252E) && p.textDim == Color(0xFF8B96A3) && p.text == Color(0xFFE6EDF3) &&
            p.canvas == Color(0xFF080A0E) && p.selected == Color(0xFF17332F) && p.accentDim == Color(0xFF29726C))
        assertTrue(AppTheme.style == ThemeStyle.STANDARD && AppTheme.mode == ThemeMode.DARK)
    }
}
