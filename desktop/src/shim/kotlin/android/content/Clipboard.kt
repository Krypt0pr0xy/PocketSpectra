// SPDX-License-Identifier: GPL-2.0-or-later
package android.content

import java.awt.Toolkit
import java.awt.datatransfer.StringSelection

class ClipData private constructor(val text: String) {
    companion object {
        fun newPlainText(label: CharSequence?, text: CharSequence): ClipData = ClipData(text.toString())
    }
}

class ClipboardManager {
    fun setPrimaryClip(c: ClipData) = setText(c.text)
    fun setText(s: String) {
        runCatching { Toolkit.getDefaultToolkit().systemClipboard.setContents(StringSelection(s), null) }
    }
}

abstract class BroadcastReceiver {
    abstract fun onReceive(c: Context, intent: Intent)
}
