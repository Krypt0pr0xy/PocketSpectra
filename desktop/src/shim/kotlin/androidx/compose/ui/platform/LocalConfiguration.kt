// SPDX-License-Identifier: GPL-2.0-or-later
package androidx.compose.ui.platform

import androidx.compose.runtime.compositionLocalOf

/** Window size in dp, as Android's Configuration gives it; the Linux window provides it. */
class Configuration(@JvmField val screenWidthDp: Int, @JvmField val screenHeightDp: Int)

val LocalConfiguration = compositionLocalOf { Configuration(1280, 800) }
