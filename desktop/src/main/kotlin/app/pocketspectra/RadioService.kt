// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra

import android.content.Context

/**
 * Linux: no foreground service and no notification; the window itself shows what plays.
 * [refresh] is called where Android updates the notification.
 */
class RadioService {
    companion object {
        fun refresh(ctx: Context) {}
    }
}
