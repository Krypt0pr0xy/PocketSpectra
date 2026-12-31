// SPDX-License-Identifier: GPL-2.0-or-later
package android.os

/** No Android version on Linux: code that asks gets 0, the oldest (the app shows its own notes, e.g. "copied"). */
object Build {
    object VERSION {
        const val SDK_INT = 0
    }
}
