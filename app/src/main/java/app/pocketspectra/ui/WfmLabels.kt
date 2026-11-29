// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.ui

import app.pocketspectra.i18n.tr

import androidx.compose.runtime.Composable
import app.pocketspectra.data.formatBandwidth
import app.pocketspectra.sdr.SignalState
import kotlin.math.roundToInt

/**
 * Stereo indicator for a station with pilot tone. The receiver blends towards mono when the
 * station is weak or a neighbour disturbs it, so the badge shows how much stereo is left.
 */
@Composable
fun StereoBadge(sig: SignalState) {
    when {
        sig.stereoShare >= 0.75f -> Badge("STEREO", Good)
        sig.stereoShare >= 0.05f -> Badge("STEREO ${(sig.stereoShare * 100).roundToInt()} %", Warn)
        else -> Badge("MONO", TextDim)
    }
}

/** Width label; with the automatic UKW width it adds the width in use, e.g. "Auto · 110 kHz". */
fun widthLabel(bw: Int, sig: SignalState, active: Boolean): String =
    if (bw <= 0 && active && sig.wfmWidth > 0) tr("Auto · {0} kHz", sig.wfmWidth / 1000) else formatBandwidth(bw)
