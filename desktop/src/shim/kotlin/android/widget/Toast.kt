// SPDX-License-Identifier: GPL-2.0-or-later
package android.widget

import android.content.Context
import kotlinx.coroutines.flow.MutableStateFlow

/** Short message at the bottom of the window (the window shows [Toast.current]). */
class Toast private constructor(private val text: String) {
    fun show() { current.value = text to System.currentTimeMillis() }
    companion object {
        const val LENGTH_SHORT = 0
        const val LENGTH_LONG = 1
        val current = MutableStateFlow<Pair<String, Long>?>(null)
        fun makeText(ctx: Context, text: CharSequence, duration: Int) = Toast(text.toString())
    }
}
