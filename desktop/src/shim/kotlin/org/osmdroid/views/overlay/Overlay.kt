// SPDX-License-Identifier: GPL-2.0-or-later
package org.osmdroid.views.overlay

import android.graphics.Canvas
import android.view.MotionEvent
import org.osmdroid.views.MapView

/** A layer above the map, drawn and tapped like an osmdroid overlay. */
abstract class Overlay {
    @Deprecated("osmdroid API")
    open fun draw(c: Canvas, mv: MapView, shadow: Boolean) {}
    open fun onSingleTapConfirmed(e: MotionEvent, mv: MapView): Boolean = false
}
