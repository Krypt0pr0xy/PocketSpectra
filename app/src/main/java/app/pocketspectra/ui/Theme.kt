// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.ui

import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.darkColorScheme
import androidx.compose.runtime.Composable
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp

// App colours: one dark theme (the app is used outdoors and at night; the waterfall needs a dark background)
val Accent = Color(0xFF4FD1C5)
val AccentDim = Color(0xFF29726C)  // filled buttons / containers (light text 4.8:1)
// background of selected or highlighted rows and cards; dimmed text on it still reaches 4.5:1
val Selected = Color(0xFF17332F)

/** Thin accent frame that marks the selected row/card (the background alone is close to Surface2). */
fun selectedBorder(selected: Boolean): androidx.compose.foundation.BorderStroke? =
    if (selected) androidx.compose.foundation.BorderStroke(1.dp, Accent.copy(alpha = 0.6f)) else null
val Bg = Color(0xFF0E1116)
val Surface1 = Color(0xFF161B22)
val Surface2 = Color(0xFF1E252E)
val TextDim = Color(0xFF8B96A3)
val Good = Color(0xFF5BD67C)
val Warn = Color(0xFFF2B33D)
val Bad = Color(0xFFEF6461)

private val scheme = darkColorScheme(
    primary = Accent,
    onPrimary = Color(0xFF00201D),
    primaryContainer = AccentDim,
    onPrimaryContainer = Color.White,
    secondary = Color(0xFF9CC9FF),
    secondaryContainer = Color(0xFF243447),
    onSecondaryContainer = Color(0xFFD6E6FF),
    background = Bg,
    onBackground = Color(0xFFE6EDF3),
    surface = Bg,
    onSurface = Color(0xFFE6EDF3),
    surfaceVariant = Color(0xFF1F262F),  // not equal to Surface2, so text on Surface2 stays light
    onSurfaceVariant = TextDim,
    surfaceContainer = Surface1,
    surfaceContainerLow = Surface1,
    surfaceContainerHigh = Surface2,
    surfaceContainerHighest = Color(0xFF26303B),
    outline = Color(0xFF3A4552),
    outlineVariant = Color(0xFF2A333E),
    error = Bad,
)

val TextMain = Color(0xFFE6EDF3)

// Drawing colours of the spectrum, waterfall, radar and sky plot (dark canvas backgrounds)
val CanvasBg = Color(0xFF080A0E)
val GridLine = Color(0x22FFFFFF)          // spectrum grid
val GridLineDim = Color(0x223A4552)       // radar / sky plot rings and axes
val ScaleText = Color(0xFF8B96A3)         // frequency scale (6.6:1 on the canvas)
val BandText = Color(0xFFE8ECF1)          // band plan stripe labels
val ChannelMarker = Color(0x33FFFFFF)     // filter width around the tuned frequency
val TuneLine = Color(0xFFFF5A5A)          // tuned frequency

/**
 * Aircraft colour by altitude, the same hues on the radar and on the map: below 5000 ft orange,
 * below 20000 ft green, below 32000 ft blue, above violet. [onLight] gives darker shades for the
 * light street map, otherwise brighter ones for the dark radar.
 */
fun altitudeColor(ft: Int?, onLight: Boolean): Color = when {
    ft == null -> if (onLight) Color(0xFF8A939E) else TextDim
    ft < 5000 -> if (onLight) Color(0xFFF08C2E) else Color(0xFFF2A65A)
    ft < 20000 -> if (onLight) Color(0xFF43A047) else Color(0xFF8BD17C)
    ft < 32000 -> if (onLight) Color(0xFF1E9BD7) else Color(0xFF6FB8FF)
    else -> if (onLight) Color(0xFF5E5CE6) else Color(0xFFA99BFF)
}

/** Type scale (sp). Every text in the app uses one of these sizes. */
object Type {
    val Tiny = 10.sp      // labels drawn on maps, spectrum and radar, small counters
    val Hint = 11.sp      // explanations under controls
    val Caption = 12.sp   // secondary lines, meta data
    val Label = 13.sp     // control labels, compact rows
    val Body = 14.sp
    val Lead = 15.sp      // list item titles
    val Title = 16.sp     // card and section titles
    val Large = 18.sp     // panel titles, callsigns
    val Heading = 20.sp
    val Sheet = 22.sp     // bottom sheet titles
    val Hero = 24.sp      // onboarding page titles, keypad digits
    val Display = 26.sp   // large values (app name, big readouts)
    val Keypad = 32.sp    // frequency in the keypad dialog
}

/** Corner radii (dp). */
object Corner {
    val XS = 4.dp         // thin bars and indicators
    val S = 8.dp          // badges, small overlays
    val M = 12.dp         // cards, list rows, buttons
    val L = 16.dp         // panels, sheets, canvases
}

/** One type scale for the whole app (sizes in sp, German texts tend to be long). */
private val typography = androidx.compose.material3.Typography().let { t ->
    t.copy(
        titleLarge = t.titleLarge.copy(fontSize = Type.Heading, fontWeight = FontWeight.Bold),
        titleMedium = t.titleMedium.copy(fontSize = Type.Title, fontWeight = FontWeight.SemiBold),
        bodyLarge = t.bodyLarge.copy(fontSize = Type.Lead),
        bodyMedium = t.bodyMedium.copy(fontSize = Type.Body),
        bodySmall = t.bodySmall.copy(fontSize = Type.Caption),
        labelLarge = t.labelLarge.copy(fontSize = Type.Body, fontWeight = FontWeight.SemiBold),
    )
}

/** Material 3 theme with the colours and type scale above. */
@Composable
fun PocketSpectraTheme(content: @Composable () -> Unit) {
    MaterialTheme(colorScheme = scheme, typography = typography) {
        // light text everywhere, also where no Surface/Scaffold sets a content colour
        androidx.compose.runtime.CompositionLocalProvider(
            androidx.compose.material3.LocalContentColor provides TextMain,
            content = content,
        )
    }
}
