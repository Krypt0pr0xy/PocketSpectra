// SPDX-License-Identifier: GPL-2.0-or-later
package androidx.compose.ui.platform

import android.content.Context
import androidx.compose.runtime.staticCompositionLocalOf

/** The one application [Context] of the Linux build. */
val LocalContext = staticCompositionLocalOf { DesktopContext.app }

object DesktopContext { val app = Context() }
